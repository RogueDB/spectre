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
#include "algorithms/history.h"
#include "commands/replace_workflow.h"
#include "compositor/compositor.h"
#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "view/menu_model.h"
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

    void writeFileBytes(const std::filesystem::path& path, const std::string_view content)
    {
        std::ofstream out{ path, std::ios::binary | std::ios::trunc };
        ASSERT_TRUE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
    }

    [[nodiscard]] std::string readFileBytes(const std::filesystem::path& path)
    {
        std::ifstream in{ path, std::ios::binary };
        EXPECT_TRUE(in.is_open());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] rogue::MultiCommand makeCmd(const rogue::Action action, const char32_t targetChar = 0) noexcept
    {
        rogue::MultiCommand cmd{};
        cmd.m_action = action;
        cmd.m_count = 1U;
        cmd.m_targetChar = targetChar;
        return cmd;
    }

    void typeAscii(
        rogue::Compositor& compositor,
        rogue::Buffer& scratchPreview,
        const std::string_view text)
    {
        for (const char c : text)
        {
            rogue::handleReplaceMenuCommand(
                compositor,
                makeCmd(rogue::Action::InsertChar, static_cast<char32_t>(static_cast<unsigned char>(c))),
                scratchPreview);
        }
    }

    [[nodiscard]] rogue::ReplaceMatchItem makeMatchItem(
        std::string targetPath,
        const size_t byteOffset,
        const size_t matchLength,
        const bool enabled = true)
    {
        rogue::ReplaceMatchItem item{};
        item.m_targetPath = std::move(targetPath);
        item.m_byteOffset = byteOffset;
        item.m_matchLength = matchLength;
        item.m_enabled = enabled;
        return item;
    }

    void seedBuffer(rogue::Buffer& buf, const std::string_view text)
    {
        buf.clear();
        buf.m_data.insert(text);
        buf.m_data.moveCursor(0ULL);
        buf.m_modified = false;
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. isReplaceMenuSource: All Replace Variants vs Non-Replace & Empty Sources
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, IsReplaceMenuSourceIdentifiesAllReplaceAndNonReplaceVariants)
{
    rogue::Compositor comp{};
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("sample.txt") };
    rogue::MenuSession session{};

    // Default / closed session (std::monostate)
    EXPECT_FALSE(rogue::isReplaceMenuSource(session));

    // Non-replace menu sources
    session.m_source = rogue::FindFileSource{ { "a.txt" } };
    EXPECT_FALSE(rogue::isReplaceMenuSource(session));

    session.m_source = rogue::FindBufferSource{ ws.m_openBuffers };
    EXPECT_FALSE(rogue::isReplaceMenuSource(session));

    session.m_source = rogue::SearchBufferSource{ &buf };
    EXPECT_FALSE(rogue::isReplaceMenuSource(session));

    session.m_source = rogue::SelectMacroSource{};
    EXPECT_FALSE(rogue::isReplaceMenuSource(session));

    // All three replace sources
    session.m_source = rogue::ReplaceInBufferSource{ &buf };
    EXPECT_TRUE(rogue::isReplaceMenuSource(session));

    session.m_source = rogue::ReplaceInBuffersSource{ ws.m_openBuffers };
    EXPECT_TRUE(rogue::isReplaceMenuSource(session));

    session.m_source = rogue::ReplaceInFilesSource{ ".", "./.rogueignore" };
    EXPECT_TRUE(rogue::isReplaceMenuSource(session));
}

// -----------------------------------------------------------------------------
// 2. openReplaceMenu: Closes GraphMenu, Resets Session, Configures Dual Input
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, OpenReplaceMenuClosesGraphMenuAndConfiguresDualInput)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("open_test.txt") };
    seedBuffer(buf, "foo bar foo\n");
    ws.getActiveWindow().setDocument(buf);

    // Pre-existing graph menu and filter mode must be closed
    comp.m_graphMenuOpen = true;
    comp.m_graphMenu.m_filterMode = true;
    user.m_mode = rogue::Mode::Normal;

    rogue::Buffer scratchPreview{};
    rogue::openReplaceMenu(comp, user, comp.getActiveMenu(), rogue::ReplaceInBufferSource{ &buf }, scratchPreview);

    EXPECT_FALSE(comp.m_graphMenuOpen);
    EXPECT_FALSE(comp.m_graphMenu.m_filterMode);
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);
    EXPECT_TRUE(rogue::isReplaceMenuSource(comp.getActiveMenu()));
    EXPECT_FALSE(comp.getActiveMenu().m_model.m_focusInOptions);
    EXPECT_EQ(comp.getActiveMenu().m_model.sourceValue(), "");
    EXPECT_EQ(comp.getActiveMenu().m_model.targetValue(), "");
}

