#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>

#include "document/appearance.h"
#include "view/window.h"

namespace
{
    [[nodiscard]] std::string rowText(const rogue::Window& win, const uint32_t row, const uint32_t startCol, const uint32_t endCol)
    {
        std::string out{};
        for (uint32_t c{ startCol }; c < endCol && c < win.m_width; ++c)
        {
            const char32_t cp{ win.m_back.m_codepoints[win.getLocalIndex(row, c)] };
            out.push_back((cp < 0x80U) ? static_cast<char>(cp) : '?');
        }
        return out;
    }

    [[nodiscard]] bool getStyleBit(const std::vector<uint64_t>& bitset, const uint32_t cellIndex) noexcept
    {
        const size_t word{ static_cast<size_t>(cellIndex) >> 6ULL };
        if (word >= bitset.size()) return false;
        return (bitset[word] & (1ULL << (cellIndex & 63U))) != 0ULL;
    }

    void setEnvVar(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1);
        else unsetenv(name);
#endif
    }
} // namespace

class WindowTest : public ::testing::Test
{
protected:
    rogue::Buffer m_document{};
    rogue::Window m_window{ m_document };

    void SetUp() override
    {
        m_window.m_gutterWidth = 4U;
    }
};

TEST_F(WindowTest, BoundsRebindingAndDegenerateDimensions)
{
    const rogue::Window& constWin{ m_window };
    EXPECT_EQ(&m_window.getDocument(), &m_document);
    EXPECT_EQ(&constWin.getDocument(), &m_document);

    m_window.setBounds(0U, 0U, 0U, 0U, 0U);
    EXPECT_EQ(m_window.getTextWidth(), 0U);
    EXPECT_EQ(m_window.getTextHeight(), 0U);
    EXPECT_NO_THROW(m_window.clearHeaderRow(rogue::FOREGROUND, rogue::BACKGROUND));
    EXPECT_NO_THROW(m_window.clearDocumentBody());
    EXPECT_NO_THROW(m_window.renderHeader(true));
    EXPECT_NO_THROW(m_window.render(0ULL, 0ULL));

    m_window.setBounds(0U, 0U, 10U, 1U, 0U); // Header-only height
    EXPECT_EQ(m_window.getTextHeight(), 0U);
    EXPECT_NO_THROW(m_window.clearDocumentBody());
    EXPECT_NO_THROW(m_window.render(0ULL, 0ULL));

    m_window.setBounds(0U, 0U, 3U, 5U, 0U); // Width <= gutterWidth (textWidth == 0)
    EXPECT_EQ(m_window.getTextWidth(), 0U);
    EXPECT_NO_THROW(m_window.render(0ULL, 0ULL));

    // Same-document rebind normalizes cursors (merging when not in MC mode, preserving when in MC mode)
    m_document.m_data.insert("a€b");
    m_window.m_cursorIndex = 2ULL; // UTF-8 continuation byte inside '€' -> clamps to 1
    m_window.addSecondaryCursor(1ULL, 0U);
    m_window.m_isMultiCursorMode = true;
    m_window.setDocument(m_document);
    EXPECT_EQ(m_window.m_cursorIndex, 1ULL);
    EXPECT_EQ(m_window.m_secondaryCursors.size(), 1ULL);

    m_window.m_isMultiCursorMode = false;
    m_window.setDocument(m_document);
    EXPECT_EQ(m_window.m_cursorIndex, 1ULL);
    EXPECT_TRUE(m_window.m_secondaryCursors.empty());

    // Rebinding to another document clamps incoming saved UTF-8 continuation offset
    rogue::Buffer secondDoc{};
    secondDoc.m_data.insert("€Y");
    secondDoc.m_savedCursorOffset = 2ULL; // Inside '€' -> clamps to 0
    m_window.setDocument(secondDoc);
    EXPECT_EQ(m_window.m_cursorIndex, 0ULL);

    m_window.setBounds(0U, 0U, 10U, 3U, 0U);
    m_window.render(0ULL, 100ULL);
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 4U)], U'€');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 5U)], U'Y');
}

TEST_F(WindowTest, EmptyDocumentPhantomCursorAndLineNumbers)
{
    m_window.setBounds(0U, 0U, 10U, 5U, 0U);
    m_document.setLineTagged(1U, true);
    m_window.render(0ULL, 0ULL);

    // Tagged empty doc highlights row 1 text columns, with primary phantom cursor at col 4
    const uint32_t cursorIdx{ m_window.getLocalIndex(1U, 4U) };
    EXPECT_EQ(m_window.m_back.m_codepoints[cursorIdx], U' ');
    EXPECT_EQ(m_window.m_back.m_foreground[cursorIdx], rogue::BACKGROUND);
    EXPECT_EQ(m_window.m_back.m_background[cursorIdx], rogue::FOREGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 5U)], rogue::TAG_BACKGROUND);

    // Degenerate gutterWidth <= 1 skips line numbers; renderPhantomCursor out-of-bounds is a safe no-op
    m_window.m_gutterWidth = 1U;
    EXPECT_NO_THROW(m_window.renderEmptyDocument());
    EXPECT_NO_THROW(m_window.renderLineNumber(1U, 1ULL, false));
    EXPECT_NO_THROW(m_window.renderPhantomCursor(1U, 100U, true));
    m_window.m_gutterWidth = 4U;

    // Very large line number exceeding gutterWidth does not overrun gutter bounds
    EXPECT_NO_THROW(m_window.renderLineNumber(2U, 123456ULL, false));
    EXPECT_NO_THROW(m_window.renderLineNumber(2U, 1ULL, true)); // Continuation skips line number

    m_document.setLineTagged(1U, false);
    m_document.m_data.insert("HELLO\nWORLD");
    m_window.render(0ULL, 100ULL);
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 2U)], U'1');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 4U)], U'H');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(2U, 2U)], U'2');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(2U, 4U)], U'W');
}

