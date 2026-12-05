#include "menus/graph_menu.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "workspace/jj_client.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] char toLowerAscii(const char c) noexcept
        {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
        }

        [[nodiscard]] bool startsWithCaseInsensitive(const std::string_view text, const std::string_view prefix) noexcept
        {
            if (prefix.size() > text.size()) return false;
            for (size_t i{ 0ULL }; i < prefix.size(); ++i)
            {
                if (toLowerAscii(text[i]) != toLowerAscii(prefix[i])) return false;
            }
            return true;
        }

        [[nodiscard]] bool containsCaseInsensitive(const std::string_view text, const std::string_view needle) noexcept
        {
            if (needle.empty()) return true;
            if (needle.size() > text.size()) return false;
            for (size_t i{ 0ULL }; i + needle.size() <= text.size(); ++i)
            {
                if (startsWithCaseInsensitive(text.substr(i, needle.size()), needle)) return true;
            }
            return false;
        }

        [[nodiscard]] uint32_t scoreRevisionId(const std::string_view revisionId, const std::string_view query) noexcept
        {
            if (query.empty() || revisionId.empty()) return 0U;

            const bool revHasHash{ revisionId.front() == '#' };
            const std::string_view bareRev{ revHasHash ? revisionId.substr(1ULL) : revisionId };
            const bool queryHasHash{ query.front() == '#' };
            const std::string_view bareQuery{ queryHasHash ? query.substr(1ULL) : query };

            if (bareQuery.empty()) return (queryHasHash && revHasHash) ? 50U : 0U;

            if (queryHasHash)
            {
                if (revisionId.size() == query.size() && startsWithCaseInsensitive(revisionId, query)) return 1000U;
                if (startsWithCaseInsensitive(revisionId, query)) return 600U;
                return 0U;
            }

            if (bareRev.size() == bareQuery.size() && startsWithCaseInsensitive(bareRev, bareQuery)) return 1000U;
            if (startsWithCaseInsensitive(bareRev, bareQuery)) return 500U;
            if (containsCaseInsensitive(bareRev, bareQuery)) return 200U;
            return 0U;
        }

        [[nodiscard]] std::string summarizeChange(
            const std::string& fileKey,
            const Change& ch,
            const bool isRoot,
            const size_t parentCount)
        {
            if (isRoot) return "[" + fileKey + " (root)]";

            std::string out{};
            if (parentCount > 1ULL || ch.m_action == HistoryAction::Merge)
            {
                out += "merge ";
            }
            else if (ch.m_action != HistoryAction::None)
            {
                out.push_back(static_cast<char>(ch.m_action));
                out.push_back(' ');
            }
            else
            {
                out += "edit ";
            }

            out += "@" + std::to_string(ch.m_begin) +
                   " (-" + std::to_string(ch.m_erasedCount) +
                   "/+" + std::to_string(ch.m_replacement.size()) + ")";
            return out;
        }

        [[nodiscard]] std::string_view boxDrawingGlyph(
            const bool up,
            const bool down,
            const bool left,
            const bool right) noexcept
        {
            const uint8_t mask{ static_cast<uint8_t>(
                (up ? 0x01U : 0x00U) |
                (down ? 0x02U : 0x00U) |
                (left ? 0x04U : 0x00U) |
                (right ? 0x08U : 0x00U)) };

            switch (mask)
            {
                case 0x03U: return "│";
                case 0x0CU: return "─";
                case 0x09U: return "╰";
                case 0x05U: return "╯";
                case 0x0AU: return "╭";
                case 0x06U: return "╮";
                case 0x0BU: return "├";
                case 0x07U: return "┤";
                case 0x0DU: return "┴";
                case 0x0EU: return "┬";
                case 0x0FU: return "┼";
                case 0x01U: return "╵";
                case 0x02U: return "╷";
                case 0x04U: return "╴";
                case 0x08U: return "╶";
                default:    return " ";
            }
        }

        [[nodiscard]] std::string buildNodeRail(
            const std::vector<std::optional<uint64_t>>& lanesOnRow,
            const size_t activeCol,
            const bool isCurrent)
        {
            std::string rail{};
            rail.reserve(lanesOnRow.size() * 4ULL + 2ULL);
            for (size_t c{ 0ULL }; c < lanesOnRow.size(); ++c)
            {
                if (c == activeCol)
                {
                    rail += isCurrent ? "@" : "│";
                }
                else if (lanesOnRow[c].has_value())
                {
                    rail += "│";
                }
                else
                {
                    rail.push_back(' ');
                }
                rail.push_back(' ');
            }
            return rail;
        }

        [[nodiscard]] std::string advanceLanesAndBuildConnector(
            std::vector<std::optional<uint64_t>>& lanes,
            const size_t activeCol,
            const std::vector<uint64_t>& parents)
        {
            const std::vector<std::optional<uint64_t>> lanesOnRow{ lanes };

            lanes[activeCol].reset();
            std::vector<size_t> connectedCols{ activeCol };
            connectedCols.reserve(parents.size() + 1ULL);

            for (size_t i{ 0ULL }; i < parents.size(); ++i)
            {
                const uint64_t pId{ parents[i] };

                std::optional<size_t> existingCol{};
                for (size_t c{ 0ULL }; c < lanes.size(); ++c)
                {
                    if (lanes[c].has_value() && *lanes[c] == pId)
                    {
                        existingCol = c;
                        break;
                    }
                }

                if (existingCol.has_value())
                {
                    connectedCols.push_back(*existingCol);
                    continue;
                }

                if (!lanes[activeCol].has_value())
                {
                    lanes[activeCol] = pId;
                    connectedCols.push_back(activeCol);
                    continue;
                }

                std::optional<size_t> freeSlot{};
                for (size_t c{ activeCol + 1ULL }; c < lanes.size(); ++c)
                {
                    if (!lanes[c].has_value() &&
                        (c >= lanesOnRow.size() || !lanesOnRow[c].has_value()))
                    {
                        freeSlot = c;
                        break;
                    }
                }

                if (freeSlot.has_value())
                {
                    lanes[*freeSlot] = pId;
                    connectedCols.push_back(*freeSlot);
                }
                else
                {
                    lanes.push_back(pId);
                    connectedCols.push_back(lanes.size() - 1ULL);
                }
            }

            while (!lanes.empty() && !lanes.back().has_value())
            {
                lanes.pop_back();
            }

            if (lanes.empty()) return {};

            const auto [minIt, maxIt] = std::minmax_element(connectedCols.begin(), connectedCols.end());
            const size_t minConn{ *minIt };
            const size_t maxConn{ *maxIt };
            const bool hasHoriz{ minConn < maxConn };

            if (!hasHoriz) return {};

            const size_t numCols{ std::max(lanesOnRow.size(), lanes.size()) };
            std::string connector{};
            connector.reserve(numCols * 4ULL);

            for (size_t c{ 0ULL }; c < numCols; ++c)
            {
                const bool up{ c < lanesOnRow.size() && lanesOnRow[c].has_value() };
                const bool down{ c < lanes.size() && lanes[c].has_value() };
                const bool left{ c > minConn && c <= maxConn };
                const bool right{ c >= minConn && c < maxConn };

                connector += boxDrawingGlyph(up, down, left, right);
                if ((c + 1ULL) < numCols)
                {
                    connector += right ? "─" : " ";
                }
            }

            while (!connector.empty() && connector.back() == ' ')
            {
                connector.pop_back();
            }
            return connector;
        }

        // Orders a file's DAG nodes topologically while keeping the active (@) trunk on column 0
        // and grouping each side branch contiguously directly above its fork point.
        [[nodiscard]] std::vector<uint64_t> orderFileNodesForDisplay(
            const HistoryGraph& graph,
            const FileSubtreeState& sub,
            std::unordered_map<uint64_t, std::vector<uint64_t>>& outFilteredParents)
        {
            std::vector<uint64_t> allNodes{};
            std::unordered_set<uint64_t> validSet{};

            for (size_t id{ 1ULL }; id < graph.m_nodes.size(); ++id)
            {
                const uint64_t nodeId{ static_cast<uint64_t>(id) };
                const auto rootId{ graph.fileRootOfNode(nodeId) };
                if (rootId.has_value() && *rootId == sub.m_rootNodeId && !graph.lineageToNode(nodeId).empty())
                {
                    allNodes.push_back(nodeId);
                    validSet.insert(nodeId);
                }
            }

            outFilteredParents.clear();
            if (allNodes.empty()) return {};

            std::unordered_map<uint64_t, std::vector<uint64_t>> childrenMap{};
            std::unordered_map<uint64_t, size_t> remainingChildren{};
            outFilteredParents.reserve(allNodes.size());
            childrenMap.reserve(allNodes.size());
            remainingChildren.reserve(allNodes.size());

            for (const uint64_t id : allNodes)
            {
                std::vector<uint64_t> pFiltered{};
                for (const uint64_t p : graph.parentsOf(id))
                {
                    if (validSet.contains(p)) pFiltered.push_back(p);
                }
                outFilteredParents[id] = std::move(pFiltered);
                childrenMap[id] = {};
                remainingChildren[id] = 0ULL;
            }

            for (const uint64_t id : allNodes)
            {
                for (const uint64_t p : outFilteredParents[id])
                {
                    childrenMap[p].push_back(id);
                    ++remainingChildren[p];
                }
            }

            std::unordered_set<uint64_t> emitted{};
            emitted.reserve(allNodes.size());

            const auto climbToReadyTip = [&](uint64_t cursor, const bool preferGraphChoice) -> uint64_t
            {
                for (size_t guard{ 0ULL }; guard < allNodes.size(); ++guard)
                {
                    if (remainingChildren[cursor] == 0ULL) return cursor;

                    std::optional<uint64_t> nextKid{};
                    if (preferGraphChoice && cursor < graph.m_preferredChild.size() &&
                        graph.m_preferredChild[cursor].has_value())
                    {
                        const uint64_t pref{ *graph.m_preferredChild[cursor] };
                        if (validSet.contains(pref) && !emitted.contains(pref))
                        {
                            nextKid = pref;
                        }
                    }

                    if (!nextKid.has_value())
                    {
                        const auto& kids{ childrenMap[cursor] };
                        for (auto it{ kids.rbegin() }; it != kids.rend(); ++it)
                        {
                            if (!emitted.contains(*it))
                            {
                                nextKid = *it;
                                break;
                            }
                        }
                    }

                    if (!nextKid.has_value()) break;
                    cursor = *nextKid;
                }
                return cursor;
            };

            std::vector<uint64_t> ordered{};
            ordered.reserve(allNodes.size());

            std::optional<uint64_t> nextNode{};
            if (validSet.contains(sub.m_currentNodeId))
            {
                nextNode = climbToReadyTip(sub.m_currentNodeId, true);
            }

            while (ordered.size() < allNodes.size())
            {
                if (!nextNode.has_value() || emitted.contains(*nextNode) || remainingChildren[*nextNode] != 0ULL)
                {
                    nextNode.reset();
                    for (auto it{ allNodes.rbegin() }; it != allNodes.rend(); ++it)
                    {
                        if (!emitted.contains(*it) && remainingChildren[*it] == 0ULL)
                        {
                            nextNode = *it;
                            break;
                        }
                    }
                }

                if (!nextNode.has_value())
                {
                    for (auto it{ allNodes.rbegin() }; it != allNodes.rend(); ++it)
                    {
                        if (!emitted.contains(*it))
                        {
                            nextNode = *it;
                            break;
                        }
                    }
                }

                const uint64_t cur{ *nextNode };
                emitted.insert(cur);
                ordered.push_back(cur);
                nextNode.reset();

                const auto& parents{ outFilteredParents[cur] };
                for (const uint64_t p : parents)
                {
                    if (remainingChildren[p] > 0ULL) --remainingChildren[p];
                }

                for (const uint64_t p : parents)
                {
                    if (!emitted.contains(p) && remainingChildren[p] == 0ULL)
                    {
                        nextNode = p;
                        break;
                    }
                }

                if (!nextNode.has_value() && !parents.empty())
                {
                    const uint64_t primaryP{ parents.front() };
                    if (!emitted.contains(primaryP) && remainingChildren[primaryP] > 0ULL)
                    {
                        nextNode = climbToReadyTip(primaryP, false);
                    }
                }
            }

            return ordered;
        }

        [[nodiscard]] std::string formatDiffPrefixedBlock(const char prefix, const std::string_view text)
        {
            if (text.empty()) return "(none)\n";

            std::string out{};
            out.reserve(text.size() + 4ULL);
            out.push_back(prefix);
            out.push_back(' ');

            for (size_t i{ 0ULL }; i < text.size(); ++i)
            {
                out.push_back(text[i]);
                if (text[i] == '\n' && (i + 1ULL) < text.size())
                {
                    out.push_back(prefix);
                    out.push_back(' ');
                }
            }
            out.push_back('\n');
            return out;
        }
    } // namespace

    uint32_t scoreFuzzyFilename(const std::string_view filename, const std::string_view query) noexcept
    {
        if (query.empty()) return 1U;

        size_t qi{ 0ULL };
        uint32_t score{ 0U };
        uint32_t consecutive{ 0U };

        for (size_t fi{ 0ULL }; fi < filename.size() && qi < query.size(); ++fi)
        {
            if (toLowerAscii(filename[fi]) == toLowerAscii(query[qi]))
            {
                ++qi;
                ++consecutive;
                const bool boundary{
                    fi == 0ULL ||
                    filename[fi - 1ULL] == '/' ||
                    filename[fi - 1ULL] == '_' ||
                    filename[fi - 1ULL] == '.'
                };
                score += 10U + (consecutive * 6U) + (boundary ? 15U : 0U);
            }
            else
            {
                consecutive = 0U;
            }
        }
        return (qi == query.size()) ? score : 0U;
    }

    void populateFromHistoryGraph(
        GraphMenuModel& model,
        const HistoryGraph& graph,
        const std::string& activeFileKey)
    {
        const uint64_t prevCursorId{ model.cursorRow() ? model.cursorRow()->m_nodeId : kNoHistoryNode };

        std::unordered_set<uint64_t> prevSelected{};
        for (const GraphRow& row : model.m_rows)
        {
            if (row.m_selected) prevSelected.insert(row.m_nodeId);
        }

        model.m_backend = GraphBackend::LocalHistory;
        model.m_title = "History Tree";
        model.m_rows.clear();

        const std::string_view query{ model.m_fileFilterQuery };

        // Precompute best change-ID match score per file root in O(N) when filtering
        std::unordered_map<uint64_t, uint32_t> bestRevScoreByRoot{};
        if (!query.empty())
        {
            for (const auto& [_, sub] : graph.m_files)
            {
                const std::string rootRev{ formatStateHashHex(sub.m_currentHash, 8ULL) };
                if (const uint32_t s{ scoreRevisionId(rootRev, query) }; s > 0U)
                {
                    bestRevScoreByRoot[sub.m_rootNodeId] = std::max(bestRevScoreByRoot[sub.m_rootNodeId], s);
                }
            }

            for (size_t id{ 1ULL }; id < graph.m_nodes.size(); ++id)
            {
                const uint64_t nodeId{ static_cast<uint64_t>(id) };
                const std::string revId{ "#" + std::to_string(nodeId) };
                const uint32_t s{ scoreRevisionId(revId, query) };
                if (s == 0U) continue;

                const auto rootId{ graph.fileRootOfNode(nodeId) };
                if (rootId.has_value() && *rootId != nodeId && !graph.lineageToNode(nodeId).empty())
                {
                    bestRevScoreByRoot[*rootId] = std::max(bestRevScoreByRoot[*rootId], s);
                }
            }
        }

        struct RankedFile
        {
            std::string m_key{};
            uint32_t m_score{ 0U };
            bool m_isActive{ false };
            bool m_filterNodesByRev{ false };
        };

        std::vector<RankedFile> matchedFiles{};
        for (const auto& [fileKey, sub] : graph.m_files)
        {
            const uint32_t fileScore{ scoreFuzzyFilename(fileKey, query) };
            if (fileScore > 0U)
            {
                matchedFiles.push_back(RankedFile{ fileKey, fileScore, fileKey == activeFileKey, false });
            }
            else if (const auto it{ bestRevScoreByRoot.find(sub.m_rootNodeId) }; it != bestRevScoreByRoot.end())
            {
                matchedFiles.push_back(RankedFile{ fileKey, it->second, fileKey == activeFileKey, true });
            }
        }

        std::sort(matchedFiles.begin(), matchedFiles.end(), [](const RankedFile& a, const RankedFile& b) {
            if (a.m_score != b.m_score) return a.m_score > b.m_score;
            if (a.m_isActive != b.m_isActive) return a.m_isActive;
            return a.m_key < b.m_key;
        });

        uint32_t bestRevMatchScore{ 0U };
        std::optional<size_t> bestRevMatchRowIdx{};

        std::unordered_map<uint64_t, std::vector<uint64_t>> filteredParents{};
        for (const RankedFile& rf : matchedFiles)
        {
            const FileSubtreeState* sub{ graph.subtreeFor(rf.m_key) };
            if (!sub) continue;

            const std::vector<uint64_t> visibleIds{
                orderFileNodesForDisplay(graph, *sub, filteredParents)
            };

            std::vector<std::optional<uint64_t>> lanes{};
            for (const uint64_t id : visibleIds)
            {
                const bool isCurrent{ id == sub->m_currentNodeId };
                const bool isRoot{ id == sub->m_rootNodeId };
                const std::string revisionId{
                    isRoot ? formatStateHashHex(sub->m_currentHash, 8ULL) : ("#" + std::to_string(id))
                };

                if (rf.m_filterNodesByRev)
                {
                    const uint32_t revScore{ scoreRevisionId(revisionId, query) };
                    if (revScore == 0U) continue;

                    if (revScore > bestRevMatchScore)
                    {
                        bestRevMatchScore = revScore;
                        bestRevMatchRowIdx = model.m_rows.size();
                    }

                    const std::vector<uint64_t>& parents{ filteredParents[id] };
                    GraphRow row{};
                    row.m_nodeId = id;
                    row.m_fileKey = rf.m_key;
                    row.m_revisionId = revisionId;
                    row.m_graphRail = isCurrent ? "@ " : "│ ";
                    row.m_connectorRail.clear();
                    row.m_summary = summarizeChange(rf.m_key, graph.m_nodes[id], isRoot, parents.size());
                    row.m_parents = graph.parentsOf(id);
                    row.m_isCurrent = isCurrent;
                    row.m_isRoot = isRoot;
                    row.m_selected = prevSelected.contains(id);
                    model.m_rows.push_back(std::move(row));
                    continue;
                }

                std::optional<size_t> existingCol{};
                for (size_t c{ 0ULL }; c < lanes.size(); ++c)
                {
                    if (lanes[c].has_value() && *lanes[c] == id)
                    {
                        existingCol = c;
                        break;
                    }
                }

                size_t col{ 0ULL };
                if (existingCol.has_value())
                {
                    col = *existingCol;
                }
                else
                {
                    std::optional<size_t> freeCol{};
                    for (size_t c{ 0ULL }; c < lanes.size(); ++c)
                    {
                        if (!lanes[c].has_value())
                        {
                            freeCol = c;
                            break;
                        }
                    }
                    if (freeCol.has_value())
                    {
                        col = *freeCol;
                        lanes[col] = id;
                    }
                    else
                    {
                        col = lanes.size();
                        lanes.push_back(id);
                    }
                }

                const std::vector<uint64_t>& parents{ filteredParents[id] };

                GraphRow row{};
                row.m_nodeId = id;
                row.m_fileKey = rf.m_key;
                row.m_revisionId = revisionId;
                row.m_graphRail = buildNodeRail(lanes, col, isCurrent);
                row.m_connectorRail = advanceLanesAndBuildConnector(lanes, col, parents);
                row.m_summary = summarizeChange(rf.m_key, graph.m_nodes[id], isRoot, parents.size());
                row.m_parents = graph.parentsOf(id);
                row.m_isCurrent = isCurrent;
                row.m_isRoot = isRoot;
                row.m_selected = prevSelected.contains(id);

                model.m_rows.push_back(std::move(row));
            }
        }

        // Restore cursor: prefer exact/best change-ID match when filtering by ID, otherwise previous vertex or head
        model.m_cursor = 0ULL;
        if (bestRevMatchRowIdx.has_value() && bestRevMatchScore >= 500U)
        {
            model.m_cursor = *bestRevMatchRowIdx;
        }
        else
        {
            uint64_t targetId{ prevCursorId };
            if (targetId == kNoHistoryNode && !activeFileKey.empty())
            {
                targetId = graph.currentNodeOfFile(activeFileKey).value_or(kNoHistoryNode);
            }

            for (size_t i{ 0ULL }; i < model.m_rows.size(); ++i)
            {
                if (model.m_rows[i].m_nodeId == targetId)
                {
                    model.m_cursor = i;
                    break;
                }
            }
        }

        if (const GraphRow* cur{ model.cursorRow() })
        {
            model.m_fileKey = cur->m_fileKey;
        }
        else
        {
            model.m_fileKey = activeFileKey;
        }
    }

    void populateFromJujutsu(
        GraphMenuModel& model,
        const std::vector<JjLogEntry>& entries,
        const std::string_view repoLabel)
    {
        model.m_backend = GraphBackend::Jujutsu;
        model.m_title = "jj log: " + std::string{ repoLabel };
        model.m_fileKey.clear();
        model.m_rows.clear();
        model.m_cursor = 0ULL;
        model.m_anchorA.reset();
        model.m_anchorB.reset();

        for (size_t i{ 0ULL }; i < entries.size(); ++i)
        {
            const JjLogEntry& e{ entries[i] };
            GraphRow row{};
            row.m_nodeId = static_cast<uint64_t>(i);
            row.m_revisionId = e.m_changeId;
            row.m_graphRail = e.m_isWorkingCopy ? "@ " : "o ";
            row.m_summary = e.m_commitId + " " + e.m_description;
            row.m_isCurrent = e.m_isWorkingCopy;
            row.m_isRoot = (i + 1ULL == entries.size());
            model.m_rows.push_back(std::move(row));
            if (e.m_isWorkingCopy) model.m_cursor = i;
        }
    }

    GraphMenuActionRequest handleGraphMenuKey(GraphMenuModel& model, const char key) noexcept
    {
        GraphMenuActionRequest req{};
        if (key == '\x1b' || key == 'q')
        {
            req.m_op = GraphOp::Close;
            return req;
        }

        if (key == 'd')
        {
            model.m_showDiffPreview = !model.m_showDiffPreview;
            req.m_op = GraphOp::TogglePreviewMode;
            return req;
        }

        if (model.m_rows.empty()) return req;

        switch (key)
        {
            case 'j':
                if (model.m_cursor + 1ULL < model.m_rows.size()) ++model.m_cursor;
                model.m_fileKey = model.m_rows[model.m_cursor].m_fileKey;
                return req;
            case 'k':
                if (model.m_cursor > 0ULL) --model.m_cursor;
                model.m_fileKey = model.m_rows[model.m_cursor].m_fileKey;
                return req;
            case ' ':
                model.m_rows[model.m_cursor].m_selected = !model.m_rows[model.m_cursor].m_selected;
                return req;
            case 'a':
                model.m_anchorA = model.m_rows[model.m_cursor].m_nodeId;
                return req;
            case 'b':
                model.m_anchorB = model.m_rows[model.m_cursor].m_nodeId;
                return req;
            case 'c':
                model.m_anchorA.reset();
                model.m_anchorB.reset();
                for (GraphRow& row : model.m_rows) row.m_selected = false;
                return req;
            case '\n':
            case '\r':
                req.m_op = GraphOp::Rewind;
                break;
            case 'r':
                req.m_op = GraphOp::Replay;
                break;
            case 'm':
                req.m_op = GraphOp::Merge;
                break;
            case 's':
                req.m_op = GraphOp::Split;
                break;
            default:
                return req;
        }

        const GraphRow& cur{ model.m_rows[model.m_cursor] };
        req.m_fileKey = cur.m_fileKey;
        req.m_cursorNodeId = cur.m_nodeId;
        req.m_anchorA = model.m_anchorA;
        req.m_anchorB = model.m_anchorB;

        for (auto it{ model.m_rows.rbegin() }; it != model.m_rows.rend(); ++it)
        {
            if (it->m_selected && it->m_fileKey == cur.m_fileKey)
            {
                req.m_selectedNodeIds.push_back(it->m_nodeId);
            }
        }
        return req;
    }

    std::optional<std::string> executeHistoryGraphAction(
        GraphMenuModel& model,
        HistoryGraph& graph,
        const GraphMenuActionRequest& req,
        const std::string_view currentBufferText)
    {
        if (req.m_op == GraphOp::None || req.m_op == GraphOp::Close || req.m_op == GraphOp::TogglePreviewMode)
        {
            return std::nullopt;
        }

        const std::string& fileKey{ req.m_fileKey.empty() ? model.m_fileKey : req.m_fileKey };
        if (!graph.subtreeFor(fileKey))
        {
            model.m_statusMessage = "Unknown file subtree.";
            return std::nullopt;
        }

        const DriftStatus drift{ graph.verifyOrDiscardExternalChanges(fileKey, currentBufferText) };
        if (drift == DriftStatus::ExternalChangeDiscarded)
        {
            model.m_statusMessage = "External file change detected: history discarded.";
            populateFromHistoryGraph(model, graph, fileKey);
            return std::nullopt;
        }

        std::optional<std::string> updatedText{ std::nullopt };

        switch (req.m_op)
        {
            case GraphOp::Rewind:
            {
                updatedText = graph.checkoutNode(fileKey, req.m_cursorNodeId, currentBufferText);
                model.m_statusMessage = updatedText.has_value()
                    ? ("Rewound " + fileKey + " to #" + std::to_string(req.m_cursorNodeId))
                    : "Rewind failed: lineage invalid.";
                break;
            }
            case GraphOp::Replay:
            case GraphOp::Merge:
            case GraphOp::Split:
                model.m_statusMessage = "Operation not supported in per-file history mode.";
                break;
            default:
                break;
        }

        if (updatedText.has_value())
        {
            model.m_anchorA.reset();
            model.m_anchorB.reset();
            for (GraphRow& row : model.m_rows) row.m_selected = false;
            populateFromHistoryGraph(model, graph, fileKey);
        }
        return updatedText;
    }

    std::string buildHistoryPreviewText(const GraphMenuModel& model, const HistoryGraph& graph)
    {
        const GraphRow* row{ model.cursorRow() };
        if (!row) return "(no history entry matches filter)";

        if (row->m_nodeId >= graph.m_nodes.size())
        {
            return "(invalid history node)";
        }

        if (row->m_isRoot)
        {
            return "File: " + row->m_fileKey + " (initial state)\n";
        }

        const Change& ch{ graph.m_nodes[row->m_nodeId] };

        std::string preview{};
        preview += "File: " + row->m_fileKey + " | Node #" + std::to_string(row->m_nodeId) +
                   " [" + row->m_revisionId + "]\n";
        preview += "Offset: " + std::to_string(ch.m_begin) +
                   " (-" + std::to_string(ch.m_erasedCount) +
                   "/+" + std::to_string(ch.m_replacement.size()) + ")\n";
        preview += "=== Removed ===\n" + formatDiffPrefixedBlock('-', ch.m_beforeText);
        preview += "=== Added ===\n" + formatDiffPrefixedBlock('+', ch.m_replacement);
        return preview;
    }
}
