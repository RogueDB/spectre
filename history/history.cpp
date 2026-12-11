#include "history/history.h"

#include <algorithm>
#include <fstream>
#include <utility>

namespace rogue
{
    static constexpr std::string_view kHistoryBinaryMagic{ "SHG4" };
    static constexpr uint32_t kMaxSerializedHistoryNodes{ 1024U * 1024U };
    static constexpr uint32_t kMaxSpansPerHistoryNode{ 65536U };

    StateHash computeStateHash(const std::string_view content) noexcept
    {
        const uint64_t len{ static_cast<uint64_t>(content.size()) };
        StateHash h{
            0x243F6A8885A308D3ULL ^ len,
            0x13198A2E03707344ULL ^ (len * 0x9E3779B97F4A7C15ULL),
            0xA4093822299F31D0ULL ^ (len * 0xBF58476D1CE4E5B9ULL),
            0x082EFA98EC4E6C89ULL ^ (len ^ 0xA5A5A5A5A5A5A5A5ULL)
        };

        for(size_t i{ 0ULL }; i < content.size(); ++i)
        {
            const uint64_t b{ static_cast<uint8_t>(content[i]) };
            const uint64_t pos{ static_cast<uint64_t>(i) };
            const std::array<uint64_t, 4> inputs{
                h[0] ^ (b + (pos << 8U)),
                (h[1] + (b * 0x100000001B3ULL)) ^ pos,
                (h[2] ^ b) + ((pos & 0xFFULL) << 48U),
                (h[3] ^ (b + 0x9E3779B9ULL)) + pos
            };

            for(size_t lane{ 0ULL }; lane < 4ULL; ++lane)
            {
                uint64_t x{ inputs[lane] + 0x9E3779B97F4A7C15ULL };
                x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
                x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
                h[lane] = x ^ (x >> 31U);
            }
        }
        return h;
    }

    std::string formatStateHashHex(const StateHash& hash, const size_t hexChars)
    {
        static constexpr char kHex[]{ "0123456789abcdef" };
        const size_t limit{ std::min<size_t>(hexChars, 64ULL) };
        std::string out(limit, '\0');

        for(size_t i{ 0ULL }; i < limit; ++i)
        {
            const uint64_t word{ hash[i >> 4U] };
            const unsigned shift{ 60U - ((static_cast<unsigned>(i) & 15U) << 2U) };
            out[i] = kHex[(word >> shift) & 0xFULL];
        }
        return out;
    }

    HistoryAction classifySpanAction(const std::span<const UndoSpanDelta> spans) noexcept
    {
        bool anyErased{ false };
        bool anyInserted{ false };
        for (const UndoSpanDelta& s : spans)
        {
            if(!s.m_erasedText.empty()) anyErased = true;

            if(!s.m_insertedText.empty()) anyInserted = true;
        }
        if(anyErased && anyInserted) return HistoryAction::Change;

        if(anyErased) return HistoryAction::Delete;

        if(anyInserted) return HistoryAction::Insert;

        return HistoryAction::None;
    }

    HistoryAction mapLeadCommandToAction(const char leadCmd, const std::span<const UndoSpanDelta> spans) noexcept
    {
        if(leadCmd == 'i' || leadCmd == 'I' || leadCmd == 'a' || leadCmd == 'A' || leadCmd == 'o' || leadCmd == 'O')
        {
            return HistoryAction::Insert;
        }

        if(leadCmd == 'x' || leadCmd == 'X' || leadCmd == 'd' || leadCmd == 'D')
        {
            return HistoryAction::Delete;
        }

        if(leadCmd == 'c' || leadCmd == 'C' || leadCmd == 'r' || leadCmd == 's' || leadCmd == 'S')
        {
            return HistoryAction::Change;
        }

        if(leadCmd == 'u') return HistoryAction::Undo;

        if(leadCmd == 'U') return HistoryAction::Redo;

        if(leadCmd == 'm') return HistoryAction::Merge;

        return classifySpanAction(spans);
    }

    bool applyHistoryChangeSpans(std::string& text, const HistoryChange& change, const bool inverse)
    {
        if(!inverse)
        {
            for (const UndoSpanDelta& sp : change.m_spans)
            {
                const size_t eraseLen{ sp.m_erasedText.size() };
                if(sp.m_offset > text.size() || eraseLen > (text.size() - sp.m_offset))
                {
                    return false;
                }

                text.replace(sp.m_offset, eraseLen, sp.m_insertedText);
            }
            return true;
        }

        for(size_t rev{ change.m_spans.size() }; rev > 0ULL; --rev)
        {
            const UndoSpanDelta& sp{ change.m_spans[rev - 1ULL] };
            const size_t insLen{ sp.m_insertedText.size() };
            if(sp.m_offset > text.size() || insLen > (text.size() - sp.m_offset))
            {
                return false;
            }

            text.replace(sp.m_offset, insLen, sp.m_erasedText);
        }
        return true;
    }

    bool readNormalizedHistoryDiskFile(const std::filesystem::path& path, std::string& outText)
    {
        std::error_code ec{};
        if(!std::filesystem::is_regular_file(path, ec) || ec) return false;

        const uint64_t size{ std::filesystem::file_size(path, ec) };
        if(ec) return false;

        std::ifstream in{ path, std::ios::binary };
        if(!in.is_open()) return false;

        outText.resize(static_cast<size_t>(size));
        if(size > 0ULL)
        {
            in.read(outText.data(), static_cast<std::streamsize>(size));
            outText.resize(static_cast<size_t>(in.gcount()));
        }

        std::erase(outText, '\r');
        return true;
    }

    std::string summarizeHistoryNode(
        const std::string_view fileKey,
        const HistoryChange& change,
        const bool isRoot,
        const size_t parentCount)
    {
        if(isRoot)
        {
            return "[" + std::string{ fileKey } + " (root)]";
        }

        std::string out{};
        if(parentCount > 1ULL || change.m_action == HistoryAction::Merge)
        {
            out += "merge ";
        }
        else if(change.m_action != HistoryAction::None)
        {
            out.push_back(static_cast<char>(change.m_action));
            out.push_back(' ');
        }
        else
        {
            out += "edit ";
        }

        size_t firstOff{ 0ULL };
        size_t totalErased{ 0ULL };
        size_t totalInserted{ 0ULL };
        if(!change.m_spans.empty())
        {
            firstOff = change.m_spans.front().m_offset;
            for (const UndoSpanDelta& sp : change.m_spans)
            {
                totalErased += sp.m_erasedText.size();
                totalInserted += sp.m_insertedText.size();
            }
        }

        out += "@" + std::to_string(firstOff) +
               " (-" + std::to_string(totalErased) +
               "/+" + std::to_string(totalInserted) + ")";
        if(change.m_spans.size() > 1ULL)
        {
            out += " [" + std::to_string(change.m_spans.size()) + "x]";
        }

        return out;
    }