// -----------------------------------------------------------------------------
// 3. applyReplacementsToText: Empty, Unsorted, Growing/Shrinking, Min/Max/OOB
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, ApplyReplacementsToTextCoversEmptyUnsortedGrowthShrinkAndBounds)
{
    // Empty enabledItems is a no-op
    {
        std::string text{ "unchanged" };
        rogue::applyReplacementsToText(text, {}, "XXX");
        EXPECT_EQ(text, "unchanged");
    }

    // Unsorted ascending items with growing replacement (must sort descending to preserve offsets)
    {
        std::string text{ "aa bb aa cc aa" };
        const auto m0{ makeMatchItem("f", 0ULL, 2ULL) };
        const auto m1{ makeMatchItem("f", 6ULL, 2ULL) };
        const auto m2{ makeMatchItem("f", 12ULL, 2ULL) };
        rogue::applyReplacementsToText(text, { &m0, &m2, &m1 }, "ALPHA");
        EXPECT_EQ(text, "ALPHA bb ALPHA cc ALPHA");
    }

    // Shrinking & deletion (replacement == "")
    {
        std::string text{ "hello world hello" };
        const auto m0{ makeMatchItem("f", 0ULL, 5ULL) };
        const auto m1{ makeMatchItem("f", 12ULL, 5ULL) };
        rogue::applyReplacementsToText(text, { &m0, &m1 }, "");
        EXPECT_EQ(text, " world ");
    }

    // Zero-length insertions at min (0) and max (text.size()) offsets
    {
        std::string text{ "mid" };
        const auto startIns{ makeMatchItem("f", 0ULL, 0ULL) };
        const auto endIns{ makeMatchItem("f", 3ULL, 0ULL) };
        rogue::applyReplacementsToText(text, { &startIns, &endIns }, "!");
        EXPECT_EQ(text, "!mid!");
    }

    // Empty text with offset 0 (valid min/max) and offset 1 (OOB skipped)
    {
        std::string empty{};
        const auto oob{ makeMatchItem("f", 1ULL, 3ULL) };
        const auto atZero{ makeMatchItem("f", 0ULL, 10ULL) };
        rogue::applyReplacementsToText(empty, { &oob, &atZero }, "ok");
        EXPECT_EQ(empty, "ok");
    }

    // Out-of-bounds byteOffset skipped; oversized matchLength (SIZE_MAX) clamped to remaining bytes
    {
        std::string text{ "abcdef" };
        const auto oobItem{ makeMatchItem("f", 99ULL, 2ULL) };
        const auto maxLenItem{ makeMatchItem("f", 4ULL, std::numeric_limits<size_t>::max()) };
        rogue::applyReplacementsToText(text, { &oobItem, &maxLenItem }, "Z");
        EXPECT_EQ(text, "abcdZ");
    }
}

// -----------------------------------------------------------------------------
// 4. toggleReplaceSelection: Toggle All, Individual Match, Invalid/Empty Guards
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, ToggleReplaceSelectionCoversToggleAllIndividualAndEmptyGuards)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("toggle.txt") };
    seedBuffer(buf, "cat dog cat\n");
    ws.getActiveWindow().setDocument(buf);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};

    // Empty session / no matches: safe no-op
    rogue::toggleReplaceSelection(session);
    EXPECT_TRUE(session.m_model.m_replaceMatches.empty());

    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);
    typeAscii(comp, scratchPreview, "cat");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview); // -> Target
    typeAscii(comp, scratchPreview, "fox");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview); // -> Options

    ASSERT_EQ(session.m_model.m_replaceMatches.size(), 2ULL);
    EXPECT_TRUE(session.m_model.m_replaceMatches[0].m_enabled);
    EXPECT_TRUE(session.m_model.m_replaceMatches[1].m_enabled);

    // Index 1 toggles first match off
    session.m_model.m_selectedIndex = 1ULL;
    rogue::toggleReplaceSelection(session);
    EXPECT_FALSE(session.m_model.m_replaceMatches[0].m_enabled);
    EXPECT_TRUE(session.m_model.m_replaceMatches[1].m_enabled);

    // Index 0 ("Toggle All") enables all when mixed, then disables all when all enabled
    session.m_model.m_selectedIndex = 0ULL;
    rogue::toggleReplaceSelection(session);
    const bool afterFirstToggleAll{ session.m_model.m_replaceMatches[0].m_enabled };
    EXPECT_EQ(session.m_model.m_replaceMatches[1].m_enabled, afterFirstToggleAll);

    rogue::toggleReplaceSelection(session);
    EXPECT_NE(session.m_model.m_replaceMatches[0].m_enabled, afterFirstToggleAll);
    EXPECT_EQ(session.m_model.m_replaceMatches[1].m_enabled, session.m_model.m_replaceMatches[0].m_enabled);

    // Out-of-bounds selectedIndex is a safe no-op
    session.m_model.m_selectedIndex = 999ULL;
    rogue::toggleReplaceSelection(session);
}

