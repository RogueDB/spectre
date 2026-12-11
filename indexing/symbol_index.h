#ifndef INDEXING_SYMBOL_INDEX_H
#define INDEXING_SYMBOL_INDEX_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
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

    struct IndexedSymbol
    {
        std::string m_name{};
        SymbolKind m_kind{ SymbolKind::Unknown };
        std::string m_ownerType{};
        std::string m_returnType{};

        std::string m_filePath{};
        uint32_t m_lineNumber{ 0U };
        uint32_t m_column{ 0U };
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
        uint32_t m_inheritanceDepth{ 0U };
    };

    struct InternedSortEntry
    {
        std::string_view m_text{};
        uint32_t m_oldId{ 0U };
    };

    // Binary serialization & named comparator helpers (zero anonymous functions)
    [[nodiscard]] uint64_t computeIndexFnv1a64(const uint8_t* data, size_t size) noexcept;
    [[nodiscard]] bool isValidRawSymbolKind(uint8_t raw) noexcept;
    [[nodiscard]] bool compareInternedSortEntryLess(const InternedSortEntry& a, const InternedSortEntry& b) noexcept;

    class IndexBinaryWriter
    {
    public:
        explicit IndexBinaryWriter(std::vector<uint8_t>& out) noexcept;
        void writeU8(uint8_t v);
        void writeU32(uint32_t v);

        void writeU64(uint64_t v);
        void writeI64(int64_t v);
        void writeBytes(const void* data, size_t len);

    private:
        std::vector<uint8_t>& m_out;
    };

    class IndexBinaryReader
    {
    public:
        IndexBinaryReader(const uint8_t* data, size_t size) noexcept;
        [[nodiscard]] size_t remaining() const noexcept;
        [[nodiscard]] bool readU8(uint8_t& out) noexcept;

        [[nodiscard]] bool readU32(uint32_t& out) noexcept;
        [[nodiscard]] bool readU64(uint64_t& out) noexcept;
        [[nodiscard]] bool readI64(int64_t& out) noexcept;
        [[nodiscard]] bool readString(std::string& out);

        [[nodiscard]] bool readBytes(uint8_t* dst, size_t len) noexcept;

    private:
        const uint8_t* m_data{ nullptr };
        size_t m_size{ 0ULL };
        size_t m_pos{ 0ULL };
    };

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

        [[nodiscard]] size_t size() const noexcept
        { return m_idToPath.size(); }
        [[nodiscard]] uint32_t nextId() const noexcept
        { return m_nextId; }

        void setNextId(uint32_t nextId) noexcept;

    private:
        uint32_t m_nextId{ 1U };
        std::unordered_map<std::string, uint32_t> m_pathToId{};
        std::unordered_map<uint32_t, std::string> m_idToPath{};
    };

    class CompactStringTable
    {
    public:
        static constexpr uint32_t kEmptyId{ 0U };
        static constexpr uint32_t kInvalidId{ std::numeric_limits<uint32_t>::max() };

        CompactStringTable();

        void clear();
        [[nodiscard]] uint32_t intern(std::string_view sv);
        [[nodiscard]] std::string_view resolve(uint32_t id) const noexcept;
        void findAllIds(std::string_view sv, std::vector<uint32_t>& outIds) const;

        void buildDeduplicatedPool(
            const std::vector<bool>& liveMask,
            std::vector<std::string>& outPool,
            std::vector<uint32_t>& outRemap) const;

        [[nodiscard]] std::vector<uint32_t> compact(const std::vector<bool>& liveMask);
        [[nodiscard]] bool loadSortedPool(std::vector<std::string> sortedPool);

        [[nodiscard]] size_t sortedCount() const noexcept
        { return m_sorted.size(); }
        [[nodiscard]] size_t stagedCount() const noexcept
        { return m_staged.size(); }

        [[nodiscard]] size_t totalCount() const noexcept
        { return m_sorted.size() + m_staged.size(); }
        [[nodiscard]] bool hasStaged() const noexcept
        { return !m_staged.empty(); }

        [[nodiscard]] const std::vector<std::string>& sortedStrings() const noexcept
        { return m_sorted; }

    private:
        std::vector<std::string> m_sorted{};
        std::vector<std::string> m_staged{};
    };

    class RepoSymbolIndex
    {
    public:
        static constexpr uint32_t kFormatVersion{ 2U };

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

        using SortedFilePair = std::pair<std::string_view, const CompactFileEntry*>;
        [[nodiscard]] static bool compareSortedFilePairLess(const SortedFilePair& a, const SortedFilePair& b) noexcept;

        RepoSymbolIndex() = default;
        ~RepoSymbolIndex() = default;
        RepoSymbolIndex(const RepoSymbolIndex&) = delete;
        RepoSymbolIndex& operator=(const RepoSymbolIndex&) = delete;

        void clear();
        void replaceFileSymbols(FileSymbols fileSymbols);
        bool removeFile(std::string_view relativePath);

        bool compact();
        bool compactIfDue(std::chrono::steady_clock::duration minInterval, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

        [[nodiscard]] bool hasPendingCompaction() const;
        [[nodiscard]] std::vector<std::string> getIndexedFilePaths() const;
        [[nodiscard]] size_t fileCount() const;
        [[nodiscard]] size_t symbolCount() const;

        [[nodiscard]] bool needsReindex(std::string_view relativePath, int64_t mtimeNs, uint64_t fileSize) const;

        [[nodiscard]] std::vector<std::string> getFileImports(std::string_view relativePath) const;
        [[nodiscard]] std::vector<IndexedSymbol> getFileSymbols(std::string_view relativePath) const;
        [[nodiscard]] std::vector<MemberMatch> getMembersOfType(std::string_view typeName, bool includeInherited = true) const;
        [[nodiscard]] std::vector<IndexedSymbol> getDefinitionsByName(std::string_view name) const;

        [[nodiscard]] std::vector<IndexedSymbol> getAllSymbols() const;

        void saveToBytes(uint32_t extractorVersion, std::vector<uint8_t>& outBytes) const;
        [[nodiscard]] bool loadFromBytes(const uint8_t* data, size_t size, uint32_t expectedExtractorVersion);
        [[nodiscard]] bool saveToFile(const std::filesystem::path& path, uint32_t extractorVersion) const;
        [[nodiscard]] bool loadFromFile(const std::filesystem::path& path, uint32_t expectedExtractorVersion);

    private:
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

        [[nodiscard]] IndexedSymbol materializeSymbolUnlocked(uint32_t fileId, const CompactSymbol& sym) const;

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

#endif // INDEXING_SYMBOL_INDEX_H