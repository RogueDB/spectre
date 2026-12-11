#include "algorithms/history.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <type_traits>
#include <utility>

namespace rogue
{
    namespace
    {
        inline constexpr std::string_view kBinaryMagic{ "SHG3" };
        inline constexpr uint32_t kMaxSerializedCount{ 1024U * 1024U };
        inline constexpr size_t kPerNodeOverheadBytes{ 48ULL };

        [[nodiscard]] constexpr uint64_t mix64(uint64_t x) noexcept
        {
            x += 0x9E3779B97F4A7C15ULL;
            x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
            x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
            return x ^ (x >> 31U);
        }

        [[nodiscard]] bool readNormalizedFileText(const std::filesystem::path& path, std::string& outText)
        {
            std::error_code ec{};
            if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
            const uint64_t size{ std::filesystem::file_size(path, ec) };
            if (ec) return false;

            std::ifstream in{ path, std::ios::binary };
            if (!in.is_open()) return false;

            outText.resize(static_cast<size_t>(size));
            if (size > 0ULL)
            {
                in.read(outText.data(), static_cast<std::streamsize>(size));
                outText.resize(static_cast<size_t>(in.gcount()));
            }
            std::erase(outText, '\r');
            return true;
        }

        [[nodiscard]] HistoryAction mapCommandsToAction(
            const std::vector<char>& commands,
            const uint32_t erasedCount,
            const std::string_view replacement) noexcept
        {
            static constexpr std::array<std::pair<std::string_view, HistoryAction>, 6> kActionGroups{{
                { "iIaAoO", HistoryAction::Insert },
                { "xXdD",   HistoryAction::Delete },
                { "cCrsS",  HistoryAction::Change },
                { "u",      HistoryAction::Undo   },
                { "U",      HistoryAction::Redo   },
                { "m",      HistoryAction::Merge  },
            }};

            if (!commands.empty())
            {
                const char lead{ commands.front() };
                for (const auto& [chars, act] : kActionGroups)
                {
                    if (chars.find(lead) != std::string_view::npos) return act;
                }
            }
            return classifyDiffAction(erasedCount, replacement);
        }

        template <typename UInt>
        void writeLE(std::string& out, UInt value)
        {
            static_assert(std::is_unsigned_v<UInt>);
            char bytes[sizeof(UInt)]{};
            for (size_t i{ 0ULL }; i < sizeof(UInt); ++i)
            {
                bytes[i] = static_cast<char>((value >> (i * 8ULL)) & 0xFFU);
            }
            out.append(bytes, sizeof(UInt));
        }

        void writeBytes(std::string& out, const std::string_view sv)
        {
            writeLE<uint32_t>(out, static_cast<uint32_t>(sv.size()));
            out.append(sv.data(), sv.size());
        }

        void writeHash(std::string& out, const StateHash& hash)
        {
            for (const uint64_t word : hash) writeLE<uint64_t>(out, word);
        }

        struct BinaryReader
        {
            std::string_view m_buf{};
            size_t m_pos{ 0ULL };

            [[nodiscard]] bool eof() const noexcept { return m_pos == m_buf.size(); }

            template <typename UInt>
            [[nodiscard]] bool readLE(UInt& out) noexcept
            {
                static_assert(std::is_unsigned_v<UInt>);
                if ((m_buf.size() - m_pos) < sizeof(UInt)) return false;
                UInt val{ 0 };
                for (size_t i{ 0ULL }; i < sizeof(UInt); ++i)
                {
                    val |= static_cast<UInt>(static_cast<uint8_t>(m_buf[m_pos + i])) << (i * 8ULL);
                }
                m_pos += sizeof(UInt);
                out = val;
                return true;
            }

            [[nodiscard]] bool readBytes(std::string& out)
            {
                uint32_t len{ 0U };
                if (!readLE<uint32_t>(len) || len > (m_buf.size() - m_pos)) return false;
                out.assign(m_buf.data() + m_pos, static_cast<size_t>(len));
                m_pos += static_cast<size_t>(len);
                return true;
            }