    std::string encodeFileHistoryBinary(
        const FileSubtreeState& sub,
        const std::span<const uint64_t> opNodeIds,
        const HistoryGraph& graph)
    {
        std::unordered_map<uint64_t, uint32_t> localIds{};
        localIds.reserve(opNodeIds.size() + 1ULL);
        localIds.emplace(sub.m_rootNodeId, 0U);
        for(size_t i{ 0ULL }; i < opNodeIds.size(); ++i)
        {
            localIds.emplace(opNodeIds[i], static_cast<uint32_t>(i + 1ULL));
        }

        const auto curIt{ localIds.find(sub.m_currentNodeId) };
        if(curIt == localIds.end()) return {};

        std::string out{};
        out.reserve(64ULL + (opNodeIds.size() * 56ULL));
        out.append(kHistoryBinaryMagic);

        for (const uint64_t word : sub.m_currentHash)
        {
            for(size_t b{ 0ULL }; b < 8ULL; ++b)
            {
                out.push_back(static_cast<char>((word >> (b * 8ULL)) & 0xFFULL));
            }
        }

        const std::array<uint32_t, 2> topCounts{
            curIt->second,
            static_cast<uint32_t>(opNodeIds.size())
        };

        for (const uint32_t val : topCounts)
        {
            for(size_t b{ 0ULL }; b < 4ULL; ++b)
            {
                out.push_back(static_cast<char>((val >> (b * 8ULL)) & 0xFFU));
            }
        }

        for (const uint64_t id : opNodeIds)
        {
            const HistoryChange& ch{ graph.m_nodes[id] };
            const uint32_t parentLocal{ localIds.at(graph.m_primaryParent[id]) };
            const uint32_t undoLocal{
                (id < graph.m_undoParent.size() && localIds.contains(graph.m_undoParent[id]))
                    ? localIds.at(graph.m_undoParent[id])
                    : UINT32_MAX
            };
            const uint32_t prefLocal{
                (id < graph.m_preferredChild.size() &&
                 graph.m_preferredChild[id].has_value() &&
                 localIds.contains(*graph.m_preferredChild[id]))
                    ? localIds.at(*graph.m_preferredChild[id])
                    : UINT32_MAX
            };

            const std::array<uint32_t, 6> nodeHeader{
                parentLocal,
                undoLocal,
                prefLocal,
                static_cast<uint32_t>(ch.m_cursorBefore),
                static_cast<uint32_t>(ch.m_cursorAfter),
                static_cast<uint32_t>(ch.m_spans.size())
            };
            for (const uint32_t val : nodeHeader)
            {
                for(size_t b{ 0ULL }; b < 4ULL; ++b)
                {
                    out.push_back(static_cast<char>((val >> (b * 8ULL)) & 0xFFU));
                }
            }
            out.push_back(static_cast<char>(ch.m_action));

            for (const UndoSpanDelta& sp : ch.m_spans)
            {
                const std::array<uint32_t, 3> spanSizes{
                    static_cast<uint32_t>(sp.m_offset),
                    static_cast<uint32_t>(sp.m_erasedText.size()),
                    static_cast<uint32_t>(sp.m_insertedText.size())
                };
                for (const uint32_t val : spanSizes)
                {
                    for(size_t b{ 0ULL }; b < 4ULL; ++b)
                    {
                        out.push_back(static_cast<char>((val >> (b * 8ULL)) & 0xFFU));
                    }
                }
                out.append(sp.m_erasedText);

                out.append(sp.m_insertedText);
            }
        }
        return out;
    }

    bool decodeFileHistoryBinary(
        const std::string_view payload,
        const StateHash& liveHash,
        uint32_t& outCurrentLocal,
        std::vector<ParsedHistoryRecord>& outRecords)
    {
        outRecords.clear();
        if(!payload.starts_with(kHistoryBinaryMagic)) return false;

        size_t pos{ kHistoryBinaryMagic.size() };
        if((payload.size() - pos) < (32ULL + 8ULL)) return false;

        StateHash savedHash{};
        for (uint64_t& word : savedHash)
        {
            word = 0ULL;
            for(size_t b{ 0ULL }; b < 8ULL; ++b)
            {
                word |= static_cast<uint64_t>(static_cast<uint8_t>(payload[pos++])) << (b * 8ULL);
            }
        }
        if(savedHash != liveHash) return false;

        std::array<uint32_t, 2> topCounts{};
        for (uint32_t& val : topCounts)
        {
            val = 0U;
            for(size_t b{ 0ULL }; b < 4ULL; ++b)
            {
                val |= static_cast<uint32_t>(static_cast<uint8_t>(payload[pos++])) << (b * 8ULL);
            }
        }
        outCurrentLocal = topCounts[0];

        const uint32_t opCount{ topCounts[1] };
        if(opCount > kMaxSerializedHistoryNodes || outCurrentLocal > opCount) return false;

        outRecords.resize(opCount);
        for(uint32_t i{ 0U }; i < opCount; ++i)
        {
            if((payload.size() - pos) < 25ULL) return false;

            std::array<uint32_t, 6> hdr{};
            for (uint32_t& val : hdr)
            {
                val = 0U;
                for(size_t b{ 0ULL }; b < 4ULL; ++b)
                {
                    val |= static_cast<uint32_t>(static_cast<uint8_t>(payload[pos++])) << (b * 8ULL);
                }
            }
            if(hdr[0] > i || hdr[5] > kMaxSpansPerHistoryNode) return false;

            ParsedHistoryRecord& rec{ outRecords[i] };
            rec.m_parentLocal = hdr[0];
            rec.m_undoParentLocal = hdr[1];
            rec.m_prefChildLocal = hdr[2];

            rec.m_change.m_cursorBefore = hdr[3];
            rec.m_change.m_cursorAfter = hdr[4];
            rec.m_change.m_action = static_cast<HistoryAction>(static_cast<uint8_t>(payload[pos++]));
            rec.m_change.m_spans.resize(hdr[5]);

            for(uint32_t s{ 0U }; s < hdr[5]; ++s)
            {
                if((payload.size() - pos) < 12ULL) return false;

                std::array<uint32_t, 3> spHdr{};
                for (uint32_t& val : spHdr)
                {
                    val = 0U;
                    for(size_t b{ 0ULL }; b < 4ULL; ++b)
                    {
                        val |= static_cast<uint32_t>(static_cast<uint8_t>(payload[pos++])) << (b * 8ULL);
                    }
                }
                const size_t totalBytesNeeded{ static_cast<size_t>(spHdr[1]) + static_cast<size_t>(spHdr[2]) };

                if((payload.size() - pos) < totalBytesNeeded) return false;

                UndoSpanDelta& sp{ rec.m_change.m_spans[s] };
                sp.m_offset = spHdr[0];
                sp.m_erasedText.assign(payload.data() + pos, spHdr[1]);
                pos += spHdr[1];

                sp.m_insertedText.assign(payload.data() + pos, spHdr[2]);
                pos += spHdr[2];
            }
        }
        return pos == payload.size();
    }

