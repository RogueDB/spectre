#include "intelligence/symbol_index.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <mutex>
#include <queue>
#include <unordered_set>
#include <utility>

namespace rogue
{
    namespace
    {
        constexpr std::array<uint8_t, 4ULL> kMagic{ 'R', 'G', 'I', '2' };
        constexpr size_t kHeaderSize{ 24ULL };
        constexpr size_t kChecksumSize{ 8ULL };
        constexpr uint32_t kMaxStringCount{ 4U * 1024U * 1024U };
        constexpr uint32_t kMaxFileCount{ 1U * 1024U * 1024U };
        constexpr uint32_t kMaxStringBytes{ 16U * 1024U * 1024U };
        constexpr uint8_t kFlagImplementation{ 0x01U };

        [[nodiscard]] uint64_t computeFnv1a64(const uint8_t* data, const size_t size) noexcept
        {
            uint64_t hash{ 14695981039346656037ULL };
            for (size_t i{ 0ULL }; i < size; ++i)
            {
                hash ^= static_cast<uint64_t>(data[i]);
                hash *= 1099511628211ULL;
            }
            return hash;
        }

        class BinaryWriter
        {
        public:
            explicit BinaryWriter(std::vector<uint8_t>& out) : m_out(out) {}

            void writeU8(const uint8_t v)
            {
                m_out.push_back(v);
            }

            void writeU32(const uint32_t v)
            {
                m_out.push_back(static_cast<uint8_t>(v & 0xFFU));
                m_out.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
                m_out.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
                m_out.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
            }

            void writeU64(const uint64_t v)
            {
                for (uint32_t shift{ 0U }; shift < 64U; shift += 8U)
                {
                    m_out.push_back(static_cast<uint8_t>((v >> shift) & 0xFFULL));
                }
            }

            void writeI64(const int64_t v)
            {
                uint64_t bits{ 0ULL };
                std::memcpy(&bits, &v, sizeof(bits));
                writeU64(bits);
            }

            void writeBytes(const void* data, const size_t len)
            {
                if (len == 0ULL) return;
                const auto* bytes{ static_cast<const uint8_t*>(data) };
                m_out.insert(m_out.end(), bytes, bytes + len);
            }

        private:
            std::vector<uint8_t>& m_out;
        };

        class BinaryReader
        {
        public:
            BinaryReader(const uint8_t* data, const size_t size) noexcept
                : m_data(data), m_size(size)
            {
            }

            [[nodiscard]] size_t remaining() const noexcept
            {
                return (m_pos <= m_size) ? (m_size - m_pos) : 0ULL;
            }

            [[nodiscard]] bool readU8(uint8_t& out) noexcept
            {
                if (remaining() < 1ULL) return false;
                out = m_data[m_pos++];
                return true;
            }

            [[nodiscard]] bool readU32(uint32_t& out) noexcept
            {
                if (remaining() < 4ULL) return false;
                out = static_cast<uint32_t>(m_data[m_pos]) |
                      (static_cast<uint32_t>(m_data[m_pos + 1ULL]) << 8U) |
                      (static_cast<uint32_t>(m_data[m_pos + 2ULL]) << 16U) |
                      (static_cast<uint32_t>(m_data[m_pos + 3ULL]) << 24U);
                m_pos += 4ULL;
                return true;
            }

            [[nodiscard]] bool readU64(uint64_t& out) noexcept
            {
                if (remaining() < 8ULL) return false;
                out = 0ULL;
                for (size_t i{ 0ULL }; i < 8ULL; ++i)
                {
                    out |= (static_cast<uint64_t>(m_data[m_pos + i]) << (i * 8ULL));
                }
                m_pos += 8ULL;
                return true;
            }

            [[nodiscard]] bool readI64(int64_t& out) noexcept
            {
                uint64_t bits{ 0ULL };
                if (!readU64(bits)) return false;
                std::memcpy(&out, &bits, sizeof(out));
                return true;
            }

            [[nodiscard]] bool readString(std::string& out)
            {
                uint32_t len{ 0U };
                if (!readU32(len)) return false;
                if (len > kMaxStringBytes || remaining() < static_cast<size_t>(len))
                {
                    return false;
                }
                out.assign(reinterpret_cast<const char*>(m_data + m_pos), len);
                m_pos += len;
                return true;
            }

            [[nodiscard]] bool readBytes(uint8_t* dst, const size_t len) noexcept
            {
                if (remaining() < len) return false;
                std::memcpy(dst, m_data + m_pos, len);
                m_pos += len;
                return true;
            }

        private:
            const uint8_t* m_data{ nullptr };
            size_t m_size{ 0ULL };
            size_t m_pos{ 0ULL };
        };

        [[nodiscard]] bool isValidSymbolKind(const uint8_t raw) noexcept
        {
            return raw <= static_cast<uint8_t>(SymbolKind::EnumConstant);
        }
    }

    std::string normalizeRelativePath(const std::string_view path)
    {
        std::string out;
        out.reserve(path.size());

        bool prevSlash{ false };
        for (const char ch : path)
        {
            const char norm{ (ch == '\\') ? '/' : ch };
            if (norm == '/')
            {
                if (!prevSlash)
                {
                    out.push_back('/');
                    prevSlash = true;
                }
            }
            else
            {
                out.push_back(norm);
                prevSlash = false;
            }
        }

        while (out.size() >= 2ULL && out[0] == '.' && out[1] == '/')
        {
            out.erase(0ULL, 2ULL);
        }

        return out;
    }