            [[nodiscard]] bool readHash(StateHash& out) noexcept
            {
                for (uint64_t& word : out)
                {
                    if (!readLE<uint64_t>(word)) return false;
                }
                return true;
            }
        };
    } // namespace

    StateHash computeStateHash(const std::string_view content) noexcept
    {
        const uint64_t len{ static_cast<uint64_t>(content.size()) };
        uint64_t h0{ 0x243F6A8885A308D3ULL ^ len };
        uint64_t h1{ 0x13198A2E03707344ULL ^ (len * 0x9E3779B97F4A7C15ULL) };
        uint64_t h2{ 0xA4093822299F31D0ULL ^ mix64(len) };
        uint64_t h3{ 0x082EFA98EC4E6C89ULL ^ mix64(len ^ 0xA5A5A5A5A5A5A5A5ULL) };

        for (size_t i{ 0ULL }; i < content.size(); ++i)
        {
            const uint64_t byteVal{ static_cast<uint8_t>(content[i]) };
            const uint64_t pos{ static_cast<uint64_t>(i) };
            h0 = mix64(h0 ^ (byteVal + (pos << 8U)));
            h1 = mix64(h1 + (byteVal * 0x100000001B3ULL) ^ pos);
            h2 = mix64((h2 ^ byteVal) + ((pos & 0xFFULL) << 48U));
            h3 = mix64(h3 ^ (byteVal + 0x9E3779B9ULL) + pos);
        }

        return StateHash{ h0, h1, h2, h3 };
    }

    std::string formatStateHashHex(const StateHash& hash, const size_t hexChars)
    {
        static constexpr char kHex[] = "0123456789abcdef";
        const size_t limit{ std::min<size_t>(hexChars, 64ULL) };
        std::string out(limit, '\0');

        for (size_t i{ 0ULL }; i < limit; ++i)
        {
            const uint64_t word{ hash[i >> 4U] };
            const unsigned shift{ 60U - ((static_cast<unsigned>(i) & 15U) << 2U) };
            out[i] = kHex[(word >> shift) & 0xFULL];
        }
        return out;
    }

    HistoryAction classifyDiffAction(const uint32_t erasedCount, const std::string_view replacement) noexcept
    {
        if (erasedCount > 0U && replacement.empty()) return HistoryAction::Delete;
        if (erasedCount == 0U && !replacement.empty()) return HistoryAction::Insert;
        if (erasedCount > 0U && !replacement.empty()) return HistoryAction::Change;
        return HistoryAction::None;
    }

    HistoryGraph::HistoryGraph()
    {
        ensureGlobalRoot();
    }

    void HistoryGraph::ensureGlobalRoot()
    {
        if (!m_nodes.empty()) return;
        m_nodes.push_back(Change{});
        m_primaryParent.push_back(kNoHistoryNode);
        m_preferredChild.push_back(std::nullopt);
        m_undoParent.push_back(kNoHistoryNode);
    }

    uint64_t HistoryGraph::registerFile(std::string fileKey, const std::string_view workingText)
    {
        discardFileHistory(fileKey, workingText);
        return m_files[fileKey].m_rootNodeId;
    }

    void HistoryGraph::discardFileHistory(const std::string& fileKey, const std::string_view currentBufferText)
    {
        ensureGlobalRoot();

        const uint64_t fileRootId{ appendNodeWithEdge(kGlobalCommitRootId, Change{}, kNoHistoryNode) };
        m_fileRootToKey[fileRootId] = fileKey;

        FileSubtreeState& sub{ m_files[fileKey] };
        sub.m_rootNodeId = fileRootId;
        sub.m_currentNodeId = fileRootId;
        sub.m_currentHash = computeStateHash(currentBufferText);
        sub.m_changeCount = 0ULL;
        sub.m_redoStack.clear();
        m_activeFile = fileKey;
    }

    const FileSubtreeState* HistoryGraph::subtreeFor(const std::string& fileKey) const noexcept
    {
        const auto it{ m_files.find(fileKey) };
        return (it != m_files.end()) ? &it->second : nullptr;
    }

