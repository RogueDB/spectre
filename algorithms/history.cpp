#include "algorithms/history.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <utility>

namespace rogue
{
    namespace
    {
        inline constexpr std::string_view kBinaryMagic{ "SHG2" };
        inline constexpr uint32_t kMaxSerializedCount{ 16U * 1024U * 1024U };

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

        [[nodiscard]] constexpr bool isUtf8ContinuationByte(const char c) noexcept
        {
            return (static_cast<uint8_t>(c) & 0xC0U) == 0x80U;
        }

        void computeUtf8TrimmedBounds(
            const std::string_view fromText,
            const std::string_view toText,
            size_t& outPrefix,
            size_t& outSuffix) noexcept
        {
            size_t prefix{ 0ULL };
            const size_t minLen{ std::min(fromText.size(), toText.size()) };
            while (prefix < minLen && fromText[prefix] == toText[prefix]) ++prefix;

            while (prefix > 0ULL && prefix < minLen && isUtf8ContinuationByte(fromText[prefix]))
            {
                --prefix;
            }

            size_t suffix{ 0ULL };
            while (suffix < (minLen - prefix) &&
                   fromText[fromText.size() - 1ULL - suffix] == toText[toText.size() - 1ULL - suffix])
            {
                ++suffix;
            }

            while (suffix > 0ULL && isUtf8ContinuationByte(fromText[fromText.size() - suffix]))
            {
                --suffix;
            }

            outPrefix = prefix;
            outSuffix = suffix;
        }

        [[nodiscard]] HistoryAction mapCommandsToAction(
            const std::vector<char>& commands,
            const uint32_t erasedCount,
            const std::string_view replacement) noexcept
        {
            if (!commands.empty())
            {
                switch (commands.front())
                {
                    case 'i': case 'I': case 'a': case 'A': case 'o': case 'O':
                        return HistoryAction::Insert;
                    case 'x': case 'X': case 'd': case 'D':
                        return HistoryAction::Delete;
                    case 'c': case 'C': case 'r': case 's': case 'S':
                        return HistoryAction::Change;
                    case 'u':
                        return HistoryAction::Undo;
                    case 'U':
                        return HistoryAction::Redo;
                    case 'm':
                        return HistoryAction::Merge;
                    default:
                        break;
                }
            }
            return classifyDiffAction(erasedCount, replacement);
        }

        void writeU8(std::string& out, const uint8_t v)
        {
            out.push_back(static_cast<char>(v));
        }

        void writeU32(std::string& out, const uint32_t v)
        {
            const char bytes[4]{
                static_cast<char>(v & 0xFFU),
                static_cast<char>((v >> 8U) & 0xFFU),
                static_cast<char>((v >> 16U) & 0xFFU),
                static_cast<char>((v >> 24U) & 0xFFU)
            };
            out.append(bytes, 4ULL);
        }

        void writeU64(std::string& out, const uint64_t v)
        {
            const char bytes[8]{
                static_cast<char>(v & 0xFFULL),
                static_cast<char>((v >> 8U) & 0xFFULL),
                static_cast<char>((v >> 16U) & 0xFFULL),
                static_cast<char>((v >> 24U) & 0xFFULL),
                static_cast<char>((v >> 32U) & 0xFFULL),
                static_cast<char>((v >> 40U) & 0xFFULL),
                static_cast<char>((v >> 48U) & 0xFFULL),
                static_cast<char>((v >> 56U) & 0xFFULL)
            };
            out.append(bytes, 8ULL);
        }

        void writeBytes(std::string& out, const std::string_view sv)
        {
            writeU32(out, static_cast<uint32_t>(sv.size()));
            out.append(sv.data(), sv.size());
        }

        void writeHash(std::string& out, const StateHash& hash)
        {
            for (const uint64_t word : hash) writeU64(out, word);
        }

        struct BinaryReader
        {
            std::string_view m_buf{};
            size_t m_pos{ 0ULL };

            [[nodiscard]] bool eof() const noexcept
            {
                return m_pos == m_buf.size();
            }

            [[nodiscard]] bool readU8(uint8_t& out) noexcept
            {
                if (m_pos >= m_buf.size()) return false;
                out = static_cast<uint8_t>(m_buf[m_pos++]);
                return true;
            }

            [[nodiscard]] bool readU32(uint32_t& out) noexcept
            {
                if ((m_buf.size() - m_pos) < 4ULL) return false;
                const auto* b{ reinterpret_cast<const uint8_t*>(m_buf.data() + m_pos) };
                out = static_cast<uint32_t>(b[0]) |
                      (static_cast<uint32_t>(b[1]) << 8U) |
                      (static_cast<uint32_t>(b[2]) << 16U) |
                      (static_cast<uint32_t>(b[3]) << 24U);
                m_pos += 4ULL;
                return true;
            }

            [[nodiscard]] bool readU64(uint64_t& out) noexcept
            {
                if ((m_buf.size() - m_pos) < 8ULL) return false;
                const auto* b{ reinterpret_cast<const uint8_t*>(m_buf.data() + m_pos) };
                out = static_cast<uint64_t>(b[0]) |
                      (static_cast<uint64_t>(b[1]) << 8U) |
                      (static_cast<uint64_t>(b[2]) << 16U) |
                      (static_cast<uint64_t>(b[3]) << 24U) |
                      (static_cast<uint64_t>(b[4]) << 32U) |
                      (static_cast<uint64_t>(b[5]) << 40U) |
                      (static_cast<uint64_t>(b[6]) << 48U) |
                      (static_cast<uint64_t>(b[7]) << 56U);
                m_pos += 8ULL;
                return true;
            }

            [[nodiscard]] bool readBytes(std::string& out)
            {
                uint32_t len{ 0U };
                if (!readU32(len) || len > (m_buf.size() - m_pos)) return false;
                out.assign(m_buf.data() + m_pos, static_cast<size_t>(len));
                m_pos += static_cast<size_t>(len);
                return true;
            }

