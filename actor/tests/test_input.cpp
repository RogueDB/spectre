#include <gtest/gtest.h>
#include <string_view>

#include "actor/input.h"

class InputTest : public ::testing::Test
{
protected:
    rogue::Input m_input{};

    rogue::MultiCommand nextAction(std::string_view& seq, rogue::Mode mode = rogue::Mode::Normal) noexcept
    {
        while (!seq.empty())
        {
            const rogue::MultiCommand cmd{ m_input.parse(seq, mode) };
            if (cmd.m_action != rogue::Action::None)
            {
                return cmd;
            }
        }
        return rogue::MultiCommand{ rogue::Action::None, rogue::Operator::None, 1U, 0 };
    }
};

TEST_F(InputTest, EmptyAndMalformedSequencesDoNotHangOrUnderflow)
{
    std::string_view empty{ "" };
    EXPECT_EQ(m_input.parse(empty, rogue::Mode::Normal).m_action, rogue::Action::None);

    // Invalid UTF-8 lead byte in Insert and Normal modes
    std::string_view badUtf8{ "\xFF" };
    EXPECT_EQ(m_input.parse(badUtf8, rogue::Mode::Insert).m_action, rogue::Action::None);
    EXPECT_TRUE(badUtf8.empty());

    std::string_view badUtf8Normal{ "\xFE" };
    EXPECT_EQ(m_input.parse(badUtf8Normal, rogue::Mode::Normal).m_action, rogue::Action::None);
    EXPECT_TRUE(badUtf8Normal.empty());

    // Unknown leader sequence resets state cleanly
    std::string_view badLeader{ " z" };
    EXPECT_EQ(nextAction(badLeader).m_action, rogue::Action::None);
    EXPECT_EQ(m_input.getState(), rogue::InputState::Idle);
}

TEST_F(InputTest, BasicMotionsMultipliersOperatorsAndEscapeReset)
{
    std::string_view seq{ "10j" };
    const auto moveDown{ nextAction(seq) };
    EXPECT_EQ(moveDown.m_action, rogue::Action::MoveDown);
    EXPECT_EQ(moveDown.m_count, 10U);

    // Operator + count + character search payload: "2df;"
    seq = "2df;";
    const auto delFind{ nextAction(seq) };
    EXPECT_EQ(delFind.m_operator, rogue::Operator::Delete);
    EXPECT_EQ(delFind.m_action, rogue::Action::FindCharForward);
    EXPECT_EQ(delFind.m_count, 2U);
    EXPECT_EQ(delFind.m_targetChar, U';');

    // Escape resets pending state
    seq = "5d\033[27u";
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::Escape);
    EXPECT_EQ(m_input.getState(), rogue::InputState::Idle);
}

TEST_F(InputTest, KittyCsiUAndXtermModifyOtherKeysAndBurstSlicing)
{
    std::string_view stream{ "\033[106;5u\033[72;6u\033[27;5;108~\033[3~" };

    EXPECT_EQ(nextAction(stream).m_action, rogue::Action::FocusWindowDown);
    EXPECT_EQ(nextAction(stream).m_action, rogue::Action::FocusWindowRight);
    EXPECT_EQ(nextAction(stream, rogue::Mode::Insert).m_action, rogue::Action::InsertDelete);
    EXPECT_TRUE(stream.empty());
}

TEST_F(InputTest, LeaderMenusWindowSplitsTagsAndMacros)
{
    std::string_view seq{ " wv sf t .3>12.5tT" };

    EXPECT_EQ(nextAction(seq).m_action, rogue::Action::WindowSplitVertical);
    EXPECT_EQ(nextAction(seq).m_action, rogue::Action::FindFile);
    EXPECT_EQ(nextAction(seq).m_action, rogue::Action::SelectTag);
    EXPECT_EQ(nextAction(seq).m_action, rogue::Action::SelectMacro);

    const auto rec{ nextAction(seq) };
    EXPECT_EQ(rec.m_action, rogue::Action::StartNumberedMacroRecord);
    EXPECT_EQ(rec.m_count, 3U);

    const auto exec{ nextAction(seq) };
    EXPECT_EQ(exec.m_action, rogue::Action::ExecuteMacro);
    EXPECT_EQ(exec.m_count, 12U);

    const auto jump{ nextAction(seq) };
    EXPECT_EQ(jump.m_action, rogue::Action::JumpToTag);
    EXPECT_EQ(jump.m_count, 5U);

    EXPECT_EQ(nextAction(seq).m_action, rogue::Action::UntagLine);
    EXPECT_TRUE(seq.empty());
}

