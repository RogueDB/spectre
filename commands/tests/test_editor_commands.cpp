#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "actor/input.h"
#include "actor/user.h"
#include "commands/editor_commands.h"
#include "commands/replace_workflow.h"
#include "compositor/compositor.h"
#include "document/appearance.h"
#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "view/menu_model.h"
#include "view/window.h"
#include "workspace/jj_client.h"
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

    void writeDiskFile(const std::filesystem::path& path, const std::string_view content)
    {
        std::ofstream out{ path, std::ios::binary | std::ios::trunc };
        ASSERT_TRUE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
    }

    [[nodiscard]] rogue::MultiCommand makeCmd(
        const rogue::Action action,
        const rogue::Operator op = rogue::Operator::None,
        const uint32_t count = 1U,
        const char32_t targetChar = 0) noexcept
    {
        return rogue::MultiCommand{ action, op, count, targetChar };
    }

    void setupActiveBuffer(
        rogue::Workspace& ws,
        rogue::Buffer& buf,
        const std::string_view text,
        const size_t cursor = 0ULL)
    {
        buf.clear();
        buf.m_data.insert(text);
        buf.m_data.moveCursor(cursor);
        buf.m_modified = false;
        ws.anchorBufferHistory(buf, false);

        rogue::Window& win{ ws.getActiveWindow() };
        win.setDocument(buf);
        win.setBounds(0U, 0U, 80U, 24U, 0U);
        win.m_cursorIndex = cursor;
        win.m_scrollOffset = 0U;
        win.m_preferredColumn = 0U;
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. executeOperatorSpanCommand: Zero-Span, Forward/Backward, Yank/Delete/Change, Null WS
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ExecuteOperatorSpanCommandCoversAllOperatorsDirectionsAndNullWs)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "alpha beta gamma\n", 0ULL);
    rogue::Window& win{ ws.getActiveWindow() };

    // Zero-length span (startPos == endPos at index 0 moving left): no yank, no mutation
    user.yankSpan("prior", true);
    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::MoveLeft, rogue::Operator::Delete), &ws);
    EXPECT_EQ(buf.m_data.toString(), "alpha beta gamma\n");
    EXPECT_EQ(user.m_yankRegister.m_text, "prior");
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::MoveLeft);

    // Operator::Yank forward: yanks charwise without mutating buffer or changing mode
    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::WordStartNext, rogue::Operator::Yank), &ws);
    EXPECT_EQ(user.m_yankRegister.m_text, "alpha ");
    EXPECT_FALSE(user.m_yankRegister.m_linewise);
    EXPECT_EQ(buf.m_data.toString(), "alpha beta gamma\n");
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);

    // Operator::Delete forward with ws: deletes span, yanks it, commits history immediately
    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::WordStartNext, rogue::Operator::Delete), &ws);
    EXPECT_EQ(buf.m_data.toString(), "beta gamma\n");
    EXPECT_EQ(user.m_yankRegister.m_text, "alpha ");
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(ws.m_pendingEdit.m_active);
    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "alpha beta gamma\n");

    // Operator::ChangeForward with ws: begins edit capture, deletes span, enters Insert mode
    win.m_cursorIndex = 0ULL;
    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::WordStartNext, rogue::Operator::ChangeForward), &ws);
    EXPECT_EQ(buf.m_data.toString(), "beta gamma\n");
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    EXPECT_TRUE(ws.m_pendingEdit.m_active);
    ws.commitEditCapture(buf);
    user.m_mode = rogue::Mode::Normal;

    // Operator::ChangeBackward (startPos > endPos): deletes backward from cursor to line start
    win.m_cursorIndex = 5ULL; // 'g' in "beta gamma\n"
    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::LineStart, rogue::Operator::ChangeBackward), &ws);
    EXPECT_EQ(user.m_yankRegister.m_text, "beta ");
    EXPECT_EQ(buf.m_data.toString(), "gamma\n");
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    EXPECT_TRUE(ws.m_pendingEdit.m_active);
    ws.commitEditCapture(buf);
    user.m_mode = rogue::Mode::Normal;

    // ws == nullptr: Delete and ChangeForward execute safely without workspace
    win.m_cursorIndex = 0ULL;
    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::MoveRight, rogue::Operator::Delete, 2U), nullptr);
    EXPECT_EQ(buf.m_data.toString(), "mma\n");

    rogue::executeOperatorSpanCommand(user, buf, win, makeCmd(rogue::Action::MoveRight, rogue::Operator::ChangeForward, 1U), nullptr);
    EXPECT_EQ(buf.m_data.toString(), "ma\n");
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
}

// -----------------------------------------------------------------------------
// 2. replayMacroSteps: Empty, Zero Repeat, Already Stopped, Preserves Recording, Mid-Quit
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ReplayMacroStepsCoversBoundariesRecordingPreservationAndMidQuit)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "abcdef\n", 0ULL);

    rogue::Buffer scratchPreview{};
    bool running{ true };
    const std::vector<rogue::MultiCommand> delOne{ makeCmd(rogue::Action::DeleteAtCursor) };

    // Empty steps & repeatCount == 0 & running == false are no-ops
    rogue::replayMacroSteps(comp, {}, 5U, running, scratchPreview);
    rogue::replayMacroSteps(comp, delOne, 0U, running, scratchPreview);
    running = false;
    rogue::replayMacroSteps(comp, delOne, 2U, running, scratchPreview);
    EXPECT_EQ(buf.m_data.toString(), "abcdef\n");

    // Multi-repeat while recording is active: suppresses recursive recording and restores m_isRecording
    running = true;
    user.m_macros.toggleRecording(1U);
    ASSERT_TRUE(user.m_macros.m_isRecording);

    rogue::replayMacroSteps(comp, delOne, 2U, running, scratchPreview);
    EXPECT_EQ(buf.m_data.toString(), "cdef\n");
    EXPECT_TRUE(user.m_macros.m_isRecording);
    EXPECT_TRUE(user.m_macros.getSlot(1U).empty());
    user.m_macros.stopRecording();

    // Quit mid-macro halts inner step loop and outer repeat loop immediately
    const std::vector<rogue::MultiCommand> quitMidSteps{
        makeCmd(rogue::Action::DeleteAtCursor),
        makeCmd(rogue::Action::Quit),
        makeCmd(rogue::Action::DeleteAtCursor) // must not run
    };
    rogue::replayMacroSteps(comp, quitMidSteps, 3U, running, scratchPreview);
    EXPECT_FALSE(running);
    EXPECT_EQ(buf.m_data.toString(), "def\n");
}