    // -------------------------------------------------------------------------
    // FilePathTable
    // -------------------------------------------------------------------------

    void FilePathTable::clear()
    {
        m_nextId = 1U;
        m_pathToId.clear();
        m_idToPath.clear();
    }

    uint32_t FilePathTable::getOrAssign(const std::string_view normalizedPath)
    {
        if (normalizedPath.empty()) return kInvalidId;

        const std::string key{ normalizedPath };
        const auto it{ m_pathToId.find(key) };
        if (it != m_pathToId.end()) return it->second;

        const uint32_t id{ m_nextId++ };
        m_pathToId.emplace(key, id);
        m_idToPath.emplace(id, key);
        return id;
    }

    uint32_t FilePathTable::findId(const std::string_view normalizedPath) const
    {
        if (normalizedPath.empty()) return kInvalidId;
        const auto it{ m_pathToId.find(std::string(normalizedPath)) };
        return (it != m_pathToId.end()) ? it->second : kInvalidId;
    }

    std::string_view FilePathTable::findPath(const uint32_t fileId) const noexcept
    {
        if (fileId == kInvalidId) return {};
        const auto it{ m_idToPath.find(fileId) };
        return (it != m_idToPath.end()) ? std::string_view(it->second) : std::string_view{};
    }

    bool FilePathTable::remove(const uint32_t fileId)
    {
        if (fileId == kInvalidId) return false;
        const auto it{ m_idToPath.find(fileId) };
        if (it == m_idToPath.end()) return false;

        m_pathToId.erase(it->second);
        m_idToPath.erase(it);
        return true;
    }

    bool FilePathTable::insertExact(const uint32_t fileId, std::string normalizedPath)
    {
        if (fileId == kInvalidId || normalizedPath.empty()) return false;
        if (m_idToPath.contains(fileId) || m_pathToId.contains(normalizedPath)) return false;

        m_pathToId.emplace(normalizedPath, fileId);
        m_idToPath.emplace(fileId, std::move(normalizedPath));
        if (fileId >= m_nextId)
        {
            m_nextId = fileId + 1U;
        }
        return true;
    }

    void FilePathTable::setNextId(const uint32_t nextId) noexcept
    {
        if (nextId > m_nextId)
        {
            m_nextId = nextId;
        }
    }

    // -------------------------------------------------------------------------
    // CompactStringTable
    // -------------------------------------------------------------------------

    CompactStringTable::CompactStringTable()
    {
        m_sorted.emplace_back(); // ID 0 is always ""
    }

    void CompactStringTable::clear()
    {
        m_sorted.clear();
        m_sorted.emplace_back();
        m_staged.clear();
        m_staged.shrink_to_fit();
    }

    uint32_t CompactStringTable::intern(const std::string_view sv)
    {
        if (sv.empty()) return kEmptyId;

        const auto it{ std::lower_bound(m_sorted.begin(), m_sorted.end(), sv) };
        if (it != m_sorted.end() && *it == sv)
        {
            return static_cast<uint32_t>(it - m_sorted.begin());
        }

        // Batch into temporary buffer; duplicates collapse on compact()
        const uint32_t stagedId{ static_cast<uint32_t>(m_sorted.size() + m_staged.size()) };
        m_staged.emplace_back(sv);
        return stagedId;
    }

    std::string_view CompactStringTable::resolve(const uint32_t id) const noexcept
    {
        if (id < m_sorted.size())
        {
            return m_sorted[id];
        }
        const size_t stagedIdx{ static_cast<size_t>(id) - m_sorted.size() };
        if (stagedIdx < m_staged.size())
        {
            return m_staged[stagedIdx];
        }
        return {};
    }

    void CompactStringTable::findAllIds(const std::string_view sv, std::vector<uint32_t>& outIds) const
    {
        outIds.clear();
        if (sv.empty())
        {
            outIds.push_back(kEmptyId);
            return;
        }

        // m_sorted and m_staged are disjoint: if found in m_sorted, it cannot exist in m_staged
        const auto it{ std::lower_bound(m_sorted.begin(), m_sorted.end(), sv) };
        if (it != m_sorted.end() && *it == sv)
        {
            outIds.push_back(static_cast<uint32_t>(it - m_sorted.begin()));
            return;
        }

        const size_t baseOffset{ m_sorted.size() };
        for (size_t i{ 0ULL }; i < m_staged.size(); ++i)
        {
            if (m_staged[i] == sv)
            {
                outIds.push_back(static_cast<uint32_t>(baseOffset + i));
            }
        }
    }