    FileSubtreeState* HistoryGraph::subtreeFor(const std::string& fileKey) noexcept
    {
        const auto it{ m_files.find(fileKey) };
        return (it != m_files.end()) ? &it->second : nullptr;
    }

    std::optional<uint64_t> HistoryGraph::rootOfFile(const std::string& fileKey) const noexcept
    {
        const auto* sub{ subtreeFor(fileKey) };
        return sub ? std::optional<uint64_t>{ sub->m_rootNodeId } : std::nullopt;
    }

    std::optional<uint64_t> HistoryGraph::currentNodeOfFile(const std::string& fileKey) const noexcept
    {
        const auto* sub{ subtreeFor(fileKey) };
        return sub ? std::optional<uint64_t>{ sub->m_currentNodeId } : std::nullopt;
    }

    std::optional<uint64_t> HistoryGraph::fileRootOfNode(const uint64_t nodeId) const noexcept
    {
        if (nodeId == kGlobalCommitRootId || nodeId >= m_primaryParent.size()) return std::nullopt;

        uint64_t cursor{ nodeId };
        for (size_t guard{ 0ULL }; guard < m_primaryParent.size(); ++guard)
        {
            const uint64_t parent{ m_primaryParent[cursor] };
            if (parent == kGlobalCommitRootId) return cursor;
            if (parent == kNoHistoryNode || parent >= m_primaryParent.size()) return std::nullopt;
            cursor = parent;
        }
        return std::nullopt;
    }

    const std::string* HistoryGraph::fileKeyOfNode(const uint64_t nodeId) const noexcept
    {
        const auto rootId{ fileRootOfNode(nodeId) };
        if (!rootId.has_value()) return nullptr;
        const auto it{ m_fileRootToKey.find(*rootId) };
        return (it != m_fileRootToKey.end()) ? &it->second : nullptr;
    }

    bool HistoryGraph::nodeBelongsToFile(const uint64_t nodeId, const std::string& fileKey) const noexcept
    {
        const auto* sub{ subtreeFor(fileKey) };
        const auto rootId{ sub ? fileRootOfNode(nodeId) : std::nullopt };
        return rootId.has_value() && *rootId == sub->m_rootNodeId;
    }

    DriftStatus HistoryGraph::verifyOrDiscardExternalChanges(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<std::filesystem::path>& trackedFile)
    {
        auto* sub{ subtreeFor(fileKey) };
        if (!sub)
        {
            discardFileHistory(fileKey, currentBufferText);
            return DriftStatus::Clean;
        }

        const StateHash liveHash{ computeStateHash(currentBufferText) };
        if (liveHash != sub->m_currentHash)
        {
            discardFileHistory(fileKey, currentBufferText);
            return DriftStatus::ExternalChangeDiscarded;
        }

        if (trackedFile.has_value())
        {
            std::string diskText{};
            if (readNormalizedFileText(*trackedFile, diskText) &&
                computeStateHash(diskText) != liveHash)
            {
                discardFileHistory(fileKey, diskText);
                return DriftStatus::ExternalChangeDiscarded;
            }
        }

        return DriftStatus::Clean;
    }

    bool HistoryGraph::applyDelta(std::string& text, const Change& delta)
    {
        const size_t beginPos{ static_cast<size_t>(delta.m_begin) };
        const size_t eraseLen{ static_cast<size_t>(delta.m_erasedCount) };
        if (beginPos > text.size() || eraseLen > (text.size() - beginPos)) return false;

        text.replace(beginPos, eraseLen, delta.m_replacement);
        return true;
    }

    bool HistoryGraph::applyInverseDelta(std::string& text, const Change& delta)
    {
        const size_t beginPos{ static_cast<size_t>(delta.m_begin) };
        const size_t replLen{ delta.m_replacement.size() };
        if (beginPos > text.size() || replLen > (text.size() - beginPos)) return false;

        text.replace(beginPos, replLen, delta.m_beforeText);
        return true;
    }