TEST_F(WindowTest, SoftWrapContinuationGutterAndTaggedLineFullRowHighlight)
{
    m_window.setBounds(0U, 0U, 8U, 4U, 0U); // 4 gutter + 4 text
    m_document.m_data.insert("ABCDE\nXY");
    m_document.setLineTagged(2U, true);

    m_window.render(0ULL, 0ULL, true);

    // Row 1: Line 1 ("ABCD")
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 2U)], U'1');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 5U)], rogue::BACKGROUND);

    // Row 2: Continuation of Line 1 ("E") -> blank gutter
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(2U, 2U)], U' ');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(2U, 4U)], U'E');

    // Row 3: Line 2 ("XY") -> tagged line highlighted across full text width (cols 4..7)
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(3U, 2U)], U'2');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(3U, 4U)], rogue::TAG_BACKGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(3U, 7U)], rogue::TAG_BACKGROUND);
}

TEST_F(WindowTest, Utf8DoubleWidthGlyphsAndHeaderMetadata)
{
    m_window.setBounds(0U, 0U, 9U, 4U, 0U); // 4 gutter + 5 text
    m_document.m_data.insert("a€你好");
    m_document.m_filePath = "café.cpp";
    m_document.m_modified = true;

    m_window.render(0ULL, 4ULL, true); // Cursor on '你'

    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(0U, 3U)], U'é');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(0U, 8U)], U'*');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 6U)], U'你');
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 7U)], U' ');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 6U)], rogue::FOREGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 7U)], rogue::FOREGROUND);
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(2U, 4U)], U'好');
}

TEST_F(WindowTest, SnapScrollOffsetAdvanceToScrollOffsetAndVisualRowBranches)
{
    // Height 4 => 1 header row + 3 visible text rows (visual rows 0, 1, 2)
    m_window.setBounds(0U, 0U, 12U, 4U, 0U); // 4 gutter + 8 text
    m_document.m_data.insert("L0\r\nL1\nL2\nL3\nL4\nL5");

    // Visual row calculation ignores '\r' and clamps past EOF
    EXPECT_EQ(m_window.getCursorVisualRow(0ULL), 0U);
    EXPECT_EQ(m_window.getCursorVisualRow(4ULL), 1U);  // Start of "L1"
    EXPECT_EQ(m_window.getCursorVisualRow(999ULL), 5U); // Past EOF clamps to last row

    // advanceToScrollOffset skips '\r', newlines, and handles scrollOffset == 0 and past EOF
    size_t lineNum{ 0ULL };
    bool isCont{ true };
    EXPECT_EQ(m_window.advanceToScrollOffset(0ULL, lineNum, isCont), 0ULL);
    EXPECT_EQ(lineNum, 1ULL);
    EXPECT_FALSE(isCont);

    EXPECT_EQ(m_window.advanceToScrollOffset(2ULL, lineNum, isCont), 7ULL); // Start of "L2"
    EXPECT_EQ(lineNum, 3ULL);
    EXPECT_FALSE(isCont);

    EXPECT_EQ(m_window.advanceToScrollOffset(99ULL, lineNum, isCont), m_document.m_data.logicalSize());

    // Soft-wrap continuation in advanceToScrollOffset & getCursorVisualRow
    m_document.m_data.clear();
    m_document.m_data.insert("0123456789\nZ");
    EXPECT_EQ(m_window.getCursorVisualRow(9ULL), 1U);
    EXPECT_EQ(m_window.advanceToScrollOffset(1ULL, lineNum, isCont), 8ULL);
    EXPECT_EQ(lineNum, 1ULL);
    EXPECT_TRUE(isCont);

    // snapScrollOffset scrolls down, stays unchanged when in view, and scrolls up
    m_document.m_data.clear();
    m_document.m_data.insert("L0\nL1\nL2\nL3\nL4\nL5");
    m_window.snapScrollOffset(12ULL); // row 4 -> (4 - 3) + 1 = 2
    EXPECT_EQ(m_window.m_scrollOffset, 2U);

    m_window.snapScrollOffset(9ULL);  // row 3 is in [2, 4] -> unchanged
    EXPECT_EQ(m_window.m_scrollOffset, 2U);

    m_window.snapScrollOffset(3ULL);  // row 1 < 2 -> scrolls up to 1
    EXPECT_EQ(m_window.m_scrollOffset, 1U);

    m_window.snapScrollOffset(0ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 0U);

    // Zero text height (height == 1) and zero text width guards
    m_window.setBounds(0U, 0U, 12U, 1U, 0U);
    m_window.m_scrollOffset = 2U;
    m_window.snapScrollOffset(12ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 2U);

    m_window.setBounds(0U, 0U, 4U, 4U, 0U); // usableWidth == 0
    EXPECT_EQ(m_window.getCursorVisualRow(12ULL), 0U);
    EXPECT_EQ(m_window.advanceToScrollOffset(2ULL, lineNum, isCont), 0ULL);
}

