#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "actor/input.h"
#include "actor/user.h"
#include "commands/command_utilities.h"
#include "document/appearance.h"
#include "document/buffer.h"
#include "view/menu_model.h"
#include "view/window.h"
#include "workspace/workspace.h"

namespace
{
    struct ScopedTempDir
    {
        std::filesystem::path m_dir{};

        explicit ScopedTempDir(const std::string& name)
            : m_dir{ std::filesystem::temp_directory_path() / name }
        {
            std::error_code ec{};
            std::filesystem::remove_all(m_dir, ec);
            std::filesystem::create_directories(m_dir, ec);
        }

        ~ScopedTempDir()
        {
            std::error_code ec{};
            std::filesystem::remove_all(m_dir, ec);
        }
    };

    void writeRawBytes(const std::filesystem::path& path, const std::string_view data)
    {
        std::ofstream out{ path, std::ios::binary | std::ios::trunc };
        ASSERT_TRUE(out.is_open());
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
    }

    [[nodiscard]] std::string readRawBytes(const std::filesystem::path& path)
    {
        std::ifstream in{ path, std::ios::binary };
        EXPECT_TRUE(in.is_open());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] rogue::MultiCommand makeCmd(
        const rogue::Action action,
        const rogue::Operator op = rogue::Operator::None,
        const uint32_t count = 1U,
        const char32_t targetChar = 0) noexcept
    {
        return rogue::MultiCommand{ action, op, count, targetChar };
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. encodeCommandMnemonic: Counts, Operators, Known/Empty/Unknown Actions & Char Bounds
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, EncodeCommandMnemonicCoversAllFieldsAndBoundaries)
{
    // Count 0 and 1 omit count prefix; empty-mnemonic and unknown actions emit nothing
    EXPECT_TRUE(rogue::encodeCommandMnemonic(makeCmd(rogue::Action::None, rogue::Operator::None, 0U, 0)).empty());
    EXPECT_TRUE(rogue::encodeCommandMnemonic(makeCmd(rogue::Action::TopFile, rogue::Operator::None, 1U, 0)).empty());
    EXPECT_TRUE(rogue::encodeCommandMnemonic(makeCmd(rogue::Action::Quit, rogue::Operator::None, 1U, 0)).empty());

    // Multi-character mnemonic ("dd") + count > 1
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::DeleteLine, rogue::Operator::None, 2U, 0)),
        (std::vector<char>{ '2', 'd', 'd' }));

    // Max uint32_t count + operator + motion + targetChar
    const std::vector<char> maxEncoded{
        rogue::encodeCommandMnemonic(
            makeCmd(rogue::Action::FindCharForward, rogue::Operator::Delete, std::numeric_limits<uint32_t>::max(), U'x'))
    };
    EXPECT_EQ(std::string(maxEncoded.begin(), maxEncoded.end()), "4294967295dfx");

    // All valid operator mnemonics
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::WordEndNext, rogue::Operator::ChangeForward, 1U, 0)),
        (std::vector<char>{ 'c', 'e' }));
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::WordStartPrevious, rogue::Operator::ChangeBackward, 1U, 0)),
        (std::vector<char>{ 'C', 'W' }));
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::LineEnd, rogue::Operator::Yank, 1U, 0)),
        (std::vector<char>{ 'y', '$' }));

    // Out-of-range operator enum value is ignored safely
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::MoveLeft, static_cast<rogue::Operator>(99), 1U, 0)),
        (std::vector<char>{ 'h' }));

    // targetChar printable boundaries: 31 (omitted), 32 ' ' (included), 126 '~' (included), 127 & non-ASCII (omitted)
    EXPECT_TRUE(rogue::encodeCommandMnemonic(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 31U)).empty());
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 32U)),
        (std::vector<char>{ ' ' }));
    EXPECT_EQ(
        rogue::encodeCommandMnemonic(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 126U)),
        (std::vector<char>{ '~' }));
    EXPECT_TRUE(rogue::encodeCommandMnemonic(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 127U)).empty());
    EXPECT_TRUE(rogue::encodeCommandMnemonic(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'🚀')).empty());
}