    HistoryGraph::HistoryGraph()
    {
        m_nodes.push_back(HistoryChange{});
        m_primaryParent.push_back(kNoHistoryNode);
        m_preferredChild.push_back(std::nullopt);
        m_undoParent.push_back(kNoHistoryNode);
    }

    const FileSubtreeState* HistoryGraph::subtreeFor(const std::string& fileKey) const noexcept
    {
        const auto it{ m_files.find(fileKey) };
        if(it == m_files.end()) return nullptr;

        return &it->second;
    }

    FileSubtreeState* HistoryGraph::subtreeFor(const std::string& fileKey) noexcept
    {
        const auto it{ m_files.find(fileKey) };
        if(it == m_files.end()) return nullptr;

        return &it->second;
    }

    void HistoryGraph::resetSubtreeToHash(const std::string& fileKey, const StateHash& textHash)
    {
        if(m_nodes.empty())
        {
            m_nodes.push_back(HistoryChange{});
            m_primaryParent.push_back(kNoHistoryNode);
            m_preferredChild.push_back(std::nullopt);
            m_undoParent.push_back(kNoHistoryNode);
        }

        const uint64_t rootId{ static_cast<uint64_t>(m_nodes.size()) };
        m_nodes.push_back(HistoryChange{});
        m_primaryParent.push_back(kGlobalCommitRootId);
        m_preferredChild.push_back(std::nullopt);

        m_undoParent.push_back(kNoHistoryNode);
        m_edges.push_back(HistoryEdge{ kGlobalCommitRootId, rootId });
        m_preferredChild[kGlobalCommitRootId] = rootId;

        m_fileRootToKey[rootId] = fileKey;
        FileSubtreeState& sub{ m_files[fileKey] };
        sub.m_rootNodeId = rootId;
        sub.m_currentNodeId = rootId;

        sub.m_currentHash = textHash;
        sub.m_changeCount = 0ULL;
        sub.m_redoStack.clear();
        m_activeFile = fileKey;
    }

    uint64_t HistoryGraph::appendNodeWithEdge(
        const uint64_t parentId,
        HistoryChange node,
        const uint64_t undoParentId,
        const bool updatePreferred)
    {
        const uint64_t newId{ static_cast<uint64_t>(m_nodes.size()) };
        m_nodes.push_back(std::move(node));
        m_primaryParent.push_back(parentId);
        m_preferredChild.push_back(std::nullopt);

        m_undoParent.push_back(undoParentId);
        m_edges.push_back(HistoryEdge{ parentId, newId });

        if(parentId < m_preferredChild.size() && (updatePreferred || !m_preferredChild[parentId].has_value()))
        {
            m_preferredChild[parentId] = newId;
        }

        return newId;
    }

    std::vector<uint64_t> HistoryGraph::lineageToNode(const uint64_t nodeId) const
    {
        if(nodeId == kGlobalCommitRootId || nodeId >= m_primaryParent.size())
        {
            return {};
        }

        std::vector<uint64_t> lineage{};
        uint64_t cur{ nodeId };
        for(size_t guard{ 0ULL }; guard < m_primaryParent.size(); ++guard)
        {
            lineage.push_back(cur);
            const uint64_t p{ m_primaryParent[cur] };
            if(p == kGlobalCommitRootId)
            {
                std::reverse(lineage.begin(), lineage.end());
                return lineage;
            }

            if(p == kNoHistoryNode || p >= m_primaryParent.size())
            {
                return {};
            }

            cur = p;
        }
        return {};
    }

    std::vector<uint64_t> HistoryGraph::parentsOf(const uint64_t nodeId) const
    {
        std::vector<uint64_t> out{};
        for (const HistoryEdge& edge : m_edges)
        {
            if(edge.m_to == nodeId && edge.m_from != kGlobalCommitRootId)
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
            if(edge.m_from == nodeId)
            {
                out.push_back(edge.m_to);
            }
        }
        return out;
    }

    void HistoryGraph::pruneExcessHistory()
    {
        HistoryGraph rebuilt{};
        rebuilt.m_activeFile = m_activeFile;

        for (const auto& [key, state] : m_files)
        {
            const uint64_t newRootId{ static_cast<uint64_t>(rebuilt.m_nodes.size()) };
            rebuilt.m_nodes.push_back(HistoryChange{});
            rebuilt.m_primaryParent.push_back(kGlobalCommitRootId);
            rebuilt.m_preferredChild.push_back(std::nullopt);

            rebuilt.m_undoParent.push_back(kNoHistoryNode);
            rebuilt.m_edges.push_back(HistoryEdge{ kGlobalCommitRootId, newRootId });
            rebuilt.m_fileRootToKey[newRootId] = key;

            const std::vector<uint64_t> lineage{ lineageToNode(state.m_currentNodeId) };
            const size_t startIdx{
                (lineage.size() > (kMaxChangesPerFile + 1ULL))
                    ? (lineage.size() - kMaxChangesPerFile)
                    : 1ULL
            };

            uint64_t cursorId{ newRootId };
            size_t keptCount{ 0ULL };
            for(size_t i{ startIdx }; i < lineage.size(); ++i)
            {
                const uint64_t nextId{ static_cast<uint64_t>(rebuilt.m_nodes.size()) };
                rebuilt.m_nodes.push_back(m_nodes[lineage[i]]);
                rebuilt.m_primaryParent.push_back(cursorId);
                rebuilt.m_preferredChild.push_back(std::nullopt);

                rebuilt.m_undoParent.push_back(cursorId);
                rebuilt.m_edges.push_back(HistoryEdge{ cursorId, nextId });
                rebuilt.m_preferredChild[cursorId] = nextId;
                cursorId = nextId;

                ++keptCount;
            }

            rebuilt.m_files[key] = FileSubtreeState{
                newRootId, cursorId, state.m_currentHash, keptCount, {}
            };
        }
        *this = std::move(rebuilt);
    }