// -----------------------------------------------------------------------------
// 5. executeReplaceWorkflow: Guards, Open/Unnamed/Help Buffers, Cursor Clamp,
//    History Commit, & ReplaceInFiles (Open + Unopened Disk Files)
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, ExecuteReplaceWorkflowGuardsEmptySourceMatchesAndAllDisabled)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    seedBuffer(buf, "hello hello\n");
    ws.getActiveWindow().setDocument(buf);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);

    // Empty source -> no-op
    rogue::executeReplaceWorkflow(comp, session, ws, user);
    EXPECT_EQ(buf.m_data.toString(), "hello hello\n");

    // Non-empty source with no matches -> no-op
    typeAscii(comp, scratchPreview, "nomatch");
    rogue::executeReplaceWorkflow(comp, session, ws, user);
    EXPECT_EQ(buf.m_data.toString(), "hello hello\n");

    // All matches disabled -> no-op
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);
    typeAscii(comp, scratchPreview, "hello");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "bye");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    ASSERT_EQ(session.m_model.m_replaceMatches.size(), 2ULL);
    for (auto& m : session.m_model.m_replaceMatches) m.m_enabled = false;

    rogue::executeReplaceWorkflow(comp, session, ws, user);
    EXPECT_EQ(buf.m_data.toString(), "hello hello\n");
}

TEST(ReplaceWorkflowTest, ExecuteReplaceWorkflowUpdatesBuffersClampsCursorAndCommitsHistory)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };

    // Unnamed buffer ("[No Name]") with cursor at end of buffer so shrinking replacement must clamp it
    rogue::Buffer& unnamed{ ws.createBuffer("[No Name]") };
    seedBuffer(unnamed, "longword longword");
    ws.anchorBufferHistory(unnamed, false);
    ws.getActiveWindow().setDocument(unnamed);
    ws.getActiveWindow().m_cursorIndex = unnamed.m_data.logicalSize();
    unnamed.m_data.moveCursor(unnamed.m_data.logicalSize());

    // Second named open buffer
    rogue::Buffer& named{ ws.createBuffer("other.cpp") };
    seedBuffer(named, "longword end");
    ws.anchorBufferHistory(named, false);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBuffersSource{ ws.m_openBuffers }, scratchPreview);
    typeAscii(comp, scratchPreview, "longword");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "x");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);

    ASSERT_EQ(session.m_model.m_replaceMatches.size(), 3ULL);
    // Disable the second match in unnamed buffer to verify selective application
    for (auto& m : session.m_model.m_replaceMatches)
    {
        if ((m.m_targetPath.empty() || m.m_targetPath == "[No Name]") && m.m_byteOffset > 0ULL)
        {
            m.m_enabled = false;
        }
    }

    rogue::executeReplaceWorkflow(comp, session, ws, user);

    EXPECT_EQ(unnamed.m_data.toString(), "x longword");
    EXPECT_EQ(named.m_data.toString(), "x end");
    EXPECT_LE(ws.getActiveWindow().m_cursorIndex, unnamed.m_data.logicalSize());

    // History change was committed with {'r', 'p'} and undoes cleanly
    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(unnamed.m_data.toString(), "longword longword");
}