// -----------------------------------------------------------------------------
// 3. executeMacroAndRepeatCommand: Record, Select, Execute, Repeat & Unhandled
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ExecuteMacroAndRepeatCommandCoversAllActionsAndGuards)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "0123456789\n", 0ULL);

    rogue::Buffer scratchPreview{};
    bool running{ true };

    // Unhandled action returns false
    EXPECT_FALSE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::MoveRight), running, scratchPreview));

    // RepeatLastAction with None or macro-control action is a safe no-op returning true
    user.m_macros.m_lastAction = makeCmd(rogue::Action::None);
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::RepeatLastAction), running, scratchPreview));
    user.m_macros.m_lastAction = makeCmd(rogue::Action::SelectMacro);
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::RepeatLastAction), running, scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "0123456789\n");

    // StartNumberedMacroRecord on empty slot: start then stop does NOT set m_lastAction to ExecuteMacro
    user.m_macros.m_lastAction = makeCmd(rogue::Action::MoveLeft);
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::StartNumberedMacroRecord, rogue::Operator::None, 2U), running, scratchPreview));
    EXPECT_TRUE(user.m_macros.m_isRecording);
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::StartNumberedMacroRecord, rogue::Operator::None, 2U), running, scratchPreview));
    EXPECT_FALSE(user.m_macros.m_isRecording);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::MoveLeft);

    // Record a real command into slot 3 and stop -> sets m_lastAction = ExecuteMacro
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::StartNumberedMacroRecord, rogue::Operator::None, 3U), running, scratchPreview));
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::DeleteAtCursor), running, scratchPreview);
    EXPECT_EQ(buf.m_data.toString(), "123456789\n");
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::StartNumberedMacroRecord, rogue::Operator::None, 3U), running, scratchPreview));
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::ExecuteMacro);

    // ExecuteMacro with count == 0 defaults to 1, and wraps oversized active slot via modulo
    user.m_macros.m_activeSlot = static_cast<uint32_t>(rogue::MacroBank::kSlotCount) + 3U;
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::ExecuteMacro, rogue::Operator::None, 0U), running, scratchPreview));
    EXPECT_EQ(user.m_macros.m_activeSlot, 3U);
    EXPECT_EQ(buf.m_data.toString(), "23456789\n");

    // RepeatLastAction when m_lastAction == ExecuteMacro replays macro slot count times
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::RepeatLastAction, rogue::Operator::None, 2U), running, scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "456789\n");

    // RepeatLastAction with regular action + count == 0 defaults to 1 and preserves m_lastAction
    user.m_macros.m_lastAction = makeCmd(rogue::Action::DeleteAtCursor);
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::RepeatLastAction, rogue::Operator::None, 0U), running, scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "56789\n");
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::DeleteAtCursor);

    // RepeatLastAction with count > 1 stops if action sets running = false
    user.m_macros.m_lastAction = makeCmd(rogue::Action::Quit);
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::RepeatLastAction, rogue::Operator::None, 5U), running, scratchPreview));
    EXPECT_FALSE(running);

    // SelectMacro opens SelectMacroSource in Normal mode with preview enabled and closes graph menu
    running = true;
    comp.m_graphMenuOpen = true;
    EXPECT_TRUE(rogue::executeMacroAndRepeatCommand(comp, makeCmd(rogue::Action::SelectMacro), running, scratchPreview));
    EXPECT_FALSE(comp.m_graphMenuOpen);
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);
    EXPECT_TRUE(std::holds_alternative<rogue::SelectMacroSource>(comp.getActiveMenu().m_source));
    EXPECT_EQ(comp.getActiveMenu().m_model.m_mode, rogue::InputMode::Normal);
    EXPECT_TRUE(comp.getActiveMenu().m_model.m_showPreview);
}