// -----------------------------------------------------------------------------
// 2. formatMacroCommand: Counts, Operator Suppression, Unknown Actions & Char Bounds
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, FormatMacroCommandCoversCountsOperatorsSuppressionAndBounds)
{
    // Count 0 and 1 omit "Nx "
    EXPECT_EQ(rogue::formatMacroCommand(makeCmd(rogue::Action::MoveRight, rogue::Operator::None, 0U, 0)), "MoveRight");
    EXPECT_EQ(rogue::formatMacroCommand(makeCmd(rogue::Action::MoveRight, rogue::Operator::None, 1U, 0)), "MoveRight");

    // Count > 1 + operator + motion + ASCII char
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::FindCharForward, rogue::Operator::Delete, 3U, U';')),
        "3x d + FindCharForward ';'");

    // Max count
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::MoveLeft, rogue::Operator::None, std::numeric_limits<uint32_t>::max(), 0)),
        "4294967295x MoveLeft");

    // Operator prefix suppressed for DeleteLine and YankLine
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::DeleteLine, rogue::Operator::Delete, 2U, 0)),
        "2x DeleteLine");
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::YankLine, rogue::Operator::Yank, 1U, 0)),
        "YankLine");

    // Out-of-range operator ignored safely
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::PasteAfter, static_cast<rogue::Operator>(99), 1U, 0)),
        "PasteAfter");

    // Unknown action falls back to "Command(<id>)"
    const uint32_t quitVal{ static_cast<uint32_t>(rogue::Action::Quit) };
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::Quit, rogue::Operator::None, 1U, 0)),
        "Command(" + std::to_string(quitVal) + ")");

    // targetChar boundaries: 0 (omitted), 1 (min included), 127 (max included), 128 & max Unicode (omitted)
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 1U)),
        std::string("InsertChar '") + '\x01' + "'");
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 127U)),
        std::string("InsertChar '") + '\x7F' + "'");
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 128U)),
        "InsertChar");
    EXPECT_EQ(
        rogue::formatMacroCommand(makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 0x10FFFFU)),
        "InsertChar");
}

// -----------------------------------------------------------------------------
// 3. isMacroControlAction & recordIfRepeatable
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, IsMacroControlActionAndRecordIfRepeatable)
{
    EXPECT_TRUE(rogue::isMacroControlAction(rogue::Action::None));
    EXPECT_TRUE(rogue::isMacroControlAction(rogue::Action::RepeatLastAction));
    EXPECT_TRUE(rogue::isMacroControlAction(rogue::Action::StartNumberedMacroRecord));
    EXPECT_TRUE(rogue::isMacroControlAction(rogue::Action::SelectMacro));

    EXPECT_FALSE(rogue::isMacroControlAction(rogue::Action::ExecuteMacro));
    EXPECT_FALSE(rogue::isMacroControlAction(rogue::Action::MoveLeft));
    EXPECT_FALSE(rogue::isMacroControlAction(rogue::Action::DeleteAtCursor));
    EXPECT_FALSE(rogue::isMacroControlAction(rogue::Action::Quit));

    rogue::User user{};
    const rogue::MultiCommand editCmd{ makeCmd(rogue::Action::DeleteAtCursor, rogue::Operator::None, 2U, 0) };
    const rogue::MultiCommand moveCmd{ makeCmd(rogue::Action::MoveRight, rogue::Operator::None, 1U, 0) };
    const rogue::MultiCommand countedMoveCmd{ makeCmd(rogue::Action::MoveDown, rogue::Operator::None, 12U, 0) };
    const rogue::MultiCommand opMoveCmd{ makeCmd(rogue::Action::WordStartNext, rogue::Operator::Delete, 1U, 0) };

    // Recording OFF: repeatable command updates m_lastAction without populating macro slot
    rogue::recordIfRepeatable(user, editCmd);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::DeleteAtCursor);
    EXPECT_EQ(user.m_macros.m_lastAction.m_count, 2U);
    EXPECT_TRUE(user.m_macros.getSlot(0U).empty());

    // Recording ON: control actions neither overwrite m_lastAction nor append to macro slot
    user.m_macros.toggleRecording(0U);
    ASSERT_TRUE(user.m_macros.m_isRecording);

    rogue::recordIfRepeatable(user, makeCmd(rogue::Action::None));
    rogue::recordIfRepeatable(user, makeCmd(rogue::Action::RepeatLastAction));
    rogue::recordIfRepeatable(user, makeCmd(rogue::Action::StartNumberedMacroRecord));
    rogue::recordIfRepeatable(user, makeCmd(rogue::Action::SelectMacro));
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::DeleteAtCursor);
    EXPECT_TRUE(user.m_macros.getSlot(0U).empty());

    // Recording ON: uncounted pure movement preserves m_lastAction, but still records into active slot
    rogue::recordIfRepeatable(user, moveCmd);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::DeleteAtCursor);
    ASSERT_EQ(user.m_macros.getSlot(0U).size(), 1ULL);
    EXPECT_EQ(user.m_macros.getSlot(0U)[0].m_action, rogue::Action::MoveRight);

    // Counted movement (e.g., 12j) updates m_lastAction AND records into active slot
    rogue::recordIfRepeatable(user, countedMoveCmd);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::MoveDown);
    EXPECT_EQ(user.m_macros.m_lastAction.m_count, 12U);
    ASSERT_EQ(user.m_macros.getSlot(0U).size(), 2ULL);
    EXPECT_EQ(user.m_macros.getSlot(0U)[1].m_action, rogue::Action::MoveDown);

    // Operator-pending movement (e.g., dw) updates m_lastAction AND records into active slot
    rogue::recordIfRepeatable(user, opMoveCmd);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::WordStartNext);
    EXPECT_EQ(user.m_macros.m_lastAction.m_operator, rogue::Operator::Delete);
    ASSERT_EQ(user.m_macros.getSlot(0U).size(), 3ULL);
    EXPECT_EQ(user.m_macros.getSlot(0U)[2].m_action, rogue::Action::WordStartNext);
}

