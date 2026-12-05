#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "menus/graph_menu.h"
#include "view/graph_menu_model.h"
#include "workspace/jj_client.h"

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
// 2. populateFromJujutsu: Empty, Single, Multi-Entry & Missing Working Copy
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
// 3. handleGraphMenuKey: Empty Guards, All Keys, Clamping & Cross-File Selection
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
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'k').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, '\n').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, '\r').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, ' ').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'a').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'b').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'r').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 's').m_op, rogue::GraphOp::None);
    EXPECT_EQ(rogue::handleGraphMenuKey(empty, 'm').m_op, rogue::GraphOp::None);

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

    // '\r' and '\n' emit Rewind with only same-file selected IDs in reverse row order ([11, 10], excluding b.cpp's 20)
    const auto crReq{ rogue::handleGraphMenuKey(model, '\r') };
    EXPECT_EQ(crReq.m_op, rogue::GraphOp::Rewind);
    EXPECT_EQ(crReq.m_fileKey, "a.cpp");
    EXPECT_EQ(crReq.m_cursorNodeId, 10ULL);
    EXPECT_EQ(crReq.m_anchorA, std::optional<uint64_t>{ 11ULL });
    EXPECT_EQ(crReq.m_anchorB, std::optional<uint64_t>{ 10ULL });
    EXPECT_EQ(crReq.m_selectedNodeIds, (std::vector<uint64_t>{ 11ULL, 10ULL }));

    EXPECT_EQ(rogue::handleGraphMenuKey(model, '\n').m_op, rogue::GraphOp::Rewind);
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'r').m_op, rogue::GraphOp::Replay);
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 's').m_op, rogue::GraphOp::Split);
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'm').m_op, rogue::GraphOp::Merge);

    // Unmapped key returns GraphOp::None
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'z').m_op, rogue::GraphOp::None);

    // 'c' clears anchors and all selections across all files
    EXPECT_EQ(rogue::handleGraphMenuKey(model, 'c').m_op, rogue::GraphOp::None);
    EXPECT_FALSE(model.m_anchorA.has_value());
    EXPECT_FALSE(model.m_anchorB.has_value());
    for (const rogue::GraphRow& row : model.m_rows) EXPECT_FALSE(row.m_selected);
}
