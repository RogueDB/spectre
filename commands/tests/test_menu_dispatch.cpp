#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "actor/input.h"
#include "actor/user.h"
#include "algorithms/history.h"
#include "commands/menu_dispatch.h"
#include "commands/replace_workflow.h"
#include "compositor/compositor.h"
#include "document/appearance.h"
#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "view/graph_menu_model.h"
#include "view/menu_model.h"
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

    [[nodiscard]] std::string readDiskFile(const std::filesystem::path& path)
    {
        std::ifstream in{ path, std::ios::binary };
        EXPECT_TRUE(in.is_open());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] rogue::JjCommandRunner makeNoopJjRunner()
    {
        return [](const std::filesystem::path&, const std::vector<std::string>&) -> rogue::JjCommandOutput
        {
            return rogue::JjCommandOutput{ 1, {} };
        };
    }

    [[nodiscard]] rogue::MultiCommand makeCmd(
        const rogue::Action action,
        const rogue::Operator op = rogue::Operator::None,
        const uint32_t count = 1U,
        const char32_t targetChar = 0) noexcept
    {
        return rogue::MultiCommand{ action, op, count, targetChar };
    }

    void typeChars(rogue::Compositor& comp, const std::string_view text, rogue::Buffer& scratch)
    {
        for (const char ch : text)
        {
            rogue::handleMenuCommand(
                comp,
                makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, static_cast<char32_t>(static_cast<unsigned char>(ch))),
                scratch);
        }
    }

    void resetHermeticWorkspace(rogue::Workspace& ws, const std::filesystem::path& dir = ".")
    {
        ws.setActiveDirectory(dir.string());
        ws.m_jjClient = rogue::JjClient{ dir, makeNoopJjRunner() };
        ws.m_history.resetForNewCommit("");
    }

    [[nodiscard]] rogue::MenuOption makeMenuOption(
        std::string label,
        std::string targetPath,
        const size_t targetLine)
    {
        rogue::MenuOption opt{};
        opt.m_label = std::move(label);
        opt.m_targetPath = std::move(targetPath);
        opt.m_targetLine = targetLine;
        return opt;
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. refreshGraphMenuPreview: Jujutsu (Valid/Nullopt/Empty) & LocalHistory (Diff/State/Empty)
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, RefreshGraphMenuPreviewCoversJujutsuAndLocalHistoryBranches)
{
    rogue::Compositor comp{};
    rogue::Workspace& ws{ comp.getActiveWorkspace() };

    bool diffSucceeds{ true };
    ws.m_jjClient = rogue::JjClient{
        ".",
        [&](const std::filesystem::path&, const std::vector<std::string>& args) -> rogue::JjCommandOutput
        {
            if (args.size() >= 3ULL && args[0] == "diff" && diffSucceeds)
            {
                return rogue::JjCommandOutput{ 0, "diff for " + args[2] + "\n" };
            }
            return rogue::JjCommandOutput{ 1, {} };
        }
    };
    ws.m_history.resetForNewCommit("");

    // Jujutsu backend: empty rows -> cursorRow() is nullptr, early return preserves existing preview
    comp.m_graphMenu.m_backend = rogue::GraphBackend::Jujutsu;
    comp.m_graphMenu.m_rows.clear();
    comp.m_graphMenu.m_previewBuffer = nullptr;
    rogue::refreshGraphMenuPreview(comp);
    EXPECT_EQ(comp.m_graphMenu.m_previewBuffer, nullptr);

    // Jujutsu backend: valid cursor row + successful getDiff
    rogue::GraphRow jjRow{};
    jjRow.m_revisionId = "rev_abc";
    comp.m_graphMenu.m_rows = { jjRow };
    comp.m_graphMenu.m_cursor = 0ULL;
    rogue::refreshGraphMenuPreview(comp);
    EXPECT_EQ(comp.m_graphMenu.m_previewBuffer, &comp.m_graphPreviewBuffer);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "diff for rev_abc\n");
    EXPECT_FALSE(comp.m_graphPreviewBuffer.m_modified);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_language, rogue::Language::None);

    // Jujutsu backend: failed getDiff falls back to "(no diff)"
    diffSucceeds = false;
    rogue::refreshGraphMenuPreview(comp);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "(no diff)");

    // LocalHistory backend: diff preview mode -> Language::None; state preview mode -> syntax highlighted C++
    rogue::Buffer& cppBuf{ ws.createBuffer("sample.cpp") };
    cppBuf.m_data.insert("int x = 1;\n");
    ws.anchorBufferHistory(cppBuf, false);
    const std::string before{ cppBuf.m_data.toString() };
    cppBuf.replaceText("int x = 2;\n");
    ASSERT_TRUE(ws.commitBufferChange(cppBuf, before, { 'c' }).has_value());
    ws.getActiveWindow().setDocument(cppBuf);

    rogue::openHistoryMenu(comp);
    comp.m_graphMenu.m_showDiffPreview = true;
    rogue::refreshGraphMenuPreview(comp);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_language, rogue::Language::None);
    EXPECT_NE(comp.m_graphPreviewBuffer.m_data.toString().find("=== Added ==="), std::string::npos);

    comp.m_graphMenu.m_showDiffPreview = false;
    rogue::refreshGraphMenuPreview(comp);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_language, rogue::Language::Cpp);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "int x = 2;\n");
    EXPECT_EQ(comp.m_graphPreviewBuffer.getForeground(0U), rogue::SYNTAX_TYPE_BUILTIN);

    // LocalHistory backend: empty rows (cur == nullptr) sets Language::None safely
    comp.m_graphMenu.m_rows.clear();
    rogue::refreshGraphMenuPreview(comp);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_language, rogue::Language::None);
    EXPECT_NE(comp.m_graphPreviewBuffer.m_data.toString().find("no history entry"), std::string::npos);
}