// -----------------------------------------------------------------------------
// 4. ensureDefaultHelpPopulated, saveBufferViewport & finalizeCursorAndScroll
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, EnsureDefaultHelpSaveViewportAndFinalizeCursor)
{
    rogue::Workspace ws{};

    // Initially empty -> populates help text
    ASSERT_TRUE(ws.getDefaultBuffer().m_data.empty());
    rogue::ensureDefaultHelpPopulated(ws);
    EXPECT_FALSE(ws.getDefaultBuffer().m_data.empty());
    EXPECT_NE(ws.getDefaultBuffer().m_data.toString().find("SPECTRE COMMANDS"), std::string::npos);

    // Already non-empty -> does not overwrite custom content
    ws.getDefaultBuffer().replaceText("custom help");
    rogue::ensureDefaultHelpPopulated(ws);
    EXPECT_EQ(ws.getDefaultBuffer().m_data.toString(), "custom help");

    // saveBufferViewport: min (empty buffer), valid offset, and oversized offset clamping
    rogue::Buffer buf{};
    rogue::Window win{ buf };
    win.setBounds(0U, 0U, 40U, 5U, 0U);

    win.m_cursorIndex = 10ULL;
    win.m_scrollOffset = 3U;
    win.m_preferredColumn = 7U;
    rogue::saveBufferViewport(buf, win);
    EXPECT_EQ(buf.m_savedCursorOffset, 0ULL); // clamped to empty size 0
    EXPECT_EQ(buf.m_savedScrollOffset, 3U);
    EXPECT_EQ(buf.m_savedPreferredColumn, 7U);

    buf.m_data.insert("0123456789\nline2\nline3\nline4\nline5\nline6\nline7\n");
    win.m_cursorIndex = 4ULL;
    rogue::saveBufferViewport(buf, win);
    EXPECT_EQ(buf.m_savedCursorOffset, 4ULL);

    win.m_cursorIndex = std::numeric_limits<size_t>::max();
    rogue::saveBufferViewport(buf, win);
    EXPECT_EQ(buf.m_savedCursorOffset, buf.m_data.logicalSize());

    // finalizeCursorAndScroll: updatePreferredCol = true updates preferred column & snaps scroll
    win.m_scrollOffset = 0U;
    win.m_preferredColumn = 0U;
    win.m_cursorIndex = buf.m_data.logicalSize() - 2ULL; // '7' on line 7 (col 4)
    rogue::finalizeCursorAndScroll(buf, win, true);
    EXPECT_EQ(win.m_preferredColumn, 4U);
    EXPECT_GT(win.m_scrollOffset, 0U);

    // finalizeCursorAndScroll: updatePreferredCol = false preserves preferred column while snapping scroll
    win.m_preferredColumn = 99U;
    win.m_cursorIndex = 0ULL;
    rogue::finalizeCursorAndScroll(buf, win, false);
    EXPECT_EQ(win.m_preferredColumn, 99U);
    EXPECT_EQ(win.m_scrollOffset, 0U);
}

