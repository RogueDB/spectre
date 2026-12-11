#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/terminal_screen.h"

namespace rogue
{
    class TerminalScreenTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] static std::string renderText(const TerminalScreen& screen, size_t* outCursor = nullptr)
        {
            size_t cursor{ 0ULL };
            std::string text{ screen.renderToText(cursor) };
            if (outCursor) *outCursor = cursor;
            return text;
        }
    };

    // =========================================================================
    // 1. Free Helpers: parseCsiNumericParams & encodeTerminalLineUtf8
    // =========================================================================

    TEST_F(TerminalScreenTest, ParseCsiNumericParams_EmptyPrefixesAndBoundaries)
    {
        EXPECT_TRUE(parseCsiNumericParams("").empty());
        EXPECT_TRUE(parseCsiNumericParams("?").empty());
        EXPECT_TRUE(parseCsiNumericParams(">").empty());
        EXPECT_TRUE(parseCsiNumericParams("!").empty());

        EXPECT_EQ(parseCsiNumericParams("12"), (std::vector<uint32_t>{ 12U }));
        EXPECT_EQ(parseCsiNumericParams("?1049;47"), (std::vector<uint32_t>{ 1049U, 47U }));
        EXPECT_EQ(parseCsiNumericParams(">1;2;3"), (std::vector<uint32_t>{ 1U, 2U, 3U }));
        EXPECT_EQ(parseCsiNumericParams(";;"), (std::vector<uint32_t>{ 0U, 0U, 0U }));
        EXPECT_EQ(parseCsiNumericParams(";5"), (std::vector<uint32_t>{ 0U, 5U }));
        EXPECT_EQ(parseCsiNumericParams("5;"), (std::vector<uint32_t>{ 5U, 0U }));
        EXPECT_EQ(parseCsiNumericParams("abc;42"), (std::vector<uint32_t>{ 0U, 42U }));
        EXPECT_EQ(parseCsiNumericParams("4294967295"), (std::vector<uint32_t>{ std::numeric_limits<uint32_t>::max() }));
    }

    TEST_F(TerminalScreenTest, EncodeTerminalLineUtf8_EmptySpacesNullAndMultibyte)
    {
        EXPECT_EQ(encodeTerminalLineUtf8(U""), "");
        EXPECT_EQ(encodeTerminalLineUtf8(U"    "), "");
        EXPECT_EQ(encodeTerminalLineUtf8(U"abc   "), "abc");
        EXPECT_EQ(encodeTerminalLineUtf8(U"  a b  "), "  a b");

        std::u32string withNull{ U'A', static_cast<char32_t>(0), U'B' };
        EXPECT_EQ(encodeTerminalLineUtf8(withNull), "AB");

        EXPECT_EQ(encodeTerminalLineUtf8(U"é€🚀 "), "é€🚀");
    }

    // =========================================================================
    // 2. Construction, Min Clamping, Clear & Resize
    // =========================================================================

    TEST_F(TerminalScreenTest, Constructor_MinClampAndDefaults)
    {
        const TerminalScreen minScreen{ 0U, 0U, 0ULL };
        EXPECT_EQ(minScreen.rows(), 1U);
        EXPECT_EQ(minScreen.cols(), 1U);
        EXPECT_EQ(minScreen.totalLineCount(), 1ULL);
        EXPECT_EQ(minScreen.cursorRow(), 0U);
        EXPECT_EQ(minScreen.cursorCol(), 0U);
        EXPECT_FALSE(minScreen.isAlternateScreen());
        EXPECT_EQ(minScreen.scrollbackLineCount(), 0ULL);
        EXPECT_TRUE(minScreen.oscTitle().empty());

        const TerminalScreen defaultScreen{};
        EXPECT_EQ(defaultScreen.rows(), 24U);
        EXPECT_EQ(defaultScreen.cols(), 80U);
    }

    TEST_F(TerminalScreenTest, Clear_ResetsAllStateAndBuffers)
    {
        TerminalScreen screen{ 3U, 10U, 20ULL };
        screen.feed("line1\nline2\nline3\nline4\n\033[?1049hALT\033[12");
        screen.appendPendingInputText("cmd");
        EXPECT_TRUE(screen.isAlternateScreen());
        EXPECT_GT(screen.scrollbackLineCount(), 0ULL);
        EXPECT_FALSE(screen.pendingInput().empty());

        screen.clear();
        EXPECT_FALSE(screen.isAlternateScreen());
        EXPECT_EQ(screen.scrollbackLineCount(), 0ULL);
        EXPECT_EQ(screen.cursorRow(), 0U);
        EXPECT_EQ(screen.cursorCol(), 0U);
        EXPECT_TRUE(screen.pendingInput().empty());
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);

        size_t cursor{ 99ULL };
        EXPECT_EQ(screen.renderToText(cursor), "");
        EXPECT_EQ(cursor, 0ULL);
    }

    TEST_F(TerminalScreenTest, Resize_GrowShrinkZeroClampAndScrollbackPush)
    {
        TerminalScreen screen{ 4U, 10U, 5ULL };
        screen.feed("L1\nL2\nL3\nL4");
        EXPECT_EQ(screen.cursorRow(), 3U);
        EXPECT_EQ(screen.cursorCol(), 2U);

        // Same size -> no-op
        screen.resize(4U, 10U);
        EXPECT_EQ(screen.rows(), 4U);
        EXPECT_EQ(screen.cols(), 10U);

        // Shrink rows -> top rows move to scrollback, cursor clamped
        screen.resize(2U, 5U);
        EXPECT_EQ(screen.rows(), 2U);
        EXPECT_EQ(screen.cols(), 5U);
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 2U);
        EXPECT_EQ(screen.scrollbackLineCount(), 2ULL);

        // Zero dimensions clamp to 1x1
        screen.resize(0U, 0U);
        EXPECT_EQ(screen.rows(), 1U);
        EXPECT_EQ(screen.cols(), 1U);
        EXPECT_EQ(screen.cursorRow(), 0U);
        EXPECT_EQ(screen.cursorCol(), 0U);

        // Grow back
        screen.resize(5U, 20U);
        EXPECT_EQ(screen.rows(), 5U);
        EXPECT_EQ(screen.cols(), 20U);
    }

    // =========================================================================
    // 3. Feed: Control Characters, Wrapping, UTF-8, Scrollback Cap
    // =========================================================================

    TEST_F(TerminalScreenTest, Feed_EmptyControlCharsTabsBackspaceAndWrap)
    {
        TerminalScreen screen{ 3U, 10U, 100ULL };
        screen.feed("");
        EXPECT_EQ(renderText(screen), "");

        // Backspace at col 0 stays at 0; ignored control chars (0x01, 0x07, 0x7F) dropped
        screen.feed("\b\x01\x07\x7F");
        EXPECT_EQ(screen.cursorCol(), 0U);
        EXPECT_EQ(renderText(screen), "");

        // Tab advances to col 8; typing past col 10 triggers deferred wrap on next char
        screen.feed("a\tbcd");
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 1U);
        EXPECT_EQ(renderText(screen), "a       bc\nd");

        // Carriage return + backspace in-place overwrite (progress bar simulation)
        screen.clear();
        screen.feed("dl 10%\rdl 100%\b!");
        EXPECT_EQ(renderText(screen), "dl 100!");
    }

    TEST_F(TerminalScreenTest, Feed_SplitUtf8AndInvalidUtf8Bytes)
    {
        TerminalScreen screen{ 2U, 20U, 100ULL };

        // Split 4-byte emoji 🚀 (F0 9F 9A 80) across two feed() calls
        const std::string emoji{ "🚀" };
        ASSERT_EQ(emoji.size(), 4ULL);
        screen.feed(std::string_view{ emoji.data(), 2ULL });
        EXPECT_EQ(renderText(screen), "");
        screen.feed(std::string_view{ emoji.data() + 2ULL, 2ULL });
        EXPECT_EQ(renderText(screen), "🚀");

        // Invalid lone continuation byte 0x80 skipped cleanly
        screen.feed("\x80ok");
        EXPECT_EQ(renderText(screen), "🚀ok");
    }

    TEST_F(TerminalScreenTest, Feed_Enforces5kLineCap)
    {
        constexpr size_t kCap{ 10ULL };
        TerminalScreen screen{ 3U, 20U, kCap };

        for (int i{ 1 }; i <= 25; ++i)
        {
            screen.feed("row-" + std::to_string(i) + "\n");
        }

        EXPECT_LE(screen.totalLineCount(), kCap);
        EXPECT_EQ(screen.scrollbackLineCount(), kCap - screen.rows());
        const std::string text{ renderText(screen) };
        EXPECT_EQ(text.find("row-1\n"), std::string::npos);
        EXPECT_NE(text.find("row-25"), std::string::npos);
    }

    // =========================================================================
    // 4. CSI & OSC Escape Sequences + Alternate Screen
    // =========================================================================

    TEST_F(TerminalScreenTest, Feed_CsiCursorMovementAndAddressing)
    {
        TerminalScreen screen{ 5U, 10U, 100ULL };

        // CUP (H / f) with explicit, default, and out-of-bounds coords
        screen.feed("\033[3;4H");
        EXPECT_EQ(screen.cursorRow(), 2U);
        EXPECT_EQ(screen.cursorCol(), 3U);

        screen.feed("\033[99;99f");
        EXPECT_EQ(screen.cursorRow(), 4U);
        EXPECT_EQ(screen.cursorCol(), 9U);

        screen.feed("\033[H");
        EXPECT_EQ(screen.cursorRow(), 0U);
        EXPECT_EQ(screen.cursorCol(), 0U);

        // Relative moves: B (down), C (right), A (up), D (left), G (col)
        screen.feed("\033[2B\033[5C");
        EXPECT_EQ(screen.cursorRow(), 2U);
        EXPECT_EQ(screen.cursorCol(), 5U);

        screen.feed("\033[10A\033[10D");
        EXPECT_EQ(screen.cursorRow(), 0U);
        EXPECT_EQ(screen.cursorCol(), 0U);

        screen.feed("\033[4G");
        EXPECT_EQ(screen.cursorCol(), 3U);

        // SGR colors stripped & unknown escape sequence returns cleanly to ground
        screen.feed("\033[31;1mRED\033[0m\033Xok");
        EXPECT_EQ(renderText(screen), "   REDok");

        // Overlong CSI parameter string (>64 bytes) handled safely
        const std::string longCsi{ "\033[" + std::string(80ULL, '1') + "mZ" };
        screen.clear();
        screen.feed(longCsi);
        EXPECT_EQ(renderText(screen), "Z");
    }

    TEST_F(TerminalScreenTest, Feed_CsiEraseLineEraseDisplayInsertDelete)
    {
        // EL (K) modes 0, 1, 2
        {
            TerminalScreen screen{ 2U, 10U, 100ULL };
            screen.feed("abcdef\033[1;4H\033[0K");
            EXPECT_EQ(renderText(screen), "abc");

            screen.clear();
            screen.feed("abcdef\033[1;3H\033[1K");
            EXPECT_EQ(renderText(screen), "   def");

            screen.clear();
            screen.feed("abcdef\033[2K");
            EXPECT_EQ(renderText(screen), "");
        }

        // ED (J) modes 0, 1, 2, 3
        {
            TerminalScreen screen{ 3U, 10U, 100ULL };
            screen.feed("1111\n2222\n3333\033[2;3H\033[0J");
            EXPECT_EQ(renderText(screen), "1111\n22");

            screen.clear();
            screen.feed("1111\n2222\n3333\033[2;2H\033[1J");
            EXPECT_EQ(renderText(screen), "\n  22\n3333");

            screen.clear();
            screen.feed("1111\n2222\033[2J");
            EXPECT_EQ(renderText(screen), "");

            screen.clear();
            screen.feed("1111\033[3J");
            EXPECT_EQ(renderText(screen), "");
        }

        // IL (L), DL (M), DCH (P)
        {
            TerminalScreen screen{ 3U, 10U, 100ULL };
            screen.feed("AAA\nBBB\nCCC\033[2;1H\033[1L");
            EXPECT_EQ(renderText(screen), "AAA\n\nBBB");

            screen.feed("\033[2;1H\033[1M");
            EXPECT_EQ(renderText(screen), "AAA\nBBB");

            screen.feed("\033[1;2H\033[1P");
            EXPECT_EQ(renderText(screen), "AA\nBBB");
        }
    }

    TEST_F(TerminalScreenTest, Feed_AlternateScreenIsolatesRefreshPrograms)
    {
        TerminalScreen screen{ 3U, 20U, 100ULL };
        screen.feed("primary-1\nprimary-2");
        const uint32_t savedRow{ screen.cursorRow() };
        const uint32_t savedCol{ screen.cursorCol() };

        // Enter alt screen (?1049h) and re-enter (idempotent)
        screen.feed("\033[?1049h\033[?1049h");
        EXPECT_TRUE(screen.isAlternateScreen());
        EXPECT_EQ(screen.totalLineCount(), 3ULL);

        // Simulate full-screen refresh program (top)
        screen.feed("\033[HFRAME 1\nCPU 10%\nMEM 20%\nEXTRA");
        EXPECT_EQ(screen.scrollbackLineCount(), 0ULL);
        EXPECT_NE(renderText(screen).find("CPU 10%"), std::string::npos);

        // Unknown private mode (?25l) ignored cleanly
        screen.feed("\033[?25l");
        EXPECT_TRUE(screen.isAlternateScreen());

        // Leave alt screen (?1049l) and leave again (idempotent)
        screen.feed("\033[?1049l\033[?1049l");
        EXPECT_FALSE(screen.isAlternateScreen());
        EXPECT_EQ(screen.cursorRow(), savedRow);
        EXPECT_EQ(screen.cursorCol(), savedCol);
        EXPECT_EQ(renderText(screen), "primary-1\nprimary-2");

        // Also verify ?47h / ?47l and ?1047h / ?1047l
        screen.feed("\033[?47hALT47\033[?47l");
        EXPECT_FALSE(screen.isAlternateScreen());
        screen.feed("\033[?1047hALT1047\033[?1047l");
        EXPECT_FALSE(screen.isAlternateScreen());
    }

    TEST_F(TerminalScreenTest, Feed_OscTitlesBelAndSt)
    {
        TerminalScreen screen{ 2U, 20U, 100ULL };

        screen.feed("\033]0;My Title\x07hello");
        EXPECT_EQ(screen.oscTitle(), "My Title");
        EXPECT_EQ(renderText(screen), "hello");

        screen.feed("\033]2;Second Title\033\\");
        EXPECT_EQ(screen.oscTitle(), "Second Title");

        // Non-title OSC ignored; OscEsc followed by non-backslash returns cleanly to ground
        screen.feed("\033]8;;https://example.com\x07\033]0;Ignored\033X!");
        EXPECT_EQ(screen.oscTitle(), "Second Title");
        EXPECT_EQ(renderText(screen), "hello!");
    }

    // =========================================================================
    // 5. Pending Input Editing & renderToText Cursor Mapping
    // =========================================================================

    TEST_F(TerminalScreenTest, PendingInput_EditingCursorMovementAndInvalidCodepoints)
    {
        TerminalScreen screen{ 4U, 40U, 100ULL };

        // Boundary no-ops on empty pending input
        screen.backspacePendingInput();
        screen.deletePendingInput();
        screen.movePendingCursorLeft();
        screen.movePendingCursorRight();
        screen.movePendingCursorHome();
        screen.movePendingCursorEnd();
        EXPECT_TRUE(screen.pendingInput().empty());
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);

        // Invalid codepoints ignored
        screen.appendPendingInput(0x00U);
        screen.appendPendingInput(0x1FU);
        screen.appendPendingInput(0x7FU);
        screen.appendPendingInput(0xD800U);
        screen.appendPendingInput(0x110000U);
        EXPECT_TRUE(screen.pendingInput().empty());

        // Valid ASCII + UTF-8 + control stripping in appendPendingInputText
        screen.appendPendingInputText("a\x01\x7Fb");
        screen.appendPendingInput(U'é');
        EXPECT_EQ(screen.pendingInput(), "abé");
        EXPECT_EQ(screen.pendingCursorByte(), 4ULL);

        // Move left across multi-byte 'é' and insert mid-line
        screen.movePendingCursorLeft();
        EXPECT_EQ(screen.pendingCursorByte(), 2ULL);
        screen.appendPendingInput(U'X');
        EXPECT_EQ(screen.pendingInput(), "abXé");
        EXPECT_EQ(screen.pendingCursorByte(), 3ULL);

        // Delete forward removes multi-byte 'é'
        screen.deletePendingInput();
        EXPECT_EQ(screen.pendingInput(), "abX");

        // Home, Right, Backspace, End, Clear
        screen.movePendingCursorHome();
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);
        screen.movePendingCursorRight();
        EXPECT_EQ(screen.pendingCursorByte(), 1ULL);
        screen.backspacePendingInput();
        EXPECT_EQ(screen.pendingInput(), "bX");
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);

        screen.movePendingCursorEnd();
        EXPECT_EQ(screen.pendingCursorByte(), 2ULL);
        screen.clearPendingInput();
        EXPECT_TRUE(screen.pendingInput().empty());
        EXPECT_EQ(screen.pendingCursorByte(), 0ULL);
    }

    TEST_F(TerminalScreenTest, CommitPendingInputLine_EchoVsNoEchoAndRenderCursor)
    {
        TerminalScreen screen{ 4U, 40U, 100ULL };
        screen.appendPendingInputText("echo hi");
        screen.movePendingCursorLeft(); // cursor between 'h' and 'i'

        size_t cursorByte{ 0ULL };
        const std::string staged{ screen.renderToText(cursorByte) };
        EXPECT_EQ(staged, "$ echo hi");
        EXPECT_EQ(cursorByte, staged.size() - 1ULL);

        // Commit with echoToScreen = true
        const std::string payload1{ screen.commitPendingInputLine(true) };
        EXPECT_EQ(payload1, "echo hi\n");
        EXPECT_TRUE(screen.pendingInput().empty());
        EXPECT_EQ(renderText(screen), "$ echo hi\n");

        // Commit with echoToScreen = false
        screen.appendPendingInputText("pwd");
        const std::string payload2{ screen.commitPendingInputLine(false) };
        EXPECT_EQ(payload2, "pwd\n");
        EXPECT_EQ(renderText(screen), "$ echo hi\n");
    }
    
    // =========================================================================
    // 6. Regressions: Bare-LF Staircase, Prompt Formatting, & 3-Byte VT Escapes
    // =========================================================================

    TEST_F(TerminalScreenTest, Regression_BareLineFeedResetsColumnNoStaircase)
    {
        TerminalScreen screen{ 6U, 40U, 100ULL };
        screen.feed("actor\nalgorithms\nBUILD\ncommands\n");

        EXPECT_EQ(screen.cursorRow(), 4U);
        EXPECT_EQ(screen.cursorCol(), 0U);
        EXPECT_EQ(renderText(screen), "actor\nalgorithms\nBUILD\ncommands\n");
    }

    TEST_F(TerminalScreenTest, Regression_PromptAlwaysShownOnInitialAndPostOutputLines)
    {
        const std::string prompt{ formatTerminalPrompt("/tmp/spectre") };
        EXPECT_TRUE(prompt.starts_with('['));
        EXPECT_TRUE(prompt.ends_with("@spectre]# "));

        // Empty and "." paths still produce valid "[user@dir]# " format
        EXPECT_TRUE(formatTerminalPrompt("").ends_with("]# "));
        EXPECT_TRUE(formatTerminalPrompt(".").ends_with("]# "));

        TerminalScreen screen{ 6U, 60U, 100ULL };
        screen.setPrompt("[dev@spectre]# ");
        EXPECT_EQ(screen.prompt(), "[dev@spectre]# ");

        // Initial blank screen renders prompt immediately with cursor at end of prompt
        size_t cursorByte{ 0ULL };
        EXPECT_EQ(screen.renderToText(cursorByte), "[dev@spectre]# ");
        EXPECT_EQ(cursorByte, screen.prompt().size());

        // Typing appends after prompt; committing echoes prompt + command and renders fresh prompt on next line
        screen.appendPendingInputText("ls");
        EXPECT_EQ(screen.renderToText(cursorByte), "[dev@spectre]# ls");
        EXPECT_EQ(cursorByte, screen.prompt().size() + 2ULL);

        const std::string sent{ screen.commitPendingInputLine(true) };
        EXPECT_EQ(sent, "ls\n");
        screen.feed("file1\nfile2\n");
        EXPECT_EQ(screen.renderToText(cursorByte), "[dev@spectre]# ls\nfile1\nfile2\n[dev@spectre]# ");
        EXPECT_EQ(cursorByte, std::string{ "[dev@spectre]# ls\nfile1\nfile2\n[dev@spectre]# " }.size());

        // Prompt is hidden while inside alternate screen and restored upon exit
        screen.feed("\033[?1049hTOP");
        EXPECT_EQ(renderText(screen), "TOP");
        screen.feed("\033[?1049l");
        EXPECT_EQ(renderText(screen), "[dev@spectre]# ls\nfile1\nfile2\n[dev@spectre]# ");

        // clear() preserves the configured prompt
        screen.clear();
        EXPECT_EQ(renderText(screen), "[dev@spectre]# ");
    }

    TEST_F(TerminalScreenTest, Regression_EscapeIntermediatesDcsAndExtendedCsiForRefreshApps)
    {
        TerminalScreen screen{ 4U, 20U, 100ULL };

        // 3-byte charset escapes (\033(B, \033)0) and DCS (\033P...\033\\) must not leak characters
        screen.feed("\033(B\033)0\033P1$r0m\033\\HEADER\n");
        EXPECT_EQ(renderText(screen), "HEADER\n");

        // ESC 7 / ESC 8 cursor save & restore + CSI s / u
        screen.feed("\033[2;5H\0337\033[4;1HX\0338Y");
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 5U);
        EXPECT_NE(renderText(screen).find("    Y"), std::string::npos);

        // CSI d (VPA), E (CNL), F (CPL), X (ECH)
        screen.clear();
        screen.feed("abcdef\033[1;2H\033[3X");
        EXPECT_EQ(renderText(screen), "a   ef");

        screen.feed("\033[3d\033[1E\033[2FZ");
        EXPECT_EQ(screen.cursorRow(), 1U);
        EXPECT_EQ(screen.cursorCol(), 1U);

        // ESC D (IND preserves column), ESC E (NEL resets column), ESC M (RI scrolls down at row 0)
        screen.clear();
        screen.feed("AB\033DC\033ED");
        EXPECT_EQ(renderText(screen), "AB\n  C\nD");

        screen.feed("\033[H\033MTOP");
        EXPECT_EQ(renderText(screen), "TOP\nAB\n  C");

        // CSI S (scroll up) & CSI T (scroll down)
        screen.clear();
        screen.feed("R1\nR2\nR3\nR4\033[1S");
        EXPECT_EQ(screen.scrollbackLineCount(), 1ULL);
        screen.feed("\033[1T");
        EXPECT_EQ(renderText(screen), "R1\n\nR2\nR3\nR4");

        // ESC c (RIS full reset)
        screen.feed("\033cRESET");
        EXPECT_EQ(screen.scrollbackLineCount(), 0ULL);
        EXPECT_EQ(renderText(screen), "RESET");
    }
    
    TEST_F(TerminalScreenTest, Regression_Csi3JClearsScrollbackAndViewport)
    {
        TerminalScreen screen{ 3U, 20U, 100ULL };
        screen.setPrompt("[dev@spectre]# ");
        screen.feed("L1\nL2\nL3\nL4\nL5\n");
        ASSERT_GT(screen.scrollbackLineCount(), 0ULL);

        // Typical ncurses `clear` sequence: CUP + ED2 + ED3
        screen.feed("\033[H\033[2J\033[3J");
        EXPECT_EQ(screen.scrollbackLineCount(), 0ULL);
        EXPECT_EQ(screen.cursorRow(), 0U);
        EXPECT_EQ(screen.cursorCol(), 0U);
        EXPECT_EQ(renderText(screen), "[dev@spectre]# ");

        // Inside alternate screen, \033[3J must not wipe primary scrollback
        screen.feed("P1\nP2\nP3\nP4\n");
        const size_t savedScrollback{ screen.scrollbackLineCount() };
        ASSERT_GT(savedScrollback, 0ULL);
        screen.feed("\033[?1049hALT\033[3J\033[?1049l");
        EXPECT_EQ(screen.scrollbackLineCount(), savedScrollback);
    }
}