TEST_F(WindowTest, SetDocumentSavesOutgoingAndRestoresIncomingCursorAndScroll)
{
    m_window.setBounds(0U, 0U, 20U, 6U, 0U);
    m_document.m_data.insert("a€🚀\nsecond line");
    m_window.m_cursorIndex = 4ULL; // On '🚀'
    m_window.m_scrollOffset = 1U;
    m_window.m_preferredColumn = 3U;

    rogue::Buffer docB{};
    docB.m_data.insert("first\nsecond\nthird\n");
    docB.m_savedCursorOffset = 6ULL; // Start of "second"
    docB.m_savedScrollOffset = 1U;
    docB.m_savedPreferredColumn = 2U;

    m_window.setDocument(docB);
    EXPECT_EQ(&m_window.getDocument(), &docB);
    EXPECT_EQ(m_window.m_cursorIndex, 6ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 1U);
    EXPECT_EQ(m_window.m_preferredColumn, 2U);
    EXPECT_EQ(m_document.m_savedCursorOffset, 4ULL);
    EXPECT_EQ(m_document.m_savedScrollOffset, 1U);
    EXPECT_EQ(m_document.m_savedPreferredColumn, 3U);

    // Switching back restores m_document's saved cursor, scroll, and preferred column
    m_window.setDocument(m_document);
    EXPECT_EQ(m_window.m_cursorIndex, 4ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 1U);
    EXPECT_EQ(m_window.m_preferredColumn, 3U);
}

TEST_F(WindowTest, SecondaryCursorAddRemoveToggleClampAndSortOrder)
{
    // "a€🚀\nxy" -> 'a':[0..1), '€':[1..4), '🚀':[4..8), '\n':[8..9), 'x':[9..10), 'y':[10..11)
    m_document.m_data.insert("a€🚀\nxy");
    const size_t total{ m_document.m_data.logicalSize() };
    EXPECT_EQ(total, 11ULL);
    EXPECT_FALSE(m_window.hasMultipleCursors());
    EXPECT_EQ(m_window.totalCursorCount(), 1ULL);

    // Add out-of-order, UTF-8 continuation byte (byte 5 inside '🚀' -> clamps to 4), and max offset
    EXPECT_TRUE(m_window.addSecondaryCursor(10ULL, 1U));
    EXPECT_TRUE(m_window.addSecondaryCursor(5ULL, 2U));
    EXPECT_TRUE(m_window.addSecondaryCursor(std::numeric_limits<size_t>::max(), 0U));
    EXPECT_FALSE(m_window.addSecondaryCursor(4ULL, 9U)); // Duplicate after clamping to 4 -> rejected

    ASSERT_EQ(m_window.m_secondaryCursors.size(), 3ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_offset, 4ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_preferredColumn, 2U);
    EXPECT_EQ(m_window.m_secondaryCursors[1].m_offset, 10ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[2].m_offset, total);

    EXPECT_TRUE(m_window.hasSecondaryCursorAt(4ULL));
    EXPECT_FALSE(m_window.hasSecondaryCursorAt(1ULL));
    EXPECT_TRUE(m_window.hasMultipleCursors());
    EXPECT_EQ(m_window.totalCursorCount(), 4ULL); // Primary at 0 + 3 secondary cursors

    // If primary overlaps a secondary cursor, totalCursorCount reflects distinct positions
    m_window.m_cursorIndex = 4ULL;
    EXPECT_EQ(m_window.totalCursorCount(), 3ULL);
    m_window.m_cursorIndex = 0ULL;

    // Toggle: true when adding, false when removing existing
    EXPECT_TRUE(m_window.toggleSecondaryCursor(1ULL, 1U));
    EXPECT_TRUE(m_window.hasSecondaryCursorAt(1ULL));
    EXPECT_FALSE(m_window.toggleSecondaryCursor(1ULL, 1U));
    EXPECT_FALSE(m_window.hasSecondaryCursorAt(1ULL));

    // Remove missing offset returns false; remove existing returns true
    EXPECT_FALSE(m_window.removeSecondaryCursorAt(999ULL));
    EXPECT_TRUE(m_window.removeSecondaryCursorAt(10ULL));
    EXPECT_EQ(m_window.m_secondaryCursors.size(), 2ULL);

    // clearPerCursorYanks clears yank data while keeping secondary cursors intact
    m_window.m_hasPrimaryYank = true;
    m_window.m_primaryYankText = "prim";
    m_window.m_primaryYankLinewise = true;
    m_window.m_secondaryCursors[0].m_hasYank = true;
    m_window.m_secondaryCursors[0].m_yankText = "sec";
    m_window.m_secondaryCursors[0].m_yankLinewise = true;

    m_window.clearPerCursorYanks();
    EXPECT_EQ(m_window.m_secondaryCursors.size(), 2ULL);
    EXPECT_FALSE(m_window.m_hasPrimaryYank);
    EXPECT_TRUE(m_window.m_primaryYankText.empty());
    EXPECT_FALSE(m_window.m_primaryYankLinewise);
    EXPECT_FALSE(m_window.m_secondaryCursors[0].m_hasYank);
    EXPECT_TRUE(m_window.m_secondaryCursors[0].m_yankText.empty());
    EXPECT_FALSE(m_window.m_secondaryCursors[0].m_yankLinewise);

    // clearSecondaryCursors clears both cursors and yanks; calling again on empty is a safe no-op
    m_window.m_hasPrimaryYank = true;
    m_window.m_primaryYankText = "again";
    m_window.clearSecondaryCursors();
    EXPECT_TRUE(m_window.m_secondaryCursors.empty());
    EXPECT_FALSE(m_window.hasMultipleCursors());
    EXPECT_FALSE(m_window.m_hasPrimaryYank);

    m_window.m_undoBatchSizes.push_back(2U);
    m_window.clearSecondaryCursors(); // Empty secondary list -> does not invalidate batches
    EXPECT_EQ(m_window.m_undoBatchSizes.size(), 1ULL);
}