// -----------------------------------------------------------------------------
// 5. tryDispatchMotion & dispatchMotionOnly: All 15 Motions, Enter & Non-Motions
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, TryDispatchMotionCoversAllEntriesEnterToggleAndNonMotions)
{
    rogue::Buffer buf{};
    buf.m_data.insert("foo bar baz\n{ inner }\nend line\n");
    rogue::Window win{ buf };
    win.setBounds(0U, 0U, 40U, 10U, 0U);
    win.m_cursorIndex = 0ULL;
    win.m_preferredColumn = 2U;

    bool updateCol{ false };

    // Non-motion returns false without modifying cursor or outUpdatePreferredCol
    EXPECT_FALSE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::Quit), true, updateCol));
    EXPECT_EQ(win.m_cursorIndex, 0ULL);
    EXPECT_FALSE(updateCol);

    // Action::Enter with allowEnterAsDown == false returns false
    EXPECT_FALSE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::Enter), false, updateCol));
    EXPECT_EQ(win.m_cursorIndex, 0ULL);

    // Action::Enter with allowEnterAsDown == true moves down with updatePreferredCol == false
    updateCol = true;
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::Enter), true, updateCol));
    EXPECT_FALSE(updateCol);
    EXPECT_GT(win.m_cursorIndex, 11ULL); // moved to line 2

    // MoveUp (updateCol == false) & MoveDown (updateCol == false)
    updateCol = true;
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::MoveUp), false, updateCol));
    EXPECT_FALSE(updateCol);
    EXPECT_LT(win.m_cursorIndex, 11ULL);

    updateCol = true;
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::MoveDown), false, updateCol));
    EXPECT_FALSE(updateCol);
    EXPECT_GT(win.m_cursorIndex, 11ULL);

    // TopFile & BottomFile
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::TopFile), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 0ULL);

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::BottomFile), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_GE(win.m_cursorIndex, 22ULL);

    // MoveRight & MoveLeft
    win.m_cursorIndex = 0ULL;
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::MoveRight, rogue::Operator::None, 3U), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 3ULL);

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::MoveLeft, rogue::Operator::None, 2U), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 1ULL);

    // WordStartNext, WordStartPrevious, WordEndNext, WordEndPrevious
    win.m_cursorIndex = 0ULL;
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::WordStartNext), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 4ULL); // "bar"

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::WordEndNext), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 6ULL); // 'r' of "bar"

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::WordStartPrevious), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_LE(win.m_cursorIndex, 4ULL);

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::WordEndPrevious), false, updateCol));
    EXPECT_TRUE(updateCol);

    // LineEnd & LineStart
    win.m_cursorIndex = 2ULL;
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::LineEnd), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_GE(win.m_cursorIndex, 10ULL);

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::LineStart), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 0ULL);

    // FindCharForward & FindCharBackward
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::FindCharForward, rogue::Operator::None, 1U, U'z'), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 10ULL);

    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::FindCharBackward, rogue::Operator::None, 1U, U'b'), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 8ULL);

    // BlockEnd ('%') on '{'
    win.m_cursorIndex = 12ULL; // '{'
    EXPECT_TRUE(rogue::tryDispatchMotion(buf, win, makeCmd(rogue::Action::BlockEnd), false, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 20ULL); // matching '}'

    // dispatchMotionOnly dispatches valid motion and ignores Enter (allowEnterAsDown = false)
    win.m_cursorIndex = 0ULL;
    rogue::dispatchMotionOnly(buf, win, makeCmd(rogue::Action::Enter));
    EXPECT_EQ(win.m_cursorIndex, 0ULL);

    rogue::dispatchMotionOnly(buf, win, makeCmd(rogue::Action::MoveRight, rogue::Operator::None, 2U));
    EXPECT_EQ(win.m_cursorIndex, 2ULL);
}

// -----------------------------------------------------------------------------
// 6. stepMenuSelection: Empty, Single, Multi-Option Min/Max & Unrelated Actions
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, StepMenuSelectionCoversEmptySingleBoundsAndOtherActions)
{
    rogue::MenuModel model{};

    // Empty options
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveDown));
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveUp));
    EXPECT_EQ(model.m_selectedIndex, 0ULL);

    // Single option (size == 1): both directions clamped
    model.m_options.push_back(rogue::MenuOption{ "only", {}, {}, 0ULL, 0ULL });
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveDown));
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveUp));
    EXPECT_EQ(model.m_selectedIndex, 0ULL);

    // Three options: step 0 -> 1 -> 2 (max) -> 1 -> 0 (min)
    model.m_options.push_back(rogue::MenuOption{ "two", {}, {}, 0ULL, 0ULL });
    model.m_options.push_back(rogue::MenuOption{ "three", {}, {}, 0ULL, 0ULL });

    EXPECT_TRUE(rogue::stepMenuSelection(model, rogue::Action::MoveDown));
    EXPECT_EQ(model.m_selectedIndex, 1ULL);
    EXPECT_TRUE(rogue::stepMenuSelection(model, rogue::Action::MoveDown));
    EXPECT_EQ(model.m_selectedIndex, 2ULL);
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveDown)); // clamped at max
    EXPECT_EQ(model.m_selectedIndex, 2ULL);

    EXPECT_TRUE(rogue::stepMenuSelection(model, rogue::Action::MoveUp));
    EXPECT_EQ(model.m_selectedIndex, 1ULL);
    EXPECT_TRUE(rogue::stepMenuSelection(model, rogue::Action::MoveUp));
    EXPECT_EQ(model.m_selectedIndex, 0ULL);
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveUp)); // clamped at min
    EXPECT_EQ(model.m_selectedIndex, 0ULL);

    // Unrelated actions return false
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::Enter));
    EXPECT_FALSE(rogue::stepMenuSelection(model, rogue::Action::MoveRight));
}