    uint64_t HistoryGraph::registerFile(const std::string& fileKey, const std::string_view workingText)
    {
        const StateHash h{ computeStateHash(workingText) };
        resetSubtreeToHash(fileKey, h);
        return m_files[fileKey].m_rootNodeId;
    }

    void HistoryGraph::discardFileHistory(const std::string& fileKey, const std::string_view currentBufferText)
    {
        const StateHash h{ computeStateHash(currentBufferText) };
        resetSubtreeToHash(fileKey, h);
    }

    DriftStatus HistoryGraph::verifyOrDiscardExternalChanges(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<std::filesystem::path>& trackedFile)
    {
        const auto it{ m_files.find(fileKey) };
        std::string diskText{};
        const bool hasDisk{
            trackedFile.has_value() && readNormalizedHistoryDiskFile(*trackedFile, diskText)
        };

        std::array<StateHash, 2> hashes{};
        const size_t hashPassCount{ hasDisk ? 2ULL : 1ULL };
        for(size_t p{ 0ULL }; p < hashPassCount; ++p)
        {
            hashes[p] = computeStateHash(p == 0ULL ? currentBufferText : std::string_view{ diskText });
        }

        if(it == m_files.end())
        {
            resetSubtreeToHash(fileKey, hashes[0]);
            return DriftStatus::Clean;
        }

        if(hashes[0] != it->second.m_currentHash)
        {
            resetSubtreeToHash(fileKey, hashes[0]);
            return DriftStatus::ExternalChangeDiscarded;
        }

        if(hasDisk && hashes[1] != hashes[0])
        {
            resetSubtreeToHash(fileKey, hashes[1]);
            return DriftStatus::ExternalChangeDiscarded;
        }

        return DriftStatus::Clean;
    }

    std::optional<uint64_t> HistoryGraph::recordCommit(
        const std::string& fileKey,
        const std::string_view textAfterEdit,
        const size_t cursorBefore,
        const size_t cursorAfter,
        std::vector<UndoSpanDelta> spans,
        const HistoryAction action)
    {
        if(spans.empty()) return std::nullopt;

        HistoryChange change{};
        change.m_cursorBefore = cursorBefore;
        change.m_cursorAfter = cursorAfter;
        change.m_action = (action != HistoryAction::None) ? action : classifySpanAction(spans);

        change.m_spans = std::move(spans);

        // Reconstruct pre-edit text to verify or seed the file subtree hash cleanly
        std::string beforeText{ textAfterEdit };
        if(!applyHistoryChangeSpans(beforeText, change, true))
        {
            return std::nullopt;
        }

        std::array<StateHash, 2> hashes{};
        for(size_t p{ 0ULL }; p < 2ULL; ++p)
        {
            hashes[p] = computeStateHash(p == 0ULL ? std::string_view{ beforeText } : textAfterEdit);
        }

        auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end() || subIt->second.m_currentHash != hashes[0])
        {
            resetSubtreeToHash(fileKey, hashes[0]);
            subIt = m_files.find(fileKey);
        }

        FileSubtreeState& sub{ subIt->second };
        sub.m_redoStack.clear();
        const uint64_t prevId{ sub.m_currentNodeId };
        const uint64_t newId{ appendNodeWithEdge(prevId, std::move(change), prevId, true) };

        sub.m_currentNodeId = newId;
        sub.m_currentHash = hashes[1];
        ++sub.m_changeCount;

        if(sub.m_changeCount > kMaxChangesPerFile)
        {
            pruneExcessHistory();
            return m_files[fileKey].m_currentNodeId;
        }

