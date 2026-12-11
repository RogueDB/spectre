#include "indexing/symbol_index.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <mutex>
#include <queue>
#include <unordered_set>

#include "ast/ast.h"

namespace rogue
{
    static constexpr std::array<uint8_t, 4ULL> kIndexMagic{{ 'R', 'G', 'I', '2' }};
    static constexpr size_t kIndexHeaderSize{ 24ULL };
    static constexpr size_t kIndexChecksumSize{ 8ULL };
    static constexpr uint32_t kIndexMaxStringCount{ 4U * 1024U * 1024U };

    static constexpr uint32_t kIndexMaxFileCount{ 1U * 1024U * 1024U };
    static constexpr uint32_t kIndexMaxStringBytes{ 16U * 1024U * 1024U };
    static constexpr uint8_t kIndexFlagImpl{ 0x01U };

    uint64_t computeIndexFnv1a64(const uint8_t* data, const size_t size) noexcept
    {
        uint64_t hash{ 14695981039346656037ULL };
        if(data == nullptr || size == 0ULL) return hash;

        for(size_t i{ 0ULL }; i < size; ++i)
        {
            hash ^= static_cast<uint64_t>(data[i]);
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    bool isValidRawSymbolKind(const uint8_t raw) noexcept
    {
        return raw <= static_cast<uint8_t>(SymbolKind::EnumConstant);
    }

    bool compareInternedSortEntryLess(const InternedSortEntry& a, const InternedSortEntry& b) noexcept
    {
        return a.m_text < b.m_text;
    }

    bool RepoSymbolIndex::compareSortedFilePairLess(const SortedFilePair& a, const SortedFilePair& b) noexcept
    {
        return a.first < b.first;
    }

    IndexBinaryWriter::IndexBinaryWriter(std::vector<uint8_t>& out) noexcept : m_out(out)
    {}

    void IndexBinaryWriter::writeU8(const uint8_t v)
    { m_out.push_back(v); }

    void IndexBinaryWriter::writeU32(const uint32_t v)
    {
        m_out.push_back(static_cast<uint8_t>(v & 0xFFU));
        m_out.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
        m_out.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
        m_out.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    }

    void IndexBinaryWriter::writeU64(const uint64_t v)
    {
        for(uint32_t shift{ 0U }; shift < 64U; shift += 8U)
        {
            m_out.push_back(static_cast<uint8_t>((v >> shift) & 0xFFULL));
        }
    }

    void IndexBinaryWriter::writeI64(const int64_t v)
    {
        uint64_t bits{ 0ULL };
        std::memcpy(&bits, &v, sizeof(bits));
        writeU64(bits);
    }

    void IndexBinaryWriter::writeBytes(const void* data, const size_t len)
    {
        if(len == 0ULL) return;

        const auto* bytes{ static_cast<const uint8_t*>(data) };
        m_out.insert(m_out.end(), bytes, bytes + len);
    }

    IndexBinaryReader::IndexBinaryReader(const uint8_t* data, const size_t size) noexcept
        : m_data(data), m_size(size)
    {
    }

    size_t IndexBinaryReader::remaining() const noexcept
    {
        return (m_pos <= m_size) ? (m_size - m_pos) : 0ULL;
    }

    bool IndexBinaryReader::readU8(uint8_t& out) noexcept
    {
        if(remaining() < 1ULL) return false;

        out = m_data[m_pos++];
        return true;
    }

    bool IndexBinaryReader::readU32(uint32_t& out) noexcept
    {
        if(remaining() < 4ULL) return false;

        out = static_cast<uint32_t>(m_data[m_pos]) |
              (static_cast<uint32_t>(m_data[m_pos + 1ULL]) << 8U) |
              (static_cast<uint32_t>(m_data[m_pos + 2ULL]) << 16U) |
              (static_cast<uint32_t>(m_data[m_pos + 3ULL]) << 24U);

        m_pos += 4ULL;
        return true;
    }

    bool IndexBinaryReader::readU64(uint64_t& out) noexcept
    {
        if(remaining() < 8ULL) return false;

        out = 0ULL;
        for(size_t i{ 0ULL }; i < 8ULL; ++i)
        {
            out |= (static_cast<uint64_t>(m_data[m_pos + i]) << (i * 8ULL));
        }

        m_pos += 8ULL;
        return true;
    }

    bool IndexBinaryReader::readI64(int64_t& out) noexcept
    {
        uint64_t bits{ 0ULL };
        if(!readU64(bits)) return false;

        std::memcpy(&out, &bits, sizeof(out));
        return true;
    }

    bool IndexBinaryReader::readString(std::string& out)
    {
        uint32_t len{ 0U };
        if(!readU32(len) || len > kIndexMaxStringBytes || remaining() < static_cast<size_t>(len))
        {
            return false;
        }

        out.assign(reinterpret_cast<const char*>(m_data + m_pos), len);
        m_pos += len;
        return true;
    }

    bool IndexBinaryReader::readBytes(uint8_t* dst, const size_t len) noexcept
    {
        if(remaining() < len) return false;

        std::memcpy(dst, m_data + m_pos, len);
        m_pos += len;
        return true;
    }

    void FilePathTable::clear()
    {
        m_nextId = 1U;
        m_pathToId.clear();
        m_idToPath.clear();
    }

    uint32_t FilePathTable::getOrAssign(const std::string_view normalizedPath)
    {
        if(normalizedPath.empty()) return kInvalidId;

        const std::string key{ normalizedPath };
        const auto it{ m_pathToId.find(key) };
        if(it != m_pathToId.end()) return it->second;

        const uint32_t id{ m_nextId++ };
        m_pathToId.emplace(key, id);
        m_idToPath.emplace(id, key);
        return id;
    }

    uint32_t FilePathTable::findId(const std::string_view normalizedPath) const
    {
        if(normalizedPath.empty()) return kInvalidId;

        const auto it{ m_pathToId.find(std::string{ normalizedPath }) };
        return (it != m_pathToId.end()) ? it->second : kInvalidId;
    }

    std::string_view FilePathTable::findPath(const uint32_t fileId) const noexcept
    {
        if(fileId == kInvalidId) return {};

        const auto it{ m_idToPath.find(fileId) };
        return (it != m_idToPath.end()) ? std::string_view{ it->second } : std::string_view{};
    }

    bool FilePathTable::remove(const uint32_t fileId)
    {
        if(fileId == kInvalidId) return false;

        const auto it{ m_idToPath.find(fileId) };
        if(it == m_idToPath.end()) return false;

        m_pathToId.erase(it->second);
        m_idToPath.erase(it);
        return true;
    }

    bool FilePathTable::insertExact(const uint32_t fileId, std::string normalizedPath)
    {
        if(fileId == kInvalidId || normalizedPath.empty()) return false;

        if(m_idToPath.contains(fileId) || m_pathToId.contains(normalizedPath)) return false;

        m_pathToId.emplace(normalizedPath, fileId);
        m_idToPath.emplace(fileId, std::move(normalizedPath));
        if(fileId >= m_nextId) m_nextId = fileId + 1U;

        return true;
    }

    void FilePathTable::setNextId(const uint32_t nextId) noexcept
    {
        if(nextId > m_nextId) m_nextId = nextId;
    }

    CompactStringTable::CompactStringTable()
    { m_sorted.emplace_back(); }

    void CompactStringTable::clear()
    {
        m_sorted.clear();
        m_sorted.emplace_back();
        m_staged.clear();
        m_staged.shrink_to_fit();
    }

    uint32_t CompactStringTable::intern(const std::string_view sv)
    {
        if(sv.empty()) return kEmptyId;

        const auto it{ std::lower_bound(m_sorted.begin(), m_sorted.end(), sv) };
        if(it != m_sorted.end() && *it == sv)
        {
            return static_cast<uint32_t>(it - m_sorted.begin());
        }

        const uint32_t stagedId{ static_cast<uint32_t>(m_sorted.size() + m_staged.size()) };
        m_staged.emplace_back(sv);
        return stagedId;
    }

    std::string_view CompactStringTable::resolve(const uint32_t id) const noexcept
    {
        if(id < m_sorted.size()) return m_sorted[id];

        const size_t stagedIdx{ static_cast<size_t>(id) - m_sorted.size() };
        return (stagedIdx < m_staged.size()) ? std::string_view{ m_staged[stagedIdx] } : std::string_view{};
    }

    void CompactStringTable::findAllIds(const std::string_view sv, std::vector<uint32_t>& outIds) const
    {
        outIds.clear();
        if(sv.empty())
        {
            outIds.push_back(kEmptyId);
            return;
        }

        const auto it{ std::lower_bound(m_sorted.begin(), m_sorted.end(), sv) };
        if(it != m_sorted.end() && *it == sv)
        {
            outIds.push_back(static_cast<uint32_t>(it - m_sorted.begin()));
            return;
        }

        const size_t baseOffset{ m_sorted.size() };
        for(size_t i{ 0ULL }; i < m_staged.size(); ++i)
        {
            if(m_staged[i] == sv) outIds.push_back(static_cast<uint32_t>(baseOffset + i));
        }
    }

    // Single deduplicating pool builder shared by both compact() and saveToBytes()
    void CompactStringTable::buildDeduplicatedPool(
        const std::vector<bool>& liveMask,
        std::vector<std::string>& outPool,
        std::vector<uint32_t>& outRemap) const
    {
        const size_t totalOld{ totalCount() };
        outRemap.assign(totalOld, kInvalidId);
        outPool.clear();

        std::vector<InternedSortEntry> entries{};
        entries.reserve(totalOld);
        entries.push_back(InternedSortEntry{ {}, kEmptyId });

        for(size_t id{ 1ULL }; id < totalOld; ++id)
        {
            if(id < liveMask.size() && liveMask[id])
            {
                entries.push_back(InternedSortEntry{ resolve(static_cast<uint32_t>(id)), static_cast<uint32_t>(id) });
            }
        }

        std::sort(entries.begin(), entries.end(), &compareInternedSortEntryLess);
        outPool.reserve(entries.size());

        for (const InternedSortEntry& e : entries)
        {
            if(!outPool.empty() && outPool.back() == e.m_text)
            {
                outRemap[e.m_oldId] = static_cast<uint32_t>(outPool.size() - 1ULL);
            }
            else
            {
                outRemap[e.m_oldId] = static_cast<uint32_t>(outPool.size());
                outPool.emplace_back(e.m_text);
            }
        }
    }

    std::vector<uint32_t> CompactStringTable::compact(const std::vector<bool>& liveMask)
    {
        std::vector<std::string> nextSorted{};
        std::vector<uint32_t> remap{};
        buildDeduplicatedPool(liveMask, nextSorted, remap);

        m_sorted = std::move(nextSorted);
        m_sorted.shrink_to_fit();
        m_staged.clear();
        m_staged.shrink_to_fit();

        return remap;
    }

    bool CompactStringTable::loadSortedPool(std::vector<std::string> sortedPool)
    {
        if(sortedPool.empty() || !sortedPool[0].empty()) return false;

        for(size_t i{ 1ULL }; i < sortedPool.size(); ++i)
        {
            if(!(sortedPool[i - 1ULL] < sortedPool[i])) return false;
        }

        m_sorted = std::move(sortedPool);
        m_staged.clear();
        m_staged.shrink_to_fit();
        return true;
    }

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
        const std::string normalizedPath{ normalizeRepoRelativePath(fileSymbols.m_relativePath) };
        if(normalizedPath.empty()) return;

        std::unique_lock lock{ m_mutex };
        const uint32_t fileId{ m_filePaths.getOrAssign(normalizedPath) };
        if(fileId == FilePathTable::kInvalidId) return;

        CompactFileEntry entry{};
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
            entry.m_inheritance.push_back(CompactInheritanceEdge{ m_strings.intern(edge.m_derivedType), m_strings.intern(edge.m_baseType) });
        }

        entry.m_symbols.reserve(fileSymbols.m_symbols.size());
        for (const IndexedSymbol& sym : fileSymbols.m_symbols)
        {
            entry.m_symbols.push_back(CompactSymbol{ m_strings.intern(sym.m_name), m_strings.intern(sym.m_ownerType), m_strings.intern(sym.m_returnType), m_strings.intern(sym.m_signature), sym.m_lineNumber, sym.m_column, sym.m_kind, sym.m_isImplementation });
        }

        const auto existingIt{ m_files.find(fileId) };
        if(existingIt != m_files.end())
        {
            unindexFileUnlocked(existingIt->second);
            existingIt->second = std::move(entry);
            indexFileUnlocked(existingIt->second);
            m_needsCompaction = true;
        }
        else
        {
            const auto [insertedIt, inserted]{ m_files.emplace(fileId, std::move(entry)) };
            if(inserted) indexFileUnlocked(insertedIt->second);
        }

        if(m_strings.hasStaged()) m_needsCompaction = true;

        if(m_needsCompaction) m_lastMutationTime = std::chrono::steady_clock::now();
    }