// -----------------------------------------------------------------------------
// 2. openHistoryMenu: Pending Edit Flush, Unanchored, Disk Drift, Virtual, Anchor Persistence
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, OpenHistoryMenuCoversPendingEditsAnchoringDriftAndStateReset)
{
    ScopedTempDir tmp{ "spectre_md_open_hist_test" };
    const std::filesystem::path diskFile{ tmp.m_dir / "tracked.cpp" };
    writeDiskFile(diskFile, "int a = 1;\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    resetHermeticWorkspace(ws, tmp.m_dir);

    // Case 1: Unanchored real disk buffer + pending edit capture gets committed & anchored
    rogue::Buffer& diskBuf{ ws.createBuffer(diskFile.string()) };
    diskBuf.m_data.insert("int a = 1;\n");
    ws.getActiveWindow().setDocument(diskBuf);

    ws.beginEditCapture(diskBuf, 0U, { 'i' });
    diskBuf.m_data.insert("// ");
    diskBuf.markModified();

    comp.m_graphMenu.m_fileKey = "stale_other_file";
    comp.m_graphMenu.m_anchorA = 42ULL;
    comp.m_graphMenu.m_anchorB = 43ULL;
    comp.m_graphMenu.m_statusMessage = "stale";
    comp.m_graphMenu.m_filterMode = true;
    comp.m_graphMenu.m_fileFilterQuery = "old_query";

    rogue::openHistoryMenu(comp);
    EXPECT_TRUE(comp.m_graphMenuOpen);
    EXPECT_FALSE(ws.m_pendingEdit.m_active);
    EXPECT_FALSE(comp.m_graphMenu.m_filterMode);
    EXPECT_TRUE(comp.m_graphMenu.m_fileFilterQuery.empty());
    EXPECT_FALSE(comp.m_graphMenu.m_anchorA.has_value());
    EXPECT_FALSE(comp.m_graphMenu.m_anchorB.has_value());
    EXPECT_TRUE(comp.m_graphMenu.m_statusMessage.empty());
    EXPECT_EQ(comp.m_graphMenu.m_fileKey, diskFile.string());
    EXPECT_FALSE(ws.m_history.hasExternalChanges(diskFile.string()));

    // Case 2: Re-opening for the SAME file preserves anchorA, anchorB, statusMessage
    comp.m_graphMenu.m_anchorA = 1ULL;
    comp.m_graphMenu.m_anchorB = 2ULL;
    comp.m_graphMenu.m_statusMessage = "keep me";
    rogue::openHistoryMenu(comp);
    EXPECT_EQ(comp.m_graphMenu.m_anchorA, std::optional<uint64_t>{ 1ULL });
    EXPECT_EQ(comp.m_graphMenu.m_anchorB, std::optional<uint64_t>{ 2ULL });
    EXPECT_EQ(comp.m_graphMenu.m_statusMessage, "keep me");

    // Case 3: External disk mutation is ingested as a marked [ext] side-branch node without drift-locking
    writeDiskFile(diskFile, "externally modified\n");
    std::filesystem::last_write_time(
        diskFile,
        std::filesystem::last_write_time(diskFile) + std::chrono::seconds(2));
    rogue::openHistoryMenu(comp);
    EXPECT_TRUE(ws.m_history.hasExternalChanges(diskFile.string()));

    bool foundExternalRow{ false };
    for (const rogue::GraphRow& row : comp.m_graphMenu.m_rows)
    {
        if (ws.m_history.isExternalNode(row.m_nodeId))
        {
            foundExternalRow = true;
            EXPECT_NE(row.m_summary.find("[ext]"), std::string::npos);
            const auto extText{ ws.m_history.materializeNode(row.m_nodeId) };
            ASSERT_TRUE(extText.has_value());
            EXPECT_EQ(*extText, "externally modified\n");
        }
    }
    EXPECT_TRUE(foundExternalRow);

    // Case 4: Virtual buffer ("[No Name]") uses non-disk verifyIntegrity branch & resets anchors on file switch
    rogue::Buffer& virtualBuf{ ws.createBuffer("[No Name]") };
    virtualBuf.m_data.insert("scratch\n");
    ws.anchorBufferHistory(virtualBuf, false);
    ws.getActiveWindow().setDocument(virtualBuf);

    rogue::openHistoryMenu(comp);
    EXPECT_FALSE(comp.m_graphMenu.m_anchorA.has_value());
    EXPECT_EQ(comp.m_graphMenu.m_fileKey, ws.historyKeyFor(virtualBuf));
}

// -----------------------------------------------------------------------------
// 3. openJjDiffMenu & openJjLogMenu: Auto-Save, Valid, Empty & Failure Branches
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, OpenJjDiffAndLogMenusAutoSaveAndHandleSuccessAndFailure)
{
    ScopedTempDir tmp{ "spectre_md_jj_menus_test" };
    const std::filesystem::path filePath{ tmp.m_dir / "dirty.txt" };
    writeDiskFile(filePath, "old\n");

    bool diffOk{ true };
    bool logHasEntries{ true };

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    ws.setActiveDirectory(tmp.m_dir.string());
    ws.m_jjClient = rogue::JjClient{
        tmp.m_dir,
        [&](const std::filesystem::path&, const std::vector<std::string>& args) -> rogue::JjCommandOutput
        {
            size_t idx{ 0ULL };
            if (!args.empty() && args[0] == "--ignore-working-copy") ++idx;
            if (idx >= args.size()) return rogue::JjCommandOutput{ 1, {} };

            if (args[idx] == "diff" && args.size() >= (idx + 3ULL))
            {
                if (!diffOk) return rogue::JjCommandOutput{ 1, {} };
                return rogue::JjCommandOutput{ 0, "diff " + args[idx + 2ULL] + "\n" };
            }
            if (args[idx] == "log")
            {
                if (!logHasEntries) return rogue::JjCommandOutput{ 0, "" };
                return rogue::JjCommandOutput{
                    0,
                    "chg00001\tcmt000000001\t1\tcurrent wc\n"
                    "chg00002\tcmt000000002\t0\tparent commit\n"
                };
            }
            return rogue::JjCommandOutput{ 1, {} };
        }
    };

    rogue::Buffer& buf{ ws.createBuffer(filePath.string()) };
    buf.m_data.insert("unsaved_edit\n");
    buf.markModified();

    // openJjDiffMenu auto-saves dirty buffers and populates diff preview
    comp.m_graphMenu.m_filterMode = true;
    comp.m_graphMenu.m_fileFilterQuery = "stale";
    rogue::openJjDiffMenu(comp);
    EXPECT_TRUE(comp.m_graphMenuOpen);
    EXPECT_EQ(readDiskFile(filePath), "unsaved_edit\n");
    EXPECT_FALSE(buf.m_modified);
    EXPECT_EQ(comp.m_graphMenu.m_backend, rogue::GraphBackend::Jujutsu);
    EXPECT_EQ(comp.m_graphMenu.m_title, "jj diff (@)");
    EXPECT_FALSE(comp.m_graphMenu.m_filterMode);
    EXPECT_TRUE(comp.m_graphMenu.m_fileFilterQuery.empty());
    EXPECT_TRUE(comp.m_graphMenu.m_rows.empty());
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "diff @\n");

    // openJjDiffMenu fallback when getDiff returns nullopt
    diffOk = false;
    rogue::openJjDiffMenu(comp);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "(no jj diff available)");

    // openJjLogMenu auto-saves, populates revision rows, and previews working-copy revision diff
    buf.replaceText("second_unsaved\n");
    buf.markModified();
    diffOk = true;
    rogue::openJjLogMenu(comp);
    EXPECT_TRUE(comp.m_graphMenuOpen);
    EXPECT_EQ(readDiskFile(filePath), "second_unsaved\n");
    ASSERT_EQ(comp.m_graphMenu.m_rows.size(), 2ULL);
    EXPECT_EQ(comp.m_graphMenu.m_rows[0].m_revisionId, "chg00001");
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "diff chg00001\n");

    // openJjLogMenu with empty log keeps m_rows empty without crashing
    logHasEntries = false;
    rogue::openJjLogMenu(comp);
    EXPECT_TRUE(comp.m_graphMenuOpen);
    EXPECT_TRUE(comp.m_graphMenu.m_rows.empty());
}