TEST_F(WindowTest, NormalizeCursorsAndSnapToFirstCursorBranches)
{
    m_window.setBounds(0U, 0U, 20U, 3U, 0U);
    m_document.m_data.insert("L0\nL1\nL2\nL3\nL4\nL5\nL6\nL7\n");

    // Empty secondary list: normalizeCursors clamps primary only; snapToFirstCursor centers primary
    m_window.m_cursorIndex = 12ULL; // Row 4 ("L4")
    m_window.snapToFirstCursor();
    EXPECT_EQ(m_window.m_cursorIndex, 12ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 3U);

    // Merge mode (mergeWithPrimary = true): deduplicates secondary cursors, clamps offsets,
    // merges overlap with m_cursorIndex, and inherits secondary yank when primary has none
    m_window.m_cursorIndex = 6ULL; // "L2"
    m_window.m_hasPrimaryYank = false;
    m_window.m_undoBatchSizes.push_back(3U);
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 9999ULL, 0U, false, {}, false });
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 6ULL, 0U, true, "inherited", true });
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 3ULL, 1U, false, {}, false });
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 3ULL, 5U, false, {}, false });

    m_window.normalizeCursors(true);
    ASSERT_EQ(m_window.m_secondaryCursors.size(), 2ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_offset, 3ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[1].m_offset, m_document.m_data.logicalSize());
    EXPECT_TRUE(m_window.m_hasPrimaryYank);
    EXPECT_EQ(m_window.m_primaryYankText, "inherited");
    EXPECT_TRUE(m_window.m_primaryYankLinewise);
    EXPECT_TRUE(m_window.m_undoBatchSizes.empty()); // Deduplication invalidated undo batches

    // Merge mode when primary ALREADY has yank: existing primary yank is preserved (not overwritten)
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 6ULL, 0U, true, "should_not_overwrite", false });
    m_window.normalizeCursors(true);
    EXPECT_EQ(m_window.m_primaryYankText, "inherited");
    EXPECT_TRUE(m_window.m_primaryYankLinewise);

    // Non-merge mode (mergeWithPrimary = false): keeps secondary cursor at m_cursorIndex
    m_window.clearSecondaryCursors();
    m_window.m_cursorIndex = 12ULL; // Row 4 ("L4")
    m_window.m_preferredColumn = 1U;
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 15ULL, 0U, true, "second_sec", false });
    m_window.m_secondaryCursors.push_back(rogue::SecondaryCursor{ 12ULL, 1U, true, "first_sec", true });

    m_window.normalizeCursors(false);
    ASSERT_EQ(m_window.m_secondaryCursors.size(), 2ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_offset, 12ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[1].m_offset, 15ULL);

    // snapToFirstCursor promotes earliest secondary cursor (12ULL), transfers its yank, and centers scroll
    m_window.snapToFirstCursor();
    EXPECT_EQ(m_window.m_cursorIndex, 12ULL);
    EXPECT_EQ(m_window.m_preferredColumn, 1U);
    EXPECT_TRUE(m_window.m_hasPrimaryYank);
    EXPECT_EQ(m_window.m_primaryYankText, "first_sec");
    EXPECT_TRUE(m_window.m_primaryYankLinewise);
    ASSERT_EQ(m_window.m_secondaryCursors.size(), 1ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_offset, 15ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 3U); // Row 4 with textHeight 2 => halfH 1 => 4 - 1 = 3
}