    std::optional<uint64_t> HistoryGraph::undoTargetOf(const uint64_t nodeId) const noexcept
    {
        if (nodeId >= m_undoParent.size() || m_undoParent[nodeId] == kNoHistoryNode) return std::nullopt;
        return m_undoParent[nodeId];
    }

    uint64_t HistoryGraph::appendNodeWithEdge(
        const uint64_t parentId,
        Change node,
        const uint64_t undoParentId,
        const bool updatePreferred)
    {
        const uint64_t newId{ static_cast<uint64_t>(m_nodes.size()) };
        m_nodes.push_back(std::move(node));
        m_primaryParent.push_back(parentId);
        m_preferredChild.push_back(std::nullopt);
        m_undoParent.push_back(undoParentId);
        m_edges.push_back(HistoryEdge{ parentId, newId });
        if (parentId < m_preferredChild.size() && (updatePreferred || !m_preferredChild[parentId].has_value()))
        {
            m_preferredChild[parentId] = newId;
        }
        return newId;
    }

    void HistoryGraph::pruneFileHistory(const std::string& fileKey)
    {
        const auto* sub{ subtreeFor(fileKey) };
        if (!sub || sub->m_changeCount <= kMaxChangesPerFile) return;

        // Rebuild the graph keeping at most the most recent kMaxChangesPerFile nodes per file
        HistoryGraph rebuilt{};
        rebuilt.m_activeFile = m_activeFile;

        for (const auto& [key, state] : m_files)
        {
            const uint64_t newRootId{ rebuilt.appendNodeWithEdge(kGlobalCommitRootId, Change{}, kNoHistoryNode) };
            rebuilt.m_fileRootToKey[newRootId] = key;

            const auto lineage{ lineageToNode(state.m_currentNodeId) };
            size_t startIdx{ 1ULL };
            if (lineage.size() > (kMaxChangesPerFile + 1ULL))
            {
                startIdx = lineage.size() - kMaxChangesPerFile;
            }

            uint64_t cursorId{ newRootId };
            size_t keptCount{ 0ULL };
            for (size_t i{ startIdx }; i < lineage.size(); ++i)
            {
                cursorId = rebuilt.appendNodeWithEdge(cursorId, m_nodes[lineage[i]], cursorId);
                ++keptCount;
            }

            FileSubtreeState newSub{};
            newSub.m_rootNodeId = newRootId;
            newSub.m_currentNodeId = cursorId;
            newSub.m_currentHash = state.m_currentHash;
            newSub.m_changeCount = keptCount;
            rebuilt.m_files[key] = std::move(newSub);
        }

        *this = std::move(rebuilt);
    }

    std::optional<uint64_t> HistoryGraph::recordChange(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const uint32_t begin,
        const uint32_t erasedCount,
        std::string replacement,
        const HistoryAction action)
    {
        auto* sub{ subtreeFor(fileKey) };
        if (!sub)
        {
            discardFileHistory(fileKey, currentBufferText);
            sub = subtreeFor(fileKey);
        }

        const size_t beginPos{ static_cast<size_t>(begin) };
        const size_t eraseLen{ static_cast<size_t>(erasedCount) };
        if (beginPos > currentBufferText.size() || eraseLen > (currentBufferText.size() - beginPos))
        {
            return std::nullopt;
        }

        const HistoryAction resolvedAction{
            (action != HistoryAction::None) ? action : classifyDiffAction(erasedCount, replacement)
        };

        Change candidate{};
        candidate.m_begin = begin;
        candidate.m_erasedCount = erasedCount;
        candidate.m_beforeText.assign(currentBufferText.data() + beginPos, eraseLen);
        candidate.m_replacement = std::move(replacement);
        candidate.m_action = resolvedAction;

        std::string afterText{ currentBufferText };
        afterText.replace(beginPos, eraseLen, candidate.m_replacement);

        sub->m_redoStack.clear();
        const uint64_t prevId{ sub->m_currentNodeId };
        const uint64_t newId{ appendNodeWithEdge(prevId, std::move(candidate), prevId) };
        sub->m_currentNodeId = newId;
        sub->m_currentHash = computeStateHash(afterText);
        ++sub->m_changeCount;

        if (sub->m_changeCount > kMaxChangesPerFile)
        {
            pruneFileHistory(fileKey);
            if (const auto* updatedSub{ subtreeFor(fileKey) }) return updatedSub->m_currentNodeId;
        }
        return newId;
    }