            [[nodiscard]] bool readHash(StateHash& out) noexcept
            {
                for (uint64_t& word : out)
                {
                    if (!readU64(word)) return false;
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

    HistoryGraph::HistoryGraph(std::string baseCommitId, BaseContentResolver resolver)
        : m_baseCommitId(std::move(baseCommitId))
        , m_baseResolver(std::move(resolver))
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

    void HistoryGraph::resetForNewCommit(std::string newBaseCommitId)
    {
        m_baseCommitId = std::move(newBaseCommitId);
        m_nodes.clear();
        m_edges.clear();
        m_primaryParent.clear();
        m_preferredChild.clear();
        m_undoParent.clear();
        m_files.clear();
        m_fileRootToKey.clear();
        ensureGlobalRoot();
    }

    void HistoryGraph::setBaseResolver(BaseContentResolver resolver) noexcept
    {
        m_baseResolver = std::move(resolver);
    }

    std::optional<std::string> HistoryGraph::resolveBaseText(const std::string& fileKey) const
    {
        if (m_baseResolver)
        {
            if (auto text{ m_baseResolver(m_baseCommitId, fileKey) }; text.has_value())
            {
                return text;
            }
        }
        return std::string{};
    }

    uint64_t HistoryGraph::registerFile(std::string fileKey, const std::string_view workingText)
    {
        reanchorFile(fileKey, workingText);
        return m_files[fileKey].m_rootNodeId;
    }

    void HistoryGraph::reanchorFile(const std::string& fileKey, const std::string_view workingText)
    {
        ensureGlobalRoot();

        const std::string baseText{ resolveBaseText(fileKey).value_or(std::string{}) };
        const StateHash baseHash{ computeStateHash(baseText) };

        const uint64_t fileRootId{ appendNodeWithEdge(kGlobalCommitRootId, Change{}, kNoHistoryNode) };
        m_fileRootToKey[fileRootId] = fileKey;

        FileSubtreeState& sub{ m_files[fileKey] };
        sub.m_rootNodeId = fileRootId;
        sub.m_currentNodeId = fileRootId;
        sub.m_baseHash = baseHash;
        sub.m_redoStack.clear();
        m_activeFile = fileKey;

        if (workingText != baseText)
        {
            Change initialDelta{ computeDiffChange(baseText, workingText, std::nullopt, false) };
            sub.m_currentNodeId = appendNodeWithEdge(fileRootId, std::move(initialDelta), fileRootId);
        }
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
        if (!sub) return false;
        const auto rootId{ fileRootOfNode(nodeId) };
        return rootId.has_value() && *rootId == sub->m_rootNodeId;
    }

    std::optional<uint64_t> HistoryGraph::findExternalChildMatching(
        const uint64_t parentNodeId,
        const std::string_view parentText,
        const std::string_view targetText) const
    {
        for (const uint64_t childId : childrenOf(parentNodeId))
        {
            if (childId >= m_nodes.size() || !m_nodes[childId].m_isExternal) continue;
            std::string candidate{ parentText };
            if (applyDelta(candidate, m_nodes[childId]) && candidate == targetText)
            {
                return childId;
            }
        }
        return std::nullopt;
    }

    Change HistoryGraph::computeDiffChange(
        const std::string_view fromText,
        const std::string_view toText,
        const std::optional<HistoryAction> explicitAction,
        const bool isExternal)
    {
        if (fromText == toText)
        {
            return Change{
                0U,
                0U,
                {},
                explicitAction.value_or(HistoryAction::None),
                isExternal
            };
        }

        size_t prefix{ 0ULL };
        size_t suffix{ 0ULL };
        computeUtf8TrimmedBounds(fromText, toText, prefix, suffix);

        const uint32_t erasedCount{ static_cast<uint32_t>(fromText.size() - prefix - suffix) };
        const std::string_view replView{ toText.substr(prefix, toText.size() - prefix - suffix) };
        const HistoryAction action{ explicitAction.value_or(classifyDiffAction(erasedCount, replView)) };

        return Change{
            static_cast<uint32_t>(prefix),
            erasedCount,
            std::string{ replView },
            action,
            isExternal
        };
    }

    std::optional<uint64_t> HistoryGraph::syncExternalChanges(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<std::filesystem::path>& trackedFile)
    {
        auto* sub{ subtreeFor(fileKey) };
        if (!sub)
        {
            registerFile(fileKey, currentBufferText);
            return std::nullopt;
        }

        if (sub->m_cachedNodeId != sub->m_currentNodeId || sub->m_cachedNodeId == 0ULL)
        {
            const auto replayedCurrent{ materializeNode(sub->m_currentNodeId) };
            if (!replayedCurrent.has_value())
            {
                reanchorFile(fileKey, currentBufferText);
                return std::nullopt;
            }
            sub->m_cachedNodeId = sub->m_currentNodeId;
            sub->m_cachedText = *replayedCurrent;
        }

        std::optional<uint64_t> createdId{ std::nullopt };

        // 1. Compare cached current-node text against active buffer text
        if (sub->m_cachedText != currentBufferText)
        {
            if (const auto existing{ findExternalChildMatching(sub->m_currentNodeId, sub->m_cachedText, currentBufferText) };
                existing.has_value())
            {
                m_preferredChild[sub->m_currentNodeId] = *existing;
                sub->m_currentNodeId = *existing;
                sub->m_redoStack.clear();
                sub->m_cachedNodeId = *existing;
                sub->m_cachedText.assign(currentBufferText);
            }
            else
            {
                Change extDiff{ computeDiffChange(sub->m_cachedText, currentBufferText, std::nullopt, true) };
                const uint64_t newId{ appendNodeWithEdge(sub->m_currentNodeId, std::move(extDiff), sub->m_currentNodeId, true) };
                sub->m_currentNodeId = newId;
                sub->m_redoStack.clear();
                sub->m_cachedNodeId = newId;
                sub->m_cachedText.assign(currentBufferText);
                createdId = newId;
            }
        }

        // 2. If a tracked disk path is supplied and differs from the buffer, record external side-branch
        if (trackedFile.has_value())
        {
            std::string diskText{};
            if (readNormalizedFileText(*trackedFile, diskText) && diskText != currentBufferText)
            {
                if (!findExternalChildMatching(sub->m_currentNodeId, currentBufferText, diskText).has_value())
                {
                    Change diskDiff{ computeDiffChange(currentBufferText, diskText, std::nullopt, true) };
                    createdId = appendNodeWithEdge(sub->m_currentNodeId, std::move(diskDiff), sub->m_currentNodeId, false);
                }
            }
        }

        return createdId;
    }

    DriftStatus HistoryGraph::verifyIntegrity(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<std::filesystem::path>& trackedFile)
    {
        syncExternalChanges(fileKey, currentBufferText, trackedFile);
        const auto* sub{ subtreeFor(fileKey) };
        if (!sub) return DriftStatus::BaseHashMismatch;

        const auto baseOpt{ resolveBaseText(fileKey) };
        if (!baseOpt.has_value() || computeStateHash(*baseOpt) != sub->m_baseHash)
        {
            return DriftStatus::BaseHashMismatch;
        }
        return DriftStatus::Clean;
    }

    bool HistoryGraph::isExternalNode(const uint64_t nodeId) const noexcept
    {
        return nodeId < m_nodes.size() && m_nodes[nodeId].m_isExternal;
    }

    bool HistoryGraph::hasExternalChanges(const std::string& fileKey) const noexcept
    {
        if (!subtreeFor(fileKey)) return false;

        for (size_t id{ 1ULL }; id < m_nodes.size(); ++id)
        {
            if (m_nodes[id].m_isExternal && nodeBelongsToFile(static_cast<uint64_t>(id), fileKey))
            {
                return true;
            }
        }
        return false;
    }

    bool HistoryGraph::applyDelta(std::string& text, const Change& delta)
    {
        const size_t beginPos{ static_cast<size_t>(delta.m_begin) };
        const size_t eraseLen{ static_cast<size_t>(delta.m_erasedCount) };
        if (beginPos > text.size() || eraseLen > (text.size() - beginPos)) return false;

        text.replace(beginPos, eraseLen, delta.m_replacement);
        return true;
    }

    bool HistoryGraph::deltasConflict(const Change& a, const Change& b) noexcept
    {
        const uint64_t aStart{ a.m_begin };
        const uint64_t bStart{ b.m_begin };
        const uint64_t aEnd{ aStart + std::max<uint64_t>(a.m_erasedCount, 1ULL) };
        const uint64_t bEnd{ bStart + std::max<uint64_t>(b.m_erasedCount, 1ULL) };
        return (aStart < bEnd) && (bStart < aEnd);
    }

    std::optional<uint64_t> HistoryGraph::undoTargetOf(const uint64_t nodeId) const noexcept
    {
        if (nodeId < m_undoParent.size())
        {
            const uint64_t target{ m_undoParent[nodeId] };
            return (target != kNoHistoryNode) ? std::optional<uint64_t>{ target } : std::nullopt;
        }
        return std::nullopt;
    }

    std::vector<Change> HistoryGraph::collectPathChanges(const uint64_t fromNodeId, const uint64_t toNodeId) const
    {
        const auto lineage{ lineageToNode(toNodeId) };
        const auto it{ std::find(lineage.begin(), lineage.end(), fromNodeId) };
        if (it == lineage.end()) return {};

        std::vector<Change> out{};
        out.reserve(static_cast<size_t>(std::distance(std::next(it), lineage.end())));
        for (auto stepIt{ std::next(it) }; stepIt != lineage.end(); ++stepIt)
        {
            out.push_back(m_nodes[*stepIt]);
        }
        return out;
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

	void HistoryGraph::pruneHistory(const HistoryPruneLimits& limits)
    {
        if (m_files.empty() || m_nodes.size() <= 1ULL) return;

        constexpr size_t kPerNodeOverheadBytes{ 48ULL };
        auto nodeByteCost = [&](const uint64_t id) noexcept -> size_t
        {
            return (id < m_nodes.size()) ? (m_nodes[id].m_replacement.size() + kPerNodeOverheadBytes) : 0ULL;
        };

        struct PlannedFile
        {
            std::string m_fileKey{};
            StateHash m_baseHash{};
            uint64_t m_lastActivityId{ 0ULL };
            bool m_isActiveFile{ false };
            bool m_squashed{ false };
            bool m_dropped{ false };
            std::vector<uint64_t> m_spineIds{}; // excludes fileRootId
            std::optional<Change> m_snapshotDelta{};
            std::string m_currentText{};
            bool m_hasCurrentText{ false };
            size_t m_bytes{ 0ULL };
        };

        std::vector<PlannedFile> plans{};
        plans.reserve(m_files.size());

        auto squashPlan = [&](PlannedFile& plan, const FileSubtreeState& sub) -> bool
        {
            if (plan.m_squashed) return false;

            std::optional<std::string> currentText{};
            if (sub.m_cachedNodeId == sub.m_currentNodeId && sub.m_cachedNodeId != 0ULL)
            {
                currentText = sub.m_cachedText;
            }
            else
            {
                currentText = materializeNode(sub.m_currentNodeId);
            }
            if (!currentText.has_value()) return false;

            const std::string baseText{ resolveBaseText(plan.m_fileKey).value_or(std::string{}) };
            plan.m_spineIds.clear();
            plan.m_squashed = true;
            plan.m_currentText = *currentText;
            plan.m_hasCurrentText = true;

            if (*currentText != baseText)
            {
                Change snap{ computeDiffChange(baseText, *currentText, std::nullopt, false) };
                plan.m_bytes = snap.m_replacement.size() + kPerNodeOverheadBytes;
                plan.m_snapshotDelta = std::move(snap);
            }
            else
            {
                plan.m_snapshotDelta.reset();
                plan.m_bytes = 0ULL;
            }
            return true;
        };

        size_t totalRepoBytes{ 0ULL };
        bool anyChangeNeeded{ false };

        // 1. Collect active spine per file (implicitly trims all dead branches)
        for (const auto& [fileKey, sub] : m_files)
        {
            PlannedFile plan{};
            plan.m_fileKey = fileKey;
            plan.m_baseHash = sub.m_baseHash;
            plan.m_lastActivityId = sub.m_currentNodeId;
            plan.m_isActiveFile = (fileKey == m_activeFile);

            const auto lineage{ lineageToNode(sub.m_currentNodeId) };
            if (lineage.size() > 1ULL)
            {
                plan.m_spineIds.assign(lineage.begin() + 1, lineage.end());
                for (const uint64_t id : plan.m_spineIds)
                {
                    plan.m_bytes += nodeByteCost(id);
                }
            }

            if (sub.m_cachedNodeId == sub.m_currentNodeId && sub.m_cachedNodeId != 0ULL)
            {
                plan.m_currentText = sub.m_cachedText;
                plan.m_hasCurrentText = true;
            }

            // 2. Per-file snapshot cap (100 nodes or 25KB)
            if (plan.m_spineIds.size() > limits.m_maxNodesPerFile || plan.m_bytes > limits.m_maxBytesPerFile)
            {
                if (squashPlan(plan, sub)) anyChangeNeeded = true;
            }

            totalRepoBytes += plan.m_bytes + kPerNodeOverheadBytes;
            plans.push_back(std::move(plan));
        }

        // Check if dead branches exist even when all spines are under per-file limits
        size_t keptNodeCount{ 1ULL }; // global root
        for (const PlannedFile& p : plans)
        {
            keptNodeCount += 1ULL + (p.m_squashed ? (p.m_snapshotDelta.has_value() ? 1ULL : 0ULL) : p.m_spineIds.size());
        }
        if (keptNodeCount < m_nodes.size()) anyChangeNeeded = true;

        // 3. Repo-level pruning (500KB): squash oldest files first, then drop oldest non-active files
        if (totalRepoBytes > limits.m_maxRepoBytes)
        {
            anyChangeNeeded = true;
            std::vector<size_t> order(plans.size());
            for (size_t i{ 0ULL }; i < plans.size(); ++i) order[i] = i;

            std::sort(order.begin(), order.end(), [&](const size_t a, const size_t b) noexcept {
                if (plans[a].m_isActiveFile != plans[b].m_isActiveFile) return !plans[a].m_isActiveFile;
                return plans[a].m_lastActivityId < plans[b].m_lastActivityId;
            });

            // Pass A: squash remaining multi-node files
            for (const size_t idx : order)
            {
                if (totalRepoBytes <= limits.m_maxRepoBytes) break;
                PlannedFile& plan{ plans[idx] };
                if (plan.m_squashed || plan.m_spineIds.size() <= 1ULL) continue;

                const size_t oldBytes{ plan.m_bytes };
                if (squashPlan(plan, m_files.at(plan.m_fileKey)))
                {
                    totalRepoBytes = (totalRepoBytes > oldBytes) ? (totalRepoBytes - oldBytes + plan.m_bytes) : plan.m_bytes;
                }
            }

            // Pass B: drop oldest non-active files if still over 500KB
            for (const size_t idx : order)
            {
                if (totalRepoBytes <= limits.m_maxRepoBytes) break;
                PlannedFile& plan{ plans[idx] };
                if (plan.m_isActiveFile) continue;

                const size_t freed{ plan.m_bytes + kPerNodeOverheadBytes };
                totalRepoBytes = (totalRepoBytes > freed) ? (totalRepoBytes - freed) : 0ULL;
                plan.m_dropped = true;
            }
        }

        if (!anyChangeNeeded) return;

        // 4. Rebuild compacted graph densely
        HistoryGraph rebuilt{ m_baseCommitId, m_baseResolver };
        rebuilt.m_activeFile = m_activeFile;

        for (PlannedFile& plan : plans)
        {
            if (plan.m_dropped) continue;

            const uint64_t newRootId{ rebuilt.appendNodeWithEdge(kGlobalCommitRootId, Change{}, kNoHistoryNode) };
            rebuilt.m_fileRootToKey[newRootId] = plan.m_fileKey;

            uint64_t cursorId{ newRootId };
            if (plan.m_squashed)
            {
                if (plan.m_snapshotDelta.has_value())
                {
                    cursorId = rebuilt.appendNodeWithEdge(newRootId, std::move(*plan.m_snapshotDelta), newRootId);
                }
            }
            else
            {
                for (const uint64_t oldId : plan.m_spineIds)
                {
                    cursorId = rebuilt.appendNodeWithEdge(cursorId, m_nodes[oldId], cursorId);
                }
            }

            FileSubtreeState newSub{};
            newSub.m_rootNodeId = newRootId;
            newSub.m_currentNodeId = cursorId;
            newSub.m_baseHash = plan.m_baseHash;
            if (plan.m_hasCurrentText)
            {
                newSub.m_cachedNodeId = cursorId;
                newSub.m_cachedText = std::move(plan.m_currentText);
            }
            rebuilt.m_files[plan.m_fileKey] = std::move(newSub);
        }

        *this = std::move(rebuilt);
        m_commitsSincePrune = 0ULL;
    }

    std::optional<uint64_t> HistoryGraph::recordChange(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const uint32_t begin,
        const uint32_t erasedCount,
        std::string replacement,
        const HistoryAction action)
    {
        syncExternalChanges(fileKey, currentBufferText);
        auto* sub{ subtreeFor(fileKey) };
        if (!sub) return std::nullopt;

        const HistoryAction resolvedAction{
            (action != HistoryAction::None) ? action : classifyDiffAction(erasedCount, replacement)
        };

        std::string checkText{ currentBufferText };
        Change candidate{ begin, erasedCount, std::move(replacement), resolvedAction, false };
        if (!applyDelta(checkText, candidate)) return std::nullopt;

        sub->m_redoStack.clear();
        const uint64_t prevId{ sub->m_currentNodeId };
        const uint64_t newId{ appendNodeWithEdge(prevId, std::move(candidate), prevId) };
        sub->m_currentNodeId = newId;
        sub->m_cachedNodeId = newId;
        sub->m_cachedText = std::move(checkText);
        if (++m_commitsSincePrune >= 32ULL)
        {
            m_commitsSincePrune = 0ULL;
            pruneHistory();
            if (const auto* updatedSub{ subtreeFor(fileKey) })
            {
                return updatedSub->m_currentNodeId;
            }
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
        const HistoryAction action{ mapCommandsToAction(commands, erasedCount, replacement) };
        return recordChange(fileKey, currentBufferText, begin, erasedCount, std::move(replacement), action);
    }

    std::optional<std::string> HistoryGraph::undo(
        const std::string& fileKey,
        const std::string_view currentBufferText)
    {
        if (!subtreeFor(fileKey)) return std::nullopt;
        syncExternalChanges(fileKey, currentBufferText);

        auto* sub{ subtreeFor(fileKey) };
        if (!sub || sub->m_currentNodeId >= m_nodes.size()) return std::nullopt;

        const uint64_t prevCurrentId{ sub->m_currentNodeId };
        const auto targetId{ undoTargetOf(prevCurrentId) };
        if (!targetId.has_value() || *targetId >= m_nodes.size()) return std::nullopt;

        auto targetState{ materializeNode(*targetId) };
        if (!targetState.has_value()) return std::nullopt;

        Change forkNode{ computeDiffChange(currentBufferText, *targetState, HistoryAction::Undo, false) };

        std::string checkText{ currentBufferText };
        if (!applyDelta(checkText, forkNode) || checkText != *targetState) return std::nullopt;

        const uint64_t nextUndoTarget{ undoTargetOf(*targetId).value_or(kNoHistoryNode) };
        const uint64_t forkId{ appendNodeWithEdge(prevCurrentId, std::move(forkNode), nextUndoTarget) };

        sub->m_redoStack.push_back(prevCurrentId);
        sub->m_currentNodeId = forkId;
        return targetState;
    }

    std::optional<std::string> HistoryGraph::redo(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<size_t> childBranchIdx)
    {
        if (!subtreeFor(fileKey)) return std::nullopt;
        syncExternalChanges(fileKey, currentBufferText);

        auto* sub{ subtreeFor(fileKey) };
        if (!sub || sub->m_currentNodeId >= m_nodes.size()) return std::nullopt;

        if (!childBranchIdx.has_value() && !sub->m_redoStack.empty())
        {
            const uint64_t prevCurrentId{ sub->m_currentNodeId };
            const uint64_t redoTargetId{ sub->m_redoStack.back() };
            if (redoTargetId >= m_nodes.size()) return std::nullopt;

            auto targetState{ materializeNode(redoTargetId) };
            if (!targetState.has_value()) return std::nullopt;

            Change redoNode{ computeDiffChange(currentBufferText, *targetState, HistoryAction::Redo, false) };

            std::string checkText{ currentBufferText };
            if (!applyDelta(checkText, redoNode) || checkText != *targetState) return std::nullopt;

            sub->m_redoStack.pop_back();
            sub->m_currentNodeId = appendNodeWithEdge(prevCurrentId, std::move(redoNode), prevCurrentId);
            return targetState;
        }

        const auto children{ childrenOf(sub->m_currentNodeId) };
        if (children.empty()) return std::nullopt;

        uint64_t targetChild{ children.back() };
        if (childBranchIdx.has_value())
        {
            if (*childBranchIdx >= children.size()) return std::nullopt;
            targetChild = children[*childBranchIdx];
        }
        else if (const auto pref{ m_preferredChild[sub->m_currentNodeId] };
                 pref.has_value() && std::find(children.begin(), children.end(), *pref) != children.end())
        {
            targetChild = *pref;
        }

        auto restored{ materializeNode(targetChild) };
        if (!restored.has_value()) return std::nullopt;

        m_preferredChild[sub->m_currentNodeId] = targetChild;
        sub->m_currentNodeId = targetChild;
        return restored;
    }

    std::optional<std::string> HistoryGraph::checkoutNode(
        const std::string& fileKey,
        const uint64_t targetNodeId,
        const std::string_view currentBufferText)
    {
        if (!subtreeFor(fileKey) || !nodeBelongsToFile(targetNodeId, fileKey)) return std::nullopt;
        syncExternalChanges(fileKey, currentBufferText);

        auto* sub{ subtreeFor(fileKey) };
        if (!sub) return std::nullopt;

        auto restored{ materializeNode(targetNodeId) };
        if (!restored.has_value()) return std::nullopt;

        const auto lineage{ lineageToNode(targetNodeId) };
        for (size_t i{ 0ULL }; i + 1ULL < lineage.size(); ++i)
        {
            m_preferredChild[lineage[i]] = lineage[i + 1ULL];
        }

        sub->m_redoStack.clear();
        sub->m_currentNodeId = targetNodeId;
        return restored;
    }

    std::optional<std::string> HistoryGraph::materializeNode(const uint64_t nodeId) const
    {
        const std::string* fileKey{ fileKeyOfNode(nodeId) };
        if (!fileKey) return std::nullopt;

        const FileSubtreeState* sub{ subtreeFor(*fileKey) };
        if (!sub) return std::nullopt;

        const auto lineage{ lineageToNode(nodeId) };
        if (lineage.empty()) return std::nullopt;

        auto baseOpt{ resolveBaseText(*fileKey) };
        if (!baseOpt.has_value() || computeStateHash(*baseOpt) != sub->m_baseHash)
        {
            return std::nullopt;
        }

        std::string working{ std::move(*baseOpt) };
        for (size_t i{ 1ULL }; i < lineage.size(); ++i)
        {
            if (!applyDelta(working, m_nodes[lineage[i]])) return std::nullopt;
        }
        return working;
    }

    std::optional<ReplayResult> HistoryGraph::replayOnto(
        const std::string& fileKey,
        const uint64_t targetParentId,
        const std::vector<uint64_t>& sourceNodeIds,
        const std::string_view currentBufferText)
    {
        if (!subtreeFor(fileKey) || sourceNodeIds.empty() || !nodeBelongsToFile(targetParentId, fileKey))
        {
            return std::nullopt;
        }
        syncExternalChanges(fileKey, currentBufferText);

        auto* sub{ subtreeFor(fileKey) };
        if (!sub) return std::nullopt;

        auto baseState{ materializeNode(targetParentId) };
        if (!baseState.has_value()) return std::nullopt;

        std::string working{ std::move(*baseState) };
        std::vector<Change> staged{};
        staged.reserve(sourceNodeIds.size());

        for (const uint64_t srcId : sourceNodeIds)
        {
            if (!nodeBelongsToFile(srcId, fileKey) || srcId == sub->m_rootNodeId) return std::nullopt;

            Change cloned{ m_nodes[srcId] };
            cloned.m_isExternal = false;
            if (!applyDelta(working, cloned)) return std::nullopt;
            staged.push_back(std::move(cloned));
        }

        uint64_t cursor{ targetParentId };
        for (Change& ch : staged)
        {
            cursor = appendNodeWithEdge(cursor, std::move(ch), cursor);
        }

        sub->m_redoStack.clear();
        sub->m_currentNodeId = cursor;
        return ReplayResult{ cursor, std::move(working) };
    }

    std::optional<SplitBranchesResult> HistoryGraph::splitBetweenBranches(
        const std::string& fileKey,
        const uint64_t splitBaseNodeId,
        const uint64_t sourceNodeId,
        const uint64_t targetNodeId,
        const std::vector<size_t>& branchAIndices,
        const std::vector<size_t>& branchBIndices,
        const std::function<bool(const Change&, const Change&)>& sortLess,
        const std::string_view currentBufferText)
    {
        if (!subtreeFor(fileKey) ||
            !nodeBelongsToFile(splitBaseNodeId, fileKey) ||
            !nodeBelongsToFile(sourceNodeId, fileKey) ||
            !nodeBelongsToFile(targetNodeId, fileKey))
        {
            return std::nullopt;
        }
        syncExternalChanges(fileKey, currentBufferText);

        auto* sub{ subtreeFor(fileKey) };
        if (!sub) return std::nullopt;

        auto baseState{ materializeNode(splitBaseNodeId) };
        const std::vector<Change> pool{ collectPathChanges(sourceNodeId, targetNodeId) };
        if (!baseState.has_value() || pool.empty()) return std::nullopt;

        struct StagedBranch
        {
            std::vector<Change> nodes{};
            std::string finalText{};
        };

        auto stageBranch = [&](const std::vector<size_t>& indices) -> std::optional<StagedBranch>
        {
            StagedBranch staged{};
            staged.nodes.reserve(indices.size());
            for (const size_t idx : indices)
            {
                if (idx >= pool.size()) return std::nullopt;
                staged.nodes.push_back(pool[idx]);
            }

            if (sortLess) std::stable_sort(staged.nodes.begin(), staged.nodes.end(), sortLess);

            staged.finalText = *baseState;
            for (const Change& ch : staged.nodes)
            {
                if (!applyDelta(staged.finalText, ch)) return std::nullopt;
            }
            return staged;
        };

        auto stagedA{ stageBranch(branchAIndices) };
        auto stagedB{ stageBranch(branchBIndices) };
        if (!stagedA.has_value() || !stagedB.has_value()) return std::nullopt;

        auto commitBranch = [&](std::vector<Change>& nodes) -> uint64_t
        {
            uint64_t cursor{ splitBaseNodeId };
            for (Change& ch : nodes) cursor = appendNodeWithEdge(cursor, std::move(ch), cursor);
            return cursor;
        };

        const uint64_t headA{ commitBranch(stagedA->nodes) };
        const uint64_t headB{ commitBranch(stagedB->nodes) };
        sub->m_redoStack.clear();
        sub->m_currentNodeId = headB;

        return SplitBranchesResult{ headA, headB, std::move(stagedA->finalText), std::move(stagedB->finalText) };
    }

    MergeResult HistoryGraph::mergeBranches(
        const std::string& fileKey,
        const uint64_t branchAHead,
        const uint64_t branchBHead,
        const std::string_view currentBufferText)
    {
        if (!subtreeFor(fileKey) || branchAHead == branchBHead ||
            !nodeBelongsToFile(branchAHead, fileKey) ||
            !nodeBelongsToFile(branchBHead, fileKey))
        {
            return MergeResult{ MergeStatus::InvalidBranch, std::nullopt, std::nullopt };
        }
        syncExternalChanges(fileKey, currentBufferText);

        auto* sub{ subtreeFor(fileKey) };
        if (!sub) return MergeResult{ MergeStatus::InvalidBranch, std::nullopt, std::nullopt };

        const auto lca{ lowestCommonAncestor(branchAHead, branchBHead) };
        if (!lca.has_value()) return MergeResult{ MergeStatus::InvalidBranch, std::nullopt, std::nullopt };

        std::vector<Change> deltasA{ collectPathChanges(*lca, branchAHead) };
        std::vector<Change> deltasB{ collectPathChanges(*lca, branchBHead) };

        constexpr int64_t kMaxU32{ static_cast<int64_t>(std::numeric_limits<uint32_t>::max()) };
        for (Change& b : deltasB)
        {
            for (Change& a : deltasA)
            {
                if (deltasConflict(a, b))
                {
                    return MergeResult{ MergeStatus::ConflictDetected, std::nullopt, std::nullopt };
                }

                const int64_t aDelta{ static_cast<int64_t>(a.m_replacement.size()) - static_cast<int64_t>(a.m_erasedCount) };
                const int64_t bDelta{ static_cast<int64_t>(b.m_replacement.size()) - static_cast<int64_t>(b.m_erasedCount) };
                const bool aBeforeB{ a.m_begin < b.m_begin };

                const int64_t nextB{ static_cast<int64_t>(b.m_begin) + (aBeforeB ? aDelta : 0LL) };
                const int64_t nextA{ static_cast<int64_t>(a.m_begin) + (aBeforeB ? 0LL : bDelta) };
                if (nextB < 0LL || nextA < 0LL || nextB > kMaxU32 || nextA > kMaxU32)
                {
                    return MergeResult{ MergeStatus::ConflictDetected, std::nullopt, std::nullopt };
                }

                b.m_begin = static_cast<uint32_t>(nextB);
                a.m_begin = static_cast<uint32_t>(nextA);
            }
        }

        auto mergedText{ materializeNode(branchAHead) };
        if (!mergedText.has_value()) return MergeResult{ MergeStatus::InvalidBranch, std::nullopt, std::nullopt };

        const std::string branchAText{ *mergedText };
        for (const Change& b : deltasB)
        {
            if (!applyDelta(*mergedText, b))
            {
                return MergeResult{ MergeStatus::ConflictDetected, std::nullopt, std::nullopt };
            }
        }

        Change mergeNode{ computeDiffChange(branchAText, *mergedText, HistoryAction::Merge, false) };
        const uint64_t mergedId{ appendNodeWithEdge(branchAHead, std::move(mergeNode), branchAHead) };
        m_edges.push_back(HistoryEdge{ branchBHead, mergedId });
        sub->m_redoStack.clear();
        sub->m_currentNodeId = mergedId;

        return MergeResult{ MergeStatus::Merged, mergedId, std::move(*mergedText) };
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
            if (edge.m_to == nodeId && edge.m_from != kGlobalCommitRootId)
            {
                out.push_back(edge.m_from);
            }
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

        std::vector<uint64_t> reversed{};
        uint64_t cursor{ nodeId };

        for (size_t guard{ 0ULL }; guard < m_primaryParent.size(); ++guard)
        {
            reversed.push_back(cursor);
            if (cursor == *fileRoot)
            {
                std::reverse(reversed.begin(), reversed.end());
                return reversed;
            }
            const uint64_t p{ m_primaryParent[cursor] };
            if (p == kNoHistoryNode || p == kGlobalCommitRootId || p >= m_primaryParent.size()) break;
            cursor = p;
        }
        return {};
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

    std::string HistoryGraph::serializeHistoryLog() const
    {
        std::string out{};
        out.reserve(64ULL + m_nodes.size() * 48ULL);

        out.append(kBinaryMagic);
        writeBytes(out, m_baseCommitId);

        std::vector<std::string> sortedFiles{};
        sortedFiles.reserve(m_files.size());
        for (const auto& [fileKey, _] : m_files)
        {
            if (fileKey.contains("[Help - Keybindings]")) continue;
            sortedFiles.push_back(fileKey);
        }
        std::sort(sortedFiles.begin(), sortedFiles.end());

        writeU32(out, static_cast<uint32_t>(sortedFiles.size()));

        std::vector<uint64_t> opIds{};
        for (const std::string& fileKey : sortedFiles)
        {
            const FileSubtreeState& sub{ m_files.at(fileKey) };
            writeBytes(out, fileKey);
            writeU64(out, sub.m_rootNodeId);
            writeU64(out, sub.m_currentNodeId);
            writeHash(out, sub.m_baseHash);

            opIds.clear();
            for (size_t id{ 1ULL }; id < m_nodes.size(); ++id)
            {
                const uint64_t nodeId{ static_cast<uint64_t>(id) };
                if (nodeId != sub.m_rootNodeId && nodeBelongsToFile(nodeId, fileKey))
                {
                    opIds.push_back(nodeId);
                }
            }

            writeU32(out, static_cast<uint32_t>(opIds.size()));
            for (const uint64_t id : opIds)
            {
                const Change& ch{ m_nodes[id] };
                const std::vector<uint64_t> parents{ parentsOf(id) };
                const uint64_t undoP{ (id < m_undoParent.size()) ? m_undoParent[id] : kNoHistoryNode };
                const uint64_t pref{
                    (id < m_preferredChild.size() && m_preferredChild[id].has_value())
                        ? *m_preferredChild[id]
                        : kNoHistoryNode
                };

                writeU64(out, id);
                writeU32(out, static_cast<uint32_t>(parents.size()));
                for (const uint64_t pId : parents) writeU64(out, pId);
                writeU64(out, undoP);
                writeU64(out, pref);
                writeU32(out, ch.m_begin);
                writeU32(out, ch.m_erasedCount);
                writeU8(out, static_cast<uint8_t>(ch.m_action));
                writeU8(out, ch.m_isExternal ? 1U : 0U);
                writeBytes(out, ch.m_replacement);
            }
        }

        return out;
    }

    bool HistoryGraph::deserializeHistoryLog(const std::string_view payload)
    {
        if (payload.size() < kBinaryMagic.size() || !payload.starts_with(kBinaryMagic))
        {
            return false;
        }

        struct ParsedOp
        {
            uint64_t m_id{ 0ULL };
            std::vector<uint64_t> m_parents{};
            uint64_t m_undoParent{ kNoHistoryNode };
            std::optional<uint64_t> m_prefChild{ std::nullopt };
            Change m_change{};
        };

        struct ParsedFileBlock
        {
            std::string m_fileKey{};
            FileSubtreeState m_state{};
            std::vector<ParsedOp> m_ops{};
        };

        BinaryReader reader{ payload, kBinaryMagic.size() };
        std::string commitId{};
        uint32_t fileCount{ 0U };
        if (!reader.readBytes(commitId) || !reader.readU32(fileCount) || fileCount > kMaxSerializedCount)
        {
            return false;
        }

        std::vector<ParsedFileBlock> blocks{};
        blocks.reserve(std::min<size_t>(fileCount, 4096ULL));
        uint64_t maxNodeId{ 0ULL };

        for (uint32_t f{ 0U }; f < fileCount; ++f)
        {
            ParsedFileBlock blk{};
            uint32_t opCount{ 0U };
            if (!reader.readBytes(blk.m_fileKey) ||
                blk.m_fileKey.empty() ||
                !reader.readU64(blk.m_state.m_rootNodeId) ||
                blk.m_state.m_rootNodeId == kGlobalCommitRootId ||
                !reader.readU64(blk.m_state.m_currentNodeId) ||
                blk.m_state.m_currentNodeId == kGlobalCommitRootId ||
                !reader.readHash(blk.m_state.m_baseHash) ||
                !reader.readU32(opCount) ||
                opCount > kMaxSerializedCount)
            {
                return false;
            }

            maxNodeId = std::max(maxNodeId, std::max(blk.m_state.m_rootNodeId, blk.m_state.m_currentNodeId));
            blk.m_ops.reserve(std::min<size_t>(opCount, 4096ULL));

            for (uint32_t i{ 0U }; i < opCount; ++i)
            {
                ParsedOp op{};
                uint32_t parentCount{ 0U };
                uint64_t prefRaw{ kNoHistoryNode };
                uint8_t actionRaw{ 0U };
                uint8_t extRaw{ 0U };

                if (!reader.readU64(op.m_id) ||
                    op.m_id == kGlobalCommitRootId ||
                    op.m_id == blk.m_state.m_rootNodeId ||
                    !reader.readU32(parentCount) ||
                    parentCount == 0U ||
                    parentCount > 1024U)
                {
                    return false;
                }

                op.m_parents.reserve(parentCount);
                for (uint32_t p{ 0U }; p < parentCount; ++p)
                {
                    uint64_t pId{ 0ULL };
                    if (!reader.readU64(pId) || pId == kGlobalCommitRootId) return false;
                    op.m_parents.push_back(pId);
                    maxNodeId = std::max(maxNodeId, pId);
                }

                if (!reader.readU64(op.m_undoParent) ||
                    !reader.readU64(prefRaw) ||
                    !reader.readU32(op.m_change.m_begin) ||
                    !reader.readU32(op.m_change.m_erasedCount) ||
                    !reader.readU8(actionRaw) ||
                    !reader.readU8(extRaw) ||
                    extRaw > 1U ||
                    !reader.readBytes(op.m_change.m_replacement))
                {
                    return false;
                }

                if (prefRaw != kNoHistoryNode) op.m_prefChild = prefRaw;
                op.m_change.m_action = static_cast<HistoryAction>(actionRaw);
                op.m_change.m_isExternal = (extRaw == 1U);

                maxNodeId = std::max(maxNodeId, op.m_id);
                blk.m_ops.push_back(std::move(op));
            }

            blocks.push_back(std::move(blk));
        }

        if (!reader.eof() || maxNodeId > kMaxSerializedCount) return false;

        HistoryGraph rebuilt{ std::move(commitId), m_baseResolver };
        const size_t totalNodes{ static_cast<size_t>(maxNodeId) + 1ULL };
        rebuilt.m_nodes.resize(totalNodes);
        rebuilt.m_primaryParent.assign(totalNodes, kNoHistoryNode);
        rebuilt.m_preferredChild.assign(totalNodes, std::nullopt);
        rebuilt.m_undoParent.assign(totalNodes, kNoHistoryNode);

        std::vector<bool> populated(totalNodes, false);
        populated[0] = true;

        for (ParsedFileBlock& blk : blocks)
        {
            const uint64_t rId{ blk.m_state.m_rootNodeId };
            if (rId >= totalNodes || populated[rId]) return false;
            populated[rId] = true;

            rebuilt.m_nodes[rId] = Change{};
            rebuilt.m_primaryParent[rId] = kGlobalCommitRootId;
            rebuilt.m_edges.push_back(HistoryEdge{ kGlobalCommitRootId, rId });
            rebuilt.m_fileRootToKey[rId] = blk.m_fileKey;

            for (ParsedOp& op : blk.m_ops)
            {
                if (op.m_id >= totalNodes || populated[op.m_id]) return false;
                populated[op.m_id] = true;

                rebuilt.m_nodes[op.m_id] = std::move(op.m_change);
                rebuilt.m_primaryParent[op.m_id] = op.m_parents[0];
                rebuilt.m_preferredChild[op.m_id] = op.m_prefChild;
                rebuilt.m_undoParent[op.m_id] = op.m_undoParent;
                for (const uint64_t pId : op.m_parents)
                {
                    if (pId >= totalNodes) return false;
                    rebuilt.m_edges.push_back(HistoryEdge{ pId, op.m_id });
                }
            }

            if (blk.m_state.m_currentNodeId >= totalNodes || !populated[blk.m_state.m_currentNodeId])
            {
                return false;
            }
            rebuilt.m_files[blk.m_fileKey] = std::move(blk.m_state);
        }

        *this = std::move(rebuilt);
        return true;
    }
}