TEST_F(WindowTest, UndoRedoBatchTrackingBoundariesAndInvalidation)
{
    // Empty stacks default to batch size 1
    EXPECT_EQ(m_window.consumeUndoBatchSize(), 1U);
    EXPECT_EQ(m_window.consumeRedoBatchSize(), 1U);

    // Zero batch size is ignored; positive & max uint32_t values are preserved
    m_window.recordUndoBatch(0U);
    m_window.pushRedoBatch(0U);
    m_window.pushUndoBatchFromRedo(0U);
    EXPECT_TRUE(m_window.m_undoBatchSizes.empty());
    EXPECT_TRUE(m_window.m_redoBatchSizes.empty());

    // Direct 0 sentinel in stacks clamps to 1U on consume
    m_window.m_undoBatchSizes.push_back(0U);
    m_window.m_redoBatchSizes.push_back(0U);
    EXPECT_EQ(m_window.consumeUndoBatchSize(), 1U);
    EXPECT_EQ(m_window.consumeRedoBatchSize(), 1U);

    const uint32_t maxU32{ std::numeric_limits<uint32_t>::max() };
    m_window.pushRedoBatch(maxU32);
    EXPECT_EQ(m_window.consumeRedoBatchSize(), maxU32);
    EXPECT_EQ(m_window.consumeRedoBatchSize(), 1U);

    m_window.pushUndoBatchFromRedo(2U);
    EXPECT_EQ(m_window.consumeUndoBatchSize(), 2U);

    // Recording a new undo batch clears stale redo batches
    m_window.pushRedoBatch(4U);
    m_window.recordUndoBatch(5U);
    EXPECT_TRUE(m_window.m_redoBatchSizes.empty());
    EXPECT_EQ(m_window.consumeUndoBatchSize(), 5U);

    // Adding/removing a cursor invalidates both undo and redo batch stacks
    m_window.recordUndoBatch(2U);
    m_window.pushRedoBatch(2U);
    m_window.addSecondaryCursor(0ULL, 0U);
    EXPECT_TRUE(m_window.m_undoBatchSizes.empty());
    EXPECT_TRUE(m_window.m_redoBatchSizes.empty());

    m_window.recordUndoBatch(2U);
    m_window.pushRedoBatch(2U);
    m_window.removeSecondaryCursorAt(0ULL);
    EXPECT_TRUE(m_window.m_undoBatchSizes.empty());
    EXPECT_TRUE(m_window.m_redoBatchSizes.empty());
}

TEST_F(WindowTest, MultiCursorRenderingPrimarySecondaryTabsEolEofAndHeaderBadges)
{
    // Width 12 => 4 gutter + 8 text; Height 5 => 1 header + 4 text rows
    // Row 1: "\tAB\n" -> '\t' at offset 0 (width 4 => cols 4..7), 'A' at offset 1 (col 8), 'B' at 2 (col 9), '\n' at 3 (col 10)
    // Row 2: "CD\n"  -> 'C' at offset 4 (col 4), 'D' at offset 5 (col 5), '\n' at 6 (col 6)
    // Row 3: "E"     -> 'E' at offset 7 (col 4), EOF at offset 8 (col 5)
    m_window.setBounds(0U, 0U, 12U, 5U, 0U);
    m_document.m_data.insert("\tAB\nCD\nE");
    m_document.m_filePath = "mc.txt";

    // Primary at 'A' (offset 1), secondary at '\t' (offset 0), '\n' (offset 3), 'D' (offset 5), EOF (offset 8)
    m_window.m_cursorIndex = 1ULL;
    m_window.addSecondaryCursor(0ULL, 0U);
    m_window.addSecondaryCursor(3ULL, 0U);
    m_window.addSecondaryCursor(5ULL, 0U);
    m_window.addSecondaryCursor(8ULL, 0U);
    m_window.m_isMultiCursorMode = true;
    m_window.m_undoBatchSizes.push_back(2U); // Must NOT be cleared by render()

    m_window.render(0ULL, m_window.m_cursorIndex, true);
    EXPECT_EQ(m_window.m_undoBatchSizes.size(), 1ULL);

    const std::string header{ rowText(m_window, 0U, 0U, 12U) };
    EXPECT_NE(header.find("mc.txt"), std::string::npos);

    // Secondary cursor on '\t' at (row 1, col 4) uses ACCENT_BLUE; tab padding at cols 5..7 uses BACKGROUND
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 4U)], rogue::ACCENT_BLUE);
    EXPECT_EQ(m_window.m_back.m_foreground[m_window.getLocalIndex(1U, 4U)], rogue::BACKGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 5U)], rogue::BACKGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 7U)], rogue::BACKGROUND);

    // Primary cursor on 'A' at (row 1, col 8) uses FOREGROUND
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(1U, 8U)], U'A');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 8U)], rogue::FOREGROUND);
    EXPECT_EQ(m_window.m_back.m_foreground[m_window.getLocalIndex(1U, 8U)], rogue::BACKGROUND);

    // Secondary phantom cursor at EOL '\n' on row 1 (col 10) uses ACCENT_BLUE
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 10U)], rogue::ACCENT_BLUE);

    // Secondary cursor on 'D' at (row 2, col 5) uses ACCENT_BLUE
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(2U, 5U)], U'D');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(2U, 5U)], rogue::ACCENT_BLUE);

    // Secondary phantom cursor at EOF after 'E' on row 3 (col 5) uses ACCENT_BLUE
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(3U, 4U)], U'E');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(3U, 5U)], rogue::ACCENT_BLUE);

    // Switching to another document clears secondary cursors and m_isMultiCursorMode
    rogue::Buffer other{};
    m_window.setDocument(other);
    EXPECT_FALSE(m_window.hasMultipleCursors());
    EXPECT_FALSE(m_window.m_isMultiCursorMode);
}

