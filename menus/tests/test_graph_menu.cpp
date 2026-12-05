#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "algorithms/history.h"
#include "menus/graph_menu.h"
#include "view/graph_menu_model.h"
#include "workspace/jj_client.h"

namespace
{
    [[nodiscard]] rogue::HistoryGraph makeGraphWithBases(
        std::unordered_map<std::string, std::string> baseFiles,
        std::string commitId = "commit_abcdef012345")
    {
        return rogue::HistoryGraph{
            std::move(commitId),
            [files = std::move(baseFiles)](std::string_view, const std::string_view fileKey) -> std::optional<std::string>
            {
                const auto it{ files.find(std::string{ fileKey }) };
                return (it != files.end()) ? std::optional<std::string>{ it->second } : std::nullopt;
            }
        };
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. scoreFuzzyFilename: Empty, Exact, Case, Boundary, Consecutive & Misses
// -----------------------------------------------------------------------------

TEST(GraphMenuTest, ScoreFuzzyFilenameCoversEmptyCaseBoundariesConsecutiveAndMisses)
{
    // Empty query always matches with minimal score 1 (even on empty filename)
    EXPECT_EQ(rogue::scoreFuzzyFilename("", ""), 1U);
    EXPECT_EQ(rogue::scoreFuzzyFilename("src/main.cpp", ""), 1U);

    // Empty filename or longer query than filename misses (0)
    EXPECT_EQ(rogue::scoreFuzzyFilename("", "a"), 0U);
    EXPECT_EQ(rogue::scoreFuzzyFilename("ab", "abc"), 0U);

    // Case-insensitive match & non-match
    EXPECT_GT(rogue::scoreFuzzyFilename("src/Editor_Main.cpp", "EDM"), 0U);
    EXPECT_EQ(rogue::scoreFuzzyFilename("src/editor.cpp", "xyz"), 0U);
    EXPECT_EQ(rogue::scoreFuzzyFilename("src/editor.cpp", "edz"), 0U); // partial match fails

    // Consecutive & boundary bonuses ('/', '_', '.', index 0) outscore scattered matches
    const uint32_t consecutiveScore{ rogue::scoreFuzzyFilename("src/graph_menu.cpp", "graph") };
    const uint32_t scatteredScore{ rogue::scoreFuzzyFilename("g_r_a_p_h_xxx.cpp", "graph") };
    const uint32_t boundaryStartScore{ rogue::scoreFuzzyFilename("alpha_beta.cpp", "ab") };
    const uint32_t midWordScore{ rogue::scoreFuzzyFilename("xaxb.cpp", "ab") };

    EXPECT_GT(consecutiveScore, 0U);
    EXPECT_GT(scatteredScore, 0U);
    EXPECT_GT(boundaryStartScore, midWordScore);

    // Verify all 4 boundary characters: start (0), '/', '_', '.'
    EXPECT_GT(rogue::scoreFuzzyFilename("a/b_c.d", "abcd"), rogue::scoreFuzzyFilename("xa1b1c1d", "abcd"));
}

// -----------------------------------------------------------------------------
// 2. populateFromHistoryGraph: Multi-File Ranking, Lanes, Summaries, Titles & Cursor
// -----------------------------------------------------------------------------

TEST(GraphMenuTest, PopulateFromHistoryGraphCoversMultiFileFuzzyRankingSummariesAndLanes)
{
    rogue::HistoryGraph graph{ makeGraphWithBases(
        {
            { "src/alpha.cpp", "aa bb\n" },
            { "src/beta.cpp", "xx yy\n" },
            { "docs/readme.md", "doc\n" }
        },
        "0123456789abcdef") };

    const uint64_t rAlpha{ graph.registerFile("src/alpha.cpp", "aa bb\n") };
    const auto a1{ graph.recordChange("src/alpha.cpp", "aa bb\n", 0U, 2U, "AA", rogue::HistoryAction::Change) };
    ASSERT_TRUE(a1.has_value());
    ASSERT_TRUE(graph.checkoutNode("src/alpha.cpp", rAlpha, "AA bb\n").has_value());
    const auto a2{ graph.recordChange("src/alpha.cpp", "aa bb\n", 3U, 2U, "BB") };
    ASSERT_TRUE(a2.has_value());
    // Force None action on a2 to cover the fallback "edit " summary label
    graph.m_nodes[*a2].m_action = rogue::HistoryAction::None;

    const auto merged{ graph.mergeBranches("src/alpha.cpp", *a1, *a2, "aa BB\n") };
    ASSERT_EQ(merged.m_status, rogue::MergeStatus::Merged);

    const uint64_t rBeta{ graph.registerFile("src/beta.cpp", "xx yy\n") };
    const auto b1{ graph.recordChange("src/beta.cpp", "xx yy\n", 0U, 2U, "XX", rogue::HistoryAction::Change) };
    ASSERT_TRUE(b1.has_value());

    const uint64_t rReadme{ graph.registerFile("docs/readme.md", "doc\n") };

    // 1. Default populate (no filter): title truncates commit ID to 10 chars, activeFile prioritized first
    rogue::GraphMenuModel model{};
    rogue::populateFromHistoryGraph(model, graph, "src/beta.cpp");
    EXPECT_EQ(model.m_backend, rogue::GraphBackend::LocalHistory);
    EXPECT_EQ(model.m_title, "History @ 0123456789");
    ASSERT_EQ(model.m_rows.size(), 7ULL); // beta(2) + readme(1) + alpha(4)
    EXPECT_EQ(model.m_rows[0].m_fileKey, "src/beta.cpp");
    EXPECT_EQ(model.m_rows[0].m_revisionId, "#" + std::to_string(*b1));
    EXPECT_EQ(model.m_rows[1].m_nodeId, rBeta);
    EXPECT_EQ(model.m_rows[1].m_revisionId, rogue::formatStateHashHex(graph.subtreeFor("src/beta.cpp")->m_baseHash, 8ULL));
    EXPECT_EQ(model.m_cursor, 0ULL);
    EXPECT_TRUE(model.m_rows[0].m_isCurrent);

    // Remaining files sorted lexicographically: docs/readme.md before src/alpha.cpp
    EXPECT_EQ(model.m_rows[2].m_nodeId, rReadme);
    EXPECT_EQ(model.m_rows[2].m_fileKey, "docs/readme.md");
    EXPECT_EQ(model.m_rows[2].m_summary, "[docs/readme.md (jj base)]");
    EXPECT_EQ(model.m_rows[3].m_fileKey, "src/alpha.cpp");

    // Verify compressed diamond merge rails & connectors:
    // [3] = merged ("@ " / "├─╮"), [4] = a1 ("│ │ " / ""), [5] = a2 ("│ │ " / "├─╯"), [6] = root ("│ " / "")
    EXPECT_NE(model.m_rows[3].m_summary.find("merge "), std::string::npos);
    EXPECT_EQ(model.m_rows[3].m_graphRail, "@ ");
    EXPECT_EQ(model.m_rows[3].m_connectorRail, "├─╮");
    EXPECT_NE(model.m_rows[4].m_summary.find("c @0"), std::string::npos);
    EXPECT_EQ(model.m_rows[4].m_graphRail, "│ │ ");
    EXPECT_EQ(model.m_rows[4].m_connectorRail, "");
    EXPECT_NE(model.m_rows[5].m_summary.find("edit "), std::string::npos);
    EXPECT_EQ(model.m_rows[5].m_graphRail, "│ │ ");
    EXPECT_EQ(model.m_rows[5].m_connectorRail, "├─╯");
    EXPECT_TRUE(model.m_rows[6].m_isRoot);
    EXPECT_EQ(model.m_rows[6].m_graphRail, "│ ");
    EXPECT_EQ(model.m_rows[6].m_connectorRail, "");

    // 2. Preserves cursor & selection across repopulate
    model.m_cursor = 4ULL;
    const uint64_t selectedNodeId{ model.m_rows[4].m_nodeId };
    model.m_rows[4].m_selected = true;
    rogue::populateFromHistoryGraph(model, graph, "src/beta.cpp");
    EXPECT_EQ(model.m_rows[model.m_cursor].m_nodeId, selectedNodeId);
    EXPECT_TRUE(model.m_rows[model.m_cursor].m_selected);

    // 3. Fuzzy filter narrows strictly to matching files
    model.m_fileFilterQuery = "alp";
    rogue::populateFromHistoryGraph(model, graph, "src/beta.cpp");
    ASSERT_EQ(model.m_rows.size(), 4ULL);
    for (const rogue::GraphRow& row : model.m_rows)
    {
        EXPECT_EQ(row.m_fileKey, "src/alpha.cpp");
    }
    EXPECT_EQ(model.m_fileKey, "src/alpha.cpp");

    // 4. Filter matching nothing clears rows cleanly and retains activeFileKey
    model.m_fileFilterQuery = "zzzz_no_match";
    rogue::populateFromHistoryGraph(model, graph, "src/beta.cpp");
    EXPECT_TRUE(model.m_rows.empty());
    EXPECT_EQ(model.m_cursor, 0ULL);
    EXPECT_EQ(model.m_fileKey, "src/beta.cpp");

    // 5. Empty commit ID uses fallback title "History Tree" + empty activeFileKey defaults cursor to 0
    rogue::HistoryGraph emptyCommitGraph{};
    emptyCommitGraph.registerFile("u.txt", "abc"); // creates root + working-copy delta (2 rows)
    rogue::GraphMenuModel emptyModel{};
    rogue::populateFromHistoryGraph(emptyModel, emptyCommitGraph, "");
    EXPECT_EQ(emptyModel.m_title, "History Tree");
    EXPECT_EQ(emptyModel.m_rows.size(), 2ULL);
    EXPECT_EQ(emptyModel.m_cursor, 0ULL);
}

// -----------------------------------------------------------------------------
// 3. populateFromJujutsu: Empty, Single, Multi-Entry & Missing Working Copy
// -----------------------------------------------------------------------------

TEST(GraphMenuTest, PopulateFromJujutsuCoversEmptySingleMultipleAndNoWorkingCopy)
{
    rogue::GraphMenuModel model{};
    model.m_fileKey = "stale.cpp";
    model.m_anchorA = 1ULL;
    model.m_anchorB = 2ULL;

    // Empty entries
    rogue::populateFromJujutsu(model, {}, "/repo/spectre");
    EXPECT_EQ(model.m_backend, rogue::GraphBackend::Jujutsu);
    EXPECT_EQ(model.m_title, "jj log: /repo/spectre");
    EXPECT_TRUE(model.m_fileKey.empty());
    EXPECT_FALSE(model.m_anchorA.has_value());
    EXPECT_FALSE(model.m_anchorB.has_value());
    EXPECT_TRUE(model.m_rows.empty());
    EXPECT_EQ(model.m_cursor, 0ULL);

    // Multiple entries with working copy at index 1
    const std::vector<rogue::JjLogEntry> entries{
        { "chg00001", "cmt000000001", "top commit", false },
        { "chg00002", "cmt000000002", "working copy", true },
        { "chg00003", "cmt000000003", "root commit", false }
    };
    rogue::populateFromJujutsu(model, entries, "spectre");
    ASSERT_EQ(model.m_rows.size(), 3ULL);
    EXPECT_EQ(model.m_cursor, 1ULL);

    EXPECT_EQ(model.m_rows[0].m_graphRail, "o ");
    EXPECT_FALSE(model.m_rows[0].m_isCurrent);
    EXPECT_FALSE(model.m_rows[0].m_isRoot);

    EXPECT_EQ(model.m_rows[1].m_revisionId, "chg00002");
    EXPECT_EQ(model.m_rows[1].m_graphRail, "@ ");
    EXPECT_EQ(model.m_rows[1].m_summary, "cmt000000002 working copy");
    EXPECT_TRUE(model.m_rows[1].m_isCurrent);
    EXPECT_FALSE(model.m_rows[1].m_isRoot);

    EXPECT_TRUE(model.m_rows[2].m_isRoot);

    // No working copy flagged -> cursor stays 0
    const std::vector<rogue::JjLogEntry> noWc{
        { "chgA", "cmtA", "only", false }
    };
    rogue::populateFromJujutsu(model, noWc, "repo");
    ASSERT_EQ(model.m_rows.size(), 1ULL);
    EXPECT_EQ(model.m_cursor, 0ULL);
    EXPECT_TRUE(model.m_rows[0].m_isRoot);
}

// -----------------------------------------------------------------------------
// 4. handleGraphMenuKey: Empty Guards, All Keys, Clamping & Cross-File Selection Filter
// -----------------------------------------------------------------------------

TEST(GraphMenuTest, HandleGraphMenuKeyCoversEmptyGuardsNavigationPinsAndCrossFileSelection)
{
    rogue::GraphMenuModel empty{};
    // Esc, 'q', and 'd' work even when m_rows is empty
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, '\x1b').m_op, rogue::GraphOp::Close);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'q').m_op, rogue::GraphOp::Close);
    EXPECT_TRUE(empty.m_showDiffPreview);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'd').m_op, rogue::GraphOp::TogglePreviewMode);
    EXPECT_FALSE(empty.m_showDiffPreview);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'j').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, '\n').m_op, rogue::GraphOp::None);

    // Populated two-file model
    rogue::GraphMenuModel model{};
    model.m_rows = {
        rogue::GraphRow{ 10ULL, "a.cpp", "#10", "@ ", "│", "top a", {}, true, false, false },
        rogue::GraphRow{ 11ULL, "a.cpp", "#11", "* ", "", "mid a", {}, false, false, false },
        rogue::GraphRow{ 20ULL, "b.cpp", "#20", "@ ", "", "top b", {}, true, false, false }
    };
    model.m_cursor = 0ULL;

    // Clamping at min (0) and max (size - 1), plus fileKey tracking
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'k').m_op, rogue::GraphOp::None);
    EXPECT_EQ(model.m_cursor, 0ULL);
    EXPECT_EQ(model.m_fileKey, "a.cpp");

    rogue::handleGraphMenuKey(model, 'j');
    EXPECT_EQ(model.m_cursor, 1ULL);
    rogue::handleGraphMenuKey(model, 'j');
    EXPECT_EQ(model.m_cursor, 2ULL);
    EXPECT_EQ(model.m_fileKey, "b.cpp");
    rogue::handleGraphMenuKey(model, 'j'); // clamped at max
    EXPECT_EQ(model.m_cursor, 2ULL);

    // Select b.cpp (node 20), then move up and select both a.cpp rows (11, 10)
    rogue::handleGraphMenuKey(model, ' ');
    EXPECT_TRUE(model.m_rows[2].m_selected);
    rogue::handleGraphMenuKey(model, 'k'); // cursor = 1 (node 11)
    rogue::handleGraphMenuKey(model, ' ');
    rogue::handleGraphMenuKey(model, 'a'); // Anchor A = 11
    rogue::handleGraphMenuKey(model, 'k'); // cursor = 0 (node 10)
    rogue::handleGraphMenuKey(model, ' ');
    rogue::handleGraphMenuKey(model, 'b'); // Anchor B = 10

    // '\r' emits Rewind with only same-file selected IDs in reverse row order ([11, 10], excluding b.cpp's 20)
    const auto crReq{ rogue::handleGraphMenuKey(model, '\r') };
    EXPECT_EQ(crReq.m_op, rogue::GraphOp::Rewind);
    EXPECT_EQ(crReq.m_fileKey, "a.cpp");
    EXPECT_EQ(crReq.m_cursorNodeId, 10ULL);
    EXPECT_EQ(crReq.m_anchorA, std::optional<uint64_t>{ 11ULL });
    EXPECT_EQ(crReq.m_anchorB, std::optional<uint64_t>{ 10ULL });
    EXPECT_EQ(crReq.m_selectedNodeIds, (std::vector<uint64_t>{ 11ULL, 10ULL }));

    // 'r' emits Replay
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'r').m_op, rogue::GraphOp::Replay);

    // Unmapped key returns GraphOp::None
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'z').m_op, rogue::GraphOp::None);

    // 'c' clears anchors and all selections across all files
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'c').m_op, rogue::GraphOp::None);
    EXPECT_FALSE(model.m_anchorA.has_value());
    EXPECT_FALSE(model.m_anchorB.has_value());
    for (const rogue::GraphRow& row : model.m_rows) EXPECT_FALSE(row.m_selected);
}