    std::vector<uint32_t> CompactStringTable::compact(const std::vector<bool>& liveMask)
    {
        const size_t totalOld{ totalCount() };
        std::vector<uint32_t> remap(totalOld, kInvalidId);

        std::vector<uint32_t> liveOldIds;
        liveOldIds.reserve(totalOld);
        liveOldIds.push_back(kEmptyId); // Always preserve "" at ID 0

        for (size_t id{ 1ULL }; id < totalOld; ++id)
        {
            if (id < liveMask.size() && liveMask[id])
            {
                liveOldIds.push_back(static_cast<uint32_t>(id));
            }
        }

        std::sort(liveOldIds.begin(), liveOldIds.end(), [this](const uint32_t a, const uint32_t b) {
            return resolve(a) < resolve(b);
        });

        std::vector<std::string> newSorted;
        newSorted.reserve(liveOldIds.size());

        for (const uint32_t oldId : liveOldIds)
        {
            const std::string_view sv{ resolve(oldId) };
            if (!newSorted.empty() && newSorted.back() == sv)
            {
                remap[oldId] = static_cast<uint32_t>(newSorted.size() - 1ULL);
            }
            else
            {
                remap[oldId] = static_cast<uint32_t>(newSorted.size());
                newSorted.emplace_back(sv);
            }
        }

        m_sorted = std::move(newSorted);
        m_sorted.shrink_to_fit();
        m_staged.clear();
        m_staged.shrink_to_fit();

        return remap;
    }

    bool CompactStringTable::loadSortedPool(std::vector<std::string> sortedPool)
    {
        if (sortedPool.empty() || !sortedPool[0].empty()) return false;
        for (size_t i{ 1ULL }; i < sortedPool.size(); ++i)
        {
            if (!(sortedPool[i - 1ULL] < sortedPool[i]))
            {
                return false;
            }
        }

        m_sorted = std::move(sortedPool);
        m_staged.clear();
        m_staged.shrink_to_fit();
        return true;
    }

    // -------------------------------------------------------------------------
    // RepoSymbolIndex
    // -------------------------------------------------------------------------

    void RepoSymbolIndex::clear()
    {
        std::unique_lock lock{ m_mutex };
        m_filePaths.clear();
        m_strings.clear();
        m_files.clear();
        m_membersByType.clear();
        m_defsByName.clear();
        m_baseTypesByType.clear();
        m_totalSymbols = 0ULL;
        m_needsCompaction = false;
    }

    void RepoSymbolIndex::replaceFileSymbols(FileSymbols fileSymbols)
    {
        const std::string normalizedPath{ normalizeRelativePath(fileSymbols.m_relativePath) };
        if (normalizedPath.empty()) return;

        std::unique_lock lock{ m_mutex };

        const uint32_t fileId{ m_filePaths.getOrAssign(normalizedPath) };
        if (fileId == FilePathTable::kInvalidId) return;

        CompactFileEntry entry;
        entry.m_fileId = fileId;
        entry.m_mtimeNs = fileSymbols.m_mtimeNs;
        entry.m_fileSize = fileSymbols.m_fileSize;
        entry.m_language = fileSymbols.m_language;

        entry.m_importIds.reserve(fileSymbols.m_imports.size());
        for (const std::string& imp : fileSymbols.m_imports)
        {
            entry.m_importIds.push_back(m_strings.intern(imp));
        }

        entry.m_inheritance.reserve(fileSymbols.m_inheritance.size());
        for (const InheritanceEdge& edge : fileSymbols.m_inheritance)
        {
            entry.m_inheritance.push_back(CompactInheritanceEdge{
                m_strings.intern(edge.m_derivedType),
                m_strings.intern(edge.m_baseType)
            });
        }

        entry.m_symbols.reserve(fileSymbols.m_symbols.size());
        for (const IndexedSymbol& sym : fileSymbols.m_symbols)
        {
            entry.m_symbols.push_back(CompactSymbol{
                m_strings.intern(sym.m_name),
                m_strings.intern(sym.m_ownerType),
                m_strings.intern(sym.m_returnType),
                m_strings.intern(sym.m_signature),
                sym.m_lineNumber,
                sym.m_column,
                sym.m_kind,
                sym.m_isImplementation
            });
        }

        const auto existingIt{ m_files.find(fileId) };
        if (existingIt != m_files.end())
        {
            unindexFileUnlocked(existingIt->second);
            existingIt->second = std::move(entry);
            indexFileUnlocked(existingIt->second);
            m_needsCompaction = true;
        }
        else
        {
            const auto [insertedIt, inserted]{ m_files.emplace(fileId, std::move(entry)) };
            if (inserted)
            {
                indexFileUnlocked(insertedIt->second);
            }
        }

        if (m_strings.hasStaged())
        {
            m_needsCompaction = true;
        }
        if (m_needsCompaction)
        {
            m_lastMutationTime = std::chrono::steady_clock::now();
        }
    }

    bool RepoSymbolIndex::removeFile(const std::string_view relativePath)
    {
        const std::string normalized{ normalizeRelativePath(relativePath) };
        std::unique_lock lock{ m_mutex };

        const uint32_t fileId{ m_filePaths.findId(normalized) };
        if (fileId == FilePathTable::kInvalidId) return false;

        const auto it{ m_files.find(fileId) };
        if (it != m_files.end())
        {
            unindexFileUnlocked(it->second);
            m_files.erase(it);
        }
        m_filePaths.remove(fileId);

        m_needsCompaction = true;
        m_lastMutationTime = std::chrono::steady_clock::now();
        return true;
    }

    bool RepoSymbolIndex::compact()
    {
        std::unique_lock lock{ m_mutex };
        return compactUnlocked();
    }

