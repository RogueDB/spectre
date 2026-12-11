#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "document/appearance.h"
#include "document/buffer.h"
#include "protocol/types.h"
#include "view/window.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] Buffer makeBuffer(const std::string_view text, const std::string_view path = "test.cpp")
        {
            Buffer buf{};
            buf.m_id = 1U;
            buf.setFilePath(path);
            if(!text.empty())
            {
                buf.m_data.insert(text);
                buf.m_data.moveCursor(0ULL);
            }

            return buf;
        }
    }

    // =========================================================================
    // 1. VisualRange & Free Helpers
    // =========================================================================

    TEST(WindowHelpersTest, VisualRangeAndFreeHelpers)
    {
        // VisualRange::empty & contains
        constexpr VisualRange emptyRange{ 5ULL, 5ULL };
        constexpr VisualRange invertedRange{ 8ULL, 3ULL };
        constexpr VisualRange validRange{ 2ULL, 6ULL };

        EXPECT_TRUE(emptyRange.empty());
        EXPECT_TRUE(invertedRange.empty());
        EXPECT_FALSE(validRange.empty());

        EXPECT_FALSE(validRange.contains(1ULL));
        EXPECT_TRUE(validRange.contains(2ULL));
        EXPECT_TRUE(validRange.contains(5ULL));
        EXPECT_FALSE(validRange.contains(6ULL));

        // isOffsetInVisualRanges: empty span, inside, outside, boundary
        EXPECT_FALSE(isOffsetInVisualRanges({}, 0ULL));
        const std::array<VisualRange, 2> ranges{
            VisualRange{ 2ULL, 5ULL },
            VisualRange{ 10ULL, 12ULL }
        };

        EXPECT_FALSE(isOffsetInVisualRanges(ranges, 1ULL));
        EXPECT_TRUE(isOffsetInVisualRanges(ranges, 2ULL));
        EXPECT_FALSE(isOffsetInVisualRanges(ranges, 5ULL));
        EXPECT_TRUE(isOffsetInVisualRanges(ranges, 11ULL));

        EXPECT_FALSE(isOffsetInVisualRanges(ranges, 12ULL));

        // sanitizeDisplayCodepoint: control chars, ASCII, Unicode, out-of-range
        EXPECT_EQ(sanitizeDisplayCodepoint(U'A'), U'A');
        EXPECT_EQ(sanitizeDisplayCodepoint(U'\u00E9'), U'\u00E9');
        EXPECT_NE(sanitizeDisplayCodepoint(U'\0'), U'\0');
        EXPECT_NE(sanitizeDisplayCodepoint(static_cast<char32_t>(0x07U)), static_cast<char32_t>(0x07U));

        (void)sanitizeDisplayCodepoint(static_cast<char32_t>(0x110000U));

        // computeGlyphDisplayWidth: tab stops, ASCII, newline, wide CJK
        EXPECT_EQ(computeGlyphDisplayWidth(U'a', 0U), 1U);
        EXPECT_EQ(computeGlyphDisplayWidth(U'\t', 0U), kTabStopWidth);
        EXPECT_EQ(computeGlyphDisplayWidth(U'\t', 1U), kTabStopWidth - 1U);
        EXPECT_EQ(computeGlyphDisplayWidth(U'\t', kTabStopWidth), kTabStopWidth);

        EXPECT_GE(computeGlyphDisplayWidth(U'\u4E2D', 0U), 1U);

        // clampCodepointOffset: empty buffer, ASCII, mid-UTF8 byte, past-end
        const Buffer emptyBuf{ makeBuffer("") };
        EXPECT_EQ(clampCodepointOffset(emptyBuf, 0ULL), 0ULL);
        EXPECT_EQ(clampCodepointOffset(emptyBuf, 50ULL), 0ULL);

        // "a" (0) + "é" (1..2) + "b" (3) => size 4
        const Buffer utf8Buf{ makeBuffer("a\xC3\xA9""b") };
        EXPECT_EQ(clampCodepointOffset(utf8Buf, 0ULL), 0ULL);
        EXPECT_EQ(clampCodepointOffset(utf8Buf, 1ULL), 1ULL);
        EXPECT_EQ(clampCodepointOffset(utf8Buf, 2ULL), 1ULL); // continuation byte snapped back

        EXPECT_EQ(clampCodepointOffset(utf8Buf, 3ULL), 3ULL);
        EXPECT_EQ(clampCodepointOffset(utf8Buf, 999ULL), utf8Buf.m_data.logicalSize());

        // SecondaryCursor comparators
        SecondaryCursor c1{};
        c1.m_offset = 4ULL;
        SecondaryCursor c2{};
        c2.m_offset = 10ULL;

        EXPECT_TRUE(compareSecondaryCursorLess(c1, c2));
        EXPECT_FALSE(compareSecondaryCursorLess(c2, c1));
        EXPECT_FALSE(compareSecondaryCursorLess(c1, c1));
        EXPECT_TRUE(compareSecondaryCursorOffsetLess(c1, 5ULL));

        EXPECT_FALSE(compareSecondaryCursorOffsetLess(c1, 4ULL));
    }

    // =========================================================================
    // 2. Bounds, Geometry, Buffer Binding & Move Semantics
    // =========================================================================

    TEST(WindowTest, BoundsGeometryBindBufferAndMove)
    {
        Window win{ 7U, 1U };
        EXPECT_EQ(win.m_id, 7U);
        EXPECT_EQ(win.m_bufferId, 1U);

        // Zero / min bounds
        win.setBounds(0U, 0U, 0U, 0U, 0U);
        EXPECT_EQ(win.getTextWidth(), 0U);
        EXPECT_EQ(win.getTextHeight(), 0U);

        // Width <= gutterWidth and height == 1 with header
        win.m_gutterWidth = 6U;
        win.m_showHeader = true;
        win.setBounds(2U, 3U, 4U, 1U, 1U);
        EXPECT_EQ(win.getTextWidth(), 0U);

        EXPECT_EQ(win.getTextHeight(), 0U);

        // Normal bounds with and without header
        win.setBounds(2U, 3U, 40U, 12U, 2U);
        EXPECT_EQ(win.getTextWidth(), 34U);
        EXPECT_EQ(win.getTextHeight(), 11U);
        EXPECT_EQ(win.getLocalIndex(2U, 5U), 2U * 40U + 5U);

        win.m_showHeader = false;
        EXPECT_EQ(win.getTextHeight(), 12U);
        win.m_showHeader = true;

        // bindBuffer persists previous cursor/scroll and restores next buffer's saved state
        Buffer prevDoc{ makeBuffer("first\nsecond\nthird\n", "a.cpp") };
        prevDoc.m_id = 1U;
        Buffer nextDoc{ makeBuffer("alpha\nbeta\ngamma\n", "b.cpp") };
        nextDoc.m_id = 2U;

        nextDoc.m_savedCursorOffset = 6ULL;
        nextDoc.m_savedScrollOffset = 1U;
        nextDoc.m_savedPreferredColumn = 2U;

        win.m_cursorIndex = 5ULL;
        win.m_scrollOffset = 2U;
        win.m_preferredColumn = 4U;

        win.bindBuffer(prevDoc, nextDoc);
        EXPECT_EQ(prevDoc.m_savedCursorOffset, 5ULL);
        EXPECT_EQ(prevDoc.m_savedScrollOffset, 2U);
        EXPECT_EQ(prevDoc.m_savedPreferredColumn, 4U);

        EXPECT_EQ(win.m_bufferId, 2U);
        EXPECT_EQ(win.m_cursorIndex, 6ULL);
        EXPECT_EQ(win.m_scrollOffset, 1U);
        EXPECT_EQ(win.m_preferredColumn, 2U);

        // Move constructor preserves state
        Window moved{ std::move(win) };
        EXPECT_EQ(moved.m_id, 7U);
        EXPECT_EQ(moved.m_bufferId, 2U);
    }

    // =========================================================================
    // 3. Multi-Cursor Operations & Undo/Redo Batch Counters
    // =========================================================================

    TEST(WindowTest, MultiCursorOperationsAndUndoBatches)
  {
      const Buffer doc{ makeBuffer("line0\nline1\nline2\nline3\n") };
      Window win{ 1U, doc.m_id };
      win.m_cursorIndex = 0ULL;

      EXPECT_FALSE(win.hasMultipleCursors());
      EXPECT_EQ(win.totalCursorCount(), 1ULL);
      EXPECT_FALSE(win.hasSecondaryCursorAt(6ULL));

      // Add two secondary cursors (out of order)
      EXPECT_TRUE(win.addSecondaryCursor(doc, 12ULL, 0U));
      EXPECT_TRUE(win.addSecondaryCursor(doc, 6ULL, 0U));
      EXPECT_TRUE(win.hasMultipleCursors());
      EXPECT_EQ(win.totalCursorCount(), 3ULL);

      EXPECT_TRUE(win.hasSecondaryCursorAt(6ULL));
      EXPECT_TRUE(win.hasSecondaryCursorAt(12ULL));

      // Duplicate secondary cursor rejected
      EXPECT_FALSE(win.addSecondaryCursor(doc, 6ULL, 0U));

      // Toggle returns false when removing existing, true when re-adding
      EXPECT_FALSE(win.toggleSecondaryCursor(doc, 6ULL, 0U));
      EXPECT_FALSE(win.hasSecondaryCursorAt(6ULL));
      EXPECT_TRUE(win.toggleSecondaryCursor(doc, 6ULL, 0U));
      EXPECT_TRUE(win.hasSecondaryCursorAt(6ULL));

      // Remove nonexistent -> false; remove existing -> true
      EXPECT_FALSE(win.removeSecondaryCursorAt(999ULL));
      EXPECT_TRUE(win.removeSecondaryCursorAt(6ULL));
      EXPECT_EQ(win.totalCursorCount(), 2ULL);

      // Per-cursor yanks cleared cleanly
      win.m_hasPrimaryYank = true;
      win.m_primaryYankText = "abc";
      win.m_secondaryCursors[0].m_hasYank = true;
      win.m_secondaryCursors[0].m_yankText = "def";

      win.clearPerCursorYanks();
      EXPECT_FALSE(win.m_hasPrimaryYank);
      EXPECT_TRUE(win.m_primaryYankText.empty());
      EXPECT_FALSE(win.m_secondaryCursors[0].m_hasYank);

      EXPECT_TRUE(win.m_secondaryCursors[0].m_yankText.empty());

      // normalizeCursors clamps out-of-bounds and merges duplicate with primary
      win.m_cursorIndex = 12ULL;
      win.m_secondaryCursors.push_back(SecondaryCursor{ .m_offset = 9999ULL });
      win.normalizeCursors(doc, true);
      EXPECT_FALSE(win.hasSecondaryCursorAt(12ULL));

      for(const SecondaryCursor& sc : win.m_secondaryCursors)
      {
          EXPECT_LE(sc.m_offset, doc.m_data.logicalSize());
      }

      // snapToFirstCursor promotes the lowest secondary cursor to primary
      win.clearSecondaryCursors();
      (void)win.addSecondaryCursor(doc, 2ULL, 0U);
      win.snapToFirstCursor(doc);
      EXPECT_FALSE(win.hasMultipleCursors());

      EXPECT_EQ(win.m_cursorIndex, 2ULL);

      win.clearSecondaryCursors();
      EXPECT_EQ(win.totalCursorCount(), 1ULL);

      // Undo/Redo batch counters
      EXPECT_EQ(win.consumeUndoBatchSize(), 1U);
      EXPECT_EQ(win.consumeRedoBatchSize(), 1U);

      win.recordUndoBatch(3U);
      win.recordUndoBatch(2U);
      EXPECT_EQ(win.consumeUndoBatchSize(), 2U);
      win.pushRedoBatch(2U);

      EXPECT_EQ(win.consumeRedoBatchSize(), 2U);
      win.pushUndoBatchFromRedo(2U);
      EXPECT_EQ(win.consumeUndoBatchSize(), 2U);

      win.invalidateCursorUndoBatches();
      EXPECT_TRUE(win.m_undoBatchSizes.empty());
      EXPECT_TRUE(win.m_redoBatchSizes.empty());
  }

    // =========================================================================
    // 4. Selection & Visual Range Computation
    // =========================================================================

    TEST(WindowTest, SelectionAndComputeVisualRange)
    {
        const Buffer doc{ makeBuffer("abc\ndef\nghi\n") };
        Window win{ 1U, doc.m_id };
        win.m_cursorIndex = 1ULL; // 'b'

        win.beginSelection(doc, false);
        EXPECT_TRUE(win.m_selectionActive);
        EXPECT_FALSE(win.m_selectionLinewise);
        EXPECT_EQ(win.m_visualAnchor, 1ULL);

        win.m_cursorIndex = 5ULL; // 'e'
        const VisualRange charRange{ win.computeVisualRange(doc, win.m_visualAnchor, win.m_cursorIndex, false) };
        EXPECT_FALSE(charRange.empty());
        EXPECT_EQ(charRange.m_begin, 1ULL);

        EXPECT_GT(charRange.m_end, 5ULL);

        // Reverse direction (cursor < anchor) produces identical range
        const VisualRange revRange{ win.computeVisualRange(doc, 5ULL, 1ULL, false) };
        EXPECT_EQ(revRange.m_begin, charRange.m_begin);
        EXPECT_EQ(revRange.m_end, charRange.m_end);

        // Linewise selection spans full lines
        const VisualRange lineRange{ win.computeVisualRange(doc, 1ULL, 5ULL, true) };
        EXPECT_EQ(lineRange.m_begin, 0ULL);
        EXPECT_GE(lineRange.m_end, 8ULL);

        // Swap anchors swaps cursor and visualAnchor
        win.swapSelectionAnchors();
        EXPECT_EQ(win.m_cursorIndex, 1ULL);
        EXPECT_EQ(win.m_visualAnchor, 5ULL);

        win.clearSelection();
        EXPECT_FALSE(win.m_selectionActive);
        EXPECT_FALSE(win.m_selectionLinewise);
    }

    // =========================================================================
    // 5. Scroll, Visual Position, Metrics & Rendering
    // =========================================================================

    TEST(WindowTest, ScrollMetricsAndRenderingAllBranches)
    {
        // Multi-line buffer with a wrapped long line
        std::string content{};
        for(int i{ 0 }; i < 30; ++i)
        {
            content += "line_" + std::to_string(i) + "_payload_text\n";
        }

        Buffer doc{ makeBuffer(content, "render.cpp") };
        doc.setLineTagged(1U, true);

        Window win{ 1U, doc.m_id };
        win.m_gutterWidth = 6U;
        win.m_showHeader = true;
        win.setBounds(0U, 0U, 24U, 10U, 0U);

        // Visual position & cursor metrics at start, middle, and end
        uint32_t vRow{ 0U };
        uint32_t vCol{ 0U };
        win.getCursorVisualPosition(doc, 0ULL, vRow, vCol);
        EXPECT_EQ(vRow, 0U);

        EXPECT_EQ(vCol, 0U);
        EXPECT_EQ(win.getCursorVisualRow(doc, 0ULL), 0U);

        const size_t endOff{ doc.m_data.logicalSize() };
        win.getCursorVisualPosition(doc, endOff, vRow, vCol);
        EXPECT_GT(vRow, 0U);

        // snapScrollOffset & centerScrollOffset
        win.snapScrollOffset(doc, endOff);
        EXPECT_GT(win.m_scrollOffset, 0U);

        win.centerScrollOffset(doc, endOff / 2ULL);
        win.m_cursorIndex = endOff / 2ULL;

        size_t curLine{ 0ULL };
        size_t totLines{ 0ULL };
        size_t curCol{ 0ULL };
        size_t totCols{ 0ULL };

        win.computeCursorMetrics(doc, curLine, totLines, curCol, totCols);
        EXPECT_GE(curLine, 1ULL);
        EXPECT_GE(totLines, 30ULL);

        // advanceToScrollOffset
        size_t lineNum{ 0ULL };
        bool isCont{ false };
        const size_t scrollByte{ win.advanceToScrollOffset(doc, 3ULL, lineNum, isCont) };
        EXPECT_GT(scrollByte, 0ULL);

        EXPECT_GE(lineNum, 1ULL);

        // Render active window with header, macro badge, multi-cursor, and selection
        win.m_isRecordingMacro = true;
        win.m_recordingSlot = 1U;
        win.m_multiCursorBadge = true;
        win.m_searchMatchInfo = "1/5";

        win.m_inFunction = true;
        win.m_currentFunctionName = "main";
        win.beginSelection(doc, false);
        win.render(doc, true, true);

        // Render inactive window
        win.render(doc, false, false);

        // Render empty document (tagged & untagged)
        const Buffer emptyDoc{ makeBuffer("", "[No Name]") };
        win.m_cursorIndex = 0ULL;
        win.m_scrollOffset = 0U;
        win.render(emptyDoc, true, true);

        win.renderEmptyDocument(true, true);
        win.renderEmptyDocument(false, false);

        // Direct rendering leaf primitives (including out-of-bounds safety)
        win.clearHeaderRow(FOREGROUND, BACKGROUND);
        const uint32_t nextCol{ win.blitHeaderText("Header", 0U, FOREGROUND, BACKGROUND) };
        EXPECT_EQ(nextCol, 6U);
        (void)win.blitHeaderText("ClippedTextBeyondWidth", 20U, FOREGROUND, BACKGROUND);

        win.clearDocumentBody();
        win.renderLineNumber(1U, 42ULL, false);
        win.renderLineNumber(2U, 42ULL, true);
        win.renderPhantomCursor(1U, 0U, false);

        win.renderPhantomCursor(1U, 2U, true);
        win.renderPhantomCursor(999U, 999U, false); // out-of-bounds no-op

        // Zero-sized window render must not crash
        win.setBounds(0U, 0U, 0U, 0U, 0U);
        win.render(doc, true, true);
    }
}