TEST(ReplaceWorkflowTest, ExecuteReplaceWorkflowInFilesWritesOpenAndUnopenedFilesWithoutDrift)
{
    ScopedTempDir tmp{ "spectre_replace_files_test" };
    const std::filesystem::path openFile{ tmp.m_dir / "open.txt" };
    const std::filesystem::path closedFile{ tmp.m_dir / "closed.txt" };
    writeFileBytes(openFile, "token alpha token\n");
    writeFileBytes(closedFile, "token beta\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };

    rogue::Buffer& openBuf{ ws.createBuffer(openFile.string()) };
    seedBuffer(openBuf, "token alpha token\n");
    ws.anchorBufferHistory(openBuf, true);
    ws.getActiveWindow().setDocument(openBuf);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};
    rogue::openReplaceMenu(
        comp,
        user,
        session,
        rogue::ReplaceInFilesSource{ tmp.m_dir.string(), (tmp.m_dir / ".rogueignore").string() },
        scratchPreview);

    typeAscii(comp, scratchPreview, "token");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "VALUE");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);

    ASSERT_GE(session.m_model.m_replaceMatches.size(), 3ULL);
    rogue::executeReplaceWorkflow(comp, session, ws, user);

    EXPECT_EQ(openBuf.m_data.toString(), "VALUE alpha VALUE\n");
    EXPECT_EQ(readFileBytes(openFile), "VALUE alpha VALUE\n");
    EXPECT_EQ(readFileBytes(closedFile), "VALUE beta\n");

    // Disk anchor was refreshed so verifyIntegrity remains Clean (no false external drift)
    EXPECT_EQ(
        ws.m_history.verifyIntegrity(ws.historyKeyFor(openBuf), openBuf.m_data.toString(), openFile),
        rogue::DriftStatus::Clean);
}

// -----------------------------------------------------------------------------
// 6. refreshReplacePreview: Guard Branches, Disabled Preview, Cursor Shift & Disk
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, RefreshReplacePreviewCoversGuardsDisabledSelectedAndCursorShift)
{
    ScopedTempDir tmp{ "spectre_replace_preview_test" };
    const std::filesystem::path diskOnlyFile{ tmp.m_dir / "disk_only.txt" };
    writeFileBytes(diskOnlyFile, "foo middle foo\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("preview.txt") };
    seedBuffer(buf, "aa mid aa tail aa\n");
    ws.getActiveWindow().setDocument(buf);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};

    // Guard 1: Non-replace source -> false
    EXPECT_FALSE(rogue::refreshReplacePreview(comp, scratchPreview));

    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);
    typeAscii(comp, scratchPreview, "aa");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "BBBBB"); // +3 bytes per match

    // Guard 2: Not focused in options yet -> false
    EXPECT_FALSE(rogue::refreshReplacePreview(comp, scratchPreview));

    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview); // -> Options
    ASSERT_EQ(session.m_model.m_replaceMatches.size(), 3ULL);

    // Guard 3: selectedIndex == 0 ("Toggle All") -> false
    session.m_model.m_selectedIndex = 0ULL;
    EXPECT_FALSE(rogue::refreshReplacePreview(comp, scratchPreview));

    // Guard 4: selectedIndex out of bounds -> false
    session.m_model.m_selectedIndex = 100ULL;
    EXPECT_FALSE(rogue::refreshReplacePreview(comp, scratchPreview));

    // Disable match 1 (selected) and match 2 (not selected); keep match 0 enabled.
    // Preview must apply match 0 (enabled) + match 1 (selected even though disabled), NOT match 2.
    session.m_model.m_replaceMatches[0].m_enabled = true;
    session.m_model.m_replaceMatches[1].m_enabled = false;
    session.m_model.m_replaceMatches[2].m_enabled = false;
    session.m_model.m_selectedIndex = 2ULL; // matchIdx = 1 (original offset 7)

    ASSERT_TRUE(rogue::refreshReplacePreview(comp, scratchPreview));
    EXPECT_EQ(session.m_model.m_previewBuffer, &scratchPreview);
    EXPECT_TRUE(session.m_model.m_highlightTargetLineBg);
    EXPECT_TRUE(session.m_model.m_showPreview);
    EXPECT_FALSE(scratchPreview.m_isDirty);
    EXPECT_FALSE(scratchPreview.m_modified);
    EXPECT_EQ(scratchPreview.m_filePath, "preview.txt");
    EXPECT_EQ(scratchPreview.m_data.toString(), "BBBBB mid BBBBB tail aa\n");
    // Original offset 7 + (+3 delta from match 0) = 10
    EXPECT_EQ(scratchPreview.m_data.prefix().size(), 10ULL);

    // Disk-only file preview branch (unopened file on disk)
    rogue::openReplaceMenu(
        comp,
        user,
        session,
        rogue::ReplaceInFilesSource{ tmp.m_dir.string(), (tmp.m_dir / ".rogueignore").string() },
        scratchPreview);
    typeAscii(comp, scratchPreview, "foo");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "X"); // -2 bytes per match (negative delta test)
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);

    ASSERT_EQ(session.m_model.m_replaceMatches.size(), 2ULL);
    session.m_model.m_selectedIndex = 2ULL; // second "foo" originally at offset 11
    ASSERT_TRUE(rogue::refreshReplacePreview(comp, scratchPreview));
    EXPECT_EQ(scratchPreview.m_filePath, diskOnlyFile.string());
    EXPECT_EQ(scratchPreview.m_data.toString(), "X middle X\n");
    // Original offset 11 + (-2 delta from match 0) = 9
    EXPECT_EQ(scratchPreview.m_data.prefix().size(), 9ULL);
}

