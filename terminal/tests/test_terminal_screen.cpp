#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "document/appearance.h"
#include "document/buffer.h"
#include "terminal/terminal_screen.h"

namespace rogue
{
    // =========================================================================
    // 1. Pure CSI / SGR / Color / Prompt Helpers
    // =========================================================================

    TEST(TerminalScreenHelpersTest, ParseCsiNumericParams)
    {
        // Empty
        EXPECT_TRUE(parseCsiNumericParams("").empty());

        // Single and multi-parameter sequences
        const auto single{ parseCsiNumericParams("42") };
        ASSERT_EQ(single.size(), 1ULL);
        EXPECT_EQ(single[0], 42U);

        const auto multi{ parseCsiNumericParams("1;31;44") };
        ASSERT_EQ(multi.size(), 3ULL);
        EXPECT_EQ(multi[0], 1U);
        EXPECT_EQ(multi[1], 31U);

        EXPECT_EQ(multi[2], 44U);

        // Leading, middle, and trailing empty fields default to 0
        const auto empties{ parseCsiNumericParams(";5;;") };
        ASSERT_GE(empties.size(), 3ULL);
        EXPECT_EQ(empties[0], 0U);
        EXPECT_EQ(empties[1], 5U);

        EXPECT_EQ(empties[2], 0U);

        // Private prefix / non-numeric characters handled safely
        const auto priv{ parseCsiNumericParams("?1049") };
        EXPECT_FALSE(priv.empty());

        // Very large / overflowing number doesn't crash
        const auto huge{ parseCsiNumericParams("99999999999999999999") };
        EXPECT_EQ(huge.size(), 1ULL);
    }

    TEST(TerminalScreenHelpersTest, ResolveAnsi16AndXterm256Colors)
    {
        // ANSI 16: min (0), standard (1..7), bright (8..15), out-of-range
        const uint32_t c0{ resolveAnsi16Color(0U) };
        const uint32_t c1{ resolveAnsi16Color(1U) };
        const uint32_t c15{ resolveAnsi16Color(15U) };
        EXPECT_NE(c0, c15);

        EXPECT_NE(c1, c15);

        // Out-of-range indices must not crash
        (void)resolveAnsi16Color(16U);
        (void)resolveAnsi16Color(std::numeric_limits<uint32_t>::max());

        // Xterm 256: 0..15 match ANSI 16
        for(uint32_t i{ 0U }; i < 16U; ++i)
        {
            EXPECT_EQ(resolveXterm256Color(i), resolveAnsi16Color(i));
        }

        // 6x6x6 color cube (16..231) and grayscale ramp (232..255)
        const uint32_t cubeMin{ resolveXterm256Color(16U) };
        const uint32_t cubeMid{ resolveXterm256Color(196U) };
        const uint32_t cubeMax{ resolveXterm256Color(231U) };
        EXPECT_NE(cubeMin, cubeMax);

        EXPECT_NE(cubeMid, cubeMin);

        const uint32_t grayMin{ resolveXterm256Color(232U) };
        const uint32_t grayMax{ resolveXterm256Color(255U) };
        EXPECT_NE(grayMin, grayMax);

        // Out-of-range Xterm 256
        (void)resolveXterm256Color(256U);
        (void)resolveXterm256Color(std::numeric_limits<uint32_t>::max());
    }