// -----------------------------------------------------------------------------
// 5. End-to-End Rewind, Replay, Split & Merge (Valid + Failure Branches)
// -----------------------------------------------------------------------------

TEST(GraphMenuTest, PopulateAndNavigateRewindReplaySplitMerge)
{
    const std::string fileKey{ "src/editor.cpp" };
    std::string buf{ "aa bb cc\n" };

    rogue::HistoryGraph graph{ makeGraphWithBases({ { fileKey, buf } }) };
    const uint64_t root{ graph.registerFile(fileKey, buf) }; // 1

    const auto c1{ graph.recordChange(fileKey, buf, 0U, 2U, "AAAA", rogue::HistoryAction::Change) }; // 2: "AAAA bb cc\n"
    ASSERT_TRUE(c1.has_value());
    buf = *graph.materializeNode(*c1);

    const auto c2{ graph.recordChange(fileKey, buf, 8U, 2U, "CCCC", rogue::HistoryAction::Change) }; // 3: "AAAA bb CCCC\n"
    ASSERT_TRUE(c2.has_value());
    buf = *graph.materializeNode(*c2);

    rogue::GraphMenuModel model{};
    rogue::populateFromHistoryGraph(model, graph, fileKey);
    ASSERT_EQ(model.m_rows.size(), 3ULL);
    EXPECT_EQ(model.m_rows[0].m_nodeId, *c2);
    EXPECT_TRUE(model.m_rows[0].m_isCurrent);
    EXPECT_EQ(model.m_cursor, 0ULL);

    // 1. Move down to root (index 2) and Rewind via Enter
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'j').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'j').m_op, rogue::GraphOp::None);
    EXPECT_EQ(model.m_rows[model.m_cursor].m_nodeId, root);

    const auto rewindReq{ rogue::handleGraphMenuKey(model, '\n') };
    EXPECT_EQ(rewindReq.m_op, rogue::GraphOp::Rewind);
    const auto rewound{ rogue::executeHistoryGraphAction(model, graph, rewindReq, buf) };
    ASSERT_TRUE(rewound.has_value());
    buf = *rewound;
    EXPECT_EQ(buf, "aa bb cc\n");
    EXPECT_EQ(graph.currentNodeOfFile(fileKey), std::optional<uint64_t>{ root });

    // 2. Split independent equal-width edits via Anchor A, Space mark, Anchor B, 's'
    rogue::HistoryGraph splitGraph{ makeGraphWithBases({ { "s.txt", "11 22\n" } }) };
    std::string sbuf{ "11 22\n" };
    const uint64_t sroot{ splitGraph.registerFile("s.txt", sbuf) };
    const auto s1{ splitGraph.recordChange("s.txt", sbuf, 0U, 2U, "AA") };
    sbuf = *splitGraph.materializeNode(*s1);
    const auto s2{ splitGraph.recordChange("s.txt", sbuf, 3U, 2U, "BB") };
    sbuf = *splitGraph.materializeNode(*s2);

    rogue::GraphMenuModel splitModel{};
    rogue::populateFromHistoryGraph(splitModel, splitGraph, "s.txt");
    ASSERT_EQ(splitModel.m_rows.size(), 3ULL); // [0]=s2, [1]=s1, [2]=sroot
    rogue::handleGraphMenuKey(splitModel, 'b'); // B = s2
    rogue::handleGraphMenuKey(splitModel, 'j'); // cursor = s1
    rogue::handleGraphMenuKey(splitModel, ' '); // mark s1 for Branch A
    rogue::handleGraphMenuKey(splitModel, 'j'); // cursor = sroot
    rogue::handleGraphMenuKey(splitModel, 'a'); // A = sroot

    const auto splitReq{ rogue::handleGraphMenuKey(splitModel, 's') };
    ASSERT_EQ(splitReq.m_op, rogue::GraphOp::Split);
    const auto splitOut{ rogue::executeHistoryGraphAction(splitModel, splitGraph, splitReq, sbuf) };
    ASSERT_TRUE(splitOut.has_value());
    EXPECT_EQ(*splitOut, "11 BB\n");
    EXPECT_EQ(splitGraph.childrenOf(sroot).size(), 3ULL);

    // 3. Merge the two split branches via Anchor A & B
    const auto children{ splitGraph.childrenOf(sroot) };
    splitModel.m_anchorA = children[1]; // Branch A ("AA 22\n")
    splitModel.m_anchorB = children[2]; // Branch B ("11 BB\n")
    const auto mergeReq{ rogue::handleGraphMenuKey(splitModel, 'm') };
    ASSERT_EQ(mergeReq.m_op, rogue::GraphOp::Merge);
    const auto mergedOut{ rogue::executeHistoryGraphAction(splitModel, splitGraph, mergeReq, *splitOut) };
    ASSERT_TRUE(mergedOut.has_value());
    EXPECT_EQ(*mergedOut, "AA BB\n");

    // 4. Replay s1 onto root
    splitModel.m_anchorA = sroot;
    rogue::GraphMenuActionRequest replayReq{};
    replayReq.m_op = rogue::GraphOp::Replay;
    replayReq.m_anchorA = sroot;
    replayReq.m_selectedNodeIds = { *s1 };
    const auto replayedOut{ rogue::executeHistoryGraphAction(splitModel, splitGraph, replayReq, *mergedOut) };
    ASSERT_TRUE(replayedOut.has_value());
    EXPECT_EQ(*replayedOut, "AA 22\n");
}