    std::optional<uint64_t> HistoryGraph::recordChange(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const uint32_t begin,
        const uint32_t erasedCount,
        std::string replacement,
        const std::vector<char>& commands)
    {
        return recordChange(
            fileKey, currentBufferText, begin, erasedCount,
            std::move(replacement), mapCommandsToAction(commands, erasedCount, replacement));
    }

    std::optional<std::string> HistoryGraph::undo(
        const std::string& fileKey,
        const std::string_view currentBufferText)
    {
        auto* sub{ subtreeFor(fileKey) };
        if (!sub || sub->m_currentNodeId == sub->m_rootNodeId || sub->m_currentNodeId >= m_nodes.size())
        {
            return std::nullopt;
        }

        if (computeStateHash(currentBufferText) != sub->m_currentHash)
        {
            discardFileHistory(fileKey, currentBufferText);
            return std::nullopt;
        }

        const uint64_t curId{ sub->m_currentNodeId };
        const auto parentId{ undoTargetOf(curId) };
        if (!parentId.has_value() || *parentId >= m_nodes.size()) return std::nullopt;

        std::string restored{ currentBufferText };
        if (!applyInverseDelta(restored, m_nodes[curId])) return std::nullopt;

        sub->m_redoStack.push_back(curId);
        sub->m_currentNodeId = *parentId;
        sub->m_currentHash = computeStateHash(restored);
        return restored;
    }

    std::optional<std::string> HistoryGraph::redo(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<size_t> childBranchIdx)
    {
        auto* sub{ subtreeFor(fileKey) };
        if (!sub || sub->m_currentNodeId >= m_nodes.size()) return std::nullopt;

        if (computeStateHash(currentBufferText) != sub->m_currentHash)
        {
            discardFileHistory(fileKey, currentBufferText);
            return std::nullopt;
        }

        uint64_t targetId{ kNoHistoryNode };
        if (!childBranchIdx.has_value() && !sub->m_redoStack.empty())
        {
            targetId = sub->m_redoStack.back();
            sub->m_redoStack.pop_back();
        }
        else
        {
            const auto children{ childrenOf(sub->m_currentNodeId) };
            if (children.empty()) return std::nullopt;

            if (childBranchIdx.has_value())
            {
                if (*childBranchIdx >= children.size()) return std::nullopt;
                targetId = children[*childBranchIdx];
            }
            else if (const auto pref{ m_preferredChild[sub->m_currentNodeId] };
                     pref.has_value() && std::find(children.begin(), children.end(), *pref) != children.end())
            {
                targetId = *pref;
            }
            else
            {
                targetId = children.back();
            }
        }

        if (targetId >= m_nodes.size()) return std::nullopt;

        std::string restored{ currentBufferText };
        if (!applyDelta(restored, m_nodes[targetId])) return std::nullopt;

        m_preferredChild[sub->m_currentNodeId] = targetId;
        sub->m_currentNodeId = targetId;
        sub->m_currentHash = computeStateHash(restored);
        return restored;
    }

