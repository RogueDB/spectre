#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "document/appearance.h"
#include "document/buffer.h"
#include "view/graph_menu_model.h"
#include "view/graph_menu_view.h"
#include "view/view_buffer.h"

namespace
{
    [[nodiscard]] rogue::ViewBuffer makeFilledView(
        const uint32_t cols,
        const uint32_t rows,
        const char32_t fillChar = U'#',
        const uint32_t fg = 0x112233U,
        const uint32_t bg = 0x445566U)
    {
        rogue::ViewBuffer vb{};
        const uint32_t total{ cols * rows };
        vb.resize(total);
        for (uint32_t i{ 0U }; i < total; ++i)
        {
            vb.m_codepoints[i] = fillChar;
            vb.m_foreground[i] = fg;
            vb.m_background[i] = bg;
        }
        return vb;
    }

    [[nodiscard]] bool isBoldAt(
        const rogue::ViewBuffer& vb,
        const uint32_t cols,
        const uint32_t row,
        const uint32_t col) noexcept
    {
        const uint32_t idx{ (row * cols) + col };
        const size_t word{ static_cast<size_t>(idx) >> 6ULL };
        const uint64_t mask{ 1ULL << (idx & 63U) };
        return word < vb.m_bold.size() && (vb.m_bold[word] & mask) != 0ULL;
    }

    [[nodiscard]] std::string extractAsciiRow(
        const rogue::ViewBuffer& vb,
        const uint32_t cols,
        const uint32_t row,
        const uint32_t startCol,
        const uint32_t width)
    {
        std::string out{};
        out.reserve(width);
        for (uint32_t c{ 0U }; c < width; ++c)
        {
            const uint32_t idx{ (row * cols) + startCol + c };
            if (idx >= vb.m_codepoints.size()) break;
            const char32_t cp{ vb.m_codepoints[idx] };
            out.push_back((cp >= 32U && cp < 127U) ? static_cast<char>(cp) : '?');
        }
        return out;
    }

    [[nodiscard]] rogue::GraphRow makeRow(
        const uint64_t nodeId,
        std::string revId,
        std::string rail,
        std::string summary,
        const bool isCurrent = false,
        const bool selected = false)
    {
        rogue::GraphRow row{};
        row.m_nodeId = nodeId;
        row.m_fileKey = "src/main.cpp";
        row.m_revisionId = std::move(revId);
        row.m_graphRail = std::move(rail);
        row.m_summary = std::move(summary);
        row.m_isCurrent = isCurrent;
        row.m_selected = selected;
        return row;
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. Guard Conditions & Minimum/Undersized Geometry
// -----------------------------------------------------------------------------

TEST(GraphMenuViewTest, RejectsInvalidAndBelowMinimumGeometryWithoutMutatingBuffer)
{
    rogue::GraphMenuModel model{};
    model.m_title = "History";

    // Zero screen dimensions
    {
        rogue::ViewBuffer vb{ makeFilledView(30U, 10U) };
        rogue::renderGraphMenu(model, vb, 0U, 10U, 0U, 0U, 20U, 6U);
        rogue::renderGraphMenu(model, vb, 30U, 0U, 0U, 0U, 20U, 6U);
        EXPECT_EQ(vb.m_codepoints[0], U'#');
    }

    // Width == 19 (just below min 20) and Height == 5 (just below min 6)
    {
        rogue::ViewBuffer vb{ makeFilledView(40U, 12U) };
        rogue::renderGraphMenu(model, vb, 40U, 12U, 0U, 0U, 19U, 6U);
        rogue::renderGraphMenu(model, vb, 40U, 12U, 0U, 0U, 20U, 5U);
        for (const char32_t cp : vb.m_codepoints)
        {
            EXPECT_EQ(cp, U'#');
        }
    }

    // 4-arg overload on tiny screens (cols <= 4, rows <= 2, or centered size < 20x6)
    {
        rogue::ViewBuffer vb{ makeFilledView(23U, 7U) };
        rogue::renderGraphMenu(model, vb, 4U, 2U);   // width=4 < 20, height=2 < 6
        rogue::renderGraphMenu(model, vb, 23U, 7U);  // width=19 < 20, height=5 < 6
        for (const char32_t cp : vb.m_codepoints)
        {
            EXPECT_EQ(cp, U'#');
        }
    }

    // Undersized ViewBuffer (empty backing arrays) must not crash
    {
        rogue::ViewBuffer emptyVb{};
        rogue::renderGraphMenu(model, emptyVb, 80U, 24U, 0U, 0U, 60U, 16U);
        EXPECT_TRUE(emptyVb.m_codepoints.empty());
    }
}

TEST(GraphMenuViewTest, ExactMinimumDimensionsRenderAllRegionsCleanly)
{
    constexpr uint32_t kCols{ 20U };
    constexpr uint32_t kRows{ 6U };
    rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };

    rogue::GraphMenuModel model{};
    model.m_title = "H";
    model.m_fileKey = "a.cpp";
    model.m_rows.push_back(makeRow(1ULL, "abcd", "@ ", "edit", true, false));

    rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, 20U, 6U);