// -----------------------------------------------------------------------------
// 7. appendQueryCodepoint & backspaceQueryCodepoint: UTF-8 Widths & Invalid Inputs
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, QueryCodepointAppendAndBackspaceHandleUtf8AndInvalidCases)
{
    std::string query{};

    // Backspace on empty string is a safe no-op
    rogue::backspaceQueryCodepoint(query);
    EXPECT_TRUE(query.empty());

    // Zero, surrogate, and > U+10FFFF codepoints are ignored safely
    rogue::appendQueryCodepoint(query, 0U);
    rogue::appendQueryCodepoint(query, 0xD800U);
    rogue::appendQueryCodepoint(query, 0x110000U);
    rogue::appendQueryCodepoint(query, std::numeric_limits<char32_t>::max());
    EXPECT_TRUE(query.empty());

    // Append 1-byte, 2-byte, 3-byte, and 4-byte UTF-8 codepoints
    rogue::appendQueryCodepoint(query, U'A');       // 1 byte
    rogue::appendQueryCodepoint(query, U'\u00E9');  // 'é', 2 bytes
    rogue::appendQueryCodepoint(query, U'\u20AC');  // '€', 3 bytes
    rogue::appendQueryCodepoint(query, U'\U0001F680'); // '🚀', 4 bytes
    EXPECT_EQ(query, "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x9A\x80");

    // Backspace pops one full codepoint at a time
    rogue::backspaceQueryCodepoint(query);
    EXPECT_EQ(query, "A\xC3\xA9\xE2\x82\xAC");

    rogue::backspaceQueryCodepoint(query);
    EXPECT_EQ(query, "A\xC3\xA9");

    rogue::backspaceQueryCodepoint(query);
    EXPECT_EQ(query, "A");

    rogue::backspaceQueryCodepoint(query);
    EXPECT_TRUE(query.empty());

    // Malformed trailing continuation bytes only (tests empty guard after continuation-stripping loop)
    std::string malformed{ "\x80\x80" };
    rogue::backspaceQueryCodepoint(malformed);
    EXPECT_TRUE(malformed.empty());
}

// -----------------------------------------------------------------------------
// 8. loadFileIntoBuffer & writeTextToDisk: Min, Large Multi-Chunk, CRLF & Guards
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, LoadFileIntoBufferCoversMissingEmptyCrlfAndMultiChunk)
{
    ScopedTempDir tmp{ "spectre_cmd_util_io_test" };
    const std::filesystem::path missingPath{ tmp.m_dir / "does_not_exist.txt" };
    const std::filesystem::path emptyPath{ tmp.m_dir / "empty.txt" };
    const std::filesystem::path crlfPath{ tmp.m_dir / "crlf.txt" };
    const std::filesystem::path largePath{ tmp.m_dir / "large.txt" };

    // Missing file clears prior buffer data and updates path
    rogue::Buffer buf{};
    buf.m_data.insert("stale content");
    rogue::loadFileIntoBuffer(buf, missingPath.string());
    EXPECT_EQ(buf.m_filePath, missingPath.string());
    EXPECT_TRUE(buf.m_data.empty());

    // Empty file (min = 0 bytes)
    writeRawBytes(emptyPath, "");
    rogue::loadFileIntoBuffer(buf, emptyPath.string());
    EXPECT_EQ(buf.m_filePath, emptyPath.string());
    EXPECT_TRUE(buf.m_data.empty());
    EXPECT_FALSE(buf.m_modified);
    EXPECT_EQ(buf.m_data.prefix().size(), 0ULL);

    // CRLF, lone CR, and trailing CR stripped cleanly
    writeRawBytes(crlfPath, "\rline1\r\nline2\rline3\r\n\r");
    rogue::loadFileIntoBuffer(buf, crlfPath.string());
    EXPECT_EQ(buf.m_data.toString(), "line1\nline2line3\n");
    EXPECT_FALSE(buf.m_modified);
    EXPECT_EQ(buf.m_data.prefix().size(), 0ULL);

    // Large file > 65536 bytes with '\r' spanning exact 64 KiB read chunk boundary
    std::string largePayload(65535ULL, 'a');
    largePayload += "\r\n";
    largePayload.append(128ULL, 'b');
    writeRawBytes(largePath, largePayload);

    rogue::loadFileIntoBuffer(buf, largePath.string());
    std::string expectedLarge(65535ULL, 'a');
    expectedLarge += "\n";
    expectedLarge.append(128ULL, 'b');
    EXPECT_EQ(buf.m_data.toString(), expectedLarge);
    EXPECT_FALSE(buf.m_modified);
    EXPECT_EQ(buf.m_data.prefix().size(), 0ULL);
}