// -----------------------------------------------------------------------------
// 4. executeMenuAndTagCommand: Menus, Undo/Redo, Tags, JumpToTag & Jujutsu
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ExecuteMenuAndTagCommandCoversMenusUndoRedoAndTags)
{
    ScopedTempDir tmp{ "spectre_ec_menu_test" };
    const std::filesystem::path sampleFile{ tmp.m_dir / "sample.txt" };
    writeDiskFile(sampleFile, "line1\nline2\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "first\nsecond\n", 0ULL);
    rogue::Window& win{ ws.getActiveWindow() };
    rogue::Buffer scratchPreview{};

    // Unhandled action returns false
    EXPECT_FALSE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::MoveDown), scratchPreview));

    // HistoryMenu closes active standard menu and opens GraphMenu
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::HistoryMenu), scratchPreview));
    EXPECT_TRUE(comp.m_graphMenuOpen);
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);

    // All standard search/find menus close graph menu and configure expected source & preview behavior
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::FindFile), scratchPreview));
    EXPECT_FALSE(comp.m_graphMenuOpen);
    EXPECT_TRUE(std::holds_alternative<rogue::FindFileSource>(comp.getActiveMenu().m_source));
    EXPECT_TRUE(comp.getActiveMenu().m_model.m_showPreview);

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::FindBuffer), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::FindBufferSource>(comp.getActiveMenu().m_source));

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::SearchBuffer), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::SearchBufferSource>(comp.getActiveMenu().m_source));

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::FindContentFiles), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::FindContentFilesSource>(comp.getActiveMenu().m_source));
    EXPECT_EQ(comp.getActiveMenu().m_model.m_previewBuffer, nullptr);

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::FindContentBuffers), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::FindContentBuffersSource>(comp.getActiveMenu().m_source));
    EXPECT_EQ(comp.getActiveMenu().m_model.m_previewBuffer, nullptr);

    // All three Replace menus
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::ReplaceInBuffer), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::ReplaceInBufferSource>(comp.getActiveMenu().m_source));

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::ReplaceInBuffers), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::ReplaceInBuffersSource>(comp.getActiveMenu().m_source));

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::ReplaceInFiles), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::ReplaceInFilesSource>(comp.getActiveMenu().m_source));
    comp.getActiveMenu().close();
    user.m_mode = rogue::Mode::Normal;

    // Undo / Redo with count == 0 (no-op), exact multi-step count, and count > history depth
    const std::string before1{ buf.m_data.toString() };
    buf.replaceText("FIRST\nsecond\n");
    ASSERT_TRUE(ws.commitBufferChange(buf, before1, { 'c' }).has_value());
    const std::string before2{ buf.m_data.toString() };
    buf.replaceText("FIRST\nSECOND\n");
    ASSERT_TRUE(ws.commitBufferChange(buf, before2, { 'c' }).has_value());

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::Undo, rogue::Operator::None, 0U), scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "FIRST\nSECOND\n");

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::Undo, rogue::Operator::None, 2U), scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "first\nsecond\n");

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::Undo, rogue::Operator::None, 10U), scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "");

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::Redo, rogue::Operator::None, 0U), scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "");

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::Redo, rogue::Operator::None, 2U), scratchPreview));
    EXPECT_EQ(buf.m_data.toString(), "FIRST\nsecond\n");

    // ToggleTag, UntagLine, SelectTag, and JumpToTag (valid buffer, help fallback, null non-help, missing slot)
    win.m_cursorIndex = 6ULL; // line 2
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::ToggleTag), scratchPreview));
    EXPECT_TRUE(buf.isLineTagged(2U));

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::SelectTag), scratchPreview));
    EXPECT_TRUE(std::holds_alternative<rogue::SelectTagSource>(comp.getActiveMenu().m_source));
    comp.getActiveMenu().close();
    user.m_mode = rogue::Mode::Normal;

    // JumpToTag on missing slot (99) is a safe no-op
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::JumpToTag, rogue::Operator::None, 99U), scratchPreview));

    // JumpToTag onto default help buffer when tag->m_buffer == nullptr and help buffer is empty
    user.m_tags.push_back(rogue::Tag{ nullptr, "[Help - Keybindings]", 10ULL, 1U });
    const uint32_t helpTagSlot{ static_cast<uint32_t>(user.m_tags.size()) };
    ws.getDefaultBuffer().clear();
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::JumpToTag, rogue::Operator::None, helpTagSlot), scratchPreview));
    EXPECT_EQ(&win.getDocument(), &ws.getDefaultBuffer());
    EXPECT_FALSE(ws.getDefaultBuffer().m_data.empty());
    EXPECT_EQ(win.m_cursorIndex, 10ULL);

    // JumpToTag back to buf (slot 1) with an oversized byteOffset clamps to buf.logicalSize()
    user.m_tags[0].m_byteOffset = 999999ULL;
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, ws.getDefaultBuffer(), win, makeCmd(rogue::Action::JumpToTag, rogue::Operator::None, 1U), scratchPreview));
    EXPECT_EQ(&win.getDocument(), &buf);
    EXPECT_EQ(win.m_cursorIndex, buf.m_data.logicalSize());

    // JumpToTag with nullptr buffer & non-help path is a safe no-op
    user.m_tags.push_back(rogue::Tag{ nullptr, "unloaded.txt", 0ULL, 1U });
    const uint32_t unloadedSlot{ static_cast<uint32_t>(user.m_tags.size()) };
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::JumpToTag, rogue::Operator::None, unloadedSlot), scratchPreview));
    EXPECT_EQ(&win.getDocument(), &buf);

    // UntagLine removes tag on line 2
    win.m_cursorIndex = 6ULL;
    EXPECT_TRUE(rogue::executeMenuAndTagCommand(comp, ws, user, buf, win, makeCmd(rogue::Action::UntagLine), scratchPreview));
    EXPECT_FALSE(buf.isLineTagged(2U));
}