// -----------------------------------------------------------------------------
// 7. handleReplaceMenuCommand: Full State Machine (Input, Backspace, Newline,
//    Navigation, Retreat/Close on Escape, Toggle/Quit in Options, Execute)
// -----------------------------------------------------------------------------

TEST(ReplaceWorkflowTest, HandleReplaceMenuCommandExercisesFullInputFocusAndExecutionFlow)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("flow.txt") };
    seedBuffer(buf, "alpha\nbeta\nalpha\n");
    ws.getActiveWindow().setDocument(buf);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);

    // InsertChar + InsertBackspace (including backspace on empty) + InsertModeNewLine
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratchPreview);
    typeAscii(comp, scratchPreview, "alphX");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratchPreview);
    typeAscii(comp, scratchPreview, "a");
    EXPECT_EQ(session.m_model.sourceValue(), "alpha");

    // Advance Source -> Target, then insert newline and backspace it back
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "OMEGA");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::InsertModeNewLine), scratchPreview);
    EXPECT_EQ(session.m_model.targetValue(), "OMEGA\n");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratchPreview);
    EXPECT_EQ(session.m_model.targetValue(), "OMEGA");

    // Escape retreats Target -> Source without closing menu
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Escape), scratchPreview);
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);

    // Advance Source -> Target -> Options
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::InsertNewline), scratchPreview);
    EXPECT_TRUE(session.m_model.m_focusInOptions);
    ASSERT_EQ(session.m_model.m_replaceMatches.size(), 2ULL);

    // Step selection down to match 0 (index 1), toggle it off with DeleteAtCursor ('x')
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::MoveDown), scratchPreview);
    EXPECT_EQ(session.m_model.m_selectedIndex, 1ULL);
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::DeleteAtCursor), scratchPreview);
    EXPECT_FALSE(session.m_model.m_replaceMatches[0].m_enabled);
    EXPECT_TRUE(session.m_model.m_replaceMatches[1].m_enabled);

    // Typing a character while focused in options is ignored
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::InsertChar, U'z'), scratchPreview);
    EXPECT_EQ(session.m_model.targetValue(), "OMEGA");

    // Enter in options executes replace workflow and closes menu
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(session.isActive());
    EXPECT_TRUE(scratchPreview.m_data.empty());
    EXPECT_EQ(buf.m_data.toString(), "alpha\nbeta\nOMEGA\n");
}

TEST(ReplaceWorkflowTest, HandleReplaceMenuCommandClosesCleanlyOnRootEscapeAndOptionsQuit)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws.createBuffer("quit.txt") };
    seedBuffer(buf, "one two\n");
    ws.getActiveWindow().setDocument(buf);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    rogue::Buffer scratchPreview{};

    // Case 1: Escape from Source (first field) closes menu immediately
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Escape), scratchPreview);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(session.isActive());
    EXPECT_EQ(buf.m_data.toString(), "one two\n");

    // Case 2: Quit ('q') in Options closes menu without applying replacements
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &buf }, scratchPreview);
    typeAscii(comp, scratchPreview, "one");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    typeAscii(comp, scratchPreview, "ONE");
    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Enter), scratchPreview);
    ASSERT_TRUE(session.m_model.m_focusInOptions);

    rogue::handleReplaceMenuCommand(comp, makeCmd(rogue::Action::Quit), scratchPreview);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(session.isActive());
    EXPECT_EQ(buf.m_data.toString(), "one two\n");
}