// -----------------------------------------------------------------------------
// 4. refreshPreviewForMenu: Null Selection, Replace Delegation, Macro Slots & File Paths
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, RefreshPreviewForMenuCoversNullReplaceMacroSlotsAndFilePaths)
{
    ScopedTempDir tmp{ "spectre_md_preview_test" };
    const std::filesystem::path diskFile{ tmp.m_dir / "disk.txt" };
    writeDiskFile(diskFile, "disk preview content\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    resetHermeticWorkspace(ws, tmp.m_dir);
    rogue::Buffer scratch{};
    rogue::MenuModel& model{ comp.getActiveMenu().m_model };

    // 1. Empty options -> selectedOption() == nullptr -> m_previewBuffer = nullptr
    model.m_previewBuffer = &scratch;
    rogue::refreshPreviewForMenu(comp, scratch);
    EXPECT_EQ(model.m_previewBuffer, nullptr);

    // 2. Macro slot resolved via targetLine (min = 0 empty register, max = kSlotCount - 1 populated register)
    const uint32_t maxSlot{ static_cast<uint32_t>(rogue::MacroBank::kSlotCount - 1ULL) };
    comp.getUser().m_macros.toggleRecording(maxSlot);
    comp.getUser().m_macros.recordCommand(makeCmd(rogue::Action::DeleteAtCursor));
    comp.getUser().m_macros.stopRecording();

    model.m_options = {
        makeMenuOption("Slot 0", "", 0ULL),
        makeMenuOption("Slot Max", "", maxSlot),
        makeMenuOption("Macro @9", "", 999ULL),     // fallback label match
        makeMenuOption("Macro @", "", 999ULL),      // invalid: label length == 7
        makeMenuOption("Macro @z", "", 999ULL),     // invalid: non-digit
        makeMenuOption("Unrelated", "", 999ULL),    // invalid: wrong prefix
        makeMenuOption("Disk File", diskFile.string(), 1ULL)
    };

    // Min slot (0) empty register
    model.m_selectedIndex = 0ULL;
    rogue::refreshPreviewForMenu(comp, scratch);
    EXPECT_EQ(model.m_previewBuffer, &scratch);
    EXPECT_TRUE(model.m_showPreview);
    EXPECT_EQ(scratch.m_filePath, "[Macro @0]");
    EXPECT_NE(scratch.m_data.toString().find("(empty register)"), std::string::npos);

    // Max slot (kSlotCount - 1) populated register
    model.m_selectedIndex = 1ULL;
    rogue::refreshPreviewForMenu(comp, scratch);
    EXPECT_EQ(scratch.m_filePath, "[Macro @" + std::to_string(maxSlot) + "]");
    EXPECT_NE(scratch.m_data.toString().find("1. DeleteAtCursor"), std::string::npos);

    // Fallback label match ("Macro @9")
    model.m_selectedIndex = 2ULL;
    rogue::refreshPreviewForMenu(comp, scratch);
    EXPECT_EQ(model.m_previewBuffer, &scratch);
    EXPECT_EQ(scratch.m_filePath, "[Macro @9]");

    // Invalid macro labels clear previewBuffer
    for (const size_t invalidIdx : { 3ULL, 4ULL, 5ULL })
    {
        model.m_selectedIndex = invalidIdx;
        model.m_previewBuffer = &scratch;
        rogue::refreshPreviewForMenu(comp, scratch);
        EXPECT_EQ(model.m_previewBuffer, nullptr);
    }

    // Valid targetPath delegates to previewTargetPath
    model.m_selectedIndex = 6ULL;
    rogue::refreshPreviewForMenu(comp, scratch);
    EXPECT_EQ(model.m_previewBuffer, &scratch);
    EXPECT_EQ(scratch.m_data.toString(), "disk preview content\n");

    // 3. Replace menu delegation branch
    rogue::Buffer& repBuf{ ws.createBuffer("rep.txt") };
    repBuf.m_data.insert("foo bar\n");
    ws.getActiveWindow().setDocument(repBuf);
    rogue::openReplaceMenu(comp, comp.getUser(), comp.getActiveMenu(), rogue::ReplaceInBufferSource{ &repBuf }, scratch);
    typeChars(comp, "foo", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    typeChars(comp, "BAR", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    comp.getActiveMenu().m_model.m_selectedIndex = 1ULL;
    rogue::refreshPreviewForMenu(comp, scratch);
    EXPECT_EQ(comp.getActiveMenu().m_model.m_previewBuffer, &scratch);
    EXPECT_EQ(scratch.m_data.toString(), "BAR bar\n");
}

// -----------------------------------------------------------------------------
// 5. acceptActiveMenu: Replace, Macro, Empty, Open/Default/Disk Buffers & Line Clamping
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, AcceptActiveMenuCoversReplaceMacroEmptyOpenDefaultDiskAndLines)
{
    ScopedTempDir tmp{ "spectre_md_accept_test" };
    const std::filesystem::path diskCpp{ tmp.m_dir / "loaded.cpp" };
    writeDiskFile(diskCpp, "int a = 1;\nint b = 2;\nint c = 3;\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    resetHermeticWorkspace(ws, tmp.m_dir);
    rogue::Buffer scratch{};

    // 1. Replace source executes replacement, closes session, resets mode & scratch
    rogue::Buffer& startBuf{ ws.createBuffer("[No Name]") };
    startBuf.m_data.insert("aaa bbb\n");
    ws.getActiveWindow().setDocument(startBuf);
    rogue::openReplaceMenu(comp, user, comp.getActiveMenu(), rogue::ReplaceInBufferSource{ &startBuf }, scratch);
    typeChars(comp, "aaa", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    typeChars(comp, "ZZZ", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    rogue::acceptActiveMenu(comp, scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(comp.getActiveMenu().isActive());
    EXPECT_TRUE(scratch.m_data.empty());
    EXPECT_EQ(startBuf.m_data.toString(), "ZZZ bbb\n");

    // 2. Macro selection executes selected macro slot and sets m_lastAction
    user.m_macros.toggleRecording(2U);
    user.m_macros.recordCommand(makeCmd(rogue::Action::DeleteAtCursor));
    user.m_macros.stopRecording();
    comp.getActiveMenu().m_model.m_options = { makeMenuOption("Macro @2", "", 2ULL) };
    comp.getActiveMenu().m_model.m_selectedIndex = 0ULL;
    user.m_mode = rogue::Mode::Menu;
    rogue::acceptActiveMenu(comp, scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(user.m_macros.m_activeSlot, 2U);
    EXPECT_EQ(user.m_macros.m_lastAction.m_action, rogue::Action::ExecuteMacro);
    EXPECT_EQ(startBuf.m_data.toString(), "ZZ bbb\n");

    // 3. Empty selection / non-macro empty targetPath closes menu without changing document
    comp.getActiveMenu().m_model.m_options = { makeMenuOption("NoTarget", "", 999ULL) };
    comp.getActiveMenu().m_model.m_selectedIndex = 0ULL;
    user.m_mode = rogue::Mode::Menu;
    rogue::acceptActiveMenu(comp, scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(&ws.getActiveWindow().getDocument(), &startBuf);

    // 4. Unopened disk file: commits pending edit on oldBuf, saves viewport, loads file, highlights C++, jumps to line 2
    ws.getActiveWindow().m_cursorIndex = 2ULL;
    ws.getActiveWindow().m_scrollOffset = 1U;
    ws.getActiveWindow().m_preferredColumn = 2U;
    ws.beginEditCapture(startBuf, 0U, { 'i' });
    startBuf.m_data.insert("!");

    comp.getActiveMenu().m_model.m_options = { makeMenuOption("loaded.cpp", diskCpp.string(), 2ULL) };
    comp.getActiveMenu().m_model.m_selectedIndex = 0ULL;
    rogue::acceptActiveMenu(comp, scratch);

    EXPECT_FALSE(ws.m_pendingEdit.m_active);
    EXPECT_EQ(startBuf.m_savedCursorOffset, 2ULL);
    EXPECT_EQ(startBuf.m_savedScrollOffset, 1U);
    EXPECT_EQ(startBuf.m_savedPreferredColumn, 2U);

    rogue::Buffer& loadedDoc{ ws.getActiveWindow().getDocument() };
    EXPECT_EQ(loadedDoc.m_filePath, diskCpp.string());
    EXPECT_FALSE(loadedDoc.m_isDirty);
    EXPECT_EQ(loadedDoc.getForeground(0U), rogue::SYNTAX_TYPE_BUILTIN);
    EXPECT_TRUE(loadedDoc.isItalic(0U));
    EXPECT_EQ(ws.getActiveWindow().m_cursorIndex, 11ULL); // start of "int b = 2;\n"

    // 5. Already-open buffer with targetLine == 0 keeps cursor, and oversized targetLine clamps to logicalSize()
    loadedDoc.m_isDirty = true;
    ws.getActiveWindow().m_cursorIndex = 5ULL;
    comp.getActiveMenu().m_model.m_options = { makeMenuOption("loaded.cpp", diskCpp.string(), 0ULL) };
    comp.getActiveMenu().m_model.m_selectedIndex = 0ULL;
    rogue::acceptActiveMenu(comp, scratch);
    EXPECT_FALSE(loadedDoc.m_isDirty);
    EXPECT_EQ(ws.getActiveWindow().m_cursorIndex, 5ULL);

    comp.getActiveMenu().m_model.m_options = { makeMenuOption("loaded.cpp", diskCpp.string(), 9999ULL) };
    comp.getActiveMenu().m_model.m_selectedIndex = 0ULL;
    rogue::acceptActiveMenu(comp, scratch);
    EXPECT_EQ(ws.getActiveWindow().m_cursorIndex, loadedDoc.m_data.logicalSize());

    // 6. Default help buffer fallback when removed from m_openBuffers, jumping to line 1 (min line)
    std::erase(ws.m_openBuffers, &ws.getDefaultBuffer());
    ws.getDefaultBuffer().clear();
    comp.getActiveMenu().m_model.m_options = { makeMenuOption("Help", "[Help - Keybindings]", 1ULL) };
    comp.getActiveMenu().m_model.m_selectedIndex = 0ULL;
    rogue::acceptActiveMenu(comp, scratch);
    EXPECT_EQ(&ws.getActiveWindow().getDocument(), &ws.getDefaultBuffer());
    EXPECT_FALSE(ws.getDefaultBuffer().m_data.empty());
    EXPECT_EQ(ws.getActiveWindow().m_cursorIndex, 0ULL);
}

// -----------------------------------------------------------------------------
// 6. handleMenuCommand (GraphMenu): Filter Mode, Navigation, Rewind/Replay/Merge/Split & JJ
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, HandleMenuCommandExercisesGraphMenuFilterActionsAndTargets)
{
    ScopedTempDir tmp{ "spectre_md_graph_cmd_test" };
    const std::filesystem::path fileA{ tmp.m_dir / "alpha.cpp" };
    const std::filesystem::path fileB{ tmp.m_dir / "beta.cpp" };
    writeDiskFile(fileA, "one\n");
    writeDiskFile(fileB, "two\n");

    rogue::Compositor comp{ STDOUT_FILENO, tmp.m_dir.string() };
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    resetHermeticWorkspace(ws, tmp.m_dir);
    rogue::Buffer scratch{};

    rogue::Buffer& bufA{ ws.createBuffer(fileA.string()) };
    bufA.m_data.insert("one\n");
    ws.anchorBufferHistory(bufA, true);
    const std::string beforeA{ bufA.m_data.toString() };
    bufA.replaceText("ONE\n");
    ASSERT_TRUE(ws.commitBufferChange(bufA, beforeA, { 'c' }).has_value());

    rogue::Buffer& bufB{ ws.createBuffer(fileB.string()) };
    bufB.m_data.insert("two\n");
    ws.anchorBufferHistory(bufB, true);
    ws.getActiveWindow().setDocument(bufA);

    rogue::openHistoryMenu(comp);
    user.m_mode = rogue::Mode::Menu;
    ASSERT_GE(comp.m_graphMenu.m_rows.size(), 3ULL);

    // Enter filter mode via SearchBuffer ('/'), test empty backspace, null char, typing, backspace, exit
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::SearchBuffer), scratch);
    EXPECT_TRUE(comp.m_graphMenu.m_filterMode);

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch); // empty query no-op
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 0), scratch); // null char no-op
    typeChars(comp, "bet", scratch);
    EXPECT_EQ(comp.m_graphMenu.m_fileFilterQuery, "bet");
    ASSERT_FALSE(comp.m_graphMenu.m_rows.empty());
    EXPECT_EQ(comp.m_graphMenu.m_rows[0].m_fileKey, fileB.string());

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    EXPECT_EQ(comp.m_graphMenu.m_fileFilterQuery, "be");

    // Exit filter mode with Enter (stays inside GraphMenu)
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    EXPECT_FALSE(comp.m_graphMenu.m_filterMode);
    EXPECT_TRUE(comp.m_graphMenuOpen);

    // Re-enter filter mode via InsertMode ('i'), clear query, exit via Escape
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertMode), scratch);
    EXPECT_TRUE(comp.m_graphMenu.m_filterMode);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Escape), scratch);
    EXPECT_FALSE(comp.m_graphMenu.m_filterMode);
    // Clearing filter preserves cursor on the node previously selected under "bet" (beta.cpp)
    EXPECT_EQ(comp.m_graphMenu.m_fileKey, fileB.string());

    // Filter onto alpha.cpp so cursor targets alpha.cpp's head ("ONE\n")
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::SearchBuffer), scratch);
    typeChars(comp, "alp", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    ASSERT_GE(comp.m_graphMenu.m_rows.size(), 2ULL);
    EXPECT_EQ(comp.m_graphMenu.m_fileKey, fileA.string());

    // Unmapped action (MoveLeft) is a no-op
    const size_t cursorBeforeUnmapped{ comp.m_graphMenu.m_cursor };
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::MoveLeft), scratch);
    EXPECT_EQ(comp.m_graphMenu.m_cursor, cursorBeforeUnmapped);

    // Mapped graph actions: MoveDown, MoveUp, VisualMode (toggle diff), Pin A, Pin B, Mark, Clear
    const bool prevDiffMode{ comp.m_graphMenu.m_showDiffPreview };
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::VisualMode), scratch);
    EXPECT_NE(comp.m_graphMenu.m_showDiffPreview, prevDiffMode);

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertModeAppend), scratch); // 'a' pin A
    EXPECT_TRUE(comp.m_graphMenu.m_anchorA.has_value());
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::GraphPinB), scratch);        // 'b' pin B
    EXPECT_TRUE(comp.m_graphMenu.m_anchorB.has_value());
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::DeleteAtCursor), scratch);   // 'x' mark
    EXPECT_TRUE(comp.m_graphMenu.cursorRow()->m_selected);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::DeleteBehindCursor), scratch); // 'X' clear
    EXPECT_FALSE(comp.m_graphMenu.m_anchorA.has_value());
    EXPECT_FALSE(comp.m_graphMenu.m_anchorB.has_value());
    EXPECT_FALSE(comp.m_graphMenu.cursorRow()->m_selected);

    // Step down to previous vertex of alpha.cpp ("one\n") and press Enter to Rewind + auto-save
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::MoveDown), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    EXPECT_EQ(bufA.m_data.toString(), "one\n");
    EXPECT_EQ(readDiskFile(fileA), "one\n");

    // Step back up and press Quit ('q') to close GraphMenu
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::MoveUp), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Quit), scratch);
    EXPECT_FALSE(comp.m_graphMenuOpen);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_TRUE(scratch.m_data.empty());

    // Escape also closes GraphMenu cleanly
    rogue::openHistoryMenu(comp);
    user.m_mode = rogue::Mode::Menu;
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Escape), scratch);
    EXPECT_FALSE(comp.m_graphMenuOpen);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
}