    // leftWidth = 10, sepCol = 10, topSepY = 2, bottomSepY = 4, listStartY = 3, statusY = 5
    EXPECT_EQ(vb.m_codepoints[2U * kCols + 0U], U'-');
    EXPECT_EQ(vb.m_codepoints[2U * kCols + 10U], U'+');
    EXPECT_EQ(vb.m_codepoints[3U * kCols + 10U], U'|');
    EXPECT_EQ(vb.m_codepoints[4U * kCols + 10U], U'+');
    EXPECT_EQ(vb.m_codepoints[4U * kCols + 19U], U'-');
    EXPECT_EQ(vb.m_foreground[3U * kCols + 10U], rogue::GUTTER_FOREGROUND);

    // Single visible row at row 3 is rendered with cursor highlight
    EXPECT_EQ(vb.m_codepoints[3U * kCols + 0U], U'>');
    EXPECT_EQ(vb.m_background[3U * kCols + 0U], rogue::ACCENT_GREEN);
    EXPECT_EQ(vb.m_background[5U * kCols + 0U], rogue::BAR_BACKGROUND);
}

// -----------------------------------------------------------------------------
// 2. Four-Argument Overload Centering & Clipping Bounds
// -----------------------------------------------------------------------------

TEST(GraphMenuViewTest, FourArgOverloadCentersPopupAndPreservesOuterBorder)
{
    constexpr uint32_t kCols{ 80U };
    constexpr uint32_t kRows{ 20U };
    rogue::ViewBuffer vb{ makeFilledView(kCols, kRows, U'#') };

    rogue::GraphMenuModel model{};
    model.m_title = "Centered";
    rogue::renderGraphMenu(model, vb, kCols, kRows);

    // width = 76, height = 18, x = 2, y = 1
    // Outer border rows (0 and 19) and outer columns (0, 1, 78, 79) remain untouched '#'
    EXPECT_EQ(vb.m_codepoints[0U * kCols + 0U], U'#');
    EXPECT_EQ(vb.m_codepoints[0U * kCols + 40U], U'#');
    EXPECT_EQ(vb.m_codepoints[19U * kCols + 40U], U'#');
    EXPECT_EQ(vb.m_codepoints[5U * kCols + 1U], U'#');
    EXPECT_EQ(vb.m_codepoints[5U * kCols + 78U], U'#');

    // Inside popup at (x=2, y=1) is cleared/rendered
    EXPECT_NE(vb.m_codepoints[1U * kCols + 2U], U'#');
    EXPECT_EQ(vb.m_codepoints[3U * kCols + 2U], U'-');
    EXPECT_EQ(vb.m_codepoints[3U * kCols + (2U + 76U / 2U)], U'+');
}