TEST_F(WindowTest, HeaderBadgesMetricsCenterScrollAndDisplayPathBranches)
{
    m_window.setBounds(0U, 0U, 80U, 5U, 0U);

    // Empty document metrics -> 1:1, 1:1
    size_t line{ 0ULL };
    size_t totalLines{ 0ULL };
    size_t col{ 0ULL };
    size_t totalCols{ 0ULL };
    m_window.computeCursorMetrics(line, totalLines, col, totalCols);
    EXPECT_EQ(line, 1ULL);
    EXPECT_EQ(totalLines, 1ULL);
    EXPECT_EQ(col, 1ULL);
    EXPECT_EQ(totalCols, 1ULL);

    // "ab\ncde\rfg\n": 3 lines; line 2 has 6 codepoints ("cde\rfg" -> totalCols == 7)
    m_document.m_data.insert("ab\ncde\rfg\n");
    m_window.m_cursorIndex = 5ULL; // 'e' on line 2, col 3
    m_window.computeCursorMetrics(line, totalLines, col, totalCols);
    EXPECT_EQ(line, 2ULL);
    EXPECT_EQ(totalLines, 3ULL);
    EXPECT_EQ(col, 3ULL);
    EXPECT_EQ(totalCols, 7ULL);

    // Cursor past end of buffer clamps cleanly to line 3, col 1
    m_window.m_cursorIndex = 999ULL;
    m_window.computeCursorMetrics(line, totalLines, col, totalCols);
    EXPECT_EQ(line, 3ULL);
    EXPECT_EQ(col, 1ULL);

    // resolveDisplayPath: empty, relative under current_path, HOME (~ and ~/sub), and unrelated absolute path
    m_document.m_filePath.clear();
    EXPECT_EQ(m_window.resolveDisplayPath(), "[No Name]");

    const std::filesystem::path cwdFile{ std::filesystem::current_path() / "sub" / "demo.cpp" };
    m_document.m_filePath = cwdFile.string();
    EXPECT_EQ(m_window.resolveDisplayPath(), (std::filesystem::path{ "sub" } / "demo.cpp").string());

    const char* savedHomeRaw{ std::getenv("HOME") };
    const std::string savedHome{ savedHomeRaw ? savedHomeRaw : "" };
    const bool hadHome{ savedHomeRaw != nullptr };
    const std::string fakeHome{ "/tmp/spectre_fake_home_xyz" };
    setEnvVar("HOME", fakeHome.c_str());

    m_document.m_filePath = fakeHome;
    EXPECT_EQ(m_window.resolveDisplayPath(), "~");
    m_document.m_filePath = fakeHome + "/notes.md";
    EXPECT_EQ(m_window.resolveDisplayPath(), "~/notes.md");

    m_document.m_filePath = "/var/tmp/unrelated_spectre_path.txt";
    EXPECT_EQ(m_window.resolveDisplayPath(), "/var/tmp/unrelated_spectre_path.txt");
    setEnvVar("HOME", hadHome ? savedHome.c_str() : nullptr);

    // Header badge rendering with [MC], [1x], [REC @1], inactive colors, and searchMatchInfo middle text
    m_window.setBounds(0U, 0U, 100U, 5U, 0U);
    m_document.m_filePath = "test.cpp";
    m_window.addSecondaryCursor(0ULL, 0U);
    m_window.m_isMultiCursorMode = true;
    m_window.m_isRecordingMacro = true;
    m_window.m_recordingSlot = 1U;
    m_window.m_searchMatchInfo = "1/3";
    m_window.renderHeader(true);

    const std::string hdrActive{ rowText(m_window, 0U, 0U, 100U) };
    EXPECT_NE(hdrActive.find("[MC]"), std::string::npos);
    EXPECT_NE(hdrActive.find("[1x]"), std::string::npos);
    EXPECT_NE(hdrActive.find("[REC @1]"), std::string::npos);
    EXPECT_NE(hdrActive.find("1/3"), std::string::npos);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(0U, 0U)], rogue::BAR_BACKGROUND);

    // Normal mode (not MC) shows totalCursorCount [2x]; inactive header uses BACKGROUND
    m_window.m_isMultiCursorMode = false;
    m_window.m_cursorIndex = 3ULL;
    m_window.renderHeader(false);
    const std::string hdrInactive{ rowText(m_window, 0U, 0U, 100U) };
    EXPECT_EQ(hdrInactive.find("[MC]"), std::string::npos);
    EXPECT_NE(hdrInactive.find("[2x]"), std::string::npos);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(0U, 0U)], rogue::BACKGROUND);

    // blitHeaderText: invalid UTF-8 emits replacement char (0xFFFD) and double-width char at right edge clips cleanly
    m_window.setBounds(0U, 0U, 6U, 2U, 0U);
    const uint32_t endColInvalid{ m_window.blitHeaderText(std::string_view{ "\xFF", 1ULL }, 0U, rogue::FOREGROUND, rogue::BACKGROUND) };
    EXPECT_EQ(endColInvalid, 1U);
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(0U, 0U)], 0xFFFDU);

    const uint32_t endColClip{ m_window.blitHeaderText("你", 5U, rogue::FOREGROUND, rogue::BACKGROUND) };
    EXPECT_EQ(endColClip, 5U); // Needs 2 cells, only 1 left -> stops without writing

    // centerScrollOffset: clamp to 0 near top, center on deeper row, and no-op at textHeight == 0
    m_window.setBounds(0U, 0U, 20U, 6U, 0U); // textHeight = 5, halfH = 2
    m_document.m_data.clear();
    m_document.m_data.insert("0\n1\n2\n3\n4\n5\n6\n7\n8\n");
    m_window.centerScrollOffset(2ULL);  // row 1 <= halfH => 0
    EXPECT_EQ(m_window.m_scrollOffset, 0U);
    m_window.centerScrollOffset(12ULL); // row 6 => 6 - 2 = 4
    EXPECT_EQ(m_window.m_scrollOffset, 4U);

    m_window.setBounds(0U, 0U, 20U, 1U, 0U);
    m_window.m_scrollOffset = 2U;
    m_window.centerScrollOffset(12ULL);
    EXPECT_EQ(m_window.m_scrollOffset, 2U);

    // Trailing newline renders line number 3 on row 3 when enough rows exist
    m_window.setBounds(0U, 0U, 20U, 5U, 0U);
    m_document.m_data.clear();
    m_document.m_data.insert("a\nb\n");
    m_window.render(0ULL, 4ULL, true);
    EXPECT_EQ(m_window.m_back.m_codepoints[m_window.getLocalIndex(3U, 2U)], U'3');
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(3U, 4U)], rogue::FOREGROUND);
}