    bool RepoSymbolIndex::removeFile(const std::string_view relativePath)
    {
        const std::string normalized{ normalizeRepoRelativePath(relativePath) };
        std::unique_lock lock{ m_mutex };

        const uint32_t fileId{ m_filePaths.findId(normalized) };
        if(fileId == FilePathTable::kInvalidId) return false;

        const auto it{ m_files.find(fileId) };
        if(it != m_files.end())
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

    bool RepoSymbolIndex::compactIfDue(const std::chrono::steady_clock::duration minInterval, const std::chrono::steady_clock::time_point now)
    {
        std::unique_lock lock{ m_mutex };
        if(!m_needsCompaction && !m_strings.hasStaged()) return false;

        if((now - m_lastMutationTime) < minInterval) return false;

        return compactUnlocked();
    }

    bool RepoSymbolIndex::hasPendingCompaction() const
    {
        std::shared_lock lock{ m_mutex };
        return m_needsCompaction || m_strings.hasStaged();
    }

    std::vector<std::string> RepoSymbolIndex::getIndexedFilePaths() const
    {
        std::shared_lock lock{ m_mutex };
        std::vector<std::string> paths{};
        paths.reserve(m_files.size());
        for (const auto& [fileId, entry] : m_files)
        {
            (void)entry;
            const std::string_view p{ m_filePaths.findPath(fileId) };
            if(!p.empty()) paths.emplace_back(p);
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
        const std::string normalized{ normalizeRepoRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };
        const uint32_t fileId{ m_filePaths.findId(normalized) };
        if(fileId == FilePathTable::kInvalidId) return true;

        const auto it{ m_files.find(fileId) };
        if(it == m_files.end()) return true;

        return it->second.m_mtimeNs != mtimeNs || it->second.m_fileSize != fileSize;
    }

    std::vector<std::string> RepoSymbolIndex::getFileImports(const std::string_view relativePath) const
    {
        const std::string normalized{ normalizeRepoRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };
        const uint32_t fileId{ m_filePaths.findId(normalized) };
        const auto it{ m_files.find(fileId) };

        if(fileId == FilePathTable::kInvalidId || it == m_files.end()) return {};

        std::vector<std::string> out{};
        out.reserve(it->second.m_importIds.size());
        for (const uint32_t id : it->second.m_importIds) out.emplace_back(m_strings.resolve(id));
        return out;
    }

    std::vector<IndexedSymbol> RepoSymbolIndex::getFileSymbols(const std::string_view relativePath) const
    {
        const std::string normalized{ normalizeRepoRelativePath(relativePath) };
        std::shared_lock lock{ m_mutex };
        const uint32_t fileId{ m_filePaths.findId(normalized) };
        const auto it{ m_files.find(fileId) };

        if(fileId == FilePathTable::kInvalidId || it == m_files.end()) return {};

        std::vector<IndexedSymbol> out{};
        out.reserve(it->second.m_symbols.size());
        for (const CompactSymbol& sym : it->second.m_symbols)
        {
            out.push_back(materializeSymbolUnlocked(fileId, sym));
        }

        return out;
    }

    std::vector<MemberMatch> RepoSymbolIndex::getMembersOfType(const std::string_view typeName, const bool includeInherited) const
    {
        if(typeName.empty()) return {};

        std::shared_lock lock{ m_mutex };
        std::vector<MemberMatch> results{};
        std::unordered_set<std::string_view> visited{};
        std::queue<std::pair<std::string_view, uint32_t>> frontier{};

        std::vector<uint32_t> matchingIds{};

        visited.insert(typeName);
        frontier.emplace(typeName, 0U);

        while(!frontier.empty())
        {
            const auto [curType, depth]{ frontier.front() };
            frontier.pop();

            m_strings.findAllIds(curType, matchingIds);
            for (const uint32_t typeId : matchingIds)
            {
                const auto membersIt{ m_membersByType.find(typeId) };
                if(membersIt != m_membersByType.end())
                {
                    for (const SymbolRef& ref : membersIt->second)
                    {
                        const auto fIt{ m_files.find(ref.m_fileId) };
                        if(fIt != m_files.end() && ref.m_symbolIndex < fIt->second.m_symbols.size())
                        {
                            results.push_back(MemberMatch{ materializeSymbolUnlocked(ref.m_fileId, fIt->second.m_symbols[ref.m_symbolIndex]), depth });
                        }
                    }
                }

                if(!includeInherited) continue;

                const auto basesIt{ m_baseTypesByType.find(typeId) };
                if(basesIt != m_baseTypesByType.end())
                {
                    for (const BaseEdgeRef& edge : basesIt->second)
                    {
                        const std::string_view baseName{ m_strings.resolve(edge.m_baseTypeId) };
                        if(!baseName.empty() && visited.insert(baseName).second)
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
        if(name.empty()) return {};

        std::shared_lock lock{ m_mutex };
        std::vector<uint32_t> matchingIds{};
        m_strings.findAllIds(name, matchingIds);

        std::vector<IndexedSymbol> results{};
        for (const uint32_t nameId : matchingIds)
        {
            const auto it{ m_defsByName.find(nameId) };
            if(it == m_defsByName.end()) continue;

            for (const SymbolRef& ref : it->second)
            {
                const auto fIt{ m_files.find(ref.m_fileId) };
                if(fIt != m_files.end() && ref.m_symbolIndex < fIt->second.m_symbols.size())
                {
                    results.push_back(materializeSymbolUnlocked(ref.m_fileId, fIt->second.m_symbols[ref.m_symbolIndex]));
                }
            }
        }
        return results;
    }

    std::vector<IndexedSymbol> RepoSymbolIndex::getAllSymbols() const
    {
        std::shared_lock lock{ m_mutex };
        std::vector<IndexedSymbol> results{};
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

    void RepoSymbolIndex::saveToBytes(const uint32_t extractorVersion, std::vector<uint8_t>& outBytes) const
    {
        outBytes.clear();
        std::shared_lock lock{ m_mutex };

        std::vector<SortedFilePair> sortedFiles{};
        sortedFiles.reserve(m_files.size());
        for (const auto& [fileId, entry] : m_files)
        {
            sortedFiles.emplace_back(m_filePaths.findPath(fileId), &entry);
        }

        std::sort(sortedFiles.begin(), sortedFiles.end(), &compareSortedFilePairLess);

        const std::vector<std::string>* poolPtr{ &m_strings.sortedStrings() };
        std::vector<std::string> tempPool{};
        std::vector<uint32_t> remap{};
        const bool needsRemap{ m_needsCompaction || m_strings.hasStaged() };

        if(needsRemap)
        {
            std::vector<bool> liveMask{};
            buildLiveStringMaskUnlocked(liveMask);
            m_strings.buildDeduplicatedPool(liveMask, tempPool, remap);
            poolPtr = &tempPool;
        }

        IndexBinaryWriter writer{ outBytes };
        writer.writeBytes(kIndexMagic.data(), kIndexMagic.size());
        writer.writeU32(kFormatVersion);
        writer.writeU32(extractorVersion);

        writer.writeU32(static_cast<uint32_t>(poolPtr->size()));
        writer.writeU32(static_cast<uint32_t>(sortedFiles.size()));
        writer.writeU32(m_filePaths.nextId());

        for (const std::string& s : *poolPtr)
        {
            writer.writeU32(static_cast<uint32_t>(s.size()));
            writer.writeBytes(s.data(), s.size());
        }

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
                const uint32_t mapped{ (!needsRemap) ? impId : ((impId < remap.size()) ? remap[impId] : 0U) };
                writer.writeU32(mapped);
            }

            writer.writeU32(static_cast<uint32_t>(entry->m_inheritance.size()));
            for (const CompactInheritanceEdge& edge : entry->m_inheritance)
            {
                const uint32_t dId{ (!needsRemap) ? edge.m_derivedTypeId : ((edge.m_derivedTypeId < remap.size()) ? remap[edge.m_derivedTypeId] : 0U) };
                const uint32_t bId{ (!needsRemap) ? edge.m_baseTypeId : ((edge.m_baseTypeId < remap.size()) ? remap[edge.m_baseTypeId] : 0U) };
                writer.writeU32(dId);
                writer.writeU32(bId);
            }

            writer.writeU32(static_cast<uint32_t>(entry->m_symbols.size()));
            for (const CompactSymbol& sym : entry->m_symbols)
            {
                const uint32_t nId{ (!needsRemap) ? sym.m_nameId : ((sym.m_nameId < remap.size()) ? remap[sym.m_nameId] : 0U) };
                const uint32_t oId{ (!needsRemap) ? sym.m_ownerTypeId : ((sym.m_ownerTypeId < remap.size()) ? remap[sym.m_ownerTypeId] : 0U) };
                const uint32_t rId{ (!needsRemap) ? sym.m_returnTypeId : ((sym.m_returnTypeId < remap.size()) ? remap[sym.m_returnTypeId] : 0U) };
                const uint32_t sId{ (!needsRemap) ? sym.m_signatureId : ((sym.m_signatureId < remap.size()) ? remap[sym.m_signatureId] : 0U) };

                writer.writeU32(nId);
                writer.writeU8(static_cast<uint8_t>(sym.m_kind));
                writer.writeU32(oId);
                writer.writeU32(rId);

                writer.writeU32(sym.m_lineNumber);
                writer.writeU32(sym.m_column);
                writer.writeU32(sId);
                writer.writeU8(sym.m_isImplementation ? kIndexFlagImpl : 0U);
            }
        }

        writer.writeU64(computeIndexFnv1a64(outBytes.data(), outBytes.size()));
    }

    bool RepoSymbolIndex::loadFromBytes(
        const uint8_t* data,
        const size_t size,
        const uint32_t expectedExtractorVersion)
    {
        if(!data || size < (kIndexHeaderSize + kIndexChecksumSize)) return false;

        const size_t payloadSize{ size - kIndexChecksumSize };
        IndexBinaryReader csReader{ data + payloadSize, kIndexChecksumSize };
        uint64_t storedCs{ 0ULL };
        if(!csReader.readU64(storedCs) || computeIndexFnv1a64(data, payloadSize) != storedCs)
        {
            return false;
        }

        IndexBinaryReader reader{ data, payloadSize };
        std::array<uint8_t, 4ULL> magic{};
        if(!reader.readBytes(magic.data(), magic.size()) || magic != kIndexMagic) return false;

        uint32_t fmtVer{ 0U };
        uint32_t extVer{ 0U };
        uint32_t poolCount{ 0U };
        uint32_t fCount{ 0U };

        uint32_t nextFid{ 0U };

        if(!reader.readU32(fmtVer)
            || !reader.readU32(extVer)
            || !reader.readU32(poolCount)
            || !reader.readU32(fCount)
            || !reader.readU32(nextFid))
        {
            return false;
        }

        if(fmtVer != kFormatVersion
            || extVer != expectedExtractorVersion
            || poolCount == 0U
            || poolCount > kIndexMaxStringCount
            || fCount > kIndexMaxFileCount
            || nextFid == 0U)
        {
            return false;
        }

        std::vector<std::string> pool{};
        pool.reserve(poolCount);
        for(uint32_t i{ 0U }; i < poolCount; ++i)
        {
            std::string s{};
            if(!reader.readString(s)) return false;

            pool.push_back(std::move(s));
        }

        CompactStringTable parsedStrings{};
        if(!parsedStrings.loadSortedPool(std::move(pool))) return false;

        const size_t maxStrId{ parsedStrings.sortedCount() };

        FilePathTable parsedPaths{};
        parsedPaths.setNextId(nextFid);
        std::vector<CompactFileEntry> parsedFiles{};
        parsedFiles.reserve(fCount);

        for(uint32_t f{ 0U }; f < fCount; ++f)
        {
            CompactFileEntry entry{};
            std::string rawPath{};
            if(!reader.readU32(entry.m_fileId)
                || !reader.readString(rawPath)
                || !reader.readI64(entry.m_mtimeNs)
                || !reader.readU64(entry.m_fileSize)
                || !reader.readU8(entry.m_language))
            {
                return false;
            }

            if(!parsedPaths.insertExact(entry.m_fileId, normalizeRepoRelativePath(rawPath)))
            {
                return false;
            }

            uint32_t impCount{ 0U };
            if(!reader.readU32(impCount) || static_cast<size_t>(impCount) > (reader.remaining() / 4ULL)) return false;

            entry.m_importIds.reserve(impCount);
            for(uint32_t i{ 0U }; i < impCount; ++i)
            {
                uint32_t id{ 0U };
                if(!reader.readU32(id) || id >= maxStrId) return false;

                entry.m_importIds.push_back(id);
            }

            uint32_t inhCount{ 0U };
            if(!reader.readU32(inhCount) || static_cast<size_t>(inhCount) > (reader.remaining() / 8ULL)) return false;

            entry.m_inheritance.reserve(inhCount);
            for(uint32_t i{ 0U }; i < inhCount; ++i)
            {
                uint32_t dId{ 0U };
                uint32_t bId{ 0U };
                if(!reader.readU32(dId) || !reader.readU32(bId) || dId >= maxStrId || bId >= maxStrId) return false;

                entry.m_inheritance.push_back(CompactInheritanceEdge{ dId, bId });
            }

            uint32_t symCount{ 0U };
            if(!reader.readU32(symCount) || static_cast<size_t>(symCount) > (reader.remaining() / 26ULL)) return false;

            entry.m_symbols.reserve(symCount);
            for(uint32_t i{ 0U }; i < symCount; ++i)
            {
                uint32_t nId{ 0U };
                uint8_t rawKind{ 0U };
                uint32_t oId{ 0U };
                uint32_t rId{ 0U };

                uint32_t ln{ 0U };
                uint32_t col{ 0U };
                uint32_t sId{ 0U };
                uint8_t flags{ 0U };

                if(!reader.readU32(nId)
                    || !reader.readU8(rawKind)
                    || !reader.readU32(oId)
                    || !reader.readU32(rId)
                    || !reader.readU32(ln)
                    || !reader.readU32(col)
                    || !reader.readU32(sId)
                    || !reader.readU8(flags))
                {
                    return false;
                }

                if(!isValidRawSymbolKind(rawKind)
                    || nId >= maxStrId
                    || oId >= maxStrId
                    || rId >= maxStrId
                    || sId >= maxStrId)
                {
                    return false;
                }

                entry.m_symbols.push_back(CompactSymbol{ nId, oId, rId, sId, ln, col, static_cast<SymbolKind>(rawKind), (flags & kIndexFlagImpl) != 0U });
            }
            parsedFiles.push_back(std::move(entry));
        }

        if(reader.remaining() != 0ULL) return false;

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
            const auto [it, inserted]{ m_files.emplace(fid, std::move(entry)) };
            if(inserted) indexFileUnlocked(it->second);
        }
        return true;
    }

    bool RepoSymbolIndex::saveToFile(const std::filesystem::path& path, const uint32_t extractorVersion) const
    {
        if(path.empty()) return false;

        std::error_code ec{};
        if(path.has_parent_path())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
            if(ec) return false;
        }

        std::vector<uint8_t> bytes{};
        saveToBytes(extractorVersion, bytes);

        std::filesystem::path tmpPath{ path };
        tmpPath += ".tmp";
        {
            std::ofstream ofs{ tmpPath, std::ios::binary | std::ios::trunc };
            if(!ofs.is_open()) return false;

            if(!bytes.empty())
            {
                ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            }

            ofs.flush();
            if(!ofs.good())
            {
                ofs.close();
                std::filesystem::remove(tmpPath, ec);
                return false;
            }
        }

        std::filesystem::rename(tmpPath, path, ec);
        if(ec)
        {
            std::error_code rmEc{};
            std::filesystem::remove(path, rmEc);
            ec.clear();
            std::filesystem::rename(tmpPath, path, ec);

            if(ec)
            {
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }
        }

        return true;
    }

    bool RepoSymbolIndex::loadFromFile(const std::filesystem::path& path, const uint32_t expectedExtractorVersion)
    {
        if(path.empty()) return false;

        std::ifstream ifs{ path, std::ios::binary | std::ios::ate };
        if(!ifs.is_open()) return false;

        const std::streampos endPos{ ifs.tellg() };
        if(endPos < static_cast<std::streampos>(kIndexHeaderSize + kIndexChecksumSize)) return false;

        std::vector<uint8_t> bytes(static_cast<size_t>(endPos));
        ifs.seekg(0, std::ios::beg);
        if(!ifs.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        {
            return false;
        }

        return loadFromBytes(bytes.data(), bytes.size(), expectedExtractorVersion);
    }

    void RepoSymbolIndex::indexFileUnlocked(const CompactFileEntry& entry)
    {
        for(uint32_t i{ 0U }; i < static_cast<uint32_t>(entry.m_symbols.size()); ++i)
        {
            const CompactSymbol& sym{ entry.m_symbols[i] };
            const SymbolRef ref{ entry.m_fileId, i };
            if(sym.m_nameId != CompactStringTable::kEmptyId) m_defsByName[sym.m_nameId].push_back(ref);

            if(sym.m_ownerTypeId != CompactStringTable::kEmptyId) m_membersByType[sym.m_ownerTypeId].push_back(ref);
        }

        for (const CompactInheritanceEdge& edge : entry.m_inheritance)
        {
            if(edge.m_derivedTypeId != CompactStringTable::kEmptyId && edge.m_baseTypeId != CompactStringTable::kEmptyId)
            {
                m_baseTypesByType[edge.m_derivedTypeId].push_back(BaseEdgeRef{ edge.m_baseTypeId, entry.m_fileId });
            }
        }
        m_totalSymbols += entry.m_symbols.size();
    }

    void RepoSymbolIndex::unindexFileUnlocked(const CompactFileEntry& entry)
    {
        const uint32_t targetFid{ entry.m_fileId };

        for (const CompactSymbol& sym : entry.m_symbols)
        {
            if(sym.m_nameId != CompactStringTable::kEmptyId)
            {
                const auto it{ m_defsByName.find(sym.m_nameId) };
                if(it != m_defsByName.end())
                {
                    size_t w{ 0ULL };
                    for(size_t r{ 0ULL }; r < it->second.size(); ++r)
                    {
                        if(it->second[r].m_fileId != targetFid) it->second[w++] = it->second[r];
                    }

                    it->second.resize(w);
                    if(w == 0ULL) m_defsByName.erase(it);
                }
            }

            if(sym.m_ownerTypeId != CompactStringTable::kEmptyId)
            {
                const auto it{ m_membersByType.find(sym.m_ownerTypeId) };
                if(it != m_membersByType.end())
                {
                    size_t w{ 0ULL };
                    for(size_t r{ 0ULL }; r < it->second.size(); ++r)
                    {
                        if(it->second[r].m_fileId != targetFid) it->second[w++] = it->second[r];
                    }

                    it->second.resize(w);
                    if(w == 0ULL) m_membersByType.erase(it);
                }
            }
        }

        for (const CompactInheritanceEdge& edge : entry.m_inheritance)
        {
            if(edge.m_derivedTypeId != CompactStringTable::kEmptyId)
            {
                const auto it{ m_baseTypesByType.find(edge.m_derivedTypeId) };
                if(it != m_baseTypesByType.end())
                {
                    size_t w{ 0ULL };
                    for(size_t r{ 0ULL }; r < it->second.size(); ++r)
                    {
                        if(it->second[r].m_fileId != targetFid) it->second[w++] = it->second[r];
                    }

                    it->second.resize(w);
                    if(w == 0ULL) m_baseTypesByType.erase(it);
                }
            }
        }

        m_totalSymbols = (m_totalSymbols >= entry.m_symbols.size())
            ? (m_totalSymbols - entry.m_symbols.size())
            : 0ULL;
    }

    void RepoSymbolIndex::buildLiveStringMaskUnlocked(std::vector<bool>& outMask) const
    {
        outMask.assign(m_strings.totalCount(), false);
        if(!outMask.empty()) outMask[CompactStringTable::kEmptyId] = true;

        for (const auto& [fileId, entry] : m_files)
        {
            (void)fileId;
            for (const uint32_t impId : entry.m_importIds)
            {
                if(impId < outMask.size()) outMask[impId] = true;
            }

            for (const CompactInheritanceEdge& edge : entry.m_inheritance)
            {
                if(edge.m_derivedTypeId < outMask.size()) outMask[edge.m_derivedTypeId] = true;

                if(edge.m_baseTypeId < outMask.size()) outMask[edge.m_baseTypeId] = true;
            }
            for (const CompactSymbol& sym : entry.m_symbols)
            {
                if(sym.m_nameId < outMask.size()) outMask[sym.m_nameId] = true;

                if(sym.m_ownerTypeId < outMask.size()) outMask[sym.m_ownerTypeId] = true;

                if(sym.m_returnTypeId < outMask.size()) outMask[sym.m_returnTypeId] = true;

                if(sym.m_signatureId < outMask.size()) outMask[sym.m_signatureId] = true;
            }
        }
    }

    bool RepoSymbolIndex::compactUnlocked()
    {
        if(!m_needsCompaction && !m_strings.hasStaged()) return false;

        std::vector<bool> liveMask{};
        buildLiveStringMaskUnlocked(liveMask);
        const std::vector<uint32_t> remap{ m_strings.compact(liveMask) };

        m_membersByType.clear();
        m_defsByName.clear();
        m_baseTypesByType.clear();
        m_totalSymbols = 0ULL;

        for (auto& [fileId, entry] : m_files)
        {
            (void)fileId;
            for (uint32_t& impId : entry.m_importIds)
            {
                impId = (impId < remap.size() && remap[impId] != CompactStringTable::kInvalidId) ? remap[impId] : 0U;
            }

            for (CompactInheritanceEdge& edge : entry.m_inheritance)
            {
                edge.m_derivedTypeId = (edge.m_derivedTypeId < remap.size() && remap[edge.m_derivedTypeId] != CompactStringTable::kInvalidId) ? remap[edge.m_derivedTypeId] : 0U;
                edge.m_baseTypeId = (edge.m_baseTypeId < remap.size() && remap[edge.m_baseTypeId] != CompactStringTable::kInvalidId) ? remap[edge.m_baseTypeId] : 0U;
            }
            for (CompactSymbol& sym : entry.m_symbols)
            {
                sym.m_nameId = (sym.m_nameId < remap.size() && remap[sym.m_nameId] != CompactStringTable::kInvalidId) ? remap[sym.m_nameId] : 0U;
                sym.m_ownerTypeId = (sym.m_ownerTypeId < remap.size() && remap[sym.m_ownerTypeId] != CompactStringTable::kInvalidId) ? remap[sym.m_ownerTypeId] : 0U;
                sym.m_returnTypeId = (sym.m_returnTypeId < remap.size() && remap[sym.m_returnTypeId] != CompactStringTable::kInvalidId) ? remap[sym.m_returnTypeId] : 0U;
                sym.m_signatureId = (sym.m_signatureId < remap.size() && remap[sym.m_signatureId] != CompactStringTable::kInvalidId) ? remap[sym.m_signatureId] : 0U;
            }
            indexFileUnlocked(entry);
        }

        m_needsCompaction = false;
        return true;
    }

    IndexedSymbol RepoSymbolIndex::materializeSymbolUnlocked(const uint32_t fileId, const CompactSymbol& sym) const
    {
        return IndexedSymbol{
            .m_name = std::string{ m_strings.resolve(sym.m_nameId) },
            .m_kind = sym.m_kind,
            .m_ownerType = std::string{ m_strings.resolve(sym.m_ownerTypeId) },
            .m_returnType = std::string{ m_strings.resolve(sym.m_returnTypeId) },
            .m_filePath = std::string{ m_filePaths.findPath(fileId) },
            .m_lineNumber = sym.m_lineNumber,
            .m_column = sym.m_column,
            .m_signature = std::string{ m_strings.resolve(sym.m_signatureId) },
            .m_isImplementation = sym.m_isImplementation
        };
    }
}