        return newId;
    }

    std::optional<uint64_t> HistoryGraph::recordSingleSpanBeforeEdit(
        const std::string& fileKey,
        const std::string_view textBeforeEdit,
        const uint32_t beginOffset,
        const uint32_t erasedCount,
        std::string replacement,
        const char leadCommand)
    {
        const size_t bPos{ static_cast<size_t>(beginOffset) };
        const size_t eLen{ static_cast<size_t>(erasedCount) };
        if(bPos > textBeforeEdit.size() || eLen > (textBeforeEdit.size() - bPos))
        {
            return std::nullopt;
        }

        UndoSpanDelta span{};
        span.m_offset = bPos;
        span.m_erasedText.assign(textBeforeEdit.data() + bPos, eLen);
        span.m_insertedText = std::move(replacement);

        HistoryChange change{};
        change.m_cursorBefore = bPos;
        change.m_cursorAfter = bPos + span.m_insertedText.size();
        change.m_spans.push_back(std::move(span));

        change.m_action = mapLeadCommandToAction(leadCommand, change.m_spans);

        std::string afterText{ textBeforeEdit };
        if(!applyHistoryChangeSpans(afterText, change, false))
        {
            return std::nullopt;
        }

        std::array<StateHash, 2> hashes{};
        for(size_t p{ 0ULL }; p < 2ULL; ++p)
        {
            hashes[p] = computeStateHash(p == 0ULL ? textBeforeEdit : std::string_view{ afterText });
        }

        auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end() || subIt->second.m_currentHash != hashes[0])
        {
            resetSubtreeToHash(fileKey, hashes[0]);
            subIt = m_files.find(fileKey);
        }

        FileSubtreeState& sub{ subIt->second };
        sub.m_redoStack.clear();
        const uint64_t prevId{ sub.m_currentNodeId };
        const uint64_t newId{ appendNodeWithEdge(prevId, std::move(change), prevId, true) };

        sub.m_currentNodeId = newId;
        sub.m_currentHash = hashes[1];
        ++sub.m_changeCount;

        if(sub.m_changeCount > kMaxChangesPerFile)
        {
            pruneExcessHistory();
            return m_files[fileKey].m_currentNodeId;
        }

        return newId;
    }

    std::optional<std::string> HistoryGraph::undo(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        size_t* outRestoredCursor)
    {
        const auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end()) return std::nullopt;

        FileSubtreeState& sub{ subIt->second };
        const uint64_t curId{ sub.m_currentNodeId };
        if(curId == sub.m_rootNodeId
            || curId >= m_nodes.size()
            || curId >= m_undoParent.size()
            || m_undoParent[curId] == kNoHistoryNode)
        {
            return std::nullopt;
        }

        const uint64_t parentId{ m_undoParent[curId] };
        if(parentId >= m_nodes.size()) return std::nullopt;

        std::string working{ currentBufferText };
        for(int pass{ 0 }; pass < 2; ++pass)
        {
            const StateHash h{ computeStateHash(working) };
            if(pass == 0)
            {
                if(h != sub.m_currentHash)
                {
                    resetSubtreeToHash(fileKey, h);
                    return std::nullopt;
                }

                if(!applyHistoryChangeSpans(working, m_nodes[curId], true))
                {
                    return std::nullopt;
                }
            }
            else
            {
                sub.m_currentHash = h;
            }
        }

        if(outRestoredCursor) *outRestoredCursor = m_nodes[curId].m_cursorBefore;

        sub.m_redoStack.push_back(curId);
        sub.m_currentNodeId = parentId;
        return working;
    }

    std::optional<std::string> HistoryGraph::redo(
        const std::string& fileKey,
        const std::string_view currentBufferText,
        const std::optional<size_t> childBranchIdx,
        size_t* outRestoredCursor)
    {
        const auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end()) return std::nullopt;

        FileSubtreeState& sub{ subIt->second };
        if(sub.m_currentNodeId >= m_nodes.size()) return std::nullopt;

        bool poppedRedoStack{ false };
        uint64_t targetId{ kNoHistoryNode };

        if(!childBranchIdx.has_value() && !sub.m_redoStack.empty())
        {
            targetId = sub.m_redoStack.back();
            poppedRedoStack = true;
        }
        else
        {
            const std::vector<uint64_t> kids{ childrenOf(sub.m_currentNodeId) };
            if(kids.empty()) return std::nullopt;

            if(childBranchIdx.has_value())
            {
                if(*childBranchIdx >= kids.size()) return std::nullopt;

                targetId = kids[*childBranchIdx];
            }
            else if(const auto pref{ m_preferredChild[sub.m_currentNodeId] };
                     pref.has_value() && std::find(kids.begin(), kids.end(), *pref) != kids.end())
            {
                targetId = *pref;
            }
            else
            {
                targetId = kids.back();
            }
        }

        if(targetId >= m_nodes.size()) return std::nullopt;

        std::string working{ currentBufferText };
        for(int pass{ 0 }; pass < 2; ++pass)
        {
            const StateHash h{ computeStateHash(working) };
            if(pass == 0)
            {
                if(h != sub.m_currentHash)
                {
                    resetSubtreeToHash(fileKey, h);
                    return std::nullopt;
                }

                if(!applyHistoryChangeSpans(working, m_nodes[targetId], false))
                {
                    return std::nullopt;
                }
            }
            else
            {
                sub.m_currentHash = h;
            }
        }

        if(poppedRedoStack && !sub.m_redoStack.empty()) sub.m_redoStack.pop_back();

        if(outRestoredCursor) *outRestoredCursor = m_nodes[targetId].m_cursorAfter;

        m_preferredChild[sub.m_currentNodeId] = targetId;
        sub.m_currentNodeId = targetId;
        return working;
    }

    std::optional<std::string> HistoryGraph::checkoutNode(
        const std::string& fileKey,
        const uint64_t targetNodeId,
        const std::string_view currentBufferText,
        size_t* outRestoredCursor)
    {
        const auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end()) return std::nullopt;

        FileSubtreeState& sub{ subIt->second };

        std::array<std::vector<uint64_t>, 2> paths{};
        const std::array<uint64_t, 2> endpoints{ sub.m_currentNodeId, targetNodeId };
        for(size_t k{ 0ULL }; k < 2ULL; ++k)
        {
            paths[k] = lineageToNode(endpoints[k]);
            if(paths[k].empty() || paths[k].front() != sub.m_rootNodeId)
            {
                return std::nullopt;
            }
        }

        size_t lcaDepth{ 0ULL };
        const size_t minLen{ std::min(paths[0].size(), paths[1].size()) };
        while(lcaDepth < minLen && paths[0][lcaDepth] == paths[1][lcaDepth])
        {
            ++lcaDepth;
        }

        if(lcaDepth == 0ULL) return std::nullopt;

        struct StepSpec
        {
            uint64_t m_nodeId;
            bool m_inverse;
        };
        std::vector<StepSpec> steps{};

        for(size_t rev{ paths[0].size() }; rev > lcaDepth; --rev)
        {
            steps.push_back(StepSpec{ paths[0][rev - 1ULL], true });
        }

        for(size_t fwd{ lcaDepth }; fwd < paths[1].size(); ++fwd)
        {
            steps.push_back(StepSpec{ paths[1][fwd], false });
        }

        std::string working{ currentBufferText };
        for(int pass{ 0 }; pass < 2; ++pass)
        {
            const StateHash h{ computeStateHash(working) };
            if(pass == 0)
            {
                if(h != sub.m_currentHash)
                {
                    resetSubtreeToHash(fileKey, h);
                    return std::nullopt;
                }

                for (const StepSpec& st : steps)
                {
                    if(st.m_nodeId >= m_nodes.size() || !applyHistoryChangeSpans(
                        working,
                        m_nodes[st.m_nodeId],
                        st.m_inverse))
                    {
                        return std::nullopt;
                    }
                }
            }
            else
            {
                sub.m_currentHash = h;
            }
        }

        for(size_t i{ 0ULL }; (i + 1ULL) < paths[1].size(); ++i)
        {
            m_preferredChild[paths[1][i]] = paths[1][i + 1ULL];
        }

        sub.m_redoStack.clear();
        sub.m_currentNodeId = targetNodeId;
        if(outRestoredCursor)
        {
            *outRestoredCursor = (targetNodeId == sub.m_rootNodeId)
                ? 0ULL
                : m_nodes[targetNodeId].m_cursorAfter;
        }

        return working;
    }

    std::optional<std::string> HistoryGraph::executeDagOperation(
        const GraphOpKind op,
        const std::string& fileKey,
        const uint64_t cursorNodeId,
        const std::optional<uint64_t> anchorA,
        const std::optional<uint64_t> anchorB,
        const std::span<const uint64_t> selectedNodeIds,
        const std::string_view currentBufferText,
        std::string& outStatusMessage,
        size_t* outRestoredCursor)
    {
        if(op == GraphOpKind::Rewind)
        {
            auto rewound{ checkoutNode(fileKey, cursorNodeId, currentBufferText, outRestoredCursor) };
            outStatusMessage = rewound.has_value()
                ? ("Rewound " + fileKey + " to #" + std::to_string(cursorNodeId))
                : "Rewind failed: external drift or invalid lineage.";

            return rewound;
        }

        if(op == GraphOpKind::Replay)
        {
            if(!anchorA.has_value())
            {
                outStatusMessage = "Pin Anchor [A] on the destination node before replaying.";
                return std::nullopt;
            }

            auto baseText{ checkoutNode(fileKey, *anchorA, currentBufferText, outRestoredCursor) };
            if(!baseText.has_value())
            {
                outStatusMessage = "Replay failed: could not check out Anchor [A].";
                return std::nullopt;
            }

            std::vector<uint64_t> toApply{};
            if(!selectedNodeIds.empty()) toApply.assign(selectedNodeIds.begin(), selectedNodeIds.end());
            else toApply.push_back(cursorNodeId);

            std::string working{ *baseText };
            std::vector<UndoSpanDelta> combinedSpans{};
            size_t finalCursor{ outRestoredCursor ? *outRestoredCursor : 0ULL };

            for (const uint64_t nid : toApply)
            {
                if(nid >= m_nodes.size() || m_nodes[nid].m_spans.empty()) continue;

                if(!applyHistoryChangeSpans(working, m_nodes[nid], false))
                {
                    outStatusMessage = "Replay conflict on node #" + std::to_string(nid) + ".";
                    return std::nullopt;
                }

                combinedSpans.insert(combinedSpans.end(), m_nodes[nid].m_spans.begin(), m_nodes[nid].m_spans.end());
                finalCursor = m_nodes[nid].m_cursorAfter;
            }

            if(combinedSpans.empty())
            {
                outStatusMessage = "Nothing to replay.";
                return std::nullopt;
            }

            const auto createdId{ recordCommit(
                fileKey,
                working,
                0ULL,
                finalCursor,
                std::move(combinedSpans),
                HistoryAction::Change) };
            if(outRestoredCursor) *outRestoredCursor = finalCursor;

            outStatusMessage = createdId.has_value()
                ? ("Replayed onto #" + std::to_string(*anchorA) + " -> #" + std::to_string(*createdId))
                : "Replay failed during commit.";
            return working;
        }

        if(op == GraphOpKind::Merge)
        {
            const uint64_t nodeA{ anchorA.value_or(kNoHistoryNode) };
            const uint64_t nodeB{ anchorB.value_or(cursorNodeId) };
            if(nodeA == kNoHistoryNode || nodeB >= m_nodes.size() || nodeA == nodeB)
            {
                outStatusMessage = "Pin Anchor [A] and select a distinct branch node [B] to merge.";
                return std::nullopt;
            }

            auto baseText{ checkoutNode(fileKey, nodeA, currentBufferText, outRestoredCursor) };
            if(!baseText.has_value())
            {
                outStatusMessage = "Merge failed: could not check out Anchor [A].";
                return std::nullopt;
            }

            std::string working{ *baseText };
            if(m_nodes[nodeB].m_spans.empty() || !applyHistoryChangeSpans(working, m_nodes[nodeB], false))
            {
                outStatusMessage = "Merge conflict applying #" + std::to_string(nodeB) + " onto #" + std::to_string(nodeA) + ".";
                return std::nullopt;
            }

            const size_t finalCursor{ m_nodes[nodeB].m_cursorAfter };
            const auto mergedId{ recordCommit(
                fileKey,
                working,
                m_nodes[nodeB].m_cursorBefore,
                finalCursor,
                m_nodes[nodeB].m_spans,
                HistoryAction::Merge) };
            if(mergedId.has_value())
            {
                m_edges.push_back(HistoryEdge{ nodeB, *mergedId });
            }

            if(outRestoredCursor) *outRestoredCursor = finalCursor;

            outStatusMessage = mergedId.has_value()
                ? ("Merged #" + std::to_string(nodeA) + " + #" + std::to_string(nodeB) + " -> #" + std::to_string(*mergedId))
                : "Merge failed.";
            return working;
        }

        if(op == GraphOpKind::Split)
        {
            const FileSubtreeState* sub{ subtreeFor(fileKey) };
            if(!sub)
            {
                outStatusMessage = "Split failed: file has no history.";
                return std::nullopt;
            }

            std::vector<uint64_t> toSplit{};
            if(!selectedNodeIds.empty()) toSplit.assign(selectedNodeIds.begin(), selectedNodeIds.end());
            else toSplit.push_back(cursorNodeId);

            // Branch base: pinned Anchor [A] if set, otherwise the parent of the first selected node (or root)
            uint64_t baseNodeId{ sub->m_rootNodeId };
            if(anchorA.has_value())
            {
                baseNodeId = *anchorA;
            }
            else if(!toSplit.empty()
                && toSplit.front() < m_primaryParent.size()
                && m_primaryParent[toSplit.front()] != kGlobalCommitRootId
                && m_primaryParent[toSplit.front()] != kNoHistoryNode)
            {
                baseNodeId = m_primaryParent[toSplit.front()];
            }

            auto baseText{ checkoutNode(fileKey, baseNodeId, currentBufferText, outRestoredCursor) };
            if(!baseText.has_value())
            {
                outStatusMessage = "Split failed: could not check out branch base #" + std::to_string(baseNodeId) + ".";
                return std::nullopt;
            }

            std::string working{ *baseText };
            size_t finalCursor{ outRestoredCursor ? *outRestoredCursor : 0ULL };
            size_t appliedCount{ 0ULL };
            uint64_t lastCreatedId{ baseNodeId };

            for(const uint64_t nid : toSplit)
            {
                if(nid >= m_nodes.size() || m_nodes[nid].m_spans.empty()) continue;

                const HistoryChange& srcChange{ m_nodes[nid] };
                if(!applyHistoryChangeSpans(working, srcChange, false))
                {
                    outStatusMessage = "Split conflict cherry-picking #" + std::to_string(nid) + ".";
                    return std::nullopt;
                }

                const auto createdId{ recordCommit(
                    fileKey,
                    working,
                    srcChange.m_cursorBefore,
                    srcChange.m_cursorAfter,
                    srcChange.m_spans,
                    srcChange.m_action) };
                if(!createdId.has_value())
                {
                    outStatusMessage = "Split failed while committing #" + std::to_string(nid) + ".";
                    return std::nullopt;
                }

                lastCreatedId = *createdId;
                finalCursor = srcChange.m_cursorAfter;
                ++appliedCount;
            }

            if(appliedCount == 0ULL)
            {
                outStatusMessage = "Nothing to split.";
                return std::nullopt;
            }

            if(outRestoredCursor) *outRestoredCursor = finalCursor;

            outStatusMessage = "Split " + std::to_string(appliedCount)
                + " change(s) onto new branch from #" + std::to_string(baseNodeId)
                + " -> #" + std::to_string(lastCreatedId);
            return working;
        }

        outStatusMessage = "Unsupported graph operation.";
        return std::nullopt;
    }

    DagProjectionOutput HistoryGraph::buildDagProjection(const std::string_view activeFileKey, const std::string_view filterQuery) const
    {
        std::vector<DagSubtreeRecord> subtrees{};
        subtrees.reserve(m_files.size());

        std::unordered_map<uint64_t, std::vector<uint64_t>> parentMap{};
        for (const HistoryEdge& edge : m_edges)
        {
            if(edge.m_from != kGlobalCommitRootId)
            {
                parentMap[edge.m_to].push_back(edge.m_from);
            }
        }

        for (const auto& [fileKey, sub] : m_files)
        {
            DagSubtreeRecord rec{};
            rec.m_fileKey = fileKey;
            rec.m_rootNodeId = sub.m_rootNodeId;
            rec.m_currentNodeId = sub.m_currentNodeId;

            const std::string rootHex{ formatStateHashHex(sub.m_currentHash, 8ULL) };

            for(size_t id{ 1ULL }; id < m_nodes.size(); ++id)
            {
                const uint64_t nodeId{ static_cast<uint64_t>(id) };
                const std::vector<uint64_t> lin{ lineageToNode(nodeId) };
                if(lin.empty() || lin.front() != sub.m_rootNodeId) continue;

                const bool isRoot{ nodeId == sub.m_rootNodeId };
                const auto pIt{ parentMap.find(nodeId) };
                const std::vector<uint64_t> nodeParents{
                    (pIt != parentMap.end()) ? pIt->second : std::vector<uint64_t>{}
                };

                DagNodeRecord dagNode{};
                dagNode.m_nodeId = nodeId;
                if(nodeId < m_preferredChild.size() && m_preferredChild[nodeId].has_value())
                {
                    dagNode.m_hasPreferredChild = true;
                    dagNode.m_preferredChildId = *m_preferredChild[nodeId];
                }

                dagNode.m_revisionId = isRoot ? rootHex : ("#" + std::to_string(nodeId));
                dagNode.m_summary = summarizeHistoryNode(fileKey, m_nodes[nodeId], isRoot, nodeParents.size());
                dagNode.m_parents = nodeParents;
                rec.m_nodes.push_back(std::move(dagNode));
            }
            subtrees.push_back(std::move(rec));
        }

        return projectHistoryDagRows(subtrees, activeFileKey, filterQuery);
    }

    std::string HistoryGraph::buildNodePreview(
        const uint64_t nodeId,
        const std::string_view currentFileText,
        const bool showDiffPreview,
        size_t& outFocusLine) const
    {
        outFocusLine = 0ULL;
        if(nodeId == kGlobalCommitRootId || nodeId >= m_nodes.size())
        {
            return "(invalid history node)";
        }

        const std::vector<uint64_t> targetLineage{ lineageToNode(nodeId) };
        if(targetLineage.empty()) return "(orphaned history node)";

        const uint64_t rootId{ targetLineage.front() };
        const auto keyIt{ m_fileRootToKey.find(rootId) };
        const std::string fileKey{ (keyIt != m_fileRootToKey.end()) ? keyIt->second : std::string{ "[unknown]" } };
        const bool isRoot{ nodeId == rootId };

        const HistoryChange& ch{ m_nodes[nodeId] };

        if(showDiffPreview)
        {
            std::vector<UndoSpanDelta> hunks{};
            for(const UndoSpanDelta& sp : ch.m_spans)
            {
                if(!hunks.empty())
                {
                    UndoSpanDelta& prev{ hunks.back() };
                    const bool contiguousInsert{
                        prev.m_erasedText.empty()
                        && sp.m_erasedText.empty()
                        && sp.m_offset == (prev.m_offset + prev.m_insertedText.size())
                    };
                    if(contiguousInsert)
                    {
                        prev.m_insertedText += sp.m_insertedText;
                        continue;
                    }
                }

                hunks.push_back(sp);
            }

            std::string beforeJoined{};
            std::string afterJoined{};
            size_t firstOff{ 0ULL };
            if(!hunks.empty())
            {
                firstOff = hunks.front().m_offset;
                for(const UndoSpanDelta& hk : hunks)
                {
                    if(!hk.m_erasedText.empty())
                    {
                        if(!beforeJoined.empty()) beforeJoined += "\n---\n";

                        beforeJoined += hk.m_erasedText;
                    }

                    if(!hk.m_insertedText.empty())
                    {
                        if(!afterJoined.empty()) afterJoined += "\n---\n";

                        afterJoined += hk.m_insertedText;
                    }
                }
            }

            const auto subIt{ m_files.find(fileKey) };
            const std::string revId{
                isRoot && subIt != m_files.end()
                    ? formatStateHashHex(subIt->second.m_currentHash, 8ULL)
                    : ("#" + std::to_string(nodeId))
            };
            return formatHistoryChangeDiffPreview(fileKey, nodeId, revId, isRoot, firstOff, beforeJoined, afterJoined);
        }

        // State snapshot preview: reconstruct file state at nodeId without mutating HistoryGraph
        const auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end()) return std::string{ currentFileText };

        std::string working{ currentFileText };
        uint64_t walk{ subIt->second.m_currentNodeId };
        while(walk != rootId && walk < m_nodes.size())
        {
            if(!applyHistoryChangeSpans(working, m_nodes[walk], true)) break;

            walk = m_primaryParent[walk];
        }
        for(size_t i{ 1ULL }; i < targetLineage.size(); ++i)
        {
            if(!applyHistoryChangeSpans(working, m_nodes[targetLineage[i]], false)) break;
        }

        if(!isRoot && !ch.m_spans.empty())
        {
            const size_t clampOff{ std::min(ch.m_spans.front().m_offset, working.size()) };
            size_t ln{ 1ULL };
            for(size_t i{ 0ULL }; i < clampOff; ++i)
            {
                if(working[i] == '\n') ++ln;
            }

            outFocusLine = ln;
        }

        return working;
    }

    std::filesystem::path HistoryGraph::resolveFileHistoryPath(const std::filesystem::path& workspaceRoot, const std::string_view fileKey)
    {
        if(workspaceRoot.empty() || fileKey.empty()) return {};

        const StateHash keyHash{ computeStateHash(fileKey) };
        return workspaceRoot / ".spectre" / "history" / (formatStateHashHex(keyHash, 16ULL) + ".hist");
    }

    std::string HistoryGraph::serializeFileHistory(const std::string& fileKey) const
    {
        const auto subIt{ m_files.find(fileKey) };
        if(subIt == m_files.end()) return {};

        std::vector<uint64_t> opIds{};
        for(size_t id{ 1ULL }; id < m_nodes.size(); ++id)
        {
            const uint64_t nodeId{ static_cast<uint64_t>(id) };
            if(nodeId == subIt->second.m_rootNodeId) continue;

            const std::vector<uint64_t> lin{ lineageToNode(nodeId) };
            if(!lin.empty() && lin.front() == subIt->second.m_rootNodeId)
            {
                opIds.push_back(nodeId);
            }
        }
        return encodeFileHistoryBinary(subIt->second, opIds, *this);
    }

    bool HistoryGraph::deserializeFileHistory(
        const std::string& fileKey,
        const std::string_view payload,
        const std::string_view currentBufferText)
    {
        const StateHash liveHash{ computeStateHash(currentBufferText) };
        uint32_t currentLocal{ 0U };
        std::vector<ParsedHistoryRecord> records{};

        if(!decodeFileHistoryBinary(payload, liveHash, currentLocal, records))
        {
            resetSubtreeToHash(fileKey, liveHash);
            return false;
        }

        resetSubtreeToHash(fileKey, liveHash);
        FileSubtreeState& sub{ m_files[fileKey] };

        std::vector<uint64_t> localToGlobal(records.size() + 1ULL, kNoHistoryNode);
        localToGlobal[0] = sub.m_rootNodeId;

        for(size_t i{ 0ULL }; i < records.size(); ++i)
        {
            const uint64_t parentGlobal{ localToGlobal[records[i].m_parentLocal] };
            const uint64_t undoGlobal{
                (records[i].m_undoParentLocal <= i)
                    ? localToGlobal[records[i].m_undoParentLocal]
                    : parentGlobal
            };
            localToGlobal[i + 1ULL] = appendNodeWithEdge(
                parentGlobal,
                std::move(records[i].m_change),
                undoGlobal,
                false);
        }

        for(size_t i{ 0ULL }; i < records.size(); ++i)
        {
            if(records[i].m_prefChildLocal <= records.size())
            {
                m_preferredChild[localToGlobal[i + 1ULL]] = localToGlobal[records[i].m_prefChildLocal];
            }
        }

        sub.m_currentNodeId = localToGlobal[currentLocal];
        sub.m_changeCount = records.size();
        if(sub.m_changeCount > kMaxChangesPerFile)
        {
            pruneExcessHistory();
        }

        return true;
    }

    bool HistoryGraph::saveFileHistory(const std::filesystem::path& workspaceRoot, const std::string& fileKey) const
    {
        if(fileKey.empty() || fileKey.front() == '[') return false;

        const std::filesystem::path targetPath{ resolveFileHistoryPath(workspaceRoot, fileKey) };
        const std::string payload{ serializeFileHistory(fileKey) };
        if(targetPath.empty() || payload.empty()) return false;

        std::error_code ec{};
        std::filesystem::create_directories(targetPath.parent_path(), ec);
        if(ec) return false;

        std::filesystem::path tmpPath{ targetPath };
        tmpPath += ".tmp";
        {
            std::ofstream out{ tmpPath, std::ios::binary | std::ios::trunc };
            if(!out.is_open()) return false;

            out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
            out.flush();
            if(!out.good()) return false;
        }

        std::filesystem::rename(tmpPath, targetPath, ec);
        if(ec)
        {
            ec.clear();
            std::filesystem::remove(targetPath, ec);
            ec.clear();
            std::filesystem::rename(tmpPath, targetPath, ec);

            if(ec) return false;
        }

        return true;
    }

    bool HistoryGraph::loadFileHistory(
        const std::filesystem::path& workspaceRoot,
        const std::string& fileKey,
        const std::string_view currentBufferText)
    {
        const std::filesystem::path targetPath{ resolveFileHistoryPath(workspaceRoot, fileKey) };
        std::string payload{};

        if(!targetPath.empty())
        {
            std::error_code ec{};
            if(std::filesystem::is_regular_file(targetPath, ec) && !ec)
            {
                const uint64_t size{ std::filesystem::file_size(targetPath, ec) };
                std::ifstream in{ targetPath, std::ios::binary };
                if(!ec && in.is_open() && size > 0ULL)
                {
                    payload.resize(static_cast<size_t>(size));
                    in.read(payload.data(), static_cast<std::streamsize>(size));
                    payload.resize(static_cast<size_t>(in.gcount()));
                }
            }
        }

        return deserializeFileHistory(fileKey, payload, currentBufferText);
    }
}