TEST_F(InputTest, ParseLineDeleteYankAndPasteCommands)
{
    std::string_view seq{ "dd" };
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    const auto delLine{ m_input.parse(seq, rogue::Mode::Normal) };
    EXPECT_EQ(delLine.m_action, rogue::Action::DeleteLine);
    EXPECT_EQ(delLine.m_count, 1U);

    seq = "3yy";
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    const auto yankLine{ m_input.parse(seq, rogue::Mode::Normal) };
    EXPECT_EQ(yankLine.m_action, rogue::Action::YankLine);
    EXPECT_EQ(yankLine.m_count, 3U);

    seq = "yw";
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    const auto yankWord{ m_input.parse(seq, rogue::Mode::Normal) };
    EXPECT_EQ(yankWord.m_operator, rogue::Operator::Yank);
    EXPECT_EQ(yankWord.m_action, rogue::Action::WordStartNext);

    seq = "2p";
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::None);
    const auto pasteAfter{ m_input.parse(seq, rogue::Mode::Normal) };
    EXPECT_EQ(pasteAfter.m_action, rogue::Action::PasteAfter);
    EXPECT_EQ(pasteAfter.m_count, 2U);

    seq = "P";
    EXPECT_EQ(m_input.parse(seq, rogue::Mode::Normal).m_action, rogue::Action::PasteBefore);
}

TEST_F(InputTest, MultiCursorModeEntryAndCursorActionDispatchAcrossModes)
{
    // Min boundary: empty sequence in Mode::MultiCursor returns Action::None with count 1
    {
        rogue::Input parser{};
        std::string_view empty{};
        const rogue::MultiCommand cmd{ parser.parse(empty, rogue::Mode::MultiCursor) };
        EXPECT_EQ(cmd.m_action, rogue::Action::None);
        EXPECT_EQ(cmd.m_operator, rogue::Operator::None);
        EXPECT_EQ(cmd.m_count, 1U);
        EXPECT_EQ(parser.getState(), rogue::InputState::Idle);
    }

    // 'b' branch coverage across all 5 modes:
    // Normal, Visual, MultiCursor -> MultiCursorMode; Menu -> GraphPinB; Insert -> InsertChar('b')
    {
        std::string_view sNormal{ "b" };
        std::string_view sVisual{ "b" };
        std::string_view sMulti{ "b" };
        std::string_view sMenu{ "b" };
        std::string_view sInsert{ "b" };

        EXPECT_EQ(nextAction(sNormal, rogue::Mode::Normal).m_action, rogue::Action::MultiCursorMode);
        EXPECT_EQ(nextAction(sVisual, rogue::Mode::Visual).m_action, rogue::Action::MultiCursorMode);
        EXPECT_EQ(nextAction(sMulti, rogue::Mode::MultiCursor).m_action, rogue::Action::MultiCursorMode);
        EXPECT_EQ(nextAction(sMenu, rogue::Mode::Menu).m_action, rogue::Action::GraphPinB);

        const rogue::MultiCommand insCmd{ nextAction(sInsert, rogue::Mode::Insert) };
        EXPECT_EQ(insCmd.m_action, rogue::Action::InsertChar);
        EXPECT_EQ(insCmd.m_targetChar, U'b');
    }

    // Valid 'g' and Shift + H/J/K/L in Normal and MultiCursor modes
    for (const rogue::Mode mode : { rogue::Mode::Normal, rogue::Mode::MultiCursor })
    {
        std::string_view stream{ "gHJKL" };
        EXPECT_EQ(nextAction(stream, mode).m_action, rogue::Action::ToggleCursor);
        EXPECT_EQ(nextAction(stream, mode).m_action, rogue::Action::AddCursorLeft);
        EXPECT_EQ(nextAction(stream, mode).m_action, rogue::Action::AddCursorDown);
        EXPECT_EQ(nextAction(stream, mode).m_action, rogue::Action::AddCursorUp);
        EXPECT_EQ(nextAction(stream, mode).m_action, rogue::Action::AddCursorRight);
        EXPECT_TRUE(stream.empty());
    }

    // In Mode::Insert, 'g' and 'H'/'J'/'K'/'L' emit InsertChar instead of cursor actions
    {
        std::string_view insStream{ "gHJKL" };
        for (const char32_t expected : { U'g', U'H', U'J', U'K', U'L' })
        {
            const rogue::MultiCommand cmd{ nextAction(insStream, rogue::Mode::Insert) };
            EXPECT_EQ(cmd.m_action, rogue::Action::InsertChar);
            EXPECT_EQ(cmd.m_targetChar, expected);
        }
        EXPECT_TRUE(insStream.empty());
    }

    // Leader disambiguation: 'Space + g' -> TopFile, 'Space + H' -> ShowDiagnostics, 'Space + J' -> None
    {
        rogue::Input parser{};
        std::string_view leaderStream{ " g H Jg" };

        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.getState(), rogue::InputState::PendingLeader);
        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::TopFile);

        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.getState(), rogue::InputState::PendingLeader);
        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::ShowDiagnostics);

        // Invalid leader suffix 'J' resets state cleanly so subsequent 'g' parses as ToggleCursor
        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.getState(), rogue::InputState::Idle);
        EXPECT_EQ(parser.parse(leaderStream, rogue::Mode::MultiCursor).m_action, rogue::Action::ToggleCursor);
        EXPECT_TRUE(leaderStream.empty());
    }
}