    bool RepoSymbolIndex::compactIfDue(
        const std::chrono::steady_clock::duration minInterval,
        const std::chrono::steady_clock::time_point now)
    {
        std::unique_lock lock{ m_mutex };
        if (!m_needsCompaction && !m_strings.hasStaged()) return false;
        if ((now - m_lastMutationTime) < minInterval) return false;
        return compactUnlocked();
    }

    bool RepoSymbolIndex::hasPendingCompaction() const
    {
        std::shared_lock lock{ m_mutex };
        return m_needsCompaction || m_strings.hasStaged();
    }

    size_t RepoSymbolIndex::stringPoolSize() const
    {
        std::shared_lock lock{ m_mutex };
        return m_strings.totalCount();
    }

    size_t RepoSymbolIndex::stagedStringCount() const
    {
        std::shared_lock lock{ m_mutex };
        return m_strings.stagedCount();
    }

    uint32_t RepoSymbolIndex::getFileId(const std::string_view relativePath) const
    {
        const std::string normalized{ normalizeRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };
        return m_filePaths.findId(normalized);
    }

    std::string RepoSymbolIndex::getFilePath(const uint32_t fileId) const
    {
        std::shared_lock lock{ m_mutex };
        return std::string(m_filePaths.findPath(fileId));
    }

    std::vector<std::string> RepoSymbolIndex::getIndexedFilePaths() const
    {
        std::shared_lock lock{ m_mutex };
        std::vector<std::string> paths;
        paths.reserve(m_files.size());
        for (const auto& [fileId, entry] : m_files)
        {
            const std::string_view p{ m_filePaths.findPath(fileId) };
            if (!p.empty())
            {
                paths.emplace_back(p);
            }
        }
        return paths;
    }

    size_t RepoSymbolIndex::fileCount() const
    {
        std::shared_lock lock{ m_mutex };
        return m_files.size();
    }

    size_t RepoSymbolIndex::symbolCount() const
    {
        std::shared_lock lock{ m_mutex };
        return m_totalSymbols;
    }

    bool RepoSymbolIndex::needsReindex(
        const std::string_view relativePath,
        const int64_t mtimeNs,
        const uint64_t fileSize) const
    {
        const std::string normalized{ normalizeRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };

        const uint32_t fileId{ m_filePaths.findId(normalized) };
        if (fileId == FilePathTable::kInvalidId) return true;

        const auto it{ m_files.find(fileId) };
        if (it == m_files.end()) return true;
        return it->second.m_mtimeNs != mtimeNs || it->second.m_fileSize != fileSize;
    }

    std::vector<std::string> RepoSymbolIndex::getFileImports(const std::string_view relativePath) const
    {
        const std::string normalized{ normalizeRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };

        const uint32_t fileId{ m_filePaths.findId(normalized) };
        if (fileId == FilePathTable::kInvalidId) return {};

        const auto it{ m_files.find(fileId) };
        if (it == m_files.end()) return {};

        std::vector<std::string> results;
        results.reserve(it->second.m_importIds.size());
        for (const uint32_t id : it->second.m_importIds)
        {
            results.emplace_back(m_strings.resolve(id));
        }
        return results;
    }

    std::vector<IndexedSymbol> RepoSymbolIndex::getFileSymbols(const std::string_view relativePath) const
    {
        const std::string normalized{ normalizeRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };

        const uint32_t fileId{ m_filePaths.findId(normalized) };
        if (fileId == FilePathTable::kInvalidId) return {};

        const auto it{ m_files.find(fileId) };
        if (it == m_files.end()) return {};

        std::vector<IndexedSymbol> results;
        results.reserve(it->second.m_symbols.size());
        for (const CompactSymbol& sym : it->second.m_symbols)
        {
            results.push_back(materializeSymbolUnlocked(fileId, sym));
        }
        return results;
    }

    std::vector<MemberMatch> RepoSymbolIndex::getMembersOfType(
        const std::string_view typeName,
        const bool includeInherited) const
    {
        if (typeName.empty()) return {};

        std::shared_lock lock{ m_mutex };
        std::vector<MemberMatch> results;

        std::unordered_set<std::string_view> visitedTypes;
        std::queue<std::pair<std::string_view, uint32_t>> frontier;
        std::vector<uint32_t> matchingIds;

        visitedTypes.insert(typeName);
        frontier.emplace(typeName, 0U);

        while (!frontier.empty())
        {
            const auto [currentType, depth]{ frontier.front() };
            frontier.pop();

            m_strings.findAllIds(currentType, matchingIds);
            for (const uint32_t typeId : matchingIds)
            {
                const auto membersIt{ m_membersByType.find(typeId) };
                if (membersIt != m_membersByType.end())
                {
                    for (const SymbolRef& ref : membersIt->second)
                    {
                        const auto fileIt{ m_files.find(ref.m_fileId) };
                        if (fileIt != m_files.end() && ref.m_symbolIndex < fileIt->second.m_symbols.size())
                        {
                            results.push_back(MemberMatch{
                                materializeSymbolUnlocked(ref.m_fileId, fileIt->second.m_symbols[ref.m_symbolIndex]),
                                depth
                            });
                        }
                    }
                }

                if (!includeInherited) continue;

                const auto basesIt{ m_baseTypesByType.find(typeId) };
                if (basesIt != m_baseTypesByType.end())
                {
                    for (const BaseEdgeRef& edge : basesIt->second)
                    {
                        const std::string_view baseName{ m_strings.resolve(edge.m_baseTypeId) };
                        if (!baseName.empty() && visitedTypes.insert(baseName).second)
                        {
                            frontier.emplace(baseName, depth + 1U);
                        }
                    }
                }
            }
        }

        return results;
    }