// -----------------------------------------------------------------------------
// 5. executeWindowAndModeCommand: Focus, Splits, Close, Modes, NewFile, Quit, Escape
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ExecuteWindowAndModeCommandCoversWindowsFocusAndModes)
{
    rogue::Compositor comp{};
    comp.m_columns = 80U;
    comp.m_rows = 24U;

    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Window& rootWin{ ws.getActiveWindow() };
    bool running{ true };

    // Action::NewFile is now handled by executeMenuAndTagCommand (opens NewFileSource), not here
    EXPECT_FALSE(rogue::executeWindowAndModeCommand(
        comp, ws, user, rootWin.getDocument(), rootWin, makeCmd(rogue::Action::NewFile), running));
    EXPECT_EQ(rootWin.getDocument().m_filePath, "[Help - Keybindings]");

    // Create a scratch buffer for split/focus/mode/close coverage
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "hello world\nsecond line", 2ULL);

    // Vertical split moves focus to the right pane; FocusWindowLeft returns to rootWin
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, ws.getActiveWindow(), makeCmd(rogue::Action::WindowSplitVertical), running));
    rogue::Window* rightWin{ &ws.getActiveWindow() };
    EXPECT_NE(rightWin, &rootWin);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, *rightWin, makeCmd(rogue::Action::FocusWindowLeft), running));
    EXPECT_EQ(&ws.getActiveWindow(), &rootWin);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::FocusWindowRight), running));
    EXPECT_EQ(&ws.getActiveWindow(), rightWin);

    // Horizontal split + Up/Down focus + WindowClose
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, *rightWin, makeCmd(rogue::Action::WindowSplitHorizontal), running));
    rogue::Window* bottomWin{ &ws.getActiveWindow() };
    EXPECT_NE(bottomWin, rightWin);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, *bottomWin, makeCmd(rogue::Action::FocusWindowUp), running));
    EXPECT_EQ(&ws.getActiveWindow(), rightWin);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, *rightWin, makeCmd(rogue::Action::FocusWindowDown), running));
    EXPECT_EQ(&ws.getActiveWindow(), bottomWin);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, *bottomWin, makeCmd(rogue::Action::WindowClose), running));
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, ws.getActiveWindow(), makeCmd(rogue::Action::WindowClose), running));
    EXPECT_EQ(&ws.getActiveWindow(), &rootWin);

    // Mode transitions: InsertMode, Escape (steps cursor back 1 col), Append, LineStart, NewLine, Visual toggle
    rootWin.m_cursorIndex = 2ULL;
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::InsertMode), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    EXPECT_TRUE(ws.m_pendingEdit.m_active);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::Escape), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(ws.m_pendingEdit.m_active);
    EXPECT_EQ(rootWin.m_cursorIndex, 1ULL);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::InsertModeAppend), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    EXPECT_EQ(rootWin.m_cursorIndex, 2ULL);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::InsertModeLineStart), running));
    EXPECT_EQ(rootWin.m_cursorIndex, 0ULL);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::InsertModeNewLine), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    EXPECT_EQ(buf.m_data.toString(), "hello world\n\nsecond line");
    EXPECT_EQ(rootWin.m_cursorIndex, 12ULL);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::Escape), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);

    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::VisualMode), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::VisualMode), running));
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);

    // BufferClose closes matching graph menu and falls back to default help buffer
    comp.m_graphMenuOpen = true;
    comp.m_graphMenu.m_fileKey = ws.historyKeyFor(buf);
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, buf, rootWin, makeCmd(rogue::Action::BufferClose), running));
    EXPECT_FALSE(comp.m_graphMenuOpen);
    EXPECT_EQ(&rootWin.getDocument(), &ws.getDefaultBuffer());

    // Quit stops active macro recording and sets running = false
    user.m_macros.toggleRecording(0U);
    ASSERT_TRUE(user.m_macros.m_isRecording);
    EXPECT_TRUE(rogue::executeWindowAndModeCommand(
        comp, ws, user, rootWin.getDocument(), rootWin, makeCmd(rogue::Action::Quit), running));
    EXPECT_FALSE(user.m_macros.m_isRecording);
    EXPECT_FALSE(running);
}

TEST(EditorCommandsTest, NewFileActionOpensNewFileMenuInInsertMode)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Window& win{ ws.getActiveWindow() };
    rogue::Buffer scratchPreview{};

    EXPECT_TRUE(rogue::executeMenuAndTagCommand(
        comp, ws, user, win.getDocument(), win, makeCmd(rogue::Action::NewFile), scratchPreview));
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);
    EXPECT_TRUE(std::holds_alternative<rogue::NewFileSource>(comp.getActiveMenu().m_source));
    EXPECT_EQ(comp.getActiveMenu().m_model.m_mode, rogue::InputMode::Insert);
}