TEST(GraphMenuTest, ExecuteHistoryGraphActionCoversAllErrorAndFallbackBranches)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "err.txt", "ab\n" } }) };
    const uint64_t root{ graph.registerFile("err.txt", "ab\n") };
    const auto n1{ graph.recordChange("err.txt", "ab\n", 0U, 1U, "AAA") }; // "AAAb\n"
    ASSERT_TRUE(n1.has_value());
    const auto n2{ graph.recordChange("err.txt", "AAAb\n", 4U, 0U, "!") }; // offset 4 (OOB on root "ab\n" len 3)
    ASSERT_TRUE(n2.has_value());

    rogue::GraphMenuModel model{};
    rogue::populateFromHistoryGraph(model, graph, "err.txt");
    const std::string curText{ "AAAb!\n" };

    // 1. No-op ops return nullopt immediately
    for (const rogue::GraphOp op : { rogue::GraphOp::None, rogue::GraphOp::Close, rogue::GraphOp::TogglePreviewMode })
    {
        rogue::GraphMenuActionRequest req{};
        req.m_op = op;
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, req, curText).has_value());
    }

    // 2. Unknown file subtree
    {
        rogue::GraphMenuActionRequest req{};
        req.m_op = rogue::GraphOp::Rewind;
        req.m_fileKey = "missing.txt";
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, req, curText).has_value());
        EXPECT_EQ(model.m_statusMessage, "Unknown file subtree.");
    }

    // 3. Rewind failure (invalid node ID) + external text sync refreshes rows even on failed action
    {
        const size_t rowsBefore{ model.m_rows.size() };
        rogue::GraphMenuActionRequest req{};
        req.m_op = rogue::GraphOp::Rewind;
        req.m_cursorNodeId = 999ULL;
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, req, "AAAb!?\n").has_value());
        EXPECT_NE(model.m_statusMessage.find("Rewind failed"), std::string::npos);
        EXPECT_EQ(model.m_rows.size(), rowsBefore + 1ULL);
        ASSERT_TRUE(graph.checkoutNode("err.txt", *n2, "AAAb!?\n").has_value());
        rogue::populateFromHistoryGraph(model, graph, "err.txt");
    }

    // 4. Replay failure (replaying root node with default targetParent & empty selectedNodeIds)
    {
        rogue::GraphMenuActionRequest req{};
        req.m_op = rogue::GraphOp::Replay;
        req.m_cursorNodeId = root;
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, req, curText).has_value());
        EXPECT_NE(model.m_statusMessage.find("Replay failed"), std::string::npos);
    }

    // 5. Split failures: (a) A not ancestor of B, (b) no marks for Branch A, (c) OOB delta from base
    {
        rogue::GraphMenuActionRequest badAnc{};
        badAnc.m_op = rogue::GraphOp::Split;
        badAnc.m_anchorA = *n2;
        badAnc.m_anchorB = root;
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, badAnc, curText).has_value());
        EXPECT_NE(model.m_statusMessage.find("ancestor"), std::string::npos);

        rogue::GraphMenuActionRequest noMarks{};
        noMarks.m_op = rogue::GraphOp::Split;
        noMarks.m_anchorA = root;
        noMarks.m_anchorB = *n2;
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, noMarks, curText).has_value());
        EXPECT_NE(model.m_statusMessage.find("Mark changes"), std::string::npos);

        // Selecting only n2 (offset 4) to apply directly onto root ("ab\n", len 3) fails splitBetweenBranches
        rogue::GraphMenuActionRequest badDelta{};
        badDelta.m_op = rogue::GraphOp::Split;
        badDelta.m_anchorA = root;
        badDelta.m_anchorB = *n2;
        badDelta.m_selectedNodeIds = { *n2 };
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, badDelta, curText).has_value());
        EXPECT_NE(model.m_statusMessage.find("Split failed"), std::string::npos);
    }

    // 6. Merge failures: self-merge (InvalidBranch) and overlapping edits (ConflictDetected)
    {
        rogue::GraphMenuActionRequest selfMerge{};
        selfMerge.m_op = rogue::GraphOp::Merge;
        selfMerge.m_cursorNodeId = *n2; // defaults A = current (*n2), B = cursor (*n2)
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, selfMerge, curText).has_value());
        EXPECT_NE(model.m_statusMessage.find("Merge failed"), std::string::npos);

        ASSERT_TRUE(graph.checkoutNode("err.txt", root, curText).has_value());
        const auto conflictB{ graph.recordChange("err.txt", "ab\n", 0U, 1U, "ZZZ") };
        ASSERT_TRUE(conflictB.has_value());

        rogue::GraphMenuActionRequest conflictReq{};
        conflictReq.m_op = rogue::GraphOp::Merge;
        conflictReq.m_anchorA = *n1;
        conflictReq.m_anchorB = *conflictB;
        EXPECT_FALSE(rogue::executeHistoryGraphAction(model, graph, conflictReq, "ZZZb\n").has_value());
        EXPECT_NE(model.m_statusMessage.find("conflict detected"), std::string::npos);
    }
}