    std::vector<IndexedSymbol> RepoSymbolIndex::getDefinitionsByName(const std::string_view name) const
    {
        if (name.empty()) return {};

        std::shared_lock lock{ m_mutex };
        std::vector<uint32_t> matchingIds;
        m_strings.findAllIds(name, matchingIds);

        std::vector<IndexedSymbol> results;
        for (const uint32_t nameId : matchingIds)
        {
            const auto it{ m_defsByName.find(nameId) };
            if (it == m_defsByName.end()) continue;

            for (const SymbolRef& ref : it->second)
            {
                const auto fileIt{ m_files.find(ref.m_fileId) };
                if (fileIt != m_files.end() && ref.m_symbolIndex < fileIt->second.m_symbols.size())
                {
                    results.push_back(
                        materializeSymbolUnlocked(ref.m_fileId, fileIt->second.m_symbols[ref.m_symbolIndex])
                    );
                }
            }
        }
        return results;
    }

    std::vector<IndexedSymbol> RepoSymbolIndex::getAllSymbols() const
    {
        std::shared_lock lock{ m_mutex };
        std::vector<IndexedSymbol> results;
        results.reserve(m_totalSymbols);
        for (const auto& [fileId, entry] : m_files)
        {
            for (const CompactSymbol& sym : entry.m_symbols)
            {
                results.push_back(materializeSymbolUnlocked(fileId, sym));
            }
        }
        return results;
    }

    void RepoSymbolIndex::saveToBytes(
        const uint32_t extractorVersion,
        std::vector<uint8_t>& outBytes) const
    {
        outBytes.clear();
        std::shared_lock lock{ m_mutex };

        // Deterministic file ordering by relative path
        std::vector<std::pair<std::string_view, const CompactFileEntry*>> sortedFiles;
        sortedFiles.reserve(m_files.size());
        for (const auto& [fileId, entry] : m_files)
        {
            sortedFiles.emplace_back(m_filePaths.findPath(fileId), &entry);
        }
        std::sort(sortedFiles.begin(), sortedFiles.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });

        // If already compacted, write m_strings directly with zero extra allocation;
        // otherwise build a temporary deduplicated sorted view without mutating this.
        const std::vector<std::string>* poolPtr{ &m_strings.sortedStrings() };
        std::vector<std::string> tempPool;
        std::vector<uint32_t> remap;
        const bool needsTempRemap{ m_needsCompaction || m_strings.hasStaged() };

        if (needsTempRemap)
        {
            std::vector<bool> liveMask;
            buildLiveStringMaskUnlocked(liveMask);

            const size_t totalOld{ m_strings.totalCount() };
            remap.assign(totalOld, CompactStringTable::kInvalidId);

            std::vector<uint32_t> liveOldIds;
            liveOldIds.reserve(totalOld);
            liveOldIds.push_back(CompactStringTable::kEmptyId);
            for (size_t id{ 1ULL }; id < totalOld; ++id)
            {
                if (id < liveMask.size() && liveMask[id])
                {
                    liveOldIds.push_back(static_cast<uint32_t>(id));
                }
            }
            std::sort(liveOldIds.begin(), liveOldIds.end(), [this](const uint32_t a, const uint32_t b) {
                return m_strings.resolve(a) < m_strings.resolve(b);
            });

            tempPool.reserve(liveOldIds.size());
            for (const uint32_t oldId : liveOldIds)
            {
                const std::string_view sv{ m_strings.resolve(oldId) };
                if (!tempPool.empty() && tempPool.back() == sv)
                {
                    remap[oldId] = static_cast<uint32_t>(tempPool.size() - 1ULL);
                }
                else
                {
                    remap[oldId] = static_cast<uint32_t>(tempPool.size());
                    tempPool.emplace_back(sv);
                }
            }
            poolPtr = &tempPool;
        }

        auto mapId = [&](const uint32_t id) noexcept -> uint32_t {
            if (!needsTempRemap) return id;
            return (id < remap.size()) ? remap[id] : CompactStringTable::kEmptyId;
        };

        BinaryWriter writer{ outBytes };

        // Header (24 bytes)
        writer.writeBytes(kMagic.data(), kMagic.size());
        writer.writeU32(kFormatVersion);
        writer.writeU32(extractorVersion);
        writer.writeU32(static_cast<uint32_t>(poolPtr->size()));
        writer.writeU32(static_cast<uint32_t>(sortedFiles.size()));
        writer.writeU32(m_filePaths.nextId());

        // Sorted, deduplicated string pool
        for (const std::string& s : *poolPtr)
        {
            writer.writeU32(static_cast<uint32_t>(s.size()));
            writer.writeBytes(s.data(), s.size());
        }