// -----------------------------------------------------------------------------
// 6. executeMutationAndMotionCommand: Motions, Insert, Deletes, YankLine, Paste, Default
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ExecuteMutationAndMotionCommandCoversInsertDeleteYankPasteAndMotions)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "line1\nline2\nline3", 0ULL);
    rogue::Window& win{ ws.getActiveWindow() };

    // Default / unhandled action returns early without updating m_lastAction
    user.m_macros.m_lastAction = makeCmd(rogue::Action::MoveRight);
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::Quit), &ws);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::MoveRight);

    // Motion dispatch (Enter acts as MoveDown because allowEnterAsDown == true)
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::Enter), &ws);
    EXPECT_EQ(win.m_cursorIndex, 6ULL); // start of "line2"

    // InsertChar (printable ASCII + non-ASCII), InsertNewline, InsertBackspace, InsertDelete in Insert mode
    user.m_mode = rogue::Mode::Insert;
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'Z'), &ws);
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'\u00E9'), &ws);
    EXPECT_TRUE(ws.m_pendingEdit.m_active);
    EXPECT_EQ(ws.m_pendingEdit.m_commands, (std::vector<char>{ 'i', 'Z' })); // non-ASCII not appended to char mnemonic

    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::InsertBackspace), &ws); // removes 'é'
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::InsertNewline), &ws);
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::InsertDelete), &ws); // deletes 'l' of line2 (stays pending)
    EXPECT_TRUE(ws.m_pendingEdit.m_active);
    EXPECT_EQ(buf.m_data.toString(), "line1\nZ\nine2\nline3");
    ws.commitEditCapture(buf);

    // InsertDelete in Normal mode falls through to DeleteAtCursor and commits immediately
    user.m_mode = rogue::Mode::Normal;
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::InsertDelete), &ws);
    EXPECT_FALSE(ws.m_pendingEdit.m_active);
    EXPECT_EQ(buf.m_data.toString(), "line1\nZ\nne2\nline3");

    // DeleteAtCursor & DeleteBehindCursor
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::DeleteAtCursor, rogue::Operator::None, 2U), &ws);
    EXPECT_EQ(buf.m_data.toString(), "line1\nZ\n2\nline3");

    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::DeleteBehindCursor, rogue::Operator::None, 1U), &ws);
    EXPECT_EQ(buf.m_data.toString(), "line1\nZ2\nline3");

    // YankLine: 1 line, multi-line > remaining lines (no trailing newline), and empty buffer guard
    win.m_cursorIndex = 0ULL;
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::YankLine, rogue::Operator::None, 1U), &ws);
    EXPECT_EQ(user.m_yankRegister.m_text, "line1\n");
    EXPECT_TRUE(user.m_yankRegister.m_linewise);

    win.m_cursorIndex = 7ULL; // inside "Z2\n"
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::YankLine, rogue::Operator::None, 10U), &ws);
    EXPECT_EQ(user.m_yankRegister.m_text, "Z2\nline3");
    EXPECT_TRUE(user.m_yankRegister.m_linewise);

    // DeleteLine yanks deleted line and commits
    win.m_cursorIndex = 0ULL;
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::DeleteLine, rogue::Operator::None, 1U), &ws);
    EXPECT_EQ(user.m_yankRegister.m_text, "line1\n");
    EXPECT_EQ(buf.m_data.toString(), "Z2\nline3");

    // PasteAfter & PasteBefore (linewise and charwise)
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::PasteBefore), &ws);
    EXPECT_EQ(buf.m_data.toString(), "line1\nZ2\nline3");

    user.yankSpan("!", false);
    win.m_cursorIndex = 0ULL;
    rogue::executeMutationAndMotionCommand(user, buf, win, makeCmd(rogue::Action::PasteAfter, rogue::Operator::None, 2U), &ws);
    EXPECT_EQ(buf.m_data.toString(), "l!!ine1\nZ2\nline3");

    // Empty buffer guards for DeleteLine and YankLine (must not clobber existing yank register)
    rogue::Buffer emptyBuf{};
    rogue::Window emptyWin{ emptyBuf };
    emptyWin.setBounds(0U, 0U, 40U, 10U, 0U);
    user.yankSpan("keep", false);
    rogue::executeMutationAndMotionCommand(user, emptyBuf, emptyWin, makeCmd(rogue::Action::DeleteLine), nullptr);
    rogue::executeMutationAndMotionCommand(user, emptyBuf, emptyWin, makeCmd(rogue::Action::YankLine), nullptr);
    EXPECT_EQ(user.m_yankRegister.m_text, "keep");
}

// -----------------------------------------------------------------------------
// 7. executeEditorCommand: Top-Level Dispatcher Routing & Operator Exceptions
// -----------------------------------------------------------------------------

TEST(EditorCommandsTest, ExecuteEditorCommandRoutesAllDispatchStagesCorrectly)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    setupActiveBuffer(ws, buf, "one two\nthree four\n", 0ULL);
    ws.getDefaultBuffer().clear();

    rogue::Buffer scratchPreview{};
    bool running{ true };

    // 1. Populates default help buffer lazily + routes operator span (`dw`)
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::WordStartNext, rogue::Operator::Delete), running, scratchPreview);
    EXPECT_FALSE(ws.getDefaultBuffer().m_data.empty());
    EXPECT_EQ(buf.m_data.toString(), "two\nthree four\n");

    // 2. Operator::Yank + Action::YankLine bypasses executeOperatorSpanCommand and hits YankLine
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::YankLine, rogue::Operator::Yank), running, scratchPreview);
    EXPECT_EQ(user.m_yankRegister.m_text, "two\n");
    EXPECT_TRUE(user.m_yankRegister.m_linewise);

    // 3. Operator::Delete + Action::DeleteLine bypasses executeOperatorSpanCommand and hits DeleteLine
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::DeleteLine, rogue::Operator::Delete), running, scratchPreview);
    EXPECT_EQ(buf.m_data.toString(), "three four\n");

    // 4. Routes macro/repeat stage ('.' repeats DeleteLine)
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::RepeatLastAction), running, scratchPreview);
    EXPECT_EQ(buf.m_data.toString(), "");

    // 5. Routes menu/tag stage (Undo restores deleted line)
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::Undo), running, scratchPreview);
    EXPECT_EQ(buf.m_data.toString(), "three four\n");

    // 6. Routes window/mode stage (Quit flips running = false)
    rogue::executeEditorCommand(comp, makeCmd(rogue::Action::Quit), running, scratchPreview);
    EXPECT_FALSE(running);
}

