#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "protocol/types.h"
#include "view/graph_menu_model.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] Buffer makeBuffer(const std::string_view text)
        {
            Buffer buf{};
            buf.m_id = 1U;
            if(!text.empty())
            {
                buf.m_data.insert(text);
                buf.m_data.moveCursor(0ULL);
            }

            return buf;
        }

        [[nodiscard]] AsyncGraphRow makeGraphRow(
            const uint64_t nodeId,
            const bool selected = false,
            const std::string_view fileKey = "src/main.cpp",
            const std::string_view connectorRail = "")
        {
            AsyncGraphRow row{};
            row.m_nodeId = nodeId;
            row.m_fileKey = std::string{ fileKey };
            row.m_connectorRail = std::string{ connectorRail };

            row.m_selected = selected;
            return row;
        }
    }

    // =========================================================================
    // 1. Free Helpers: Preview Lines, Row Visual Height & Diff Focus Line
    // =========================================================================

    TEST(GraphMenuModelHelpersTest, CountLinesRowHeightAndDiffFocusLine)
    {
        // countGraphPreviewLines: empty, single line, multi-line
        const Buffer emptyBuf{ makeBuffer("") };
        EXPECT_LE(countGraphPreviewLines(emptyBuf), 1U);

        const Buffer singleLine{ makeBuffer("plain text") };
        EXPECT_EQ(countGraphPreviewLines(singleLine), 1U);

        const Buffer multiLine{ makeBuffer("l1\nl2\nl3\n") };
        EXPECT_GE(countGraphPreviewLines(multiLine), 3U);

        // graphRowVisualHeight: plain row vs row with connector rail
        const GraphRow plainRow{ makeGraphRow(1ULL, false, "src/main.cpp", "") };
        const GraphRow railRow{ makeGraphRow(2ULL, false, "src/main.cpp", "|\\") };
        EXPECT_EQ(graphRowVisualHeight(plainRow), 1ULL);
        EXPECT_GE(graphRowVisualHeight(railRow), 2ULL);

        // findGraphDiffFocusLine: empty, no diff markers, deletion-only, and "+ " priority
        EXPECT_EQ(findGraphDiffFocusLine(emptyBuf), 0ULL);
        EXPECT_EQ(findGraphDiffFocusLine(singleLine), 0ULL);

        const Buffer delOnlyBuf{ makeBuffer(" ctx\n- removed\n") };
        EXPECT_EQ(findGraphDiffFocusLine(delOnlyBuf), 2ULL);

        const Buffer diffBuf{ makeBuffer(" int x = 1;\n" "- int y = 2;\n" "+ int y = 3;\n") };

        EXPECT_EQ(findGraphDiffFocusLine(diffBuf), 3ULL);
    }

    // =========================================================================
    // 2. Cursor, Clamping, Movement, Scrolling & Reset
    // =========================================================================

    TEST(GraphMenuModelTest, CursorMovementScrollingAndReset)
    {
        GraphMenuModel model{};

        // Empty rows: safe no-ops
        EXPECT_EQ(model.cursorRow(), nullptr);
        model.m_cursor = 7ULL;
        model.m_scrollRowIndex = 4ULL;
        model.clampCursor();

        EXPECT_EQ(model.m_cursor, 0ULL);
        EXPECT_EQ(model.m_scrollRowIndex, 0ULL);

        model.moveCursorBy(1);
        model.moveCursorBy(-1);
        model.syncScrollToCursor(0ULL);
        model.syncScrollToCursor(10ULL);

        EXPECT_EQ(model.cursorRow(), nullptr);

        // Populate 6 rows
        for(uint64_t id{ 1ULL }; id <= 6ULL; ++id)
        {
            model.m_rows.push_back(makeGraphRow(id));
        }

        // Clamp out-of-range cursor
        model.m_cursor = 99ULL;
        model.clampCursor();
        EXPECT_EQ(model.m_cursor, 5ULL);
        ASSERT_NE(model.cursorRow(), nullptr);

        EXPECT_EQ(model.cursorRow()->m_nodeId, 6ULL);

        // moveCursorBy: zero, negative, min/max int64 clamping
        model.moveCursorBy(0);
        EXPECT_EQ(model.m_cursor, 5ULL);

        model.moveCursorBy(-2);
        EXPECT_EQ(model.m_cursor, 3ULL);

        model.moveCursorBy(std::numeric_limits<int64_t>::min());
        EXPECT_EQ(model.m_cursor, 0ULL);

        model.moveCursorBy(std::numeric_limits<int64_t>::max());
        EXPECT_EQ(model.m_cursor, 5ULL);

        // syncScrollToCursor with 0 and small viewport
        model.syncScrollToCursor(0ULL);
        model.syncScrollToCursor(2ULL);
        EXPECT_GT(model.m_scrollRowIndex, 0ULL);

        model.m_cursor = 0ULL;
        model.syncScrollToCursor(2ULL);
        EXPECT_EQ(model.m_scrollRowIndex, 0ULL);

        // reset clears all fields to defaults
        model.m_visible = true;
        model.m_title = "History";
        model.m_fileFilterQuery = "main.cpp";
        model.m_hasAnchorA = true;

        model.m_anchorA = 10ULL;
        model.m_focusInPreview = true;
        model.m_previewScrollOffset = 5U;
        model.m_previewHorizontalOffset = 3U;

        model.reset();

        EXPECT_FALSE(model.m_visible);
        EXPECT_TRUE(model.m_rows.empty());
        EXPECT_EQ(model.m_cursor, 0ULL);
        EXPECT_EQ(model.m_scrollRowIndex, 0ULL);

        EXPECT_FALSE(model.m_hasAnchorA);
        EXPECT_FALSE(model.m_hasAnchorB);
        EXPECT_FALSE(model.m_focusInPreview);
        EXPECT_EQ(model.m_previewScrollOffset, 0U);

        EXPECT_EQ(model.m_previewHorizontalOffset, 0U);
    }

    // =========================================================================
    // 3. Marks, Anchors, Node Collection & applyRowsPreservingMarks
    // =========================================================================

    TEST(GraphMenuModelTest, MarksAnchorsSelectionAndPreserveMarks)
    {
        GraphMenuModel model{};
        model.m_fileKey = "src/main.cpp";

        // Empty model: mark/pin/collect are safe no-ops
        model.toggleCursorMark();
        model.pinAnchorA();
        model.pinAnchorB();
        EXPECT_FALSE(model.m_hasAnchorA);

        EXPECT_FALSE(model.m_hasAnchorB);
        EXPECT_TRUE(model.collectSelectedNodeIdsForCurrentFile().empty());

        const std::vector<AsyncGraphRow> initial{
            makeGraphRow(10ULL, false, "src/main.cpp"),
            makeGraphRow(20ULL, false, "src/main.cpp"),
            makeGraphRow(30ULL, false, "src/other.cpp")
        };
        model.applyRowsPreservingMarks(initial, true, 1ULL);

        ASSERT_EQ(model.m_rows.size(), 3ULL);
        EXPECT_EQ(model.m_cursor, 1ULL);

        // Toggle mark on node 20, then pin anchors A (node 20) and B (node 30)
        model.toggleCursorMark();
        EXPECT_TRUE(model.m_rows[1].m_selected);

        model.pinAnchorA();
        EXPECT_TRUE(model.m_hasAnchorA);
        EXPECT_EQ(model.m_anchorA, 20ULL);

        // On src/main.cpp, collect returns node 20
        const std::vector<uint64_t> selectedMain{ model.collectSelectedNodeIdsForCurrentFile() };
        ASSERT_EQ(selectedMain.size(), 1ULL);
        EXPECT_EQ(selectedMain[0], 20ULL);

        // Moving to src/other.cpp pins anchor B and collects 0 marked nodes for other.cpp
        model.m_cursor = 2ULL;
        model.pinAnchorB();
        EXPECT_TRUE(model.m_hasAnchorB);
        EXPECT_EQ(model.m_anchorB, 30ULL);

        EXPECT_TRUE(model.collectSelectedNodeIdsForCurrentFile().empty());

        // Re-applying rows preserves existing mark on node 20
        const std::vector<AsyncGraphRow> refreshed{
            makeGraphRow(10ULL, false, "src/main.cpp"),
            makeGraphRow(20ULL, false, "src/main.cpp"),
            makeGraphRow(40ULL, false, "src/main.cpp")
        };
        model.applyRowsPreservingMarks(refreshed, true, 1ULL);

        ASSERT_EQ(model.m_rows.size(), 3ULL);
        EXPECT_EQ(model.m_cursor, 1ULL);
        EXPECT_TRUE(model.m_rows[1].m_selected);

        // Applying empty incoming rows clears rows and resets cursor
        model.applyRowsPreservingMarks({}, false, 0ULL);
        EXPECT_TRUE(model.m_rows.empty());
        EXPECT_EQ(model.m_cursor, 0ULL);

        // clearMarksAndPins resets marks and both anchors
        model.applyRowsPreservingMarks(initial, false, 0ULL);
        model.m_cursor = 0ULL;
        model.toggleCursorMark();
        model.pinAnchorA();

        model.pinAnchorB();
        model.clearMarksAndPins();
        EXPECT_FALSE(model.m_hasAnchorA);
        EXPECT_FALSE(model.m_hasAnchorB);

        EXPECT_FALSE(model.m_rows[0].m_selected);
    }

    // =========================================================================
    // 4. Preview Focus & Vertical / Horizontal Scrolling
    // =========================================================================

    TEST(GraphMenuModelTest, PreviewFocusAndScrolling)
    {
        GraphMenuModel model{};

        EXPECT_FALSE(model.canFocusPreview());

        std::string content{};
        for(int i{ 0 }; i < 40; ++i)
        {
            content += (i == 25) ? "+ added_line_25\n" : ("  diff_line_" + std::to_string(i) + "\n");
        }

        const Buffer previewBuf{ makeBuffer(content) };

        model.m_previewBuffer = &previewBuf;
        EXPECT_TRUE(model.canFocusPreview());

        // Auto preview scroll in diff mode centers on "+ added_line_25"
        model.m_showDiffPreview = true;
        model.m_previewScrollManual = false;
        model.syncAutoPreviewScroll(10ULL);
        EXPECT_GT(model.m_previewScrollOffset, 0U);

        // Auto preview scroll in snapshot mode uses m_focusLine for non-root row
        model.m_rows.push_back(makeGraphRow(1ULL, false, "src/main.cpp"));
        model.m_cursor = 0ULL;
        model.m_showDiffPreview = false;
        model.m_focusLine = 20ULL;

        model.resetPreviewScroll();
        model.syncAutoPreviewScroll(10ULL);
        EXPECT_GT(model.m_previewScrollOffset, 0U);

        // Manual vertical scroll clamps at 0 and max
        model.scrollPreviewVertical(5, 10U);
        EXPECT_TRUE(model.m_previewScrollManual);
        const uint32_t scrolledDown{ model.m_previewScrollOffset };

        model.scrollPreviewVertical(std::numeric_limits<int32_t>::min(), 10U);
        EXPECT_EQ(model.m_previewScrollOffset, 0U);

        model.scrollPreviewVertical(10000, 10U);
        EXPECT_GE(model.m_previewScrollOffset, scrolledDown);

        // Horizontal scroll clamps at 0 on negative delta
        model.scrollPreviewHorizontal(-10);
        EXPECT_EQ(model.m_previewHorizontalOffset, 0U);
        model.scrollPreviewHorizontal(7);
        EXPECT_EQ(model.m_previewHorizontalOffset, 7U);

        model.scrollPreviewHorizontal(-2);
        EXPECT_EQ(model.m_previewHorizontalOffset, 5U);

        // resetPreviewScroll clears offsets and manual flag
        model.resetPreviewScroll();
        EXPECT_EQ(model.m_previewScrollOffset, 0U);
        EXPECT_EQ(model.m_previewHorizontalOffset, 0U);
        EXPECT_FALSE(model.m_previewScrollManual);
    }
}