TEST_F(InputTest, MultiCursorNumericPrefixMinMaxAndWrapBoundaries)
{
    rogue::Input parser{};

    // Leading '0' before 'H' is LineStart (not a 0x prefix), leaving 'H' at min count 1
    {
        std::string_view s{ "0H" };
        const rogue::MultiCommand first{ parser.parse(s, rogue::Mode::MultiCursor) };
        EXPECT_EQ(first.m_action, rogue::Action::LineStart);
        EXPECT_EQ(first.m_count, 1U);

        const rogue::MultiCommand second{ parser.parse(s, rogue::Mode::MultiCursor) };
        EXPECT_EQ(second.m_action, rogue::Action::AddCursorLeft);
        EXPECT_EQ(second.m_count, 1U);
        EXPECT_TRUE(s.empty());
    }

    // Explicit min count (1), multi-digit with trailing zero (10), counted 'g' and 'b'
    {
        std::string_view s{ "1J10K3g5b" };
        while (s.size() > 8ULL) parser.parse(s, rogue::Mode::Normal); // consume '1'
        const rogue::MultiCommand cJ{ parser.parse(s, rogue::Mode::Normal) };
        EXPECT_EQ(cJ.m_action, rogue::Action::AddCursorDown);
        EXPECT_EQ(cJ.m_count, 1U);

        parser.parse(s, rogue::Mode::MultiCursor); // '1'
        parser.parse(s, rogue::Mode::MultiCursor); // '0'
        const rogue::MultiCommand cK{ parser.parse(s, rogue::Mode::MultiCursor) };
        EXPECT_EQ(cK.m_action, rogue::Action::AddCursorUp);
        EXPECT_EQ(cK.m_count, 10U);

        parser.parse(s, rogue::Mode::MultiCursor); // '3'
        const rogue::MultiCommand cG{ parser.parse(s, rogue::Mode::MultiCursor) };
        EXPECT_EQ(cG.m_action, rogue::Action::ToggleCursor);
        EXPECT_EQ(cG.m_count, 3U);

        parser.parse(s, rogue::Mode::Normal); // '5'
        const rogue::MultiCommand cB{ parser.parse(s, rogue::Mode::Normal) };
        EXPECT_EQ(cB.m_action, rogue::Action::MultiCursorMode);
        EXPECT_EQ(cB.m_count, 5U);
        EXPECT_TRUE(s.empty());
    }

    // Max uint32_t boundary (4294967295) and 32-bit wrap-to-zero fallback (4294967296 -> clamped to 1)
    {
        std::string_view maxStream{ "4294967295L" };
        rogue::MultiCommand maxCmd{};
        while (!maxStream.empty())
        {
            maxCmd = parser.parse(maxStream, rogue::Mode::MultiCursor);
        }
        EXPECT_EQ(maxCmd.m_action, rogue::Action::AddCursorRight);
        EXPECT_EQ(maxCmd.m_count, std::numeric_limits<uint32_t>::max());

        std::string_view wrapZeroStream{ "4294967296L" };
        rogue::MultiCommand wrapCmd{};
        while (!wrapZeroStream.empty())
        {
            wrapCmd = parser.parse(wrapZeroStream, rogue::Mode::MultiCursor);
        }
        EXPECT_EQ(wrapCmd.m_action, rogue::Action::AddCursorRight);
        EXPECT_EQ(wrapCmd.m_count, 1U);
    }
}