TEST(EditorCommandsMultiCursorTest, ModeSelectionRoamingToggleAddAndEscapeTransitions)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.replaceText("one\ntwo\nthree\nfour\n");
    rogue::Window& win{ ws.getActiveWindow() };
    win.setBounds(0U, 0U, 40U, 5U, 0U);
    win.setDocument(buf);
    ws.anchorBufferHistory(buf, false);

    bool running{ true };
    rogue::Buffer scratch{};
    auto run = [&](rogue::Action a, rogue::Operator op = rogue::Operator::None, uint32_t count = 1U, char32_t ch = 0)
    {
        rogue::executeEditorCommand(comp, rogue::MultiCommand{ a, op, count, ch }, running, scratch);
    };

    // Enter Mode::MultiCursor with 'b'
    run(rogue::Action::MultiCursorMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::MultiCursor);
    EXPECT_TRUE(win.m_isMultiCursorMode);

    // Place a cursor at offset 0 ('o') with 'g', then roam down with 'j' -> pinned cursor stays at 0
    run(rogue::Action::ToggleCursor);
    EXPECT_TRUE(win.hasSecondaryCursorAt(0ULL));

    run(rogue::Action::MoveDown);
    EXPECT_EQ(win.m_cursorIndex, 4ULL); // 't' in "two"
    ASSERT_EQ(win.m_secondaryCursors.size(), 1ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 0ULL);

    // Mutations and Insert/Visual/Undo are ignored while roaming in Mode::MultiCursor
    run(rogue::Action::DeleteAtCursor);
    run(rogue::Action::InsertMode);
    run(rogue::Action::VisualMode);
    run(rogue::Action::WordStartNext, rogue::Operator::Delete);
    EXPECT_EQ(user.m_mode, rogue::Mode::MultiCursor);
    EXPECT_EQ(buf.m_data.toString(), "one\ntwo\nthree\nfour\n");

    // Place second cursor at line 3 ("three", offset 8) with 'j' then 'g'
    run(rogue::Action::MoveDown);
    EXPECT_EQ(win.m_cursorIndex, 8ULL);
    run(rogue::Action::ToggleCursor);
    ASSERT_EQ(win.m_secondaryCursors.size(), 2ULL);

    // Roam away to line 4 ("four", offset 14), then press Esc -> exits to Normal,
    // keeps placed cursors, and snaps primary to the first placed cursor (offset 0)
    run(rogue::Action::MoveDown);
    EXPECT_EQ(win.m_cursorIndex, 14ULL);
    run(rogue::Action::Escape);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(win.m_isMultiCursorMode);
    EXPECT_EQ(win.m_cursorIndex, 0ULL);
    ASSERT_EQ(win.m_secondaryCursors.size(), 1ULL);
    EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 8ULL);

    // In Normal mode, 'g' removes the controlling cursor while keeping >= 1 cursor
    run(rogue::Action::ToggleCursor);
    EXPECT_EQ(win.m_cursorIndex, 8ULL);
    EXPECT_FALSE(win.hasMultipleCursors());

    // Pressing 'g' with only 1 cursor in Normal mode is a safe no-op (always >= 1 cursor)
    run(rogue::Action::ToggleCursor);
    EXPECT_EQ(win.m_cursorIndex, 8ULL);
    EXPECT_FALSE(win.hasMultipleCursors());

    // Shift+J in Normal mode adds a cursor; Esc in Normal mode collapses all secondary cursors
    run(rogue::Action::AddCursorDown);
    EXPECT_TRUE(win.hasMultipleCursors());
    run(rogue::Action::Escape);
    EXPECT_FALSE(win.hasMultipleCursors());
}

TEST(EditorCommandsMultiCursorTest, SharedVsPerCursorClipboardDeleteYankAndPaste)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    rogue::Window& win{ ws.getActiveWindow() };
    win.setBounds(0U, 0U, 60U, 10U, 0U);
    win.setDocument(buf);

    bool running{ true };
    rogue::Buffer scratch{};
    auto run = [&](rogue::Action a, rogue::Operator op = rogue::Operator::None, uint32_t count = 1U, char32_t ch = 0)
    {
        rogue::executeEditorCommand(comp, rogue::MultiCommand{ a, op, count, ch }, running, scratch);
    };

    // Scenario 1: Single-cursor dd -> create multiple cursors -> p pastes shared line at all cursors
    buf.replaceText("clip\nline1\nline2\n");
    win.m_cursorIndex = 0ULL;
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::DeleteLine, rogue::Operator::Delete);
    EXPECT_EQ(buf.m_data.toString(), "line1\nline2\n");

    run(rogue::Action::AddCursorDown); // Cursors at line1 (0) and line2 (6)
    run(rogue::Action::PasteAfter);
    EXPECT_EQ(buf.m_data.toString(), "line1\nclip\nline2\nclip\n");

    // Scenario 2: Multiple cursors -> dw -> navigate down with j -> p pastes each cursor's own deleted word
    win.clearSecondaryCursors();
    buf.replaceText("alpha one\nA\nbeta two\nB\n");
    win.m_cursorIndex = 0ULL;            // "alpha one"
    ASSERT_TRUE(win.addSecondaryCursor(12ULL, 0U)); // "beta two"
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::WordStartNext, rogue::Operator::Delete); // dw at both cursors
    EXPECT_EQ(buf.m_data.toString(), "one\nA\ntwo\nB\n");

    run(rogue::Action::MoveDown); // Move both cursors to "A" and "B"
    run(rogue::Action::PasteAfter);
    EXPECT_EQ(buf.m_data.toString(), "one\nAalpha \ntwo\nBbeta \n");

    // Scenario 3: Multi-cursor yy + PasteBefore pastes each cursor's own yanked line
    win.clearSecondaryCursors();
    buf.replaceText("first\nsecond\n");
    win.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win.addSecondaryCursor(6ULL, 0U));
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::YankLine, rogue::Operator::Yank);
    run(rogue::Action::PasteBefore);
    EXPECT_EQ(buf.m_data.toString(), "first\nfirst\nsecond\nsecond\n");
}