TEST(CommandUtilitiesTest, WriteTextToDiskGuardsInvalidPathsAndOverwritesValidFiles)
{
    ScopedTempDir tmp{ "spectre_cmd_util_write_test" };
    const std::filesystem::path validPath{ tmp.m_dir / "out.txt" };
    const std::filesystem::path badDirPath{ tmp.m_dir / "no_such_dir" / "out.txt" };

    // Guards: empty path, "[No Name]", and unwritable path do not crash or create files
    rogue::writeTextToDisk("", "ignored");
    rogue::writeTextToDisk("[No Name]", "ignored");
    rogue::writeTextToDisk(badDirPath.string(), "ignored");
    EXPECT_FALSE(std::filesystem::exists("[No Name]"));
    EXPECT_FALSE(std::filesystem::exists(badDirPath));

    // Valid write and subsequent truncation to empty (min = 0 bytes)
    rogue::writeTextToDisk(validPath.string(), "hello disk\n");
    EXPECT_EQ(readRawBytes(validPath), "hello disk\n");

    rogue::writeTextToDisk(validPath.string(), "");
    EXPECT_EQ(readRawBytes(validPath), "");
}

// -----------------------------------------------------------------------------
// 9. previewTargetPath: Open Buffer, Default Help Branch, Disk File & Missing File
// -----------------------------------------------------------------------------

TEST(CommandUtilitiesTest, PreviewTargetPathCoversOpenDefaultDiskAndMissingBranches)
{
    ScopedTempDir tmp{ "spectre_cmd_util_preview_test" };
    const std::filesystem::path diskCpp{ tmp.m_dir / "unopened.cpp" };
    const std::filesystem::path missingFile{ tmp.m_dir / "missing.txt" };
    writeRawBytes(diskCpp, "int count = 7;\n");

    rogue::Workspace ws{ tmp.m_dir.string() };
    rogue::MenuModel model{};
    rogue::Buffer scratchPreview{};

    // Branch 1: Already-open dirty buffer is highlighted and referenced directly
    rogue::Buffer& openCpp{ ws.createBuffer("open.cpp") };
    openCpp.m_data.insert("int x = 1;\n");
    openCpp.m_isDirty = true;

    rogue::previewTargetPath(ws, model, "open.cpp", scratchPreview);
    EXPECT_EQ(model.m_previewBuffer, &openCpp);
    EXPECT_FALSE(openCpp.m_isDirty);
    EXPECT_EQ(openCpp.getForeground(0U), rogue::SYNTAX_TYPE_BUILTIN);
    EXPECT_FALSE(ws.getDefaultBuffer().m_data.empty()); // ensureDefaultHelpPopulated ran

    // Calling again when clean keeps pointing to open buffer
    rogue::previewTargetPath(ws, model, "open.cpp", scratchPreview);
    EXPECT_EQ(model.m_previewBuffer, &openCpp);

    // Branch 2: Direct default buffer fallback (when default buffer is not in m_openBuffers)
    std::erase(ws.m_openBuffers, &ws.getDefaultBuffer());
    ws.getDefaultBuffer().m_isDirty = true;
    rogue::previewTargetPath(ws, model, "[Help - Keybindings]", scratchPreview);
    EXPECT_EQ(model.m_previewBuffer, &ws.getDefaultBuffer());
    EXPECT_FALSE(ws.getDefaultBuffer().m_isDirty);

    // Branch 3: Unopened disk file loads into scratchPreview and syntax-highlights it
    rogue::previewTargetPath(ws, model, diskCpp.string(), scratchPreview);
    EXPECT_EQ(model.m_previewBuffer, &scratchPreview);
    EXPECT_EQ(scratchPreview.m_filePath, diskCpp.string());
    EXPECT_EQ(scratchPreview.m_data.toString(), "int count = 7;\n");
    EXPECT_FALSE(scratchPreview.m_isDirty);
    EXPECT_EQ(scratchPreview.getForeground(0U), rogue::SYNTAX_TYPE_BUILTIN);

    // Branch 4: Missing file clears scratchPreview and attaches it safely
    rogue::previewTargetPath(ws, model, missingFile.string(), scratchPreview);
    EXPECT_EQ(model.m_previewBuffer, &scratchPreview);
    EXPECT_EQ(scratchPreview.m_filePath, missingFile.string());
    EXPECT_TRUE(scratchPreview.m_data.empty());
}