    TEST(TerminalScreenHelpersTest, ApplySgrParamsAllBranches)
    {
        TerminalCellStyle style{};

        // Bold, italic, underline, inverse on
        const std::array<uint32_t, 4> attrsOn{ 1U, 3U, 4U, 7U };
        applySgrParams(style, attrsOn);
        EXPECT_NE(style.m_attrs & TermAttrBold, 0U);
        EXPECT_NE(style.m_attrs & TermAttrItalic, 0U);

        EXPECT_NE(style.m_attrs & TermAttrUnderline, 0U);
        EXPECT_NE(style.m_attrs & TermAttrInverse, 0U);

        // Individual attribute resets (22, 23, 24, 27)
        const std::array<uint32_t, 4> attrsOff{ 22U, 23U, 24U, 27U };
        applySgrParams(style, attrsOff);
        EXPECT_EQ(style.m_attrs, TermAttrNone);

        // Standard 16 fg/bg + default resets (39, 49)
        const std::array<uint32_t, 2> stdColors{ 31U, 42U };
        applySgrParams(style, stdColors);
        EXPECT_EQ(style.m_fg, resolveAnsi16Color(1U));
        EXPECT_EQ(style.m_bg, resolveAnsi16Color(2U));

        const std::array<uint32_t, 2> brightColors{ 91U, 102U };
        applySgrParams(style, brightColors);
        EXPECT_EQ(style.m_fg, resolveAnsi16Color(9U));
        EXPECT_EQ(style.m_bg, resolveAnsi16Color(10U));

        const std::array<uint32_t, 2> resetFgBg{ 39U, 49U };
        applySgrParams(style, resetFgBg);
        EXPECT_EQ(style.m_fg, FOREGROUND);
        EXPECT_EQ(style.m_bg, BACKGROUND);

        // 256-color fg/bg (38;5;n and 48;5;n)
        const std::array<uint32_t, 6> xterm256{ 38U, 5U, 196U, 48U, 5U, 236U };
        applySgrParams(style, xterm256);
        EXPECT_EQ(style.m_fg, resolveXterm256Color(196U));
        EXPECT_EQ(style.m_bg, resolveXterm256Color(236U));

        // 24-bit truecolor fg/bg (38;2;r;g;b and 48;2;r;g;b)
        const std::array<uint32_t, 10> trueColor{ 38U, 2U, 0x12U, 0x34U, 0x56U, 48U, 2U, 0xABU, 0xCDU, 0xEFU };
        applySgrParams(style, trueColor);
        EXPECT_EQ(style.m_fg, 0x123456U);
        EXPECT_EQ(style.m_bg, 0xABCDEFU);

        // Truncated / malformed extended SGR sequences must not crash or corrupt
        const std::array<uint32_t, 2> trunc256{ 38U, 5U };
        const std::array<uint32_t, 4> truncRgb{ 48U, 2U, 10U, 20U };
        const std::array<uint32_t, 2> badExt{ 38U, 9U };
        applySgrParams(style, trunc256);

        applySgrParams(style, truncRgb);
        applySgrParams(style, badExt);

        // Empty span resets to defaults
        applySgrParams(style, {});
        EXPECT_EQ(style.m_fg, FOREGROUND);
        EXPECT_EQ(style.m_bg, BACKGROUND);
        EXPECT_EQ(style.m_attrs, TermAttrNone);
    }

    TEST(TerminalScreenHelpersTest, FormatPromptAndStyledFrameApplication)
    {
        EXPECT_FALSE(formatTerminalPrompt("").empty());
        EXPECT_FALSE(formatTerminalPrompt(".").empty());
        EXPECT_FALSE(formatTerminalPrompt("/").empty());
        EXPECT_NE(formatTerminalPrompt("/home/user/project").find("project"), std::string::npos);

        EXPECT_NE(formatTerminalPrompt("C:\\dev\\rogue\\").find("rogue"), std::string::npos);

        TerminalRenderedFrame frame{};
        // Empty segment is a no-op
        appendStyledUtf8Segment(frame, "", FOREGROUND, BACKGROUND, TermAttrNone);
        EXPECT_TRUE(frame.m_text.empty());

        // Styled segments with bold, italic, underline, inverse
        appendStyledUtf8Segment(frame, "AB", 0xFF0000U, 0x001122U, TermAttrBold | TermAttrItalic);
        appendStyledUtf8Segment(frame, "CD", 0x00FF00U, 0x223344U, TermAttrUnderline | TermAttrInverse);
        EXPECT_EQ(frame.m_text, "ABCD");
        EXPECT_FALSE(frame.m_foreground.empty());

        EXPECT_FALSE(frame.m_background.empty());

        // appendStyledTerminalLine with empty and populated line
        TerminalLine emptyLine{};
        appendStyledTerminalLine(frame, emptyLine);

        TerminalLine line{};
        line.push_back(TerminalCell{ U'X', 0x112233U, BACKGROUND, TermAttrBold });
        line.push_back(TerminalCell{ U' ', FOREGROUND, BACKGROUND, TermAttrNone });
        appendStyledTerminalLine(frame, line);

        EXPECT_NE(frame.m_text.find('X'), std::string::npos);

        // applyTerminalFrameToBuffer transfers text and style tables
        Buffer buf{};
        applyTerminalFrameToBuffer(std::move(frame), buf);
        EXPECT_NE(buf.m_data.toString().find("ABCD"), std::string::npos);
        EXPECT_FALSE(buf.m_foreground.empty());
    }

    // =========================================================================
    // 2. TerminalScreen — Construction, Resize, Clear & VT100/ANSI Parsing
    // =========================================================================