TEST(EditorCommandsMultiCursorTest, InsertModeCulminationPerCursorHistoryAndUndoRedoBatchInvalidation)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.replaceText("foo\nbar\nbaz\n");
    rogue::Window& win{ ws.getActiveWindow() };
    win.setBounds(0U, 0U, 40U, 10U, 0U);
    win.setDocument(buf);
    ws.anchorBufferHistory(buf, false);

    bool running{ true };
    rogue::Buffer scratch{};
    auto run = [&](rogue::Action a, rogue::Operator op = rogue::Operator::None, uint32_t count = 1U, char32_t ch = 0)
    {
        rogue::executeEditorCommand(comp, rogue::MultiCommand{ a, op, count, ch }, running, scratch);
    };

    // Place 3 cursors at start of each line (0, 4, 8)
    win.m_cursorIndex = 0ULL;
    run(rogue::Action::AddCursorDown, rogue::Operator::None, 2U);
    ASSERT_EQ(win.totalCursorCount(), 3ULL);

    // Enter Insert mode, type "hi_", backspace '_', type '!', exit with Esc
    const size_t nodesBeforeInsert{ ws.m_history.m_nodes.size() };
    run(rogue::Action::InsertMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    run(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'h');
    run(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'i');
    run(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'_');
    run(rogue::Action::InsertBackspace);
    run(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'!');
    run(rogue::Action::Escape);

    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(buf.m_data.toString(), "hi!foo\nhi!bar\nhi!baz\n");

    // 3 individual history nodes recorded (one per cursor, no grouping in HistoryGraph)
    EXPECT_EQ(ws.m_history.m_nodes.size(), nodesBeforeInsert + 3ULL);

    // Single 'u' undoes all 3 cursors' edits; single 'U' redoes all 3
    run(rogue::Action::Undo);
    EXPECT_EQ(buf.m_data.toString(), "foo\nbar\nbaz\n");
    run(rogue::Action::Redo);
    EXPECT_EQ(buf.m_data.toString(), "hi!foo\nhi!bar\nhi!baz\n");

    // Changing cursor count invalidates batching -> 'u' now undoes only 1 individual change
    run(rogue::Action::ToggleCursor); // Removes controlling cursor (3 -> 2 cursors)
    EXPECT_TRUE(win.m_undoBatchSizes.empty());
    run(rogue::Action::Undo);
    EXPECT_EQ(buf.m_data.toString(), "foo\nhi!bar\nhi!baz\n");
}

TEST(EditorCommandsMultiCursorTest, MultiCursorTagsAndMenuAutoExit)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.replaceText("aaa\nbbb\nccc\n");
    rogue::Window& win{ ws.getActiveWindow() };
    win.setBounds(0U, 0U, 40U, 10U, 0U);
    win.setDocument(buf);

    bool running{ true };
    rogue::Buffer scratch{};
    auto run = [&](rogue::Action a)
    {
        rogue::executeEditorCommand(comp, rogue::MultiCommand{ a, rogue::Operator::None, 1U, 0 }, running, scratch);
    };

    // Two cursors on line 1 (offsets 0 and 2) + one on line 3 (offset 8):
    // ToggleTag must tag line 1 once (not toggle it off) and tag line 3
    win.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win.addSecondaryCursor(2ULL, 2U));
    ASSERT_TRUE(win.addSecondaryCursor(8ULL, 0U));
    run(rogue::Action::ToggleTag);
    EXPECT_TRUE(buf.isLineTagged(1U));
    EXPECT_FALSE(buf.isLineTagged(2U));
    EXPECT_TRUE(buf.isLineTagged(3U));

    run(rogue::Action::UntagLine);
    EXPECT_FALSE(buf.isLineTagged(1U));
    EXPECT_FALSE(buf.isLineTagged(3U));

    // Opening a menu while in Mode::MultiCursor exits MultiCursor mode cleanly
    win.clearSecondaryCursors();
    run(rogue::Action::MultiCursorMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::MultiCursor);
    run(rogue::Action::HistoryMenu);
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);
    EXPECT_FALSE(win.m_isMultiCursorMode);
}

TEST(EditorCommandsVisualModeTest, SingleCursorVisualCharLineSwapDeleteYankChangeAndPaste)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    rogue::Window& win{ ws.getActiveWindow() };
    win.setBounds(0U, 0U, 60U, 10U, 0U);
    win.setDocument(buf);

    bool running{ true };
    rogue::Buffer scratch{};
    auto run = [&](rogue::Action a, rogue::Operator op = rogue::Operator::None, uint32_t count = 1U, char32_t ch = 0)
    {
        rogue::executeEditorCommand(comp, rogue::MultiCommand{ a, op, count, ch }, running, scratch);
    };

    // 1. Charwise yank, anchor swap ('o'), and backward delete ('d')
    buf.replaceText("hello world\n");
    win.m_cursorIndex = 0ULL;
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::VisualMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    EXPECT_TRUE(win.m_isVisualMode);
    EXPECT_FALSE(win.m_isVisualLineMode);

    // Switching v -> V keeps anchor; pressing V again exits to Normal
    run(rogue::Action::VisualLineMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    EXPECT_TRUE(win.m_isVisualLineMode);
    run(rogue::Action::VisualMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    EXPECT_FALSE(win.m_isVisualLineMode);

    // Select "hello" [0, 5) and yank
    run(rogue::Action::MoveRight, rogue::Operator::None, 4U);
    run(rogue::Action::VisualYank);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(win.m_isVisualMode);
    EXPECT_EQ(win.m_cursorIndex, 0ULL);
    EXPECT_EQ(user.m_yankRegister.m_text, "hello");
    EXPECT_FALSE(user.m_yankRegister.m_linewise);

    // Select "wor" at [6, 9), swap anchor with 'o', extend left to include space -> delete " wor"
    win.m_cursorIndex = 6ULL;
    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 2U); // cursor=8, anchor=6
    run(rogue::Action::VisualSwapAnchor);                     // cursor=6, anchor=8
    EXPECT_EQ(win.m_cursorIndex, 6ULL);
    EXPECT_EQ(win.m_visualAnchor, 8ULL);
    run(rogue::Action::MoveLeft);                             // cursor=5, anchor=8 -> [5, 9) = " wor"
    run(rogue::Action::VisualDelete);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(buf.m_data.toString(), "hellold\n");
    EXPECT_EQ(user.m_yankRegister.m_text, " wor");

    // 2. Linewise change ('V' + 'j' + 'c') preserves trailing newline for Insert mode
    buf.replaceText("line1\nline2\nline3\n");
    win.m_cursorIndex = 2ULL;
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::VisualLineMode);
    run(rogue::Action::MoveDown);
    run(rogue::Action::VisualChange);
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    EXPECT_FALSE(win.m_isVisualMode);
    EXPECT_EQ(buf.m_data.toString(), "\nline3\n");
    EXPECT_EQ(user.m_yankRegister.m_text, "line1\nline2\n");
    EXPECT_TRUE(user.m_yankRegister.m_linewise);

    run(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'X');
    run(rogue::Action::Escape);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(buf.m_data.toString(), "X\nline3\n");

    // Single undo reverts both the visual deletion and the typed 'X'
    run(rogue::Action::Undo);
    EXPECT_EQ(buf.m_data.toString(), "line1\nline2\nline3\n");

    // 3. Visual paste replaces selection and stores replaced text in register
    buf.replaceText("foo bar\n");
    win.m_cursorIndex = 0ULL;
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 2U); // "foo"
    run(rogue::Action::VisualYank);

    win.m_cursorIndex = 4ULL;
    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 2U); // "bar"
    run(rogue::Action::PasteAfter);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(buf.m_data.toString(), "foo foo\n");
    EXPECT_EQ(user.m_yankRegister.m_text, "bar");

    // Undo / Redo are ignored while inside Mode::Visual; 'x' deletes the visual selection
    win.m_cursorIndex = 0ULL;
    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 3U); // "foo "
    run(rogue::Action::Undo);
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    EXPECT_EQ(buf.m_data.toString(), "foo foo\n");

    run(rogue::Action::DeleteAtCursor); // 'x' in Visual mode deletes selection
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(buf.m_data.toString(), "foo\n");
}