        // File entries with auto-incrementing file IDs
        for (const auto& [path, entry] : sortedFiles)
        {
            writer.writeU32(entry->m_fileId);
            writer.writeU32(static_cast<uint32_t>(path.size()));
            writer.writeBytes(path.data(), path.size());
            writer.writeI64(entry->m_mtimeNs);
            writer.writeU64(entry->m_fileSize);
            writer.writeU8(entry->m_language);

            writer.writeU32(static_cast<uint32_t>(entry->m_importIds.size()));
            for (const uint32_t impId : entry->m_importIds)
            {
                writer.writeU32(mapId(impId));
            }

            writer.writeU32(static_cast<uint32_t>(entry->m_inheritance.size()));
            for (const CompactInheritanceEdge& edge : entry->m_inheritance)
            {
                writer.writeU32(mapId(edge.m_derivedTypeId));
                writer.writeU32(mapId(edge.m_baseTypeId));
            }

            writer.writeU32(static_cast<uint32_t>(entry->m_symbols.size()));
            for (const CompactSymbol& sym : entry->m_symbols)
            {
                writer.writeU32(mapId(sym.m_nameId));
                writer.writeU8(static_cast<uint8_t>(sym.m_kind));
                writer.writeU32(mapId(sym.m_ownerTypeId));
                writer.writeU32(mapId(sym.m_returnTypeId));
                writer.writeU32(sym.m_lineNumber);
                writer.writeU32(sym.m_column);
                writer.writeU32(mapId(sym.m_signatureId));
                writer.writeU8(sym.m_isImplementation ? kFlagImplementation : 0U);
            }
        }