    std::optional<std::string> HistoryGraph::checkoutNode(
        const std::string& fileKey,
        const uint64_t targetNodeId,
        const std::string_view currentBufferText)
    {
        if (!nodeBelongsToFile(targetNodeId, fileKey)) return std::nullopt;

        auto* sub{ subtreeFor(fileKey) };
        if (!sub) return std::nullopt;

        if (computeStateHash(currentBufferText) != sub->m_currentHash)
        {
            discardFileHistory(fileKey, currentBufferText);
            return std::nullopt;
        }

        if (targetNodeId == sub->m_currentNodeId)
        {
            return std::string{ currentBufferText };
        }

        const auto lca{ lowestCommonAncestor(sub->m_currentNodeId, targetNodeId) };
        if (!lca.has_value()) return std::nullopt;

        std::string working{ currentBufferText };

        // Walk up from currentNodeId to LCA applying inverse deltas
        for (uint64_t cur{ sub->m_currentNodeId }; cur != *lca; cur = m_primaryParent[cur])
        {
            if (cur >= m_nodes.size() || !applyInverseDelta(working, m_nodes[cur])) return std::nullopt;
        }

        // Walk down from LCA to targetNodeId applying forward deltas
        const auto targetLineage{ lineageToNode(targetNodeId) };
        const auto lcaIt{ std::find(targetLineage.begin(), targetLineage.end(), *lca) };
        if (lcaIt == targetLineage.end()) return std::nullopt;

        for (auto it{ std::next(lcaIt) }; it != targetLineage.end(); ++it)
        {
            if (*it >= m_nodes.size() || !applyDelta(working, m_nodes[*it])) return std::nullopt;
        }

        for (size_t i{ 0ULL }; i + 1ULL < targetLineage.size(); ++i)
        {
            m_preferredChild[targetLineage[i]] = targetLineage[i + 1ULL];
        }

        sub->m_redoStack.clear();
        sub->m_currentNodeId = targetNodeId;
        sub->m_currentHash = computeStateHash(working);
        return working;
    }

    std::optional<uint64_t> HistoryGraph::parentOf(const uint64_t nodeId) const noexcept
    {
        if (nodeId >= m_primaryParent.size()) return std::nullopt;
        const uint64_t p{ m_primaryParent[nodeId] };
        return (p == kNoHistoryNode || p == kGlobalCommitRootId) ? std::nullopt : std::optional<uint64_t>{ p };
    }

    std::vector<uint64_t> HistoryGraph::parentsOf(const uint64_t nodeId) const
    {
        std::vector<uint64_t> out{};
        for (const HistoryEdge& edge : m_edges)
        {
            if (edge.m_to == nodeId && edge.m_from != kGlobalCommitRootId) out.push_back(edge.m_from);
        }
        return out;
    }

    std::vector<uint64_t> HistoryGraph::childrenOf(const uint64_t nodeId) const
    {
        std::vector<uint64_t> out{};
        for (const HistoryEdge& edge : m_edges)
        {
            if (edge.m_from == nodeId) out.push_back(edge.m_to);
        }
        return out;
    }

    std::vector<uint64_t> HistoryGraph::lineageToNode(const uint64_t nodeId) const
    {
        const auto fileRoot{ fileRootOfNode(nodeId) };
        if (!fileRoot.has_value()) return {};

        std::vector<uint64_t> lineage{};
        for (uint64_t cur{ nodeId }; ; cur = m_primaryParent[cur])
        {
            lineage.push_back(cur);
            if (cur == *fileRoot) break;
        }
        std::reverse(lineage.begin(), lineage.end());
        return lineage;
    }

    std::optional<uint64_t> HistoryGraph::lowestCommonAncestor(const uint64_t nodeA, const uint64_t nodeB) const
    {
        const auto lineA{ lineageToNode(nodeA) };
        const auto lineB{ lineageToNode(nodeB) };
        const size_t limit{ std::min(lineA.size(), lineB.size()) };
        size_t i{ 0ULL };
        while (i < limit && lineA[i] == lineB[i]) ++i;
        return (i > 0ULL) ? std::optional<uint64_t>{ lineA[i - 1ULL] } : std::nullopt;
    }

    std::filesystem::path HistoryGraph::resolveFileHistoryPath(
        const std::filesystem::path& workspaceRoot,
        const std::string_view fileKey)
    {
        if (workspaceRoot.empty() || fileKey.empty()) return {};
        const StateHash keyHash{ computeStateHash(fileKey) };
        const std::string fileName{ formatStateHashHex(keyHash, 16ULL) + ".hist" };
        return workspaceRoot / ".spectre" / "history" / fileName;
    }