TEST_F(WindowTest, StyleBitmaskPreservationAcross64BitWordBoundaries)
{
    // Width 70 spans across the 64-bit word boundary in row 0 and body rows
    m_window.setBounds(0U, 0U, 70U, 3U, 0U);
    m_document.m_data.insert("AB");
    m_document.m_foregroundOffset = { 0U, 1U };
    m_document.m_foreground = { rogue::ACCENT_GREEN, rogue::FOREGROUND };
    m_document.m_backgroundOffset = { 0U, 1U };
    m_document.m_background = { rogue::ACCENT_YELLOW, rogue::BACKGROUND };
    m_document.toggleBoldSpan(0U, 1U);
    m_document.toggleItalicSpan(0U, 1U);
    m_document.toggleUnderlineSpan(0U, 1U);

    m_window.render(0ULL, 1ULL, true); // Primary cursor on 'B'; 'A' keeps custom style & colors

    const uint32_t cellA{ m_window.getLocalIndex(1U, 4U) };
    EXPECT_EQ(m_window.m_back.m_foreground[cellA], rogue::ACCENT_GREEN);
    EXPECT_EQ(m_window.m_back.m_background[cellA], rogue::ACCENT_YELLOW);
    EXPECT_TRUE(getStyleBit(m_window.m_back.m_bold, cellA));
    EXPECT_TRUE(getStyleBit(m_window.m_back.m_italic, cellA));
    EXPECT_TRUE(getStyleBit(m_window.m_back.m_underline, cellA));

    // Set a bold bit on row 0, then clearDocumentBody() must preserve row 0 while clearing row 1
    m_window.m_back.m_bold[0] |= 1ULL;
    m_window.clearDocumentBody();
    EXPECT_TRUE(getStyleBit(m_window.m_back.m_bold, 0U));
    EXPECT_FALSE(getStyleBit(m_window.m_back.m_bold, cellA));

    // clearHeaderRow() clears row 0 bold bits across word 0 and word 1 without touching body cells
    const uint32_t bodyCell{ m_window.getLocalIndex(1U, 5U) };
    m_window.m_back.m_bold[bodyCell >> 6ULL] |= (1ULL << (bodyCell & 63U));
    m_window.clearHeaderRow(rogue::FOREGROUND, rogue::BACKGROUND);
    EXPECT_FALSE(getStyleBit(m_window.m_back.m_bold, 0U));
    EXPECT_TRUE(getStyleBit(m_window.m_back.m_bold, bodyCell));
}

TEST_F(WindowTest, VisualRangeCalculationBoundariesUtf8AndLinewise)
{
    // Empty document produces empty range and false selection queries
    const rogue::VisualRange emptyChar{ m_window.computeVisualRange(0ULL, 0ULL, false) };
    const rogue::VisualRange emptyLine{ m_window.computeVisualRange(0ULL, 0ULL, true) };
    EXPECT_TRUE(emptyChar.empty());
    EXPECT_TRUE(emptyLine.empty());
    EXPECT_FALSE(m_window.isOffsetVisuallySelected(0ULL));

    // "a€\nxyz\n": 'a':[0..1), '€':[1..4), '\n':[4..5), 'x':[5..6), 'y':[6..7), 'z':[7..8), '\n':[8..9)
    m_document.m_data.insert("a€\nxyz\n");

    // Characterwise forward & backward across multi-byte UTF-8 and continuation-byte clamping
    const rogue::VisualRange fwdUtf8{ m_window.computeVisualRange(0ULL, 1ULL, false) };
    EXPECT_EQ(fwdUtf8.m_begin, 0ULL);
    EXPECT_EQ(fwdUtf8.m_end, 4ULL); // Inclusive of full 3-byte '€'
    EXPECT_TRUE(fwdUtf8.contains(0ULL));
    EXPECT_TRUE(fwdUtf8.contains(3ULL));
    EXPECT_FALSE(fwdUtf8.contains(4ULL));

    const rogue::VisualRange bwdClamped{ m_window.computeVisualRange(2ULL, 0ULL, false) };
    EXPECT_EQ(bwdClamped.m_begin, 0ULL);
    EXPECT_EQ(bwdClamped.m_end, 4ULL);

    // Cursor past EOF clamps to logicalSize()
    const rogue::VisualRange eofRange{ m_window.computeVisualRange(5ULL, 999ULL, false) };
    EXPECT_EQ(eofRange.m_begin, 5ULL);
    EXPECT_EQ(eofRange.m_end, 9ULL);

    // Linewise: single line and multi-line (forward and backward)
    const rogue::VisualRange singleLine{ m_window.computeVisualRange(6ULL, 6ULL, true) };
    EXPECT_EQ(singleLine.m_begin, 5ULL);
    EXPECT_EQ(singleLine.m_end, 9ULL);

    const rogue::VisualRange multiLine{ m_window.computeVisualRange(7ULL, 1ULL, true) };
    EXPECT_EQ(multiLine.m_begin, 0ULL);
    EXPECT_EQ(multiLine.m_end, 9ULL);

    // Last line without trailing '\n'
    m_document.m_data.clear();
    m_document.m_data.insert("ab\ncd");
    const rogue::VisualRange noTrailNl{ m_window.computeVisualRange(4ULL, 3ULL, true) };
    EXPECT_EQ(noTrailNl.m_begin, 3ULL);
    EXPECT_EQ(noTrailNl.m_end, 5ULL);
}