        // Trailing 64-bit FNV-1a checksum over all preceding bytes
        const uint64_t checksum{ computeFnv1a64(outBytes.data(), outBytes.size()) };
        writer.writeU64(checksum);
    }

    bool RepoSymbolIndex::loadFromBytes(
        const uint8_t* data,
        const size_t size,
        const uint32_t expectedExtractorVersion)
    {
        if (!data || size < (kHeaderSize + kChecksumSize))
        {
            return false;
        }

        const size_t payloadSize{ size - kChecksumSize };
        BinaryReader checksumReader{ data + payloadSize, kChecksumSize };
        uint64_t storedChecksum{ 0ULL };
        if (!checksumReader.readU64(storedChecksum)) return false;

        if (computeFnv1a64(data, payloadSize) != storedChecksum)
        {
            return false;
        }

        BinaryReader reader{ data, payloadSize };

        std::array<uint8_t, 4ULL> magic{};
        if (!reader.readBytes(magic.data(), magic.size()) || magic != kMagic)
        {
            return false;
        }

        uint32_t formatVersion{ 0U };
        uint32_t extractorVersion{ 0U };
        uint32_t stringPoolCount{ 0U };
        uint32_t fileCount{ 0U };
        uint32_t nextFileId{ 0U };

        if (!reader.readU32(formatVersion) ||
            !reader.readU32(extractorVersion) ||
            !reader.readU32(stringPoolCount) ||
            !reader.readU32(fileCount) ||
            !reader.readU32(nextFileId))
        {
            return false;
        }

        if (formatVersion != kFormatVersion ||
            extractorVersion != expectedExtractorVersion ||
            stringPoolCount == 0U ||
            stringPoolCount > kMaxStringCount ||
            fileCount > kMaxFileCount ||
            nextFileId == 0U)
        {
            return false;
        }

        std::vector<std::string> pool;
        pool.reserve(stringPoolCount);
        for (uint32_t i{ 0U }; i < stringPoolCount; ++i)
        {
            std::string s;
            if (!reader.readString(s)) return false;
            pool.push_back(std::move(s));
        }

        CompactStringTable parsedStrings;
        if (!parsedStrings.loadSortedPool(std::move(pool)))
        {
            return false;
        }

        auto isValidStringId = [&](const uint32_t id) noexcept -> bool {
            return id < parsedStrings.sortedCount();
        };

        FilePathTable parsedPaths;
        parsedPaths.setNextId(nextFileId);
        std::vector<CompactFileEntry> parsedFiles;
        parsedFiles.reserve(fileCount);

        for (uint32_t f{ 0U }; f < fileCount; ++f)
        {
            CompactFileEntry entry;
            std::string rawPath;
            if (!reader.readU32(entry.m_fileId) ||
                !reader.readString(rawPath) ||
                !reader.readI64(entry.m_mtimeNs) ||
                !reader.readU64(entry.m_fileSize) ||
                !reader.readU8(entry.m_language))
            {
                return false;
            }

            std::string normPath{ normalizeRelativePath(rawPath) };
            if (!parsedPaths.insertExact(entry.m_fileId, std::move(normPath)))
            {
                return false;
            }

            uint32_t importCount{ 0U };
            if (!reader.readU32(importCount) || static_cast<size_t>(importCount) > reader.remaining() / 4ULL)
            {
                return false;
            }
            entry.m_importIds.reserve(importCount);
            for (uint32_t i{ 0U }; i < importCount; ++i)
            {
                uint32_t impId{ 0U };
                if (!reader.readU32(impId) || !isValidStringId(impId)) return false;
                entry.m_importIds.push_back(impId);
            }

            uint32_t inhCount{ 0U };
            if (!reader.readU32(inhCount) || static_cast<size_t>(inhCount) > reader.remaining() / 8ULL)
            {
                return false;
            }
            entry.m_inheritance.reserve(inhCount);
            for (uint32_t i{ 0U }; i < inhCount; ++i)
            {
                uint32_t derivedId{ 0U };
                uint32_t baseId{ 0U };
                if (!reader.readU32(derivedId) || !reader.readU32(baseId) ||
                    !isValidStringId(derivedId) || !isValidStringId(baseId))
                {
                    return false;
                }
                entry.m_inheritance.push_back(CompactInheritanceEdge{ derivedId, baseId });
            }

            uint32_t symCount{ 0U };
            constexpr size_t kMinSymbolBytes{ 26ULL };
            if (!reader.readU32(symCount) || static_cast<size_t>(symCount) > reader.remaining() / kMinSymbolBytes)
            {
                return false;
            }
            entry.m_symbols.reserve(symCount);
            for (uint32_t i{ 0U }; i < symCount; ++i)
            {
                uint32_t nameId{ 0U };
                uint8_t rawKind{ 0U };
                uint32_t ownerId{ 0U };
                uint32_t returnId{ 0U };
                uint32_t lineNum{ 0U };
                uint32_t col{ 0U };
                uint32_t sigId{ 0U };
                uint8_t flags{ 0U };

                if (!reader.readU32(nameId) ||
                    !reader.readU8(rawKind) ||
                    !reader.readU32(ownerId) ||
                    !reader.readU32(returnId) ||
                    !reader.readU32(lineNum) ||
                    !reader.readU32(col) ||
                    !reader.readU32(sigId) ||
                    !reader.readU8(flags))
                {
                    return false;
                }

                if (!isValidSymbolKind(rawKind) ||
                    !isValidStringId(nameId) ||
                    !isValidStringId(ownerId) ||
                    !isValidStringId(returnId) ||
                    !isValidStringId(sigId))
                {
                    return false;
                }

                entry.m_symbols.push_back(CompactSymbol{
                    nameId,
                    ownerId,
                    returnId,
                    sigId,
                    lineNum,
                    col,
                    static_cast<SymbolKind>(rawKind),
                    (flags & kFlagImplementation) != 0U
                });
            }

            parsedFiles.push_back(std::move(entry));
        }

        if (reader.remaining() != 0ULL)
        {
            return false;
        }

        // Commit parsed state atomically under exclusive lock
        std::unique_lock lock{ m_mutex };
        m_filePaths = std::move(parsedPaths);
        m_strings = std::move(parsedStrings);
        m_files.clear();
        m_membersByType.clear();
        m_defsByName.clear();
        m_baseTypesByType.clear();
        m_totalSymbols = 0ULL;
        m_needsCompaction = false;

        for (CompactFileEntry& entry : parsedFiles)
        {
            const uint32_t fid{ entry.m_fileId };
            const auto [insertedIt, inserted]{ m_files.emplace(fid, std::move(entry)) };
            if (inserted)
            {
                indexFileUnlocked(insertedIt->second);
            }
        }

        return true;
    }

    bool RepoSymbolIndex::saveToFile(
        const std::filesystem::path& path,
        const uint32_t extractorVersion) const
    {
        if (path.empty()) return false;

        std::error_code ec;
        if (path.has_parent_path())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec) return false;
        }

        std::vector<uint8_t> bytes;
        saveToBytes(extractorVersion, bytes);

        std::filesystem::path tmpPath{ path };
        tmpPath += ".tmp";

        {
            std::ofstream ofs{ tmpPath, std::ios::binary | std::ios::trunc };
            if (!ofs.is_open()) return false;
            if (!bytes.empty())
            {
                ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            }
            ofs.flush();
            if (!ofs.good())
            {
                ofs.close();
                std::filesystem::remove(tmpPath, ec);
                return false;
            }
        }

        std::filesystem::rename(tmpPath, path, ec);
        if (ec)
        {
            std::error_code rmEc;
            std::filesystem::remove(path, rmEc);
            ec.clear();
            std::filesystem::rename(tmpPath, path, ec);
            if (ec)
            {
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }
        }

        return true;
    }

    bool RepoSymbolIndex::loadFromFile(
        const std::filesystem::path& path,
        const uint32_t expectedExtractorVersion)
    {
        if (path.empty()) return false;

        std::ifstream ifs{ path, std::ios::binary | std::ios::ate };
        if (!ifs.is_open()) return false;

        const std::streampos endPos{ ifs.tellg() };
        if (endPos < static_cast<std::streampos>(kHeaderSize + kChecksumSize))
        {
            return false;
        }

        std::vector<uint8_t> bytes(static_cast<size_t>(endPos));
        ifs.seekg(0, std::ios::beg);
        if (!ifs.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        {
            return false;
        }

        return loadFromBytes(bytes.data(), bytes.size(), expectedExtractorVersion);
    }

    void RepoSymbolIndex::indexFileUnlocked(const CompactFileEntry& entry)
    {
        for (uint32_t i{ 0U }; i < static_cast<uint32_t>(entry.m_symbols.size()); ++i)
        {
            const CompactSymbol& sym{ entry.m_symbols[i] };
            const SymbolRef ref{ entry.m_fileId, i };

            if (sym.m_nameId != CompactStringTable::kEmptyId)
            {
                m_defsByName[sym.m_nameId].push_back(ref);
            }
            if (sym.m_ownerTypeId != CompactStringTable::kEmptyId)
            {
                m_membersByType[sym.m_ownerTypeId].push_back(ref);
            }
        }

        for (const CompactInheritanceEdge& edge : entry.m_inheritance)
        {
            if (edge.m_derivedTypeId != CompactStringTable::kEmptyId &&
                edge.m_baseTypeId != CompactStringTable::kEmptyId)
            {
                m_baseTypesByType[edge.m_derivedTypeId].push_back(
                    BaseEdgeRef{ edge.m_baseTypeId, entry.m_fileId }
                );
            }
        }

        m_totalSymbols += entry.m_symbols.size();
    }

    void RepoSymbolIndex::unindexFileUnlocked(const CompactFileEntry& entry)
    {
        const uint32_t targetFileId{ entry.m_fileId };

        for (const CompactSymbol& sym : entry.m_symbols)
        {
            if (sym.m_nameId != CompactStringTable::kEmptyId)
            {
                const auto it{ m_defsByName.find(sym.m_nameId) };
                if (it != m_defsByName.end())
                {
                    std::erase_if(it->second, [targetFileId](const SymbolRef& ref) {
                        return ref.m_fileId == targetFileId;
                    });
                    if (it->second.empty()) m_defsByName.erase(it);
                }
            }

            if (sym.m_ownerTypeId != CompactStringTable::kEmptyId)
            {
                const auto it{ m_membersByType.find(sym.m_ownerTypeId) };
                if (it != m_membersByType.end())
                {
                    std::erase_if(it->second, [targetFileId](const SymbolRef& ref) {
                        return ref.m_fileId == targetFileId;
                    });
                    if (it->second.empty()) m_membersByType.erase(it);
                }
            }
        }

        for (const CompactInheritanceEdge& edge : entry.m_inheritance)
        {
            if (edge.m_derivedTypeId != CompactStringTable::kEmptyId)
            {
                const auto it{ m_baseTypesByType.find(edge.m_derivedTypeId) };
                if (it != m_baseTypesByType.end())
                {
                    std::erase_if(it->second, [targetFileId](const BaseEdgeRef& ref) {
                        return ref.m_fileId == targetFileId;
                    });
                    if (it->second.empty()) m_baseTypesByType.erase(it);
                }
            }
        }

        if (m_totalSymbols >= entry.m_symbols.size())
        {
            m_totalSymbols -= entry.m_symbols.size();
        }
        else
        {
            m_totalSymbols = 0ULL;
        }
    }

    void RepoSymbolIndex::buildLiveStringMaskUnlocked(std::vector<bool>& outMask) const
    {
        outMask.assign(m_strings.totalCount(), false);
        if (!outMask.empty()) outMask[CompactStringTable::kEmptyId] = true;

        auto mark = [&](const uint32_t id) noexcept {
            if (id < outMask.size()) outMask[id] = true;
        };

        for (const auto& [fileId, entry] : m_files)
        {
            for (const uint32_t impId : entry.m_importIds) mark(impId);
            for (const CompactInheritanceEdge& edge : entry.m_inheritance)
            {
                mark(edge.m_derivedTypeId);
                mark(edge.m_baseTypeId);
            }
            for (const CompactSymbol& sym : entry.m_symbols)
            {
                mark(sym.m_nameId);
                mark(sym.m_ownerTypeId);
                mark(sym.m_returnTypeId);
                mark(sym.m_signatureId);
            }
        }
    }

    bool RepoSymbolIndex::compactUnlocked()
    {
        if (!m_needsCompaction && !m_strings.hasStaged()) return false;

        std::vector<bool> liveMask;
        buildLiveStringMaskUnlocked(liveMask);

        const std::vector<uint32_t> remap{ m_strings.compact(liveMask) };
        auto applyRemap = [&](uint32_t& id) noexcept {
            id = (id < remap.size() && remap[id] != CompactStringTable::kInvalidId)
                     ? remap[id]
                     : CompactStringTable::kEmptyId;
        };

        m_membersByType.clear();
        m_defsByName.clear();
        m_baseTypesByType.clear();
        m_totalSymbols = 0ULL;

        for (auto& [fileId, entry] : m_files)
        {
            for (uint32_t& impId : entry.m_importIds) applyRemap(impId);
            for (CompactInheritanceEdge& edge : entry.m_inheritance)
            {
                applyRemap(edge.m_derivedTypeId);
                applyRemap(edge.m_baseTypeId);
            }
            for (CompactSymbol& sym : entry.m_symbols)
            {
                applyRemap(sym.m_nameId);
                applyRemap(sym.m_ownerTypeId);
                applyRemap(sym.m_returnTypeId);
                applyRemap(sym.m_signatureId);
            }
            indexFileUnlocked(entry);
        }

        m_needsCompaction = false;
        return true;
    }

    IndexedSymbol RepoSymbolIndex::materializeSymbolUnlocked(
        const uint32_t fileId,
        const CompactSymbol& sym) const
    {
        IndexedSymbol out;
        out.m_name = std::string(m_strings.resolve(sym.m_nameId));
        out.m_kind = sym.m_kind;
        out.m_ownerType = std::string(m_strings.resolve(sym.m_ownerTypeId));
        out.m_returnType = std::string(m_strings.resolve(sym.m_returnTypeId));
        out.m_filePath = std::string(m_filePaths.findPath(fileId));
        out.m_lineNumber = sym.m_lineNumber;
        out.m_column = sym.m_column;
        out.m_signature = std::string(m_strings.resolve(sym.m_signatureId));
        out.m_isImplementation = sym.m_isImplementation;
        return out;
    }
}