    std::string HistoryGraph::serializeFileHistory(const std::string& fileKey) const
    {
        const auto* sub{ subtreeFor(fileKey) };
        if (!sub) return {};

        // Collect all nodes belonging to this file and remap them to compact local IDs [0..N]
        std::unordered_map<uint64_t, uint32_t> localIds{};
        localIds.emplace(sub->m_rootNodeId, 0U);

        std::vector<uint64_t> opIds{};
        for (size_t id{ 1ULL }; id < m_nodes.size(); ++id)
        {
            const uint64_t nodeId{ static_cast<uint64_t>(id) };
            if (nodeId != sub->m_rootNodeId && nodeBelongsToFile(nodeId, fileKey))
            {
                localIds.emplace(nodeId, static_cast<uint32_t>(opIds.size() + 1ULL));
                opIds.push_back(nodeId);
            }
        }

        const auto curIt{ localIds.find(sub->m_currentNodeId) };
        if (curIt == localIds.end()) return {};

        std::string out{};
        out.reserve(64ULL + opIds.size() * kPerNodeOverheadBytes);

        out.append(kBinaryMagic);
        writeHash(out, sub->m_currentHash);
        writeLE<uint32_t>(out, curIt->second);
        writeLE<uint32_t>(out, static_cast<uint32_t>(opIds.size()));

        for (const uint64_t id : opIds)
        {
            const Change& ch{ m_nodes[id] };
            const uint32_t parentLocal{ localIds.at(m_primaryParent[id]) };
            const uint32_t undoLocal{
                (id < m_undoParent.size() && localIds.contains(m_undoParent[id]))
                    ? localIds.at(m_undoParent[id])
                    : UINT32_MAX
            };
            const uint32_t prefLocal{
                (id < m_preferredChild.size() && m_preferredChild[id].has_value() && localIds.contains(*m_preferredChild[id]))
                    ? localIds.at(*m_preferredChild[id])
                    : UINT32_MAX
            };

            writeLE<uint32_t>(out, parentLocal);
            writeLE<uint32_t>(out, undoLocal);
            writeLE<uint32_t>(out, prefLocal);
            writeLE<uint32_t>(out, ch.m_begin);
            writeLE<uint32_t>(out, ch.m_erasedCount);
            writeLE<uint8_t>(out, static_cast<uint8_t>(ch.m_action));
            writeBytes(out, ch.m_beforeText);
            writeBytes(out, ch.m_replacement);
        }

        return out;
    }