TEST(CommandUtilitiesMultiCursorTest, MultiCursorMnemonicsAndMacroFormatting)
{
    const rogue::MultiCommand mc{ rogue::Action::MultiCursorMode, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand tog{ rogue::Action::ToggleCursor, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand addL{ rogue::Action::AddCursorLeft, rogue::Operator::None, 3U, 0 };
    const rogue::MultiCommand addD{ rogue::Action::AddCursorDown, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand addU{ rogue::Action::AddCursorUp, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand addR{ rogue::Action::AddCursorRight, rogue::Operator::None, 2U, 0 };

    EXPECT_EQ(rogue::encodeCommandMnemonic(mc), (std::vector<char>{ 'b' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(tog), (std::vector<char>{ 'g' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(addL), (std::vector<char>{ '3', 'H' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(addD), (std::vector<char>{ 'J' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(addU), (std::vector<char>{ 'K' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(addR), (std::vector<char>{ '2', 'L' }));

    EXPECT_EQ(rogue::formatMacroCommand(mc), "MultiCursorMode");
    EXPECT_EQ(rogue::formatMacroCommand(tog), "ToggleCursor");
    EXPECT_EQ(rogue::formatMacroCommand(addL), "3x AddCursorLeft");
    EXPECT_EQ(rogue::formatMacroCommand(addR), "2x AddCursorRight");
}

TEST(CommandUtilitiesMultiCursorTest, TryDispatchMotionAtAndForModeBranches)
{
    rogue::Buffer buf{};
    buf.replaceText("one two\nthree four\nfive six\n");
    rogue::Window win{ buf };
    win.setBounds(0U, 0U, 40U, 10U, 0U);
    win.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win.addSecondaryCursor(8ULL, 0U)); // "three"

    // Invalid (non-motion) action returns false without modifying cursors
    bool updateCol{ false };
    const rogue::MultiCommand nonMotion{ rogue::Action::ToggleCursor, rogue::Operator::None, 1U, 0 };
    EXPECT_FALSE(rogue::tryDispatchMotionForMode(buf, win, rogue::Mode::Normal, nonMotion, true, updateCol));
    EXPECT_EQ(win.m_cursorIndex, 0ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 8ULL);

    // Mode::MultiCursor moves ONLY primary roaming cursor; secondary stays pinned
    const rogue::MultiCommand moveRightCmd{ rogue::Action::MoveRight, rogue::Operator::None, 2U, 0 };
    EXPECT_TRUE(rogue::tryDispatchMotionForMode(buf, win, rogue::Mode::MultiCursor, moveRightCmd, true, updateCol));
    EXPECT_TRUE(updateCol);
    EXPECT_EQ(win.m_cursorIndex, 2ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 8ULL);

    // Mode::Normal moves both primary and secondary cursors together
    const rogue::MultiCommand enterCmd{ rogue::Action::Enter, rogue::Operator::None, 1U, 0 };
    EXPECT_FALSE(rogue::tryDispatchMotionForMode(buf, win, rogue::Mode::Normal, enterCmd, false, updateCol));
    EXPECT_TRUE(rogue::tryDispatchMotionForMode(buf, win, rogue::Mode::Normal, enterCmd, true, updateCol));
    EXPECT_FALSE(updateCol); // MoveDown preserves preferred column
    EXPECT_EQ(win.m_cursorIndex, 8ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 19ULL); // "five"

    // finalizeCursorAndScroll merges in Normal mode, preserves in MultiCursor mode
    win.m_cursorIndex = 19ULL;
    win.m_isMultiCursorMode = true;
    rogue::finalizeCursorAndScroll(buf, win, true);
    EXPECT_EQ(win.m_secondaryCursors.size(), 1ULL);

    win.m_isMultiCursorMode = false;
    rogue::finalizeCursorAndScroll(buf, win, true);
    EXPECT_TRUE(win.m_secondaryCursors.empty());
}

TEST(CommandUtilitiesMultiCursorTest, ApplyAddCursorStepNormalAndMultiCursorModesAndBoundaries)
{
    rogue::Buffer buf{};
    buf.replaceText("abcd\nefgh\nijkl\n");
    rogue::Window win{ buf };
    win.setBounds(0U, 0U, 40U, 10U, 0U);
    win.m_cursorIndex = 0ULL;

    // Invalid action returns false
    EXPECT_FALSE(rogue::applyAddCursorStep(buf, win, rogue::Action::MoveDown, 1U, rogue::Mode::Normal));

    // Boundary no-op: Shift+H at offset 0 (min) does not add a cursor
    EXPECT_TRUE(rogue::applyAddCursorStep(buf, win, rogue::Action::AddCursorLeft, 1U, rogue::Mode::Normal));
    EXPECT_FALSE(win.hasMultipleCursors());

    // Normal mode: count == 0 treated as 1; Shift+J twice creates cursors at 0, 5, 10 (primary at 10)
    EXPECT_TRUE(rogue::applyAddCursorStep(buf, win, rogue::Action::AddCursorDown, 0U, rogue::Mode::Normal));
    EXPECT_EQ(win.m_cursorIndex, 5ULL);
    ASSERT_EQ(win.m_secondaryCursors.size(), 1ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 0ULL);

    EXPECT_TRUE(rogue::applyAddCursorStep(buf, win, rogue::Action::AddCursorDown, 1U, rogue::Mode::Normal));
    EXPECT_EQ(win.m_cursorIndex, 10ULL);
    ASSERT_EQ(win.m_secondaryCursors.size(), 2ULL);

    // Backtracking with Shift+K onto existing cursor at 5 deletes source cursor (10) and moves primary to 5
    EXPECT_TRUE(rogue::applyAddCursorStep(buf, win, rogue::Action::AddCursorUp, 1U, rogue::Mode::Normal));
    EXPECT_EQ(win.m_cursorIndex, 5ULL);
    ASSERT_EQ(win.m_secondaryCursors.size(), 1ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 0ULL);

    // Mode::MultiCursor: Shift+L pins both src and dst as secondary cursors; Shift+H backtracks & removes src
    win.clearSecondaryCursors();
    win.m_cursorIndex = 0ULL;
    EXPECT_TRUE(rogue::applyAddCursorStep(buf, win, rogue::Action::AddCursorRight, 2U, rogue::Mode::MultiCursor));
    EXPECT_EQ(win.m_cursorIndex, 2ULL);
    ASSERT_EQ(win.m_secondaryCursors.size(), 3ULL); // 0, 1, 2

    EXPECT_TRUE(rogue::applyAddCursorStep(buf, win, rogue::Action::AddCursorLeft, 1U, rogue::Mode::MultiCursor));
    EXPECT_EQ(win.m_cursorIndex, 1ULL);
    ASSERT_EQ(win.m_secondaryCursors.size(), 2ULL); // 0, 1 (2 removed)
    EXPECT_FALSE(win.hasSecondaryCursorAt(2ULL));
}

TEST(CommandUtilitiesVisualModeTest, VisualActionMnemonicsAndMacroFormatting)
{
    const rogue::MultiCommand vLine{ rogue::Action::VisualLineMode, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand vDel{ rogue::Action::VisualDelete, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand vYank{ rogue::Action::VisualYank, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand vChg{ rogue::Action::VisualChange, rogue::Operator::None, 1U, 0 };
    const rogue::MultiCommand vSwap{ rogue::Action::VisualSwapAnchor, rogue::Operator::None, 1U, 0 };

    EXPECT_EQ(rogue::encodeCommandMnemonic(vLine), (std::vector<char>{ 'V' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(vDel), (std::vector<char>{ 'd' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(vYank), (std::vector<char>{ 'y' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(vChg), (std::vector<char>{ 'c' }));
    EXPECT_EQ(rogue::encodeCommandMnemonic(vSwap), (std::vector<char>{ 'o' }));

    EXPECT_EQ(rogue::formatMacroCommand(vLine), "VisualLineMode");
    EXPECT_EQ(rogue::formatMacroCommand(vDel), "VisualDelete");
    EXPECT_EQ(rogue::formatMacroCommand(vYank), "VisualYank");
    EXPECT_EQ(rogue::formatMacroCommand(vChg), "VisualChange");
    EXPECT_EQ(rogue::formatMacroCommand(vSwap), "VisualSwapAnchor");
}