TEST(GraphMenuTest, ExternalChangeReconcilesAsMarkedNodeAndAllowsGraphOperations)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "locked.txt", "clean\n" } }) };
    const uint64_t root{ graph.registerFile("locked.txt", "clean\n") };
    const auto n1{ graph.recordChange("locked.txt", "clean\n", 0U, 5U, "dirty") };
    ASSERT_TRUE(n1.has_value());

    rogue::GraphMenuModel model{};
    rogue::populateFromHistoryGraph(model, graph, "locked.txt");
    EXPECT_FALSE(graph.hasExternalChanges("locked.txt"));

    const std::string tamperedText{ "tampered\n" };

    // Rewind ingests external text as a marked [ext] node and rewinds cleanly to root
    rogue::GraphMenuActionRequest rewindReq{};
    rewindReq.m_op = rogue::GraphOp::Rewind;
    rewindReq.m_cursorNodeId = root;
    const auto rewound{ rogue::executeHistoryGraphAction(model, graph, rewindReq, tamperedText) };
    ASSERT_TRUE(rewound.has_value());
    EXPECT_EQ(*rewound, "clean\n");

    // Verify the synthesized [ext] row ('c' in-place change) and [EXTERNAL] diff preview header
    std::optional<size_t> extRowIdx{};
    for (size_t i{ 0ULL }; i < model.m_rows.size(); ++i)
    {
        if (graph.isExternalNode(model.m_rows[i].m_nodeId))
        {
            extRowIdx = i;
            break;
        }
    }
    ASSERT_TRUE(extRowIdx.has_value());
    EXPECT_NE(model.m_rows[*extRowIdx].m_summary.find("[ext] c "), std::string::npos);

    const auto extMaterialized{ graph.materializeNode(model.m_rows[*extRowIdx].m_nodeId) };
    ASSERT_TRUE(extMaterialized.has_value());
    EXPECT_EQ(*extMaterialized, tamperedText);

    model.m_cursor = *extRowIdx;
    model.m_showDiffPreview = true;
    const std::string diffPreview{ rogue::buildHistoryPreviewText(model, graph) };
    EXPECT_NE(diffPreview.find("[EXTERNAL]"), std::string::npos);

    // Replay succeeds on the reconciled graph
    rogue::GraphMenuActionRequest replayReq{};
    replayReq.m_op = rogue::GraphOp::Replay;
    replayReq.m_anchorA = root;
    replayReq.m_selectedNodeIds = { *n1 };
    const auto replayed{ rogue::executeHistoryGraphAction(model, graph, replayReq, *rewound) };
    ASSERT_TRUE(replayed.has_value());
    EXPECT_EQ(*replayed, "dirty\n");

    // Split succeeds on the reconciled graph
    rogue::GraphMenuActionRequest splitReq{};
    splitReq.m_op = rogue::GraphOp::Split;
    splitReq.m_anchorA = root;
    splitReq.m_anchorB = *n1;
    splitReq.m_selectedNodeIds = { *n1 };
    const auto split{ rogue::executeHistoryGraphAction(model, graph, splitReq, *replayed) };
    ASSERT_TRUE(split.has_value());
    EXPECT_EQ(*split, "clean\n");

    // Merge succeeds on the reconciled graph
    rogue::GraphMenuActionRequest mergeReq{};
    mergeReq.m_op = rogue::GraphOp::Merge;
    mergeReq.m_anchorA = root;
    mergeReq.m_anchorB = *n1;
    const auto merged{ rogue::executeHistoryGraphAction(model, graph, mergeReq, *split) };
    ASSERT_TRUE(merged.has_value());
    EXPECT_EQ(*merged, "dirty\n");
}