    bool HistoryGraph::deserializeFileHistory(
        const std::string& fileKey,
        const std::string_view payload,
        const std::string_view currentBufferText)
    {
        if (!payload.starts_with(kBinaryMagic))
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        BinaryReader reader{ payload, kBinaryMagic.size() };
        StateHash savedHash{};
        uint32_t currentLocal{ 0U };
        uint32_t opCount{ 0U };

        if (!reader.readHash(savedHash) ||
            !reader.readLE<uint32_t>(currentLocal) ||
            !reader.readLE<uint32_t>(opCount) ||
            opCount > kMaxSerializedCount ||
            currentLocal > opCount)
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        // Discard entire history if file changed externally
        const StateHash liveHash{ computeStateHash(currentBufferText) };
        if (savedHash != liveHash)
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        struct ParsedOp
        {
            uint32_t m_parent{ 0U };
            uint32_t m_undoParent{ UINT32_MAX };
            uint32_t m_prefChild{ UINT32_MAX };
            Change m_change{};
        };

        std::vector<ParsedOp> ops(opCount);
        for (uint32_t i{ 0U }; i < opCount; ++i)
        {
            ParsedOp& op{ ops[i] };
            uint8_t actionRaw{ 0U };
            const bool ok{
                reader.readLE<uint32_t>(op.m_parent) && op.m_parent <= i &&
                reader.readLE<uint32_t>(op.m_undoParent) &&
                reader.readLE<uint32_t>(op.m_prefChild) &&
                reader.readLE<uint32_t>(op.m_change.m_begin) &&
                reader.readLE<uint32_t>(op.m_change.m_erasedCount) &&
                reader.readLE<uint8_t>(actionRaw) &&
                reader.readBytes(op.m_change.m_beforeText) &&
                reader.readBytes(op.m_change.m_replacement)
            };
            if (!ok)
            {
                discardFileHistory(fileKey, currentBufferText);
                return false;
            }
            op.m_change.m_action = static_cast<HistoryAction>(actionRaw);
        }

        if (!reader.eof())
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        ensureGlobalRoot();
        const uint64_t newRootId{ appendNodeWithEdge(kGlobalCommitRootId, Change{}, kNoHistoryNode) };
        m_fileRootToKey[newRootId] = fileKey;

        std::vector<uint64_t> localToGlobal(static_cast<size_t>(opCount) + 1ULL, kNoHistoryNode);
        localToGlobal[0] = newRootId;

        for (uint32_t i{ 0U }; i < opCount; ++i)
        {
            const uint64_t parentGlobal{ localToGlobal[ops[i].m_parent] };
            const uint64_t undoGlobal{
                (ops[i].m_undoParent <= i) ? localToGlobal[ops[i].m_undoParent] : parentGlobal
            };
            localToGlobal[i + 1U] = appendNodeWithEdge(parentGlobal, std::move(ops[i].m_change), undoGlobal, false);
        }

        for (uint32_t i{ 0U }; i < opCount; ++i)
        {
            if (ops[i].m_prefChild <= opCount)
            {
                m_preferredChild[localToGlobal[i + 1U]] = localToGlobal[ops[i].m_prefChild];
            }
        }

        FileSubtreeState& sub{ m_files[fileKey] };
        sub.m_rootNodeId = newRootId;
        sub.m_currentNodeId = localToGlobal[currentLocal];
        sub.m_currentHash = liveHash;
        sub.m_changeCount = opCount;
        sub.m_redoStack.clear();
        m_activeFile = fileKey;

        if (sub.m_changeCount > kMaxChangesPerFile)
        {
            pruneFileHistory(fileKey);
        }
        return true;
    }

    bool HistoryGraph::saveFileHistory(
        const std::filesystem::path& workspaceRoot,
        const std::string& fileKey) const
    {
        if (fileKey.empty() || fileKey.contains("[Help - Keybindings]")) return false;

        const std::filesystem::path targetPath{ resolveFileHistoryPath(workspaceRoot, fileKey) };
        if (targetPath.empty()) return false;

        const std::string payload{ serializeFileHistory(fileKey) };
        if (payload.empty()) return false;

        std::error_code ec{};
        std::filesystem::create_directories(targetPath.parent_path(), ec);
        if (ec) return false;

        std::ofstream out{ targetPath, std::ios::binary | std::ios::trunc };
        if (!out.is_open()) return false;

        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        return out.good();
    }

    bool HistoryGraph::loadFileHistory(
        const std::filesystem::path& workspaceRoot,
        const std::string& fileKey,
        const std::string_view currentBufferText)
    {
        const std::filesystem::path targetPath{ resolveFileHistoryPath(workspaceRoot, fileKey) };
        if (targetPath.empty())
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        std::error_code ec{};
        if (!std::filesystem::is_regular_file(targetPath, ec) || ec)
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        const uint64_t size{ std::filesystem::file_size(targetPath, ec) };
        if (ec)
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        std::ifstream in{ targetPath, std::ios::binary };
        if (!in.is_open())
        {
            discardFileHistory(fileKey, currentBufferText);
            return false;
        }

        std::string payload(static_cast<size_t>(size), '\0');
        if (size > 0ULL)
        {
            in.read(payload.data(), static_cast<std::streamsize>(size));
            payload.resize(static_cast<size_t>(in.gcount()));
        }

        return deserializeFileHistory(fileKey, payload, currentBufferText);
    }
}