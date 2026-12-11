#include "menus/graph_dag.h"

#include <algorithm>
#include <utility>

namespace rogue
{
    char toLowerDagAscii(const char c) noexcept
    {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
    }

    bool startsWithDagCaseInsensitive(const std::string_view text, const std::string_view prefix) noexcept
    {
        if(prefix.size() > text.size()) return false;

        for(size_t i{ 0ULL }; i < prefix.size(); ++i)
        {
            if(toLowerDagAscii(text[i]) != toLowerDagAscii(prefix[i])) return false;
        }

        return true;
    }

    uint32_t scoreFuzzyFilename(const std::string_view filename, const std::string_view query) noexcept
    {
        if(query.empty()) return 1U;

        size_t qi{ 0ULL };
        uint32_t score{ 0U };
        uint32_t consecutive{ 0U };

        for(size_t fi{ 0ULL }; fi < filename.size() && qi < query.size(); ++fi)
        {
            if(toLowerDagAscii(filename[fi]) == toLowerDagAscii(query[qi]))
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

    uint32_t scoreRevisionId(const std::string_view revisionId, const std::string_view query) noexcept
    {
        if(query.empty() || revisionId.empty()) return 0U;

        const bool revHasHash{ revisionId.front() == '#' };
        const std::string_view bareRev{ revHasHash ? revisionId.substr(1ULL) : revisionId };
        const bool queryHasHash{ query.front() == '#' };
        const std::string_view bareQuery{ queryHasHash ? query.substr(1ULL) : query };

        if(bareQuery.empty()) return (queryHasHash && revHasHash) ? 50U : 0U;

        if(queryHasHash)
        {
            if(revisionId.size() == query.size() && startsWithDagCaseInsensitive(revisionId, query)) return 1000U;

            if(startsWithDagCaseInsensitive(revisionId, query)) return 600U;

            return 0U;
        }

        if(bareRev.size() == bareQuery.size() && startsWithDagCaseInsensitive(bareRev, bareQuery)) return 1000U;

        if(startsWithDagCaseInsensitive(bareRev, bareQuery)) return 500U;

        if(bareQuery.size() <= bareRev.size())
        {
            for(size_t i{ 0ULL }; (i + bareQuery.size()) <= bareRev.size(); ++i)
            {
                if(startsWithDagCaseInsensitive(bareRev.substr(i, bareQuery.size()), bareQuery))
                {
                    return 200U;
                }
            }
        }

        return 0U;
    }

    bool compareRankedDagSubtree(const RankedDagSubtree& a, const RankedDagSubtree& b) noexcept
    {
        if(a.m_score != b.m_score) return a.m_score > b.m_score;

        if(a.m_isActive != b.m_isActive) return a.m_isActive;

        return a.m_subtreeIndex < b.m_subtreeIndex;
    }

    std::string_view dagBoxDrawingGlyph(const bool up, const bool down, const bool left, const bool right) noexcept
    {
        const uint8_t mask{ static_cast<uint8_t>((up ? 0x01U : 0x00U) | (down ? 0x02U : 0x00U) | (left ? 0x04U : 0x00U) | (right ? 0x08U : 0x00U)) };

        switch(mask)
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

    std::string buildDagNodeRail(
        const std::vector<std::optional<uint64_t>>& lanesOnRow,
        const size_t activeCol,
        const bool isCurrent)
    {
        std::string rail{};
        rail.reserve(lanesOnRow.size() * 4ULL + 2ULL);
        for(size_t c{ 0ULL }; c < lanesOnRow.size(); ++c)
        {
            if(c == activeCol)
            {
                rail += isCurrent ? "@" : "│";
            }
            else if(lanesOnRow[c].has_value())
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

    std::string advanceDagLanesAndBuildConnector(
        std::vector<std::optional<uint64_t>>& lanes,
        const size_t activeCol,
        const std::vector<uint64_t>& parents)
    {
        const std::vector<std::optional<uint64_t>> lanesOnRow{ lanes };

        lanes[activeCol].reset();
        std::vector<size_t> connectedCols{ activeCol };
        connectedCols.reserve(parents.size() + 1ULL);

        for (const uint64_t pId : parents)
        {
            std::optional<size_t> existingCol{};
            for(size_t c{ 0ULL }; c < lanes.size(); ++c)
            {
                if(lanes[c].has_value() && *lanes[c] == pId)
                {
                    existingCol = c;
                    break;
                }
            }

            if(existingCol.has_value())
            {
                connectedCols.push_back(*existingCol);
                continue;
            }

            if(!lanes[activeCol].has_value())
            {
                lanes[activeCol] = pId;
                connectedCols.push_back(activeCol);
                continue;
            }

            std::optional<size_t> freeSlot{};
            for(size_t c{ activeCol + 1ULL }; c < lanes.size(); ++c)
            {
                if(!lanes[c].has_value() && (c >= lanesOnRow.size() || !lanesOnRow[c].has_value()))
                {
                    freeSlot = c;
                    break;
                }
            }

            if(freeSlot.has_value())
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

        while(!lanes.empty() && !lanes.back().has_value())
        {
            lanes.pop_back();
        }

        if(lanes.empty()) return {};

        const auto [minIt, maxIt]{ std::minmax_element(connectedCols.begin(), connectedCols.end()) };
        const size_t minConn{ *minIt };
        const size_t maxConn{ *maxIt };
        if(minConn >= maxConn) return {};

        const size_t numCols{ std::max(lanesOnRow.size(), lanes.size()) };
        std::string connector{};
        connector.reserve(numCols * 4ULL);

        for(size_t c{ 0ULL }; c < numCols; ++c)
        {
            const bool up{ c < lanesOnRow.size() && lanesOnRow[c].has_value() };
            const bool down{ c < lanes.size() && lanes[c].has_value() };
            const bool left{ c > minConn && c <= maxConn };
            const bool right{ c >= minConn && c < maxConn };

            connector += dagBoxDrawingGlyph(up, down, left, right);
            if((c + 1ULL) < numCols)
            {
                connector += right ? "─" : " ";
            }
        }

        while(!connector.empty() && connector.back() == ' ')
        {
            connector.pop_back();
        }

        return connector;
    }

    uint64_t climbToReadyDagTip(
        uint64_t cursor,
        const bool preferChoice,
        const size_t maxSteps,
        const std::unordered_set<uint64_t>& validSet,
        const std::unordered_set<uint64_t>& emitted,
        const std::unordered_map<uint64_t, uint64_t>& preferredChild,
        const std::unordered_map<uint64_t, std::vector<uint64_t>>& childrenMap,
        const std::unordered_map<uint64_t, size_t>& remainingChildren)
    {
        for(size_t guard{ 0ULL }; guard < maxSteps; ++guard)
        {
            const auto remIt{ remainingChildren.find(cursor) };
            if(remIt == remainingChildren.end() || remIt->second == 0ULL)
            {
                return cursor;
            }

            std::optional<uint64_t> nextKid{};
            if(preferChoice)
            {
                const auto prefIt{ preferredChild.find(cursor) };
                if(prefIt != preferredChild.end()
                    && validSet.contains(prefIt->second)
                    && !emitted.contains(prefIt->second))
                {
                    nextKid = prefIt->second;
                }
            }

            if(!nextKid.has_value())
            {
                const auto kidsIt{ childrenMap.find(cursor) };
                if(kidsIt != childrenMap.end())
                {
                    for(auto it{ kidsIt->second.rbegin() }; it != kidsIt->second.rend(); ++it)
                    {
                        if(!emitted.contains(*it))
                        {
                            nextKid = *it;
                            break;
                        }
                    }
                }
            }

            if(!nextKid.has_value()) break;

            cursor = *nextKid;
        }
        return cursor;
    }

    std::vector<uint64_t> orderSubtreeNodesTopologically(const DagSubtreeRecord& sub, std::unordered_map<uint64_t, std::vector<uint64_t>>& outFilteredParents)
    {
        outFilteredParents.clear();
        if(sub.m_nodes.empty()) return {};

        std::vector<uint64_t> allIds{};
        std::unordered_set<uint64_t> validSet{};
        std::unordered_map<uint64_t, uint64_t> preferredChild{};
        allIds.reserve(sub.m_nodes.size());

        validSet.reserve(sub.m_nodes.size());

        for (const DagNodeRecord& n : sub.m_nodes)
        {
            allIds.push_back(n.m_nodeId);
            validSet.insert(n.m_nodeId);
            if(n.m_hasPreferredChild)
            {
                preferredChild[n.m_nodeId] = n.m_preferredChildId;
            }
        }

        std::unordered_map<uint64_t, std::vector<uint64_t>> childrenMap{};
        std::unordered_map<uint64_t, size_t> remainingChildren{};

        for (const DagNodeRecord& n : sub.m_nodes)
        {
            std::vector<uint64_t> pFiltered{};
            for (const uint64_t p : n.m_parents)
            {
                if(validSet.contains(p)) pFiltered.push_back(p);
            }

            outFilteredParents[n.m_nodeId] = std::move(pFiltered);
            childrenMap[n.m_nodeId] = {};
            remainingChildren[n.m_nodeId] = 0ULL;
        }

        for (const uint64_t id : allIds)
        {
            for (const uint64_t p : outFilteredParents[id])
            {
                childrenMap[p].push_back(id);
                ++remainingChildren[p];
            }
        }

        std::unordered_set<uint64_t> emitted{};
        std::vector<uint64_t> ordered{};
        emitted.reserve(allIds.size());
        ordered.reserve(allIds.size());

        std::optional<uint64_t> nextNode{};
        if(validSet.contains(sub.m_currentNodeId))
        {
            nextNode = climbToReadyDagTip(
                sub.m_currentNodeId,
                true,
                allIds.size(),
                validSet,
                emitted,
                preferredChild,
                childrenMap,
                remainingChildren);
        }

        while(ordered.size() < allIds.size())
        {
            if(!nextNode.has_value() || emitted.contains(*nextNode) || remainingChildren[*nextNode] != 0ULL)
            {
                nextNode.reset();
                for(auto it{ allIds.rbegin() }; it != allIds.rend(); ++it)
                {
                    if(!emitted.contains(*it) && remainingChildren[*it] == 0ULL)
                    {
                        nextNode = *it;
                        break;
                    }
                }
            }

            if(!nextNode.has_value())
            {
                for(auto it{ allIds.rbegin() }; it != allIds.rend(); ++it)
                {
                    if(!emitted.contains(*it))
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

            const std::vector<uint64_t>& parents{ outFilteredParents[cur] };
            for (const uint64_t p : parents)
            {
                if(remainingChildren[p] > 0ULL) --remainingChildren[p];
            }

            for (const uint64_t p : parents)
            {
                if(!emitted.contains(p) && remainingChildren[p] == 0ULL)
                {
                    nextNode = p;
                    break;
                }
            }
            if(!nextNode.has_value() && !parents.empty())
            {
                const uint64_t primaryP{ parents.front() };
                if(!emitted.contains(primaryP) && remainingChildren[primaryP] > 0ULL)
                {
                    nextNode = climbToReadyDagTip(
                        primaryP,
                        false,
                        allIds.size(),
                        validSet,
                        emitted,
                        preferredChild,
                        childrenMap,
                        remainingChildren);
                }
            }
        }
        return ordered;
    }

    DagProjectionOutput projectHistoryDagRows(
        const std::span<const DagSubtreeRecord> subtrees,
        const std::string_view activeFileKey,
        const std::string_view filterQuery)
    {
        DagProjectionOutput out{};
        std::vector<RankedDagSubtree> matched{};
        matched.reserve(subtrees.size());

        for(size_t idx{ 0ULL }; idx < subtrees.size(); ++idx)
        {
            const DagSubtreeRecord& sub{ subtrees[idx] };
            const uint32_t fileScore{ scoreFuzzyFilename(sub.m_fileKey, filterQuery) };
            if(fileScore > 0U)
            {
                matched.push_back(RankedDagSubtree{ idx, fileScore, sub.m_fileKey == activeFileKey, false });
                continue;
            }

            if(!filterQuery.empty())
            {
                uint32_t bestRev{ 0U };
                for (const DagNodeRecord& n : sub.m_nodes)
                {
                    bestRev = std::max(bestRev, scoreRevisionId(n.m_revisionId, filterQuery));
                }

                if(bestRev > 0U)
                {
                    matched.push_back(RankedDagSubtree{ idx, bestRev, sub.m_fileKey == activeFileKey, true });
                }
            }
        }

        std::sort(matched.begin(), matched.end(), &compareRankedDagSubtree);

        uint32_t bestRevMatchScore{ 0U };
        std::optional<size_t> bestRevRowIdx{};
        std::optional<size_t> activeCurrentRowIdx{};

        std::unordered_map<uint64_t, std::vector<uint64_t>> filteredParents{};
        for (const RankedDagSubtree& rf : matched)
        {
            const DagSubtreeRecord& sub{ subtrees[rf.m_subtreeIndex] };
            std::unordered_map<uint64_t, const DagNodeRecord*> nodeById{};
            nodeById.reserve(sub.m_nodes.size());
            for (const DagNodeRecord& n : sub.m_nodes)
            {
                nodeById[n.m_nodeId] = &n;
            }

            const std::vector<uint64_t> visibleIds{ orderSubtreeNodesTopologically(sub, filteredParents) };
            std::vector<std::optional<uint64_t>> lanes{};

            for (const uint64_t id : visibleIds)
            {
                const auto nodeIt{ nodeById.find(id) };
                if(nodeIt == nodeById.end()) continue;

                const DagNodeRecord& rec{ *nodeIt->second };

                const bool isCurrent{ id == sub.m_currentNodeId };
                const bool isRoot{ id == sub.m_rootNodeId };

                if(rf.m_filterNodesByRev)
                {
                    const uint32_t revScore{ scoreRevisionId(rec.m_revisionId, filterQuery) };
                    if(revScore == 0U) continue;

                    if(revScore > bestRevMatchScore)
                    {
                        bestRevMatchScore = revScore;
                        bestRevRowIdx = out.m_rows.size();
                    }

                    out.m_rows.push_back(AsyncGraphRow{ .m_nodeId = id, .m_fileKey = sub.m_fileKey, .m_revisionId = rec.m_revisionId, .m_graphRail = isCurrent ? "@ " : "│ ", .m_connectorRail = {}, .m_summary = rec.m_summary, .m_parents = rec.m_parents, .m_isCurrent = isCurrent, .m_isRoot = isRoot });
                    continue;
                }

                std::optional<size_t> existingCol{};
                for(size_t c{ 0ULL }; c < lanes.size(); ++c)
                {
                    if(lanes[c].has_value() && *lanes[c] == id)
                    {
                        existingCol = c;
                        break;
                    }
                }

                size_t col{ 0ULL };
                if(existingCol.has_value())
                {
                    col = *existingCol;
                }
                else
                {
                    std::optional<size_t> freeCol{};
                    for(size_t c{ 0ULL }; c < lanes.size(); ++c)
                    {
                        if(!lanes[c].has_value())
                        {
                            freeCol = c;
                            break;
                        }
                    }
                    if(freeCol.has_value())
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

                if(rf.m_isActive && isCurrent && !activeCurrentRowIdx.has_value())
                {
                    activeCurrentRowIdx = out.m_rows.size();
                }

                out.m_rows.push_back(AsyncGraphRow{ .m_nodeId = id, .m_fileKey = sub.m_fileKey, .m_revisionId = rec.m_revisionId, .m_graphRail = buildDagNodeRail(
                    lanes,
                    col,
                    isCurrent), .m_connectorRail = advanceDagLanesAndBuildConnector(
                    lanes,
                    col,
                    filteredParents[id]), .m_summary = rec.m_summary, .m_parents = rec.m_parents, .m_isCurrent = isCurrent, .m_isRoot = isRoot });
            }
        }

        if(bestRevRowIdx.has_value() && bestRevMatchScore >= 500U)
        {
            out.m_preferredCursorIndex = *bestRevRowIdx;
            out.m_hasPreferredCursor = true;
        }
        else if(activeCurrentRowIdx.has_value())
        {
            out.m_preferredCursorIndex = *activeCurrentRowIdx;
            out.m_hasPreferredCursor = true;
        }

        return out;
    }

    DagProjectionOutput projectJujutsuLogRows(const std::span<const JjRevisionRecord> entries)
    {
        DagProjectionOutput out{};
        out.m_rows.reserve(entries.size());

        for(size_t i{ 0ULL }; i < entries.size(); ++i)
        {
            const JjRevisionRecord& e{ entries[i] };
            if(e.m_isWorkingCopy && !out.m_hasPreferredCursor)
            {
                out.m_preferredCursorIndex = i;
                out.m_hasPreferredCursor = true;
            }

            out.m_rows.push_back(AsyncGraphRow{ .m_nodeId = static_cast<uint64_t>(i), .m_revisionId = e.m_changeId, .m_graphRail = e.m_isWorkingCopy ? "@ " : "o ", .m_summary = e.m_commitId + " " + e.m_description, .m_isCurrent = e.m_isWorkingCopy, .m_isRoot = ((i + 1ULL) == entries.size()) });
        }
        return out;
    }

    std::string formatDiffPrefixedBlock(const char prefix, const std::string_view text)
    {
        if(text.empty()) return "(none)\n";

        std::string out{};
        out.reserve(text.size() + 4ULL);
        out.push_back(prefix);
        out.push_back(' ');

        for(size_t i{ 0ULL }; i < text.size(); ++i)
        {
            out.push_back(text[i]);
            if(text[i] == '\n' && (i + 1ULL) < text.size())
            {
                out.push_back(prefix);
                out.push_back(' ');
            }
        }
        out.push_back('\n');

        return out;
    }

    std::string formatHistoryChangeDiffPreview(
        const std::string_view fileKey,
        const uint64_t nodeId,
        const std::string_view revisionId,
        const bool isRoot,
        const size_t beginOffset,
        const std::string_view beforeText,
        const std::string_view replacementText)
    {
        if(isRoot)
        {
            return "File: " + std::string{ fileKey } + " (initial state)\n";
        }

        std::string preview{};
        preview += "File: " + std::string{ fileKey } + " | Node #" + std::to_string(nodeId) +
                   " [" + std::string{ revisionId } + "]\n";
        preview += "Offset: " + std::to_string(beginOffset) +
                   " (-" + std::to_string(beforeText.size()) +
                   "/+" + std::to_string(replacementText.size()) + ")\n";

        preview += "=== Removed ===\n" + formatDiffPrefixedBlock('-', beforeText);
        preview += "=== Added ===\n" + formatDiffPrefixedBlock('+', replacementText);
        return preview;
    }
}