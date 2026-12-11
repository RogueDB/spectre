#ifndef MENUS_GRAPH_DAG_H
#define MENUS_GRAPH_DAG_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "protocol/types.h"

namespace rogue
{
    struct DagNodeRecord
    {
        uint64_t m_nodeId{ 0ULL };
        uint64_t m_preferredChildId{ 0ULL };
        bool m_hasPreferredChild{ false };
        std::string m_revisionId{};

        std::string m_summary{};
        std::vector<uint64_t> m_parents{};
    };

    struct DagSubtreeRecord
    {
        std::string m_fileKey{};
        uint64_t m_rootNodeId{ 0ULL };
        uint64_t m_currentNodeId{ 0ULL };
        std::vector<DagNodeRecord> m_nodes{};
    };

    struct JjRevisionRecord
    {
        std::string m_changeId{};
        std::string m_commitId{};
        std::string m_description{};
        bool m_isWorkingCopy{ false };
    };

    struct RankedDagSubtree
    {
        size_t m_subtreeIndex{ 0ULL };
        uint32_t m_score{ 0U };
        bool m_isActive{ false };
        bool m_filterNodesByRev{ false };
    };

    struct DagProjectionOutput
    {
        std::vector<AsyncGraphRow> m_rows{};
        size_t m_preferredCursorIndex{ 0ULL };
        bool m_hasPreferredCursor{ false };
    };

    // Pure string & fuzzy scoring leaves (zero anonymous functions)
    [[nodiscard]] char toLowerDagAscii(char c) noexcept;
    [[nodiscard]] bool startsWithDagCaseInsensitive(std::string_view text, std::string_view prefix) noexcept;
    [[nodiscard]] uint32_t scoreFuzzyFilename(std::string_view filename, std::string_view query) noexcept;
    [[nodiscard]] uint32_t scoreRevisionId(std::string_view revisionId, std::string_view query) noexcept;

    [[nodiscard]] bool compareRankedDagSubtree(const RankedDagSubtree& a, const RankedDagSubtree& b) noexcept;

    // Box-drawing & topological ordering leaves
    [[nodiscard]] std::string_view dagBoxDrawingGlyph(bool up, bool down, bool left, bool right) noexcept;
    [[nodiscard]] std::string buildDagNodeRail(
        const std::vector<std::optional<uint64_t>>& lanesOnRow,
        size_t activeCol,
        bool isCurrent);

    [[nodiscard]] std::string advanceDagLanesAndBuildConnector(
        std::vector<std::optional<uint64_t>>& lanes,
        size_t activeCol,
        const std::vector<uint64_t>& parents);

    [[nodiscard]] uint64_t climbToReadyDagTip(
        uint64_t cursor,
        bool preferChoice,
        size_t maxSteps,
        const std::unordered_set<uint64_t>& validSet,
        const std::unordered_set<uint64_t>& emitted,
        const std::unordered_map<uint64_t, uint64_t>& preferredChild,
        const std::unordered_map<uint64_t, std::vector<uint64_t>>& childrenMap,
        const std::unordered_map<uint64_t, size_t>& remainingChildren);
    [[nodiscard]] std::vector<uint64_t> orderSubtreeNodesTopologically(const DagSubtreeRecord& sub, std::unordered_map<uint64_t, std::vector<uint64_t>>& outFilteredParents);

    // Top-level DAG row & diff builders (callable off-thread inside Storage/Jj workers)
    [[nodiscard]] DagProjectionOutput projectHistoryDagRows(
        std::span<const DagSubtreeRecord> subtrees,
        std::string_view activeFileKey,
        std::string_view filterQuery);

    [[nodiscard]] DagProjectionOutput projectJujutsuLogRows(std::span<const JjRevisionRecord> entries);
    [[nodiscard]] std::string formatDiffPrefixedBlock(char prefix, std::string_view text);
    [[nodiscard]] std::string formatHistoryChangeDiffPreview(
        std::string_view fileKey,
        uint64_t nodeId,
        std::string_view revisionId,
        bool isRoot,
        size_t beginOffset,
        std::string_view beforeText,
        std::string_view replacementText);
}

#endif // MENUS_GRAPH_DAG_H