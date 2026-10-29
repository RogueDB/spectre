#ifndef SYMBOL_INDEX_H
#define SYMBOL_INDEX_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rogue
{
    enum class SymbolKind : uint8_t
    {
        Unknown = 0,
        MemberVariable = 1,
        MemberFunction = 2,
        LocalVariable = 3,
        Parameter = 4,
        Function = 5,
        ClassOrStruct = 6,
        Namespace = 7,
        EnumConstant = 8
    };

    // Materialized boundary structs returned to callers / passed in from extractors
    struct IndexedSymbol
    {
        std::string m_name{};
        SymbolKind m_kind{ SymbolKind::Unknown };
        std::string m_ownerType{};
        std::string m_returnType{};
        std::string m_filePath{};
        uint32_t m_lineNumber{ 0U }; // 1-based
        uint32_t m_column{ 0U };     // 0-based byte column
        std::string m_signature{};
        bool m_isImplementation{ false };
    };

    struct InheritanceEdge
    {
        std::string m_derivedType{};
        std::string m_baseType{};
    };

    struct FileSymbols
    {
        std::string m_relativePath{};
        int64_t m_mtimeNs{ 0LL };
        uint64_t m_fileSize{ 0ULL };
        uint8_t m_language{ 0U };
        std::vector<std::string> m_imports{};
        std::vector<InheritanceEdge> m_inheritance{};
        std::vector<IndexedSymbol> m_symbols{};
    };

    struct MemberMatch
    {
        IndexedSymbol m_symbol{};
        uint32_t m_inheritanceDepth{ 0U }; // 0 = direct member, 1+ = inherited
    };

    [[nodiscard]] std::string normalizeRelativePath(std::string_view path);

    // Two-way file path <-> auto-incrementing uint32_t ID lookup (0 = invalid)
    class FilePathTable
    {
    public:
        static constexpr uint32_t kInvalidId{ 0U };

        void clear();
        [[nodiscard]] uint32_t getOrAssign(std::string_view normalizedPath);
        [[nodiscard]] uint32_t findId(std::string_view normalizedPath) const;
        [[nodiscard]] std::string_view findPath(uint32_t fileId) const noexcept;
        bool remove(uint32_t fileId);
        bool insertExact(uint32_t fileId, std::string normalizedPath);

        [[nodiscard]] size_t size() const noexcept { return m_idToPath.size(); }
        [[nodiscard]] uint32_t nextId() const noexcept { return m_nextId; }
        void setNextId(uint32_t nextId) noexcept;

    private:
        uint32_t m_nextId{ 1U };
        std::unordered_map<std::string, uint32_t> m_pathToId{};
        std::unordered_map<uint32_t, std::string> m_idToPath{};
    };

    // Sorted-vector string pool (implicit ID = index) + temporary staging buffer for batched writes
    class CompactStringTable
    {
    public:
        static constexpr uint32_t kEmptyId{ 0U };
        static constexpr uint32_t kInvalidId{ std::numeric_limits<uint32_t>::max() };

        CompactStringTable();

        void clear();
        [[nodiscard]] uint32_t intern(std::string_view sv);
        [[nodiscard]] std::string_view resolve(uint32_t id) const noexcept;

        // Finds canonical sorted ID (O(log N)) or all matching staged IDs if not yet compacted
        void findAllIds(std::string_view sv, std::vector<uint32_t>& outIds) const;

        // Merges sorted + live staged strings, removes dead/duplicate entries, returns oldId -> newId remap
        [[nodiscard]] std::vector<uint32_t> compact(const std::vector<bool>& liveMask);

        // Loads an already-sorted, unique string pool (pool[0] must be "")
        [[nodiscard]] bool loadSortedPool(std::vector<std::string> sortedPool);

        [[nodiscard]] size_t sortedCount() const noexcept { return m_sorted.size(); }
        [[nodiscard]] size_t stagedCount() const noexcept { return m_staged.size(); }
        [[nodiscard]] size_t totalCount() const noexcept { return m_sorted.size() + m_staged.size(); }
        [[nodiscard]] bool hasStaged() const noexcept { return !m_staged.empty(); }
        [[nodiscard]] const std::vector<std::string>& sortedStrings() const noexcept { return m_sorted; }

    private:
        std::vector<std::string> m_sorted{};
        std::vector<std::string> m_staged{};
    };

    class RepoSymbolIndex
    {
    public:
        static constexpr uint32_t kFormatVersion{ 2U };

        RepoSymbolIndex() = default;
        ~RepoSymbolIndex() = default;

        RepoSymbolIndex(const RepoSymbolIndex&) = delete;
        RepoSymbolIndex& operator=(const RepoSymbolIndex&) = delete;

        // Mutation (exclusive lock; stages new strings & marks compaction pending)
        void clear();
        void replaceFileSymbols(FileSymbols fileSymbols);
        bool removeFile(std::string_view relativePath);

        // Compaction & timer-driven deduplication / ID remapping
        bool compact();
        bool compactIfDue(
            std::chrono::steady_clock::duration minInterval,
            std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

        [[nodiscard]] bool hasPendingCompaction() const;
        [[nodiscard]] size_t stringPoolSize() const;
        [[nodiscard]] size_t stagedStringCount() const;

        [[nodiscard]] std::vector<std::string> getIndexedFilePaths() const;

        // File path two-way lookup
        [[nodiscard]] uint32_t getFileId(std::string_view relativePath) const;
        [[nodiscard]] std::string getFilePath(uint32_t fileId) const;

        // Queries (shared lock)
        [[nodiscard]] size_t fileCount() const;
        [[nodiscard]] size_t symbolCount() const;
        [[nodiscard]] bool needsReindex(
            std::string_view relativePath,
            int64_t mtimeNs,
            uint64_t fileSize) const;

        [[nodiscard]] std::vector<std::string> getFileImports(std::string_view relativePath) const;
        [[nodiscard]] std::vector<IndexedSymbol> getFileSymbols(std::string_view relativePath) const;
        [[nodiscard]] std::vector<MemberMatch> getMembersOfType(
            std::string_view typeName,
            bool includeInherited = true) const;
        [[nodiscard]] std::vector<IndexedSymbol> getDefinitionsByName(std::string_view name) const;
        [[nodiscard]] std::vector<IndexedSymbol> getAllSymbols() const;

        // Custom binary serialization (portable little-endian + FNV-1a checksum)
        void saveToBytes(uint32_t extractorVersion, std::vector<uint8_t>& outBytes) const;
        [[nodiscard]] bool loadFromBytes(
            const uint8_t* data,
            size_t size,
            uint32_t expectedExtractorVersion);

        [[nodiscard]] bool saveToFile(
            const std::filesystem::path& path,
            uint32_t extractorVersion) const;
        [[nodiscard]] bool loadFromFile(
            const std::filesystem::path& path,
            uint32_t expectedExtractorVersion);

    private:
        struct CompactSymbol
        {
            uint32_t m_nameId{ 0U };
            uint32_t m_ownerTypeId{ 0U };
            uint32_t m_returnTypeId{ 0U };
            uint32_t m_signatureId{ 0U };
            uint32_t m_lineNumber{ 0U };
            uint32_t m_column{ 0U };
            SymbolKind m_kind{ SymbolKind::Unknown };
            bool m_isImplementation{ false };
        };

        struct CompactInheritanceEdge
        {
            uint32_t m_derivedTypeId{ 0U };
            uint32_t m_baseTypeId{ 0U };
        };

        struct CompactFileEntry
        {
            uint32_t m_fileId{ FilePathTable::kInvalidId };
            int64_t m_mtimeNs{ 0LL };
            uint64_t m_fileSize{ 0ULL };
            uint8_t m_language{ 0U };
            std::vector<uint32_t> m_importIds{};
            std::vector<CompactInheritanceEdge> m_inheritance{};
            std::vector<CompactSymbol> m_symbols{};
        };

        struct SymbolRef
        {
            uint32_t m_fileId{ FilePathTable::kInvalidId };
            uint32_t m_symbolIndex{ 0U };
        };

        struct BaseEdgeRef
        {
            uint32_t m_baseTypeId{ 0U };
            uint32_t m_fileId{ FilePathTable::kInvalidId };
        };

        void indexFileUnlocked(const CompactFileEntry& entry);
        void unindexFileUnlocked(const CompactFileEntry& entry);
        bool compactUnlocked();
        void buildLiveStringMaskUnlocked(std::vector<bool>& outMask) const;
        [[nodiscard]] IndexedSymbol materializeSymbolUnlocked(
            uint32_t fileId,
            const CompactSymbol& sym) const;

        mutable std::shared_mutex m_mutex{};
        FilePathTable m_filePaths{};
        CompactStringTable m_strings{};
        std::unordered_map<uint32_t, CompactFileEntry> m_files{};
        std::unordered_map<uint32_t, std::vector<SymbolRef>> m_membersByType{};
        std::unordered_map<uint32_t, std::vector<SymbolRef>> m_defsByName{};
        std::unordered_map<uint32_t, std::vector<BaseEdgeRef>> m_baseTypesByType{};
        size_t m_totalSymbols{ 0ULL };
        bool m_needsCompaction{ false };
        std::chrono::steady_clock::time_point m_lastMutationTime{};
    };
}

#endif // SYMBOL_INDEX_H