TEST_F(WindowTest, VisualModeAnchorsSwapHighlightingAndHeaderBadges)
{
    // Width 14 => 4 gutter + 10 text; Height 4 => 1 header + 3 text rows
    m_window.setBounds(0U, 0U, 14U, 4U, 0U);
    m_document.m_data.insert("abcd\nefgh\n");
    m_document.m_filePath = "vis.cpp";

    // Primary at 'b' (1), secondary at 'f' (6)
    m_window.m_cursorIndex = 1ULL;
    ASSERT_TRUE(m_window.addSecondaryCursor(6ULL, 1U));

    // swapVisualAnchors is a no-op when not in Visual mode
    m_window.m_visualAnchor = 0ULL;
    m_window.swapVisualAnchors();
    EXPECT_EQ(m_window.m_cursorIndex, 1ULL);

    // Enter characterwise visual mode and extend both cursors right by 1 ('c' at 2, 'g' at 7)
    m_window.enterVisualMode(false);
    EXPECT_TRUE(m_window.m_isVisualMode);
    EXPECT_FALSE(m_window.m_isVisualLineMode);
    EXPECT_EQ(m_window.m_visualAnchor, 1ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_visualAnchor, 6ULL);

    m_window.m_cursorIndex = 2ULL;
    m_window.m_secondaryCursors[0].m_offset = 7ULL;

    EXPECT_TRUE(m_window.isOffsetVisuallySelected(1ULL));
    EXPECT_TRUE(m_window.isOffsetVisuallySelected(2ULL));
    EXPECT_FALSE(m_window.isOffsetVisuallySelected(3ULL));
    EXPECT_TRUE(m_window.isOffsetVisuallySelected(6ULL));
    EXPECT_TRUE(m_window.isOffsetVisuallySelected(7ULL));

    // Characterwise render: selected non-cursor cells use BAR_BACKGROUND; cursors stay FOREGROUND / ACCENT_BLUE
    m_window.render(0ULL, m_window.m_cursorIndex, true);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 4U)], rogue::BACKGROUND);     // 'a'
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 5U)], rogue::BAR_BACKGROUND); // 'b' (selected)
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 6U)], rogue::FOREGROUND);     // 'c' (primary)
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 7U)], rogue::BACKGROUND);     // 'd'

    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(2U, 4U)], rogue::BACKGROUND);     // 'e'
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(2U, 5U)], rogue::BAR_BACKGROUND); // 'f' (selected)
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(2U, 6U)], rogue::ACCENT_BLUE);    // 'g' (secondary)
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(2U, 7U)], rogue::BACKGROUND);     // 'h'

    // Wide window header displays [VIS] and [2x], then [V-LINE] when switched to linewise
    m_window.setBounds(0U, 0U, 80U, 4U, 0U);
    m_window.render(0ULL, m_window.m_cursorIndex, true);
    const std::string visHdr{ rowText(m_window, 0U, 0U, 80U) };
    EXPECT_NE(visHdr.find("[VIS]"), std::string::npos);
    EXPECT_NE(visHdr.find("[2x]"), std::string::npos);

    m_window.m_isVisualLineMode = true;
    m_window.render(0ULL, m_window.m_cursorIndex, true);
    const std::string vlineHdr{ rowText(m_window, 0U, 0U, 80U) };
    EXPECT_NE(vlineHdr.find("[V-LINE]"), std::string::npos);
    // Linewise highlights entire row 1 including col 4 ('a') and trailing empty cols (col 10)
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 4U)], rogue::BAR_BACKGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 10U)], rogue::BAR_BACKGROUND);
    EXPECT_EQ(m_window.m_back.m_background[m_window.getLocalIndex(1U, 6U)], rogue::FOREGROUND);

    // swapVisualAnchors swaps primary and secondary cursors with their anchors
    m_window.swapVisualAnchors();
    EXPECT_EQ(m_window.m_cursorIndex, 1ULL);
    EXPECT_EQ(m_window.m_visualAnchor, 2ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_offset, 6ULL);
    EXPECT_EQ(m_window.m_secondaryCursors[0].m_visualAnchor, 7ULL);

    // Switching documents clears visual state
    rogue::Buffer other{};
    m_window.setDocument(other);
    EXPECT_FALSE(m_window.m_isVisualMode);
    EXPECT_FALSE(m_window.m_isVisualLineMode);
}