TEST(GraphMenuViewTest, ClipsSafelyWhenPopupExtendsPastScreenBounds)
{
    constexpr uint32_t kCols{ 30U };
    constexpr uint32_t kRows{ 10U };
    rogue::ViewBuffer vb{ makeFilledView(kCols, kRows, U'#') };

    rogue::GraphMenuModel model{};
    model.m_title = "Clipped";
    model.m_rows.push_back(makeRow(1ULL, "12345678", "@ ", "summary"));

    // Starts near bottom-right corner and requests 40x12 (exceeds 30x10 screen)
    rogue::renderGraphMenu(model, vb, kCols, kRows, 20U, 5U, 40U, 12U);

    // Area before (x=20, y=5) stays untouched; visible slice is rendered without OOB access
    EXPECT_EQ(vb.m_codepoints[4U * kCols + 25U], U'#');
    EXPECT_EQ(vb.m_codepoints[5U * kCols + 19U], U'#');
    EXPECT_EQ(vb.m_codepoints[7U * kCols + 20U], U'-');
}

// -----------------------------------------------------------------------------
// 3. Header Badges, Filter Bar Modes & Status Bar Branches
// -----------------------------------------------------------------------------

TEST(GraphMenuViewTest, RendersTitleAndStatusBarBranches)
{
    constexpr uint32_t kCols{ 90U };
    constexpr uint32_t kRows{ 12U };

    // Case A: filterMode=false, empty query, empty statusMessage
    {
        rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };
        rogue::GraphMenuModel model{};
        model.m_title = "History @ abc123";
        model.m_fileKey = "core.cpp";
        model.m_filterMode = false;

        rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, kCols, kRows);

        const std::string titleRow{ extractAsciiRow(vb, kCols, 0U, 0U, 45U) };
        EXPECT_NE(titleRow.find("[History @ abc123]"), std::string::npos);
        EXPECT_EQ(titleRow.find("[VERIFIED]"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[0U * kCols + 1U], rogue::ACCENT_BLUE);
        EXPECT_TRUE(isBoldAt(vb, kCols, 0U, 1U));

        const std::string filterRow{ extractAsciiRow(vb, kCols, 1U, 0U, kCols) };
        EXPECT_NE(filterRow.find("[/]Filter: * | [Enter]Rewind"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[1U * kCols + 1U], rogue::MUTED_FOREGROUND);
        EXPECT_EQ(vb.m_background[1U * kCols + 1U], rogue::BAR_BACKGROUND);
        EXPECT_FALSE(isBoldAt(vb, kCols, 1U, 1U));

        const std::string statusRow{ extractAsciiRow(vb, kCols, kRows - 1U, 0U, kCols) };
        EXPECT_NE(statusRow.find("File: core.cpp | Nodes: 0"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[(kRows - 1U) * kCols + 1U], rogue::ACCENT_GREEN);
        EXPECT_EQ(vb.m_background[(kRows - 1U) * kCols + 1U], rogue::BAR_BACKGROUND);
        EXPECT_TRUE(isBoldAt(vb, kCols, kRows - 1U, 1U));
    }

    // Case B: filterMode=true, non-empty query, custom statusMessage
    {
        rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };
        rogue::GraphMenuModel model{};
        model.m_title = "History";
        model.m_filterMode = true;
        model.m_fileFilterQuery = "sess";
        model.m_statusMessage = "Status updated.";

        rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, kCols, kRows);

        const std::string titleRow{ extractAsciiRow(vb, kCols, 0U, 0U, 45U) };
        EXPECT_NE(titleRow.find("[History]"), std::string::npos);
        EXPECT_EQ(titleRow.find("[DRIFT LOCKED]"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[0U * kCols + 1U], rogue::ACCENT_BLUE);

        const std::string filterRow{ extractAsciiRow(vb, kCols, 1U, 0U, kCols) };
        EXPECT_NE(filterRow.find("[FILTER> sess_] |"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[1U * kCols + 1U], rogue::ACCENT_GREEN);
        EXPECT_TRUE(isBoldAt(vb, kCols, 1U, 1U));

        const std::string statusRow{ extractAsciiRow(vb, kCols, kRows - 1U, 0U, kCols) };
        EXPECT_NE(statusRow.find("Status updated."), std::string::npos);
        EXPECT_EQ(vb.m_foreground[(kRows - 1U) * kCols + 1U], rogue::ACCENT_GREEN);
    }
}

// -----------------------------------------------------------------------------
// 4. Left Pane: Empty State, Badges, Row Styling & Scroll Offset
// -----------------------------------------------------------------------------

TEST(GraphMenuViewTest, LeftPaneHandlesEmptyStateBadgesRowColorsAndScrolling)
{
    constexpr uint32_t kCols{ 100U };
    constexpr uint32_t kRows{ 8U }; // maxVisible = 8 - 5 = 3 rows

    // Empty rows -> "(no history entries)" + preview header without revision ID
    {
        rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };
        rogue::GraphMenuModel model{};
        model.m_title = "Empty";
        model.m_showDiffPreview = true;
        rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, kCols, kRows);

        EXPECT_NE(extractAsciiRow(vb, kCols, 3U, 0U, 50U).find("(no history entries)"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[3U * kCols + 2U], rogue::ACCENT_BLUE);

        const std::string previewHdr{ extractAsciiRow(vb, kCols, 0U, 51U, 49U) };
        EXPECT_NE(previewHdr.find("[Diff Preview]"), std::string::npos);
        EXPECT_NE(extractAsciiRow(vb, kCols, 3U, 51U, 49U).find("(no preview)"), std::string::npos);
    }

    // 5 rows with cursor on index 4 (tests scrollOffset = 4 - 3 + 1 = 2 -> visible rows: 2, 3, 4)
    {
        rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };
        rogue::GraphMenuModel model{};
        model.m_title = "DAG";
        model.m_showDiffPreview = false;
        model.m_rows = {
            makeRow(10ULL, "rev0", "* ", "scrolled_out_0"),
            makeRow(11ULL, "rev1", "* ", "scrolled_out_1"),
            makeRow(12ULL, "rev2", "@ ", "current_row", true, false),     // visible line 0 (row 3)
            makeRow(13ULL, "rev3", "* ", "regular_row", false, true),     // visible line 1 (row 4)
            makeRow(14ULL, "rev4", "* ", "cursor_row", false, true)       // visible line 2 (row 5)
        };
        model.m_cursor = 4ULL;
        model.m_anchorA = 13ULL;
        model.m_anchorB = 14ULL;

        rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, kCols, kRows);

        const std::string vis0{ extractAsciiRow(vb, kCols, 3U, 0U, 50U) };
        const std::string vis1{ extractAsciiRow(vb, kCols, 4U, 0U, 50U) };
        const std::string vis2{ extractAsciiRow(vb, kCols, 5U, 0U, 50U) };

        // Row 2 (current, not cursor): yellow bold text on normal background
        EXPECT_NE(vis0.find("  @ rev2 current_row"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[3U * kCols + 2U], rogue::ACCENT_YELLOW);
        EXPECT_EQ(vb.m_background[3U * kCols + 0U], rogue::BACKGROUND);
        EXPECT_TRUE(isBoldAt(vb, kCols, 3U, 2U));

        // Row 3 (selected + Anchor A, not cursor): regular foreground, not bold
        EXPECT_NE(vis1.find("  * rev3 [*][A] regular_row"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[4U * kCols + 2U], rogue::FOREGROUND);
        EXPECT_EQ(vb.m_background[4U * kCols + 0U], rogue::BACKGROUND);
        EXPECT_FALSE(isBoldAt(vb, kCols, 4U, 2U));

        // Row 4 (cursor + selected + Anchor B): inverted green bg, bold
        EXPECT_NE(vis2.find("> * rev4 [*][B] cursor_row"), std::string::npos);
        EXPECT_EQ(vb.m_foreground[5U * kCols + 0U], rogue::BACKGROUND);
        EXPECT_EQ(vb.m_background[5U * kCols + 0U], rogue::ACCENT_GREEN);
        EXPECT_EQ(vb.m_background[5U * kCols + 49U], rogue::ACCENT_GREEN);
        EXPECT_TRUE(isBoldAt(vb, kCols, 5U, 0U));

        // State Preview header includes cursor revision ID
        const std::string previewHdr{ extractAsciiRow(vb, kCols, 0U, 51U, 49U) };
        EXPECT_NE(previewHdr.find("[State Preview: rev4]"), std::string::npos);
    }
}