    TEST(TerminalScreenTest, ConstructionResizeClearAndLineCap)
    {
        // Min/zero dimensions clamped to >= 1
        TerminalScreen minScreen{ 0U, 0U, 0ULL };
        EXPECT_GE(minScreen.rows(), 1U);
        EXPECT_GE(minScreen.cols(), 1U);

        // Resize to zero, then grow, then shrink
        minScreen.resize(0U, 0U);
        EXPECT_GE(minScreen.rows(), 1U);
        EXPECT_GE(minScreen.cols(), 1U);

        minScreen.resize(10U, 40U);
        EXPECT_EQ(minScreen.rows(), 10U);
        EXPECT_EQ(minScreen.cols(), 40U);

        // Small maxLines cap enforces scrollback eviction
        TerminalScreen capped{ 3U, 20U, 5ULL };
        for(int i{ 0 }; i < 12; ++i)
        {
            capped.feed("line_" + std::to_string(i) + "\r\n");
        }

        EXPECT_LE(capped.totalLineCount(), 5ULL);

        // Shrink clamps cursor inside new dimensions
        capped.resize(2U, 5U);
        EXPECT_LT(capped.cursorRow(), 2U);
        EXPECT_LT(capped.cursorCol(), 5U);

        // Clear resets scrollback and cursor
        capped.clear();
        EXPECT_EQ(capped.scrollbackLineCount(), 0ULL);
        EXPECT_EQ(capped.cursorRow(), 0U);
        EXPECT_EQ(capped.cursorCol(), 0U);
    }

    TEST(TerminalScreenTest, FeedAnsiControlCsiOscDcsUtf8AndAltScreen)
    {
        TerminalScreen screen{ 4U, 12U, 100ULL };

        // Empty feed is a no-op
        screen.feed("");
        EXPECT_EQ(screen.cursorRow(), 0U);
        EXPECT_EQ(screen.cursorCol(), 0U);

        // Basic text, CR, LF, BS, TAB
        screen.feed("Hi\t!");
        EXPECT_GT(screen.cursorCol(), 2U);
        screen.feed("\b?");
        screen.feed("\r\nNext");

        // Split UTF-8 sequence across two feed() calls (U+2713 '✓' = E2 9C 93)
        screen.feed("\xE2\x9C");
        screen.feed("\x93");
        size_t cursorOff{ 0ULL };
        const std::string textUtf8{ screen.renderToText(cursorOff) };

        EXPECT_NE(textUtf8.find("\xE2\x9C\x93"), std::string::npos);

        // CSI cursor positioning, movement, save/restore, and erase
        screen.feed("\x1b[2;3H"); // Row 2, Col 3 (0-based: 1, 2)
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 2U);