TEST(EditorCommandsVisualModeTest, MultiCursorVisualYankPasteChangeOverlapAndTwoStepEscape)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    rogue::Window& win{ ws.getActiveWindow() };
    win.setBounds(0U, 0U, 60U, 10U, 0U);
    win.setDocument(buf);

    bool running{ true };
    rogue::Buffer scratch{};
    auto run = [&](rogue::Action a, rogue::Operator op = rogue::Operator::None, uint32_t count = 1U, char32_t ch = 0)
    {
        rogue::executeEditorCommand(comp, rogue::MultiCommand{ a, op, count, ch }, running, scratch);
    };

    // 1. Multi-cursor Visual yank + paste uses per-cursor registers and batches undo/redo
    buf.replaceText("aaaa one\nbbbb two\n");
    win.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win.addSecondaryCursor(9ULL, 0U));
    ws.anchorBufferHistory(buf, false);

    // Esc in Visual exits to Normal WITHOUT dropping secondary cursors
    run(rogue::Action::VisualMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    run(rogue::Action::Escape);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_TRUE(win.hasMultipleCursors());

    // Select "aaaa" and "bbbb", yank into per-cursor registers
    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 3U);
    run(rogue::Action::VisualYank);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_TRUE(win.hasMultipleCursors());

    // Move both cursors to "one" (5) and "two" (14), select 3 chars, paste per-cursor text
    run(rogue::Action::MoveRight, rogue::Operator::None, 5U);
    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 2U);
    run(rogue::Action::PasteAfter);
    EXPECT_EQ(buf.m_data.toString(), "aaaa aaaa\nbbbb bbbb\n");

    // Batched undo & redo
    run(rogue::Action::Undo);
    EXPECT_EQ(buf.m_data.toString(), "aaaa one\nbbbb two\n");
    run(rogue::Action::Redo);
    EXPECT_EQ(buf.m_data.toString(), "aaaa aaaa\nbbbb bbbb\n");

    // 2. Multi-cursor VisualChange ('c') commits 1 history node per cursor on Esc
    win.clearSecondaryCursors();
    buf.replaceText("foo\nbar\n");
    win.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win.addSecondaryCursor(4ULL, 0U));
    ws.anchorBufferHistory(buf, false);

    const size_t nodesBefore{ ws.m_history.m_nodes.size() };
    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 2U);
    run(rogue::Action::VisualChange);
    EXPECT_EQ(user.m_mode, rogue::Mode::Insert);
    run(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'Z');
    run(rogue::Action::Escape);

    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(buf.m_data.toString(), "Z\nZ\n");
    EXPECT_EQ(ws.m_history.m_nodes.size(), nodesBefore + 2ULL);

    run(rogue::Action::Undo);
    EXPECT_EQ(buf.m_data.toString(), "foo\nbar\n");

    // 3. Overlapping multi-cursor visual selections clamp cleanly without double-deleting
    win.clearSecondaryCursors();
    buf.replaceText("abcdef\n");
    win.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win.addSecondaryCursor(2ULL, 0U));
    ws.anchorBufferHistory(buf, false);

    run(rogue::Action::VisualMode);
    run(rogue::Action::MoveRight, rogue::Operator::None, 3U); // [0, 4) and [2, 6)
    run(rogue::Action::VisualDelete);
    EXPECT_EQ(buf.m_data.toString(), "\n");
    EXPECT_FALSE(win.hasMultipleCursors()); // Deduplicated to single cursor at 0
    EXPECT_EQ(win.m_cursorIndex, 0ULL);

    // 4. Opening a menu or entering MultiCursor mode exits Visual mode cleanly
    buf.replaceText("abc\n");
    win.m_cursorIndex = 0ULL;
    run(rogue::Action::VisualMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Visual);
    run(rogue::Action::MultiCursorMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::MultiCursor);
    EXPECT_FALSE(win.m_isVisualMode);
}