TEST_F(InputTest, MultiCursorExtendedCsiValidShiftedAndBlockedCtrlAltModifiers)
{
    // Valid Kitty CSI-u & xterm modifyOtherKeys for H, J, K, L, g, b
    {
        std::string_view stream{
            "\033[72;2u"         // Kitty Shift + H
            "\033[74:74:106;2:1u"// Kitty Shift + J with subfields
            "\033[27;2;75~"      // xterm modifyOtherKeys Shift + K
            "\033[27;2;76~"      // xterm modifyOtherKeys Shift + L
            "\033[103u"          // Kitty 'g' (default modifiers = 1)
            "\033[98;1u"         // Kitty 'b'
        };

        EXPECT_EQ(nextAction(stream, rogue::Mode::MultiCursor).m_action, rogue::Action::AddCursorLeft);
        EXPECT_EQ(nextAction(stream, rogue::Mode::MultiCursor).m_action, rogue::Action::AddCursorDown);
        EXPECT_EQ(nextAction(stream, rogue::Mode::MultiCursor).m_action, rogue::Action::AddCursorUp);
        EXPECT_EQ(nextAction(stream, rogue::Mode::MultiCursor).m_action, rogue::Action::AddCursorRight);
        EXPECT_EQ(nextAction(stream, rogue::Mode::MultiCursor).m_action, rogue::Action::ToggleCursor);
        EXPECT_EQ(nextAction(stream, rogue::Mode::MultiCursor).m_action, rogue::Action::MultiCursorMode);
        EXPECT_TRUE(stream.empty());
    }

    // Invalid / unbound Ctrl & Alt extended CSI combos must reset state and NOT leak as cursor/char actions
    {
        rogue::Input parser{};
        std::string_view blocked{
            "\033[72;6u"   // Ctrl + Shift + H (mods = 5)
            "\033[76;4u"   // Alt + Shift + L (mods = 3)
            "\033[104;7u"  // Ctrl + Alt + h (mods = 6)
            "4\033[103;5u" // Numeric prefix '4' cancelled by unbound Ctrl + g
            "l"            // Subsequent 'l' must have count == 1
        };

        EXPECT_EQ(parser.parse(blocked, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.parse(blocked, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.parse(blocked, rogue::Mode::MultiCursor).m_action, rogue::Action::None);

        EXPECT_EQ(parser.parse(blocked, rogue::Mode::MultiCursor).m_action, rogue::Action::None); // '4'
        EXPECT_EQ(parser.parse(blocked, rogue::Mode::MultiCursor).m_action, rogue::Action::None); // Ctrl+g resets
        EXPECT_EQ(parser.getState(), rogue::InputState::Idle);

        const rogue::MultiCommand afterReset{ parser.parse(blocked, rogue::Mode::MultiCursor) };
        EXPECT_EQ(afterReset.m_action, rogue::Action::MoveRight);
        EXPECT_EQ(afterReset.m_count, 1U);
        EXPECT_TRUE(blocked.empty());

        // Unbound Alt+b in Mode::Insert must not insert 'b'
        std::string_view insAltB{ "\033[98;3u" };
        EXPECT_EQ(parser.parse(insAltB, rogue::Mode::Insert).m_action, rogue::Action::None);
        EXPECT_TRUE(insAltB.empty());
    }
}

TEST_F(InputTest, MultiCursorPendingOperatorRejectionsControlKeysAndInvalidUtf8)
{
    rogue::Input parser{};

    // 'b', 'g', 'H', 'J', 'K', 'L' are invalid motions for PendingOperator -> cancel & reset state
    for (const char invalidMotion : { 'b', 'g', 'H', 'J', 'K', 'L' })
    {
        std::string buf{ "3d" };
        buf.push_back(invalidMotion);
        buf.push_back('x');
        std::string_view sv{ buf };

        EXPECT_EQ(parser.parse(sv, rogue::Mode::Normal).m_action, rogue::Action::None); // '3'
        EXPECT_EQ(parser.parse(sv, rogue::Mode::Normal).m_action, rogue::Action::None); // 'd'
        EXPECT_EQ(parser.getState(), rogue::InputState::PendingOperator);

        const rogue::MultiCommand cancelled{ parser.parse(sv, rogue::Mode::Normal) };
        EXPECT_EQ(cancelled.m_action, rogue::Action::None);
        EXPECT_EQ(cancelled.m_operator, rogue::Operator::None);
        EXPECT_EQ(parser.getState(), rogue::InputState::Idle);

        // Following 'x' executes cleanly with count 1 and no stale Delete operator
        const rogue::MultiCommand cleanNext{ parser.parse(sv, rogue::Mode::Normal) };
        EXPECT_EQ(cleanNext.m_action, rogue::Action::DeleteAtCursor);
        EXPECT_EQ(cleanNext.m_operator, rogue::Operator::None);
        EXPECT_EQ(cleanNext.m_count, 1U);
        EXPECT_TRUE(sv.empty());
    }

    // Menu-only keys ('r', 'm', 's') return Action::None in Mode::MultiCursor
    {
        std::string_view menuKeys{ "rms" };
        EXPECT_EQ(parser.parse(menuKeys, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.parse(menuKeys, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_EQ(parser.parse(menuKeys, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_TRUE(menuKeys.empty());
    }

    // Escape burst, Alt focus, raw control chars, CSI/SS3 navigation, and malformed UTF-8 in Mode::MultiCursor
    {
        std::string_view mixed{
            "\x1BH"     // Esc + 'H' burst -> Escape then AddCursorLeft
            "\x1Bj"     // Alt + j -> FocusWindowDown
            "\r\n"      // CRLF -> Enter
            "\n"        // LF -> FocusWindowDown
            "\033[A"    // CSI Up -> MoveUp
            "\033OF"    // SS3 End -> LineEnd
            "\xFF"      // Invalid UTF-8 byte -> Action::None
        };

        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::Escape);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::AddCursorLeft);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::FocusWindowDown);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::Enter);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::FocusWindowDown);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::MoveUp);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::LineEnd);
        EXPECT_EQ(parser.parse(mixed, rogue::Mode::MultiCursor).m_action, rogue::Action::None);
        EXPECT_TRUE(mixed.empty());
    }
}