TEST(MenuDispatchTest, HandleMenuCommandGraphMenuJujutsuSteppingDoesNotMutateBuffers)
{
    rogue::Compositor comp{};
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    ws.m_jjClient = rogue::JjClient{
        ".",
        [](const std::filesystem::path&, const std::vector<std::string>& args) -> rogue::JjCommandOutput
        {
            size_t idx{ 0ULL };
            if (!args.empty() && args[0] == "--ignore-working-copy") ++idx;
            if (idx >= args.size()) return rogue::JjCommandOutput{ 1, {} };

            if (args[idx] == "log")
            {
                return rogue::JjCommandOutput{
                    0,
                    "rev_one\tcmt111111111\t1\tfirst\n"
                    "rev_two\tcmt222222222\t0\tsecond\n"
                };
            }
            if (args[idx] == "diff" && args.size() >= (idx + 3ULL))
            {
                return rogue::JjCommandOutput{ 0, "diff_payload:" + args[idx + 2ULL] };
            }
            return rogue::JjCommandOutput{ 1, {} };
        }
    };

    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.m_data.insert("keep_intact");
    ws.getActiveWindow().setDocument(buf);
    rogue::Buffer scratch{};

    rogue::openJjLogMenu(comp);
    comp.getUser().m_mode = rogue::Mode::Menu;
    ASSERT_EQ(comp.m_graphMenu.m_rows.size(), 2ULL);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "diff_payload:rev_one");

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::MoveDown), scratch);
    EXPECT_EQ(comp.m_graphMenu.m_cursor, 1ULL);
    EXPECT_EQ(comp.m_graphPreviewBuffer.m_data.toString(), "diff_payload:rev_two");

    // Pressing Enter in Jujutsu backend does not mutate local buffers
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    EXPECT_EQ(buf.m_data.toString(), "keep_intact");
}