        screen.feed("\x1b[1A\x1b[2C\x1b[1B\x1b[1D");
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 3U);

        // Save/restore cursor via ESC 7 / ESC 8 and CSI s / CSI u
        screen.feed("\x1b""7\x1b[1;1H\x1b""8");
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 3U);

        // Reverse index (ESC M)
        screen.feed("\x1b[1;1H\x1bM");
        EXPECT_EQ(screen.cursorRow(), 0U);

        // SGR + Erase in line (K) + Erase in display (J)
        screen.feed("\x1b[1;31mRed\x1b[0m\x1b[K");
        const TerminalRenderedFrame styledFrame{ screen.renderToFrame() };
        EXPECT_FALSE(styledFrame.m_foreground.empty());

        // OSC window title (BEL terminated and ST terminated)
        screen.feed("\x1b]0;RogueShell\x07");
        EXPECT_EQ(screen.oscTitle(), "RogueShell");

        screen.feed("\x1b]2;NewTitle\x1b\\");
        EXPECT_EQ(screen.oscTitle(), "NewTitle");

        // DCS sequence is consumed without leaking into visible text
        screen.feed("\x1bP1$qignored\x1b\\OK");
        const std::string afterDcs{ screen.renderToText(cursorOff) };
        EXPECT_EQ(afterDcs.find("ignored"), std::string::npos);
        EXPECT_NE(afterDcs.find("OK"), std::string::npos);

        // Alternate screen enter (?1049h) and leave (?1049l)
        EXPECT_FALSE(screen.isAlternateScreen());
        screen.feed("\x1b[?1049hAltContent");
        EXPECT_TRUE(screen.isAlternateScreen());
        EXPECT_NE(screen.renderToText(cursorOff).find("AltContent"), std::string::npos);

        screen.feed("\x1b[?1049l");
        EXPECT_FALSE(screen.isAlternateScreen());
        EXPECT_EQ(screen.renderToText(cursorOff).find("AltContent"), std::string::npos);
    }

    // =========================================================================
    // 3. TerminalScreen — Pending Input Editing, History & Commit
    // =========================================================================

    TEST(TerminalScreenTest, PendingInputEditingUtf8AndCursorBounds)
    {
        TerminalScreen screen{ 6U, 40U };
        screen.setPrompt("$ ");
        EXPECT_EQ(screen.prompt(), "$ ");

        // Operations on empty pending input are safe no-ops
        screen.backspacePendingInput();
        screen.deletePendingInput();
        screen.movePendingCursorLeft();
        screen.movePendingCursorRight();

        screen.movePendingCursorHome();
        screen.movePendingCursorEnd();
        EXPECT_TRUE(screen.pendingInput().empty());
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);

        // Append ASCII + UTF-8 codepoint (U+00E9 'é' = 2 bytes) + text
        screen.appendPendingInput(U'a');
        screen.appendPendingInput(U'\u00E9');
        screen.appendPendingInputText("bc");
        EXPECT_EQ(screen.pendingInput(), "a\xC3\xA9""bc");

        EXPECT_EQ(screen.pendingCursorByte(), screen.pendingInput().size());

        // Move left across 'c', 'b', 'é' (2 bytes), 'a'
        screen.movePendingCursorLeft(); // before 'c'
        screen.movePendingCursorLeft(); // before 'b'
        const size_t beforeB{ screen.pendingCursorByte() };
        EXPECT_EQ(beforeB, 3ULL);

        screen.movePendingCursorLeft(); // before 'é'
        EXPECT_EQ(screen.pendingCursorByte(), 1ULL);

        // Delete 'é' in place
        screen.deletePendingInput();
        EXPECT_EQ(screen.pendingInput(), "abc");
        EXPECT_EQ(screen.pendingCursorByte(), 1ULL);

        // Backspace 'a'
        screen.backspacePendingInput();
        EXPECT_EQ(screen.pendingInput(), "bc");
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);

        // Home / End / Clear
        screen.movePendingCursorEnd();
        EXPECT_EQ(screen.pendingCursorByte(), 2ULL);
        screen.movePendingCursorHome();
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);

        screen.clearPendingInput();
        EXPECT_TRUE(screen.pendingInput().empty());
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);
    }

    TEST(TerminalScreenTest, CommandHistoryAndCommitPendingInputLine)
    {
        TerminalScreen screen{ 8U, 40U };
        screen.setPrompt("> ");

        // Empty history navigation returns false
        EXPECT_FALSE(screen.historyPrevious());
        EXPECT_FALSE(screen.historyNext());
        EXPECT_TRUE(screen.commandHistory().empty());

        // Committing empty line returns "\n" and does not pollute history
        EXPECT_EQ(screen.commitPendingInputLine(false), "\n");
        EXPECT_TRUE(screen.commandHistory().empty());

        // Commit two commands (one echoed, one not)
        screen.appendPendingInputText("ls -la");
        EXPECT_EQ(screen.commitPendingInputLine(true), "ls -la\n");
        EXPECT_TRUE(screen.pendingInput().empty());

        screen.appendPendingInputText("git status");
        EXPECT_EQ(screen.commitPendingInputLine(false), "git status\n");

        ASSERT_EQ(screen.commandHistory().size(), 2ULL);
        EXPECT_EQ(screen.commandHistory()[0], "ls -la");
        EXPECT_EQ(screen.commandHistory()[1], "git status");

        // Type draft, browse up twice, then back down to restore draft
        screen.appendPendingInputText("draft_cmd");

        EXPECT_TRUE(screen.historyPrevious());
        EXPECT_EQ(screen.pendingInput(), "git status");

        EXPECT_TRUE(screen.historyPrevious());
        EXPECT_EQ(screen.pendingInput(), "ls -la");

        // At oldest entry, historyPrevious returns false
        EXPECT_FALSE(screen.historyPrevious());
        EXPECT_EQ(screen.pendingInput(), "ls -la");

        EXPECT_TRUE(screen.historyNext());
        EXPECT_EQ(screen.pendingInput(), "git status");

        EXPECT_TRUE(screen.historyNext());
        EXPECT_EQ(screen.pendingInput(), "draft_cmd");

        // Past newest entry, historyNext returns false
        EXPECT_FALSE(screen.historyNext());

        // Render includes prompt, echoed command, and current pending draft
        size_t cursorByte{ 0ULL };
        const std::string rendered{ screen.renderToText(cursorByte) };
        EXPECT_NE(rendered.find("ls -la"), std::string::npos);
        EXPECT_NE(rendered.find("> draft_cmd"), std::string::npos);

        EXPECT_LE(cursorByte, rendered.size());
    }
}