TEST_F(InputTest, VisualModeImmediateOperatorsAnchorSwapAndModeDisambiguation)
{
    // In Mode::Visual, d/y/c/C/o/v/V dispatch immediately without entering PendingOperator
    {
        rogue::Input parser{};
        std::string_view stream{ "dycCovV" };

        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualDelete);
        EXPECT_EQ(parser.getState(), rogue::InputState::Idle);
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualYank);
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualChange);
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualChange);
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualSwapAnchor);
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualMode);
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualLineMode);
        EXPECT_TRUE(stream.empty());
    }

    // Outside Mode::Visual (Normal, MultiCursor, Menu), 'o' returns None and 'V' returns VisualLineMode
    for (const rogue::Mode mode : { rogue::Mode::Normal, rogue::Mode::MultiCursor, rogue::Mode::Menu })
    {
        rogue::Input parser{};
        std::string_view s{ "oV" };
        EXPECT_EQ(parser.parse(s, mode).m_action, rogue::Action::None);
        EXPECT_EQ(parser.parse(s, mode).m_action, rogue::Action::VisualLineMode);
        EXPECT_TRUE(s.empty());
    }

    // In Mode::Insert, 'v', 'V', 'o' emit InsertChar
    {
        std::string_view ins{ "vVo" };
        for (const char32_t expected : { U'v', U'V', U'o' })
        {
            const rogue::MultiCommand cmd{ nextAction(ins, rogue::Mode::Insert) };
            EXPECT_EQ(cmd.m_action, rogue::Action::InsertChar);
            EXPECT_EQ(cmd.m_targetChar, expected);
        }
        EXPECT_TRUE(ins.empty());
    }

    // Numeric prefixes in Mode::Visual apply to immediate actions (e.g., 3p, 2l) and Extended CSI Shift+V / Ctrl+v
    {
        rogue::Input parser{};
        std::string_view stream{ "3p\033[86;2u\033[111u\033[118;5u" };

        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::None); // '3'
        const rogue::MultiCommand pasteCmd{ parser.parse(stream, rogue::Mode::Visual) };
        EXPECT_EQ(pasteCmd.m_action, rogue::Action::PasteAfter);
        EXPECT_EQ(pasteCmd.m_count, 3U);

        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualLineMode);   // Shift+V
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::VisualSwapAnchor); // 'o'
        EXPECT_EQ(parser.parse(stream, rogue::Mode::Visual).m_action, rogue::Action::None);             // Ctrl+v blocked
        EXPECT_TRUE(stream.empty());
    }

    // 'v', 'V', 'o' are invalid motions in PendingOperator -> reset to Idle
    for (const char invalidMotion : { 'v', 'V', 'o' })
    {
        rogue::Input parser{};
        std::string seq{ "d" };
        seq.push_back(invalidMotion);
        std::string_view sv{ seq };

        EXPECT_EQ(parser.parse(sv, rogue::Mode::Normal).m_action, rogue::Action::None);
        EXPECT_EQ(parser.getState(), rogue::InputState::PendingOperator);
        EXPECT_EQ(parser.parse(sv, rogue::Mode::Normal).m_action, rogue::Action::None);
        EXPECT_EQ(parser.getState(), rogue::InputState::Idle);
    }
}