// -----------------------------------------------------------------------------
// 6. buildHistoryPreviewText: Empty, Diff, Multi-Line Hunks, Root, Snapshot & Errors
// -----------------------------------------------------------------------------

TEST(GraphMenuTest, BuildHistoryPreviewTextCoversAllPreviewModesContextWindowAndErrors)
{
    const std::string multiLine{
        "line0\nline1\nline2\nline3\nline4\nline5\nline6\nline7\nline8\nline9\n"
    };
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "multi.txt", multiLine } }) };
    const uint64_t root{ graph.registerFile("multi.txt", multiLine) };

    // Replace two lines "line4\nline5" (offset 24, len 11) with "LINE4\nLINE5" to test multi-line +/- prefixing
    const auto n1{ graph.recordChange("multi.txt", multiLine, 24U, 11U, "LINE4\nLINE5", rogue::HistoryAction::Change) };
    ASSERT_TRUE(n1.has_value());

    // Delete entire buffer to exercise empty context window ("(empty)")
    const std::string after1{ *graph.materializeNode(*n1) };
    const auto nEmpty{ graph.recordChange(
        "multi.txt", after1, 0U, static_cast<uint32_t>(after1.size()), "", rogue::HistoryAction::Delete) };
    ASSERT_TRUE(nEmpty.has_value());

    rogue::GraphMenuModel model{};
    // 1. Empty rows -> "(no history entry matches filter)"
    EXPECT_EQ(rogue::buildHistoryPreviewText(model, graph), "(no history entry matches filter)");

    rogue::populateFromHistoryGraph(model, graph, "multi.txt");
    ASSERT_EQ(model.m_rows.size(), 3ULL); // [0]=nEmpty, [1]=n1, [2]=root

    // 2. Empty resulting text in diff mode -> context window reports "(empty)"
    model.m_cursor = 0ULL;
    model.m_showDiffPreview = true;
    const std::string emptyDiff{ rogue::buildHistoryPreviewText(model, graph) };
    EXPECT_NE(emptyDiff.find("=== Context (After) ===\n(empty)"), std::string::npos);

    // 3. Multi-line diff mode -> verifies multi-line '- ' / '+ ' prefixing and 3-line radius context clipping
    model.m_cursor = 1ULL;
    const std::string diffPreview{ rogue::buildHistoryPreviewText(model, graph) };
    EXPECT_NE(diffPreview.find("File: multi.txt | Node #"), std::string::npos);
    EXPECT_NE(diffPreview.find("=== Removed ===\n- line4\n- line5\n"), std::string::npos);
    EXPECT_NE(diffPreview.find("=== Added ===\n+ LINE4\n+ LINE5\n"), std::string::npos);
    EXPECT_NE(diffPreview.find("line1\nline2\nline3\nLINE4\nLINE5\nline6\nline7"), std::string::npos);
    EXPECT_EQ(diffPreview.find("line0"), std::string::npos); // outside 3-line radius above
    EXPECT_EQ(diffPreview.find("line8"), std::string::npos); // outside 3-line radius below

    // 4. State preview mode (m_showDiffPreview == false) returns full materialized snapshot
    model.m_showDiffPreview = false;
    EXPECT_EQ(rogue::buildHistoryPreviewText(model, graph), after1);

    // 5. Root node in diff mode returns full base text (not a diff)
    model.m_showDiffPreview = true;
    model.m_cursor = 2ULL;
    EXPECT_EQ(model.m_rows[2].m_nodeId, root);
    EXPECT_EQ(rogue::buildHistoryPreviewText(model, graph), multiLine);

    // 6. Unmaterializable parent ID in row falls back to *materialized instead of failing
    model.m_cursor = 1ULL;
    const std::vector<uint64_t> savedParents{ model.m_rows[1].m_parents };
    model.m_rows[1].m_parents = { 9999ULL };
    EXPECT_EQ(rogue::buildHistoryPreviewText(model, graph), after1);
    model.m_rows[1].m_parents = savedParents;

    // 7. Corrupted file base SHA-256 hash returns unmaterializable message
    graph.subtreeFor("multi.txt")->m_baseHash[0] ^= 1ULL;
    EXPECT_EQ(rogue::buildHistoryPreviewText(model, graph), "(unable to materialize node from jj base commit)");
}