// -----------------------------------------------------------------------------
// 5. Right Pane: Preview Buffer Rendering (Empty, CRLF, Tabs, UTF-8 Wide, Clip)
// -----------------------------------------------------------------------------

TEST(GraphMenuViewTest, RightPaneRendersEmptyBufferCrlfTabsWideUtf8AndLineTruncation)
{
    constexpr uint32_t kCols{ 80U };
    constexpr uint32_t kRows{ 9U }; // maxVisible = 4, leftWidth = 40, sepCol = 40, previewX = 41, previewWidth = 39

    rogue::GraphMenuModel model{};
    model.m_title = "Preview";
    model.m_rows.push_back(makeRow(1ULL, "deadbeef", "@ ", "node"));

    // Empty preview buffer (non-null, logicalSize == 0) shows "(no preview)"
    {
        rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };
        rogue::Buffer emptyBuf{};
        model.m_previewBuffer = &emptyBuf;

        rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, kCols, kRows);
        EXPECT_NE(extractAsciiRow(vb, kCols, 3U, 41U, 39U).find("(no preview)"), std::string::npos);
    }

    // Populated buffer exercising: CRLF, tab->4 spaces, wide CJK (width 2), narrow UTF-8 (é),
    // horizontal clipping (> 39 cols), and vertical truncation (> 4 lines)
    {
        rogue::ViewBuffer vb{ makeFilledView(kCols, kRows) };
        rogue::Buffer previewBuf{};
        // "中" = U+4E2D (display width 2), "é" = U+00E9 (display width 1)
        previewBuf.m_data.insert(
            "line1\r\n"
            "\tindented\n"
            "\xE4\xB8\xAD\xC3\xA9" "X\n"
            "0123456789012345678901234567890123456789_OVERFLOW\n"
            "line5_should_not_render\n");
        model.m_previewBuffer = &previewBuf;

        rogue::renderGraphMenu(model, vb, kCols, kRows, 0U, 0U, kCols, kRows);

        // Line 0 (row 3): "line1" with '\r' stripped
        EXPECT_EQ(extractAsciiRow(vb, kCols, 3U, 41U, 6U), "line1 ");

        // Line 1 (row 4): '\t' expanded to 4 spaces followed by "indented"
        EXPECT_EQ(extractAsciiRow(vb, kCols, 4U, 41U, 12U), "    indented");

        // Line 2 (row 5): '中' at col 41, trailing pad ' ' at col 42, 'é' at col 43, 'X' at col 44
        EXPECT_EQ(vb.m_codepoints[5U * kCols + 41U], U'中');
        EXPECT_EQ(vb.m_codepoints[5U * kCols + 42U], U' ');
        EXPECT_EQ(vb.m_codepoints[5U * kCols + 43U], U'é');
        EXPECT_EQ(vb.m_codepoints[5U * kCols + 44U], U'X');
        EXPECT_EQ(vb.m_foreground[5U * kCols + 41U], rogue::FOREGROUND);

        // Line 3 (row 6): clipped cleanly at previewWidth == 39 (last cell is '8', no overflow into row 7)
        EXPECT_EQ(vb.m_codepoints[6U * kCols + 79U], U'8');

        // Row 7 is bottomSepY ('-'), confirming line 5 was truncated and did not overwrite dividers
        EXPECT_EQ(vb.m_codepoints[7U * kCols + 41U], U'-');
    }
}
