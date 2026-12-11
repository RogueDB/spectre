#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "menus/graph_dag.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        DagNodeRecord makeDagNode(
            const uint64_t nodeId,
            std::string revId,
            std::string summary,
            std::vector<uint64_t> parents = {},
            const bool hasPrefChild = false,
            const uint64_t prefChildId = 0ULL)
        {
            DagNodeRecord n{};
            n.m_nodeId = nodeId;
            n.m_preferredChildId = prefChildId;
            n.m_hasPreferredChild = hasPrefChild;
            n.m_revisionId = std::move(revId);
            n.m_summary = std::move(summary);
            n.m_parents = std::move(parents);
            return n;
        }
    }

    // =========================================================================
    // 1. Pure String, Fuzzy Scoring & Subtree Ranking Leaves
    // =========================================================================

    TEST(GraphDagTest, AsciiCaseAndPrefixLeaves)
    {
        // Min / max char values & ASCII boundaries
        EXPECT_EQ(toLowerDagAscii('\0'), '\0');
        EXPECT_EQ(toLowerDagAscii('@'), '@');
        EXPECT_EQ(toLowerDagAscii('A'), 'a');
        EXPECT_EQ(toLowerDagAscii('Z'), 'z');
        EXPECT_EQ(toLowerDagAscii('['), '[');
        EXPECT_EQ(toLowerDagAscii('a'), 'a');
        EXPECT_EQ(toLowerDagAscii('z'), 'z');
        EXPECT_EQ(toLowerDagAscii('9'), '9');
        EXPECT_EQ(toLowerDagAscii(static_cast<char>(0xFF)), static_cast<char>(0xFF));

        // startsWithDagCaseInsensitive: empty, exact, shorter, longer, mismatch
        EXPECT_TRUE(startsWithDagCaseInsensitive("", ""));
        EXPECT_TRUE(startsWithDagCaseInsensitive("AbCdEf", ""));
        EXPECT_FALSE(startsWithDagCaseInsensitive("", "a"));
        EXPECT_FALSE(startsWithDagCaseInsensitive("ab", "abc"));
        EXPECT_TRUE(startsWithDagCaseInsensitive("AbCdEf", "abcd"));
        EXPECT_TRUE(startsWithDagCaseInsensitive("AbCdEf", "ABCDEF"));
        EXPECT_FALSE(startsWithDagCaseInsensitive("AbCdEf", "abx"));
    }

    TEST(GraphDagTest, ScoreFuzzyFilenameAndRevisionId)
    {
        // Filename scoring: empty query vs empty filename vs exact/prefix/subsequence/no-match
        EXPECT_EQ(scoreFuzzyFilename("", "a"), 0U);
        const uint32_t exactScore{ scoreFuzzyFilename("src/graph_dag.cpp", "src/graph_dag.cpp") };
        const uint32_t basePrefixScore{ scoreFuzzyFilename("src/graph_dag.cpp", "graph") };
        const uint32_t subseqScore{ scoreFuzzyFilename("src/graph_dag.cpp", "gdc") };
        const uint32_t missScore{ scoreFuzzyFilename("src/graph_dag.cpp", "zzz") };

        EXPECT_GT(exactScore, 0U);
        EXPECT_GT(basePrefixScore, 0U);
        EXPECT_GT(subseqScore, 0U);
        EXPECT_GE(exactScore, subseqScore);
        EXPECT_EQ(missScore, 0U);

        // Case insensitivity
        EXPECT_GT(scoreFuzzyFilename("Menus/GraphDag.h", "graphdag"), 0U);

        // Revision ID scoring: empty, prefix match, exact match, non-matching
        EXPECT_EQ(scoreRevisionId("", "abc"), 0U);
        const uint32_t revExact{ scoreRevisionId("kxyz1234", "kxyz1234") };
        const uint32_t revPrefix{ scoreRevisionId("kxyz1234", "KXYZ") };
        const uint32_t revMiss{ scoreRevisionId("kxyz1234", "9999") };

        EXPECT_GT(revExact, 0U);
        EXPECT_GT(revPrefix, 0U);
        EXPECT_GE(revExact, revPrefix);
        EXPECT_EQ(revMiss, 0U);
    }

    TEST(GraphDagTest, CompareRankedDagSubtreeStrictWeakOrdering)
    {
        const RankedDagSubtree inactiveVeryHigh{ 0ULL, 500U, false, false };
        const RankedDagSubtree activeTieScore{ 2ULL, 200U, true, false };
        const RankedDagSubtree inactiveMidIdx1{ 1ULL, 200U, false, false };
        const RankedDagSubtree inactiveMidIdx3{ 3ULL, 200U, false, true };
        const RankedDagSubtree inactiveLow{ 0ULL, 50U, false, false };

        // Irreflexivity
        EXPECT_FALSE(compareRankedDagSubtree(activeTieScore, activeTieScore));
        EXPECT_FALSE(compareRankedDagSubtree(inactiveMidIdx1, inactiveMidIdx1));

        // Higher score sorts first regardless of m_isActive
        EXPECT_TRUE(compareRankedDagSubtree(inactiveVeryHigh, activeTieScore));
        EXPECT_FALSE(compareRankedDagSubtree(activeTieScore, inactiveVeryHigh));

        // Equal score: active subtree sorts ahead of inactive
        EXPECT_TRUE(compareRankedDagSubtree(activeTieScore, inactiveMidIdx1));
        EXPECT_FALSE(compareRankedDagSubtree(inactiveMidIdx1, activeTieScore));

        // Equal score and equal active flag: lower subtreeIndex sorts first
        EXPECT_TRUE(compareRankedDagSubtree(inactiveMidIdx1, inactiveMidIdx3));
        EXPECT_FALSE(compareRankedDagSubtree(inactiveMidIdx3, inactiveMidIdx1));

        // Higher score sorts ahead of lower score
        EXPECT_TRUE(compareRankedDagSubtree(inactiveMidIdx3, inactiveLow));
        EXPECT_FALSE(compareRankedDagSubtree(inactiveLow, inactiveMidIdx3));
    }

    // =========================================================================
    // 2. Box-Drawing & Lane Advancement Leaves
    // =========================================================================

    TEST(GraphDagTest, DagBoxDrawingGlyphAll16Combinations)
    {
        // Exhaustively exercise all 16 (up, down, left, right) boolean branches
        for(uint32_t mask{ 0U }; mask < 16U; ++mask)
        {
            const bool up{ (mask & 1U) != 0U };
            const bool down{ (mask & 2U) != 0U };
            const bool left{ (mask & 4U) != 0U };
            const bool right{ (mask & 8U) != 0U };

            const std::string_view glyph{ dagBoxDrawingGlyph(up, down, left, right) };
            EXPECT_FALSE(glyph.empty()) << "mask=" << mask;
        }

        // Distinct directional glyphs
        EXPECT_NE(dagBoxDrawingGlyph(false, false, false, false), dagBoxDrawingGlyph(true, true, false, false));
        EXPECT_NE(dagBoxDrawingGlyph(true, true, false, false), dagBoxDrawingGlyph(false, false, true, true));
        EXPECT_NE(dagBoxDrawingGlyph(true, true, true, false), dagBoxDrawingGlyph(true, true, false, true));
    }

    TEST(GraphDagTest, BuildDagNodeRailAndAdvanceLanes)
    {
        // Empty lanes / out-of-bounds activeCol handled safely
        const std::vector<std::optional<uint64_t>> emptyLanes{};
        const std::string emptyRail{ buildDagNodeRail(emptyLanes, 0ULL, false) };
        (void)emptyRail;

        // Multi-lane row: active vs current vs empty slot vs pass-through lane
        const std::vector<std::optional<uint64_t>> rowLanes{
            std::optional<uint64_t>{ 10ULL },
            std::nullopt,
            std::optional<uint64_t>{ 20ULL }
        };
        const std::string normalRail{ buildDagNodeRail(rowLanes, 0ULL, false) };
        const std::string currentRail{ buildDagNodeRail(rowLanes, 0ULL, true) };
        EXPECT_FALSE(normalRail.empty());
        EXPECT_FALSE(currentRail.empty());
        EXPECT_NE(normalRail, currentRail);

        // 1) Root node (0 parents): clears active lane
        {
            std::vector<std::optional<uint64_t>> lanes{ std::optional<uint64_t>{ 1ULL } };
            const std::string conn{ advanceDagLanesAndBuildConnector(lanes, 0ULL, {}) };
            (void)conn;
            EXPECT_TRUE(lanes.empty() || !lanes[0].has_value());
        }

        // 2) Linear commit (1 new parent, no cross-lane branching): updates active lane with no extra connector row
        {
            std::vector<std::optional<uint64_t>> lanes{ std::optional<uint64_t>{ 2ULL } };
            const std::string conn{ advanceDagLanesAndBuildConnector(lanes, 0ULL, { 1ULL }) };
            EXPECT_TRUE(conn.empty());
            ASSERT_FALSE(lanes.empty());
            EXPECT_EQ(lanes[0], std::optional<uint64_t>{ 1ULL });
        }

        // 3) Merge commit (multiple parents: new + existing lane + extra branch): emits horizontal connector rail
        {
            std::vector<std::optional<uint64_t>> lanes{
                std::optional<uint64_t>{ 5ULL },
                std::optional<uint64_t>{ 3ULL }
            };
            const std::string mergeConn{ advanceDagLanesAndBuildConnector(lanes, 0ULL, { 4ULL, 3ULL, 2ULL }) };
            EXPECT_FALSE(mergeConn.empty());

            bool has4{ false };
            bool has3{ false };
            bool has2{ false };
            for(const auto& slot : lanes)
            {
                if(slot == 4ULL) has4 = true;
                if(slot == 3ULL) has3 = true;
                if(slot == 2ULL) has2 = true;
            }
            EXPECT_TRUE(has4);
            EXPECT_TRUE(has3);
            EXPECT_TRUE(has2);
        }
    }

    // =========================================================================
    // 3. Topological Ordering Leaves
    // =========================================================================

    TEST(GraphDagTest, ClimbToReadyDagTipBranches)
    {
        // Chain: 1 (root) -> 2 -> 3 (tip), plus branch 1 -> 4 (tip)
        const std::unordered_set<uint64_t> validSet{ 1ULL, 2ULL, 3ULL, 4ULL };
        std::unordered_set<uint64_t> emitted{};
        const std::unordered_map<uint64_t, uint64_t> preferred{ { 1ULL, 4ULL }, { 2ULL, 3ULL } };
        const std::unordered_map<uint64_t, std::vector<uint64_t>> children{
            { 1ULL, { 2ULL, 4ULL } },
            { 2ULL, { 3ULL } }
        };
        const std::unordered_map<uint64_t, size_t> remChildren{
            { 1ULL, 2ULL },
            { 2ULL, 1ULL },
            { 3ULL, 0ULL },
            { 4ULL, 0ULL }
        };

        // 0 maxSteps stops immediately at cursor
        EXPECT_EQ(
            climbToReadyDagTip(1ULL, true, 0ULL, validSet, emitted, preferred, children, remChildren),
            1ULL);

        // Following preferred child from 1 reaches ready tip 4
        EXPECT_EQ(
            climbToReadyDagTip(1ULL, true, 16ULL, validSet, emitted, preferred, children, remChildren),
            4ULL);

        // Without preferred choice from 2 reaches ready tip 3
        EXPECT_EQ(
            climbToReadyDagTip(2ULL, false, 16ULL, validSet, emitted, preferred, children, remChildren),
            3ULL);

        // Once 3 and 4 are emitted and 2 has 0 remaining children, climbing from 1 reaches 2
        emitted.insert(3ULL);
        emitted.insert(4ULL);
        const std::unordered_map<uint64_t, size_t> remAfterTips{
            { 1ULL, 1ULL },
            { 2ULL, 0ULL }
        };
        EXPECT_EQ(
            climbToReadyDagTip(1ULL, false, 16ULL, validSet, emitted, preferred, children, remAfterTips),
            2ULL);

        // Cycle safety: 10 <-> 11 terminates cleanly within maxSteps
        const std::unordered_set<uint64_t> cycleValid{ 10ULL, 11ULL };
        const std::unordered_set<uint64_t> cycleEmitted{};
        const std::unordered_map<uint64_t, uint64_t> cyclePref{ { 10ULL, 11ULL }, { 11ULL, 10ULL } };
        const std::unordered_map<uint64_t, std::vector<uint64_t>> cycleChildren{
            { 10ULL, { 11ULL } },
            { 11ULL, { 10ULL } }
        };
        const std::unordered_map<uint64_t, size_t> cycleRem{ { 10ULL, 1ULL }, { 11ULL, 1ULL } };
        const uint64_t cycleStop{
            climbToReadyDagTip(10ULL, true, 8ULL, cycleValid, cycleEmitted, cyclePref, cycleChildren, cycleRem)
        };
        EXPECT_TRUE(cycleStop == 10ULL || cycleStop == 11ULL);
    }

    TEST(GraphDagTest, OrderSubtreeNodesTopologically)
    {
        std::unordered_map<uint64_t, std::vector<uint64_t>> filteredParents{};

        // Empty subtree -> empty order
        DagSubtreeRecord emptySub{};
        EXPECT_TRUE(orderSubtreeNodesTopologically(emptySub, filteredParents).empty());
        EXPECT_TRUE(filteredParents.empty());

        // Diamond DAG with unknown external parent ID (999) and duplicate parent edge:
        //   1 (root) <- 2, 1 <- 3, (2, 3) <- 4 (merge tip)
        DagSubtreeRecord diamond{};
        diamond.m_fileKey = "src/editor.cpp";
        diamond.m_rootNodeId = 1ULL;
        diamond.m_currentNodeId = 4ULL;
        diamond.m_nodes = {
            makeDagNode(1ULL, "rev1", "root", { 999ULL }, true, 2ULL),
            makeDagNode(2ULL, "rev2", "left", { 1ULL, 1ULL }, true, 4ULL),
            makeDagNode(3ULL, "rev3", "right", { 1ULL }, true, 4ULL),
            makeDagNode(4ULL, "rev4", "merge", { 2ULL, 3ULL, 999ULL })
        };

        const std::vector<uint64_t> order{ orderSubtreeNodesTopologically(diamond, filteredParents) };
        ASSERT_EQ(order.size(), 4ULL);

        // Unknown parent 999 filtered out
        EXPECT_TRUE(filteredParents[1ULL].empty());
        ASSERT_LE(filteredParents[4ULL].size(), 2ULL);

        // Children appear before parents in topological history view (tip 4 first, root 1 last)
        EXPECT_EQ(order.front(), 4ULL);
        EXPECT_EQ(order.back(), 1ULL);
    }

    // =========================================================================
    // 4. Top-Level DAG Projections & Diff Formatting
    // =========================================================================

    TEST(GraphDagTest, ProjectHistoryDagRowsAndFiltering)
    {
        // Empty input -> empty output
        const DagProjectionOutput emptyProj{ projectHistoryDagRows({}, "", "") };
        EXPECT_TRUE(emptyProj.m_rows.empty());
        EXPECT_FALSE(emptyProj.m_hasPreferredCursor);

        DagSubtreeRecord fileA{};
        fileA.m_fileKey = "src/alpha.cpp";
        fileA.m_rootNodeId = 1ULL;
        fileA.m_currentNodeId = 2ULL;
        fileA.m_nodes = {
            makeDagNode(1ULL, "aaaa1111", "initial alpha", {}, true, 2ULL),
            makeDagNode(2ULL, "aaaa2222", "update alpha", { 1ULL })
        };

        DagSubtreeRecord fileB{};
        fileB.m_fileKey = "src/beta.cpp";
        fileB.m_rootNodeId = 10ULL;
        fileB.m_currentNodeId = 10ULL;
        fileB.m_nodes = {
            makeDagNode(10ULL, "bbbb9999", "initial beta")
        };

        const std::array<DagSubtreeRecord, 2> subtrees{{ fileA, fileB }};

        // Unfiltered with activeFileKey == "src/beta.cpp": beta ranks first & sets preferred cursor
        const DagProjectionOutput projAll{ projectHistoryDagRows(subtrees, "src/beta.cpp", "") };
        EXPECT_FALSE(projAll.m_rows.empty());
        EXPECT_TRUE(projAll.m_hasPreferredCursor);
        EXPECT_LT(projAll.m_preferredCursorIndex, projAll.m_rows.size());

        // Filter matching filename ("alpha")
        const DagProjectionOutput projFileFilter{ projectHistoryDagRows(subtrees, "", "alpha") };
        EXPECT_FALSE(projFileFilter.m_rows.empty());
        for(const AsyncGraphRow& r : projFileFilter.m_rows)
        {
            if(!r.m_fileKey.empty())
            {
                EXPECT_EQ(r.m_fileKey, "src/alpha.cpp");
            }
        }

        // Filter matching revision prefix ("bbbb99")
        const DagProjectionOutput projRevFilter{ projectHistoryDagRows(subtrees, "", "bbbb99") };
        EXPECT_FALSE(projRevFilter.m_rows.empty());

        // Filter matching nothing -> empty rows
        const DagProjectionOutput projNoMatch{ projectHistoryDagRows(subtrees, "", "nonexistent_xyz_query") };
        EXPECT_TRUE(projNoMatch.m_rows.empty());
    }

    TEST(GraphDagTest, ProjectJujutsuLogRows)
    {
        // Empty span -> empty rows, no preferred cursor
        const DagProjectionOutput emptyJj{ projectJujutsuLogRows({}) };
        EXPECT_TRUE(emptyJj.m_rows.empty());
        EXPECT_FALSE(emptyJj.m_hasPreferredCursor);

        const std::array<JjRevisionRecord, 3> entries{{
            JjRevisionRecord{ "zzzz1111", "c111", "tip commit", false },
            JjRevisionRecord{ "yyyy2222", "c222", "", true },
            JjRevisionRecord{ "xxxx3333", "c333", "base commit", false }
        }};

        const DagProjectionOutput jjOut{ projectJujutsuLogRows(entries) };
        ASSERT_EQ(jjOut.m_rows.size(), 3ULL);
        EXPECT_TRUE(jjOut.m_hasPreferredCursor);
        EXPECT_EQ(jjOut.m_preferredCursorIndex, 1ULL);
        EXPECT_TRUE(jjOut.m_rows[1].m_isCurrent);
        EXPECT_EQ(jjOut.m_rows[1].m_revisionId, "yyyy2222");
    }

    TEST(GraphDagTest, FormatDiffPrefixedBlockAndHistoryDiffPreview)
    {
        // Empty text vs single line vs multi-line with trailing newline
        const std::string emptyBlock{ formatDiffPrefixedBlock('+', "") };
        (void)emptyBlock;

        const std::string singlePlus{ formatDiffPrefixedBlock('+', "int x = 1;") };
        EXPECT_NE(singlePlus.find('+'), std::string::npos);
        EXPECT_NE(singlePlus.find("int x = 1;"), std::string::npos);

        const std::string multiMinus{ formatDiffPrefixedBlock('-', "line1\nline2\n") };
        EXPECT_NE(multiMinus.find("line1"), std::string::npos);
        EXPECT_NE(multiMinus.find("line2"), std::string::npos);

        // Root node diff preview
        const std::string rootPreview{ formatHistoryChangeDiffPreview(
            "src/main.cpp",
            1ULL,
            "root0001",
            true,
            0ULL,
            "",
            "int main() { return 0; }\n") };
        EXPECT_FALSE(rootPreview.empty());
        EXPECT_NE(rootPreview.find("src/main.cpp"), std::string::npos);

        // Non-root edit diff preview (deletion + insertion)
        const std::string editPreview{ formatHistoryChangeDiffPreview(
            "src/main.cpp",
            2ULL,
            "edit0002",
            false,
            14ULL,
            "return 0;",
            "return 42;") };
        EXPECT_FALSE(editPreview.empty());
        EXPECT_NE(editPreview.find("return 0;"), std::string::npos);
        EXPECT_NE(editPreview.find("return 42;"), std::string::npos);
    }
}