// -----------------------------------------------------------------------------
// 7. handleMenuCommand (Standard & Replace Menus): Mode Transitions, Query Edits & Selection
// -----------------------------------------------------------------------------

TEST(MenuDispatchTest, HandleMenuCommandCoversStandardMenuModesQueryEditingAndDelegation)
{
    rogue::Compositor comp{};
    rogue::User& user{ comp.getUser() };
    rogue::Workspace& ws{ comp.getActiveWorkspace() };
    resetHermeticWorkspace(ws);
    rogue::Buffer scratch{};

    rogue::Buffer& bufA{ ws.createBuffer("alpha.txt") };
    bufA.m_data.insert("body A\n");
    rogue::Buffer& bufB{ ws.createBuffer("beta.txt") };
    bufB.m_data.insert("body B\n");
    ws.getActiveWindow().setDocument(bufA);

    rogue::MenuSession& session{ comp.getActiveMenu() };
    session.m_source = rogue::FindBufferSource{ ws.m_openBuffers };
    session.m_model.m_mode = rogue::InputMode::Insert;
    session.refresh();
    user.m_mode = rogue::Mode::Menu;

    // 1. Insert mode query editing: null char ignored, empty backspace ignored, typing filters, backspace restores
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, 0), scratch);
    EXPECT_TRUE(session.m_model.m_query.empty());

    typeChars(comp, "bet", scratch);
    EXPECT_EQ(session.m_model.m_query, "bet");
    EXPECT_EQ(session.m_model.m_selectedIndex, 0ULL);

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    EXPECT_EQ(session.m_model.m_query, "be");
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertBackspace), scratch);
    EXPECT_TRUE(session.m_model.m_query.empty());

    // 2. Step selection down & up refreshes preview
    const size_t initialCount{ session.m_model.m_options.size() };
    ASSERT_GE(initialCount, 2ULL);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::MoveDown), scratch);
    EXPECT_EQ(session.m_model.m_selectedIndex, 1ULL);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::MoveUp), scratch);
    EXPECT_EQ(session.m_model.m_selectedIndex, 0ULL);

    // 3. Escape in Insert -> switches to Normal (menu stays open)
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Escape), scratch);
    EXPECT_EQ(session.m_model.m_mode, rogue::InputMode::Normal);
    EXPECT_EQ(user.m_mode, rogue::Mode::Menu);

    // Normal mode ignores InsertChar, re-enters Insert via InsertMode ('i') & InsertModeAppend ('a')
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertChar, rogue::Operator::None, 1U, U'x'), scratch);
    EXPECT_TRUE(session.m_model.m_query.empty());

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertMode), scratch);
    EXPECT_EQ(session.m_model.m_mode, rogue::InputMode::Insert);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Escape), scratch);
    EXPECT_EQ(session.m_model.m_mode, rogue::InputMode::Normal);

    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertModeAppend), scratch);
    EXPECT_EQ(session.m_model.m_mode, rogue::InputMode::Insert);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Escape), scratch);

    // 4. Quit ('q') in Normal mode closes session
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Quit), scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(session.isActive());

    // 5. Escape in Normal mode also closes session
    session.m_source = rogue::FindBufferSource{ ws.m_openBuffers };
    session.m_model.m_mode = rogue::InputMode::Normal;
    session.refresh();
    user.m_mode = rogue::Mode::Menu;
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Escape), scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(session.isActive());

    // 6. InsertNewline accepts active standard menu and switches buffer
    session.m_source = rogue::FindBufferSource{ ws.m_openBuffers };
    session.m_model.m_mode = rogue::InputMode::Insert;
    session.refresh();
    user.m_mode = rogue::Mode::Menu;
    typeChars(comp, "beta", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::InsertNewline), scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(&ws.getActiveWindow().getDocument(), &bufB);

    // 7. Replace menu source delegates directly to handleReplaceMenuCommand
    rogue::openReplaceMenu(comp, user, session, rogue::ReplaceInBufferSource{ &bufB }, scratch);
    typeChars(comp, "body", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    typeChars(comp, "TEXT", scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    rogue::handleMenuCommand(comp, makeCmd(rogue::Action::Enter), scratch);
    EXPECT_EQ(user.m_mode, rogue::Mode::Normal);
    EXPECT_EQ(bufB.m_data.toString(), "TEXT B\n");
}
