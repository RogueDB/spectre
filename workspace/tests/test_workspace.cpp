#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/appearance.h"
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

    [[nodiscard]] bool hasAnyStyleBit(const rogue::ViewBuffer& vb, const uint32_t idx) noexcept
    {
        const size_t word{ static_cast<size_t>(idx) >> 6ULL };
        const uint64_t mask{ 1ULL << (idx & 63U) };
        return ((word < vb.m_bold.size()) && (vb.m_bold[word] & mask)) ||
               ((word < vb.m_italic.size()) && (vb.m_italic[word] & mask)) ||
               ((word < vb.m_underline.size()) && (vb.m_underline[word] & mask));
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. Construction, Directory State & Accessors
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, ConstructorsDirectorySyncAndConstAccessors)
{
    // Empty working directory normalizes to "."
    rogue::Workspace wsEmpty{ "", makeNoopJjRunner() };
    const rogue::Workspace& cws{ wsEmpty };

    EXPECT_EQ(wsEmpty.activeDirectory(), ".");
    EXPECT_EQ(wsEmpty.m_jjClient.workingDirectory(), std::filesystem::path{ "." });
    ASSERT_NE(wsEmpty.m_root, nullptr);
    EXPECT_TRUE(wsEmpty.m_root->isLeaf());
    EXPECT_EQ(&cws.getActiveWindow().getDocument(), &cws.getDefaultBuffer());
    EXPECT_EQ(cws.getUser(), nullptr);
    EXPECT_EQ(cws.getAgent(), nullptr);
    EXPECT_TRUE(cws.getLease().canUserEdit());
    EXPECT_FALSE(cws.getLease().canAgentEdit());

    // setActiveDirectory updates both Workspace and JjClient (empty normalizes to ".")
    wsEmpty.setActiveDirectory("/tmp/custom_dir");
    EXPECT_EQ(wsEmpty.activeDirectory(), "/tmp/custom_dir");
    EXPECT_EQ(wsEmpty.m_jjClient.workingDirectory(), std::filesystem::path{ "/tmp/custom_dir" });
    wsEmpty.setActiveDirectory("");
    EXPECT_EQ(wsEmpty.activeDirectory(), ".");
    EXPECT_EQ(wsEmpty.m_jjClient.workingDirectory(), std::filesystem::path{ "." });
}

// -----------------------------------------------------------------------------
// 2. Cooperative Control Lease & Actor Attachments
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, CooperativeControlLeaseHandlesNullAndAttachedActors)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };

    // Null agent/user guards
    ws.handOffToAgent();
    EXPECT_TRUE(ws.getLease().canUserEdit());
    ws.requestUserControl();
    ws.completeAgentHandBack();
    EXPECT_TRUE(ws.getLease().canUserEdit());

    // Attached actors
    rogue::User user{};
    rogue::Agent agent{};
    ws.attachUser(&user);
    ws.attachAgent(&agent);
    EXPECT_EQ(ws.getUser(), &user);
    EXPECT_EQ(ws.getAgent(), &agent);

    // requestUserControl while user already owns lease does not flip agent to Yielding
    agent.m_state = rogue::AgentState::Idle;
    ws.requestUserControl();
    EXPECT_EQ(agent.m_state, rogue::AgentState::Idle);

    // Prepare cursor on mid-UTF-8 continuation byte to verify reconciliation on hand-back
    rogue::Buffer& buf{ ws.createBuffer("utf8.txt") };
    buf.m_data.insert("a\xE2\x82\xAC\xF0\x9F\x9A\x80"); // "a€🚀" (8 bytes)
    ws.getActiveWindow().setDocument(buf);
    ws.getActiveWindow().m_cursorIndex = 6ULL; // Continuation byte inside '🚀'

    ws.handOffToAgent();
    EXPECT_TRUE(ws.getLease().canAgentEdit());
    EXPECT_EQ(agent.m_state, rogue::AgentState::Running);

    ws.requestUserControl();
    EXPECT_TRUE(ws.getLease().isReturnRequested());
    EXPECT_EQ(agent.m_state, rogue::AgentState::Yielding);

    ws.completeAgentHandBack();
    EXPECT_TRUE(ws.getLease().canUserEdit());
    EXPECT_EQ(agent.m_state, rogue::AgentState::Idle);
    EXPECT_EQ(ws.getActiveWindow().m_cursorIndex, 4ULL);
}

// -----------------------------------------------------------------------------
// 3. Buffer Lifecycle, Path Lookup, Close Fallback & Syntax Highlighting
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, BufferLifecycleFindCloseAndAutoSaveOnClose)
{
    ScopedTempDir tmp{ "spectre_ws_buf_test" };
    const std::filesystem::path diskPath{ tmp.m_dir / "file.txt" };
    writeDiskFile(diskPath, "initial\n");

    rogue::Workspace ws{ tmp.m_dir.string(), makeNoopJjRunner() };
    rogue::User user{};
    ws.attachUser(&user);

    // Default buffer lookup & invalid lookups
    EXPECT_EQ(ws.findBufferByPath(""), nullptr);
    EXPECT_EQ(ws.findBufferByPath("missing.cpp"), nullptr);
    EXPECT_EQ(ws.findBufferByPath("[Help - Keybindings]"), &ws.getDefaultBuffer());

    // Create unnamed buffer (empty path) and disk-backed buffer
    rogue::Buffer& unnamed{ ws.createBuffer("") };
    EXPECT_EQ(unnamed.m_filePath, "");

    rogue::Buffer& fileBuf{ ws.createBuffer(diskPath.string()) };
    fileBuf.m_data.insert("initial\n");
    ws.anchorBufferHistory(fileBuf, true);
    ws.getActiveWindow().setDocument(fileBuf);
    EXPECT_EQ(ws.findBufferByPath(diskPath.string()), &fileBuf);

    // Invalid closeBuffer calls: nullptr, default buffer, unowned stack buffer
    rogue::Buffer unowned{};
    unowned.setFilePath((tmp.m_dir / "should_not_exist.txt").string());
    unowned.m_data.insert("unowned");
    unowned.markModified();
    EXPECT_FALSE(ws.closeBuffer(nullptr));
    EXPECT_FALSE(ws.closeBuffer(&ws.getDefaultBuffer()));
    EXPECT_FALSE(ws.closeBuffer(&unowned));
    EXPECT_FALSE(std::filesystem::exists(tmp.m_dir / "should_not_exist.txt"));

    // Pending edit on closing buffer is committed, auto-saved, and persisted under .spectre/history/
    unnamed.m_data.insert("fallback_content");
    unnamed.m_savedCursorOffset = 5ULL;
    unnamed.m_savedScrollOffset = 2U;
    unnamed.m_savedPreferredColumn = 3U;

    ws.beginEditCapture(fileBuf, 0U, { 'i' });
    fileBuf.m_data.insert("edited ");
    fileBuf.markModified();

    const std::string fileKey{ ws.historyKeyFor(fileBuf) };
    EXPECT_TRUE(ws.closeBuffer(&fileBuf));
    EXPECT_FALSE(ws.m_pendingEdit.m_active);
    EXPECT_EQ(readDiskFile(diskPath), "edited initial\n");
    EXPECT_TRUE(std::filesystem::is_regular_file(
        rogue::HistoryGraph::resolveFileHistoryPath(tmp.m_dir, fileKey)));
    EXPECT_EQ(&ws.getActiveWindow().getDocument(), &unnamed);
    EXPECT_EQ(ws.getActiveWindow().m_cursorIndex, 5ULL);
    EXPECT_EQ(ws.getActiveWindow().m_scrollOffset, 2U);
    EXPECT_EQ(ws.getActiveWindow().m_preferredColumn, 3U);

    // Closing last user buffer falls back to default buffer
    EXPECT_TRUE(ws.closeBuffer(&unnamed));
    EXPECT_EQ(&ws.getActiveWindow().getDocument(), &ws.getDefaultBuffer());
}

TEST(WorkspaceTest, HighlightBufferAndUpdateDirtyBuffersCoverAllLanguages)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };

    rogue::Buffer& cBuf{ ws.createBuffer("sample.c") };
    cBuf.m_data.insert("int x = 1;\n");
    cBuf.m_isDirty = true;

    rogue::Buffer& cppBuf{ ws.createBuffer("sample.cpp") };
    cppBuf.m_data.insert("int value = 42;\n");
    cppBuf.m_isDirty = true;

    rogue::Buffer& goBuf{ ws.createBuffer("main.go") };
    goBuf.m_data.insert("package main\nfunc main() {}\n");
    goBuf.m_isDirty = true;

    rogue::Buffer& jsBuf{ ws.createBuffer("app.js") };
    jsBuf.m_data.insert("const x = 1;\n");
    jsBuf.m_isDirty = true;

    rogue::Buffer& rsBuf{ ws.createBuffer("main.rs") };
    rsBuf.m_data.insert("fn main() {}\n");
    rsBuf.m_isDirty = true;

    rogue::Buffer& javaBuf{ ws.createBuffer("App.java") };
    javaBuf.m_data.insert("public class App {}\n");
    javaBuf.m_isDirty = true;

    rogue::Buffer& csBuf{ ws.createBuffer("Program.cs") };
    csBuf.m_data.insert("namespace Demo {}\n");
    csBuf.m_isDirty = true;

    rogue::Buffer& pyBuf{ ws.createBuffer("script.py") };
    pyBuf.m_data.insert("def run(): pass\n");
    pyBuf.m_isDirty = true;

    rogue::Buffer& protoBuf{ ws.createBuffer("scip.proto") };
    protoBuf.m_data.insert("syntax = \"proto3\";\nmessage Doc {}\n");
    protoBuf.m_isDirty = true;

    rogue::Buffer& plainBuf{ ws.createBuffer("notes.txt") };
    plainBuf.m_data.insert("plain text\n");
    plainBuf.m_isDirty = true;

    ws.getDefaultBuffer().m_isDirty = true;
    ws.m_openBuffers.push_back(nullptr); // Defensive null entry

    ws.updateDirtyBuffers();

    EXPECT_FALSE(ws.getDefaultBuffer().m_isDirty);
    EXPECT_FALSE(cBuf.m_isDirty);
    EXPECT_FALSE(cppBuf.m_isDirty);
    EXPECT_FALSE(goBuf.m_isDirty);
    EXPECT_FALSE(jsBuf.m_isDirty);
    EXPECT_FALSE(rsBuf.m_isDirty);
    EXPECT_FALSE(javaBuf.m_isDirty);
    EXPECT_FALSE(csBuf.m_isDirty);
    EXPECT_FALSE(pyBuf.m_isDirty);
    EXPECT_FALSE(protoBuf.m_isDirty);
    EXPECT_FALSE(plainBuf.m_isDirty);

    EXPECT_EQ(cBuf.getForeground(0U), rogue::SYNTAX_TYPE_BUILTIN);
    EXPECT_EQ(cppBuf.getForeground(0U), rogue::SYNTAX_TYPE_BUILTIN);
    EXPECT_EQ(goBuf.getForeground(0U), rogue::SYNTAX_STORAGE);
    EXPECT_EQ(jsBuf.getForeground(0U), rogue::SYNTAX_STORAGE);
    EXPECT_EQ(rsBuf.getForeground(0U), rogue::SYNTAX_STORAGE);
    EXPECT_EQ(javaBuf.getForeground(0U), rogue::SYNTAX_STORAGE);
    EXPECT_EQ(csBuf.getForeground(0U), rogue::SYNTAX_STORAGE);
    EXPECT_EQ(pyBuf.getForeground(0U), rogue::SYNTAX_STORAGE);
    EXPECT_EQ(protoBuf.getForeground(0U), rogue::SYNTAX_DIRECTIVE);
    EXPECT_EQ(plainBuf.getForeground(0U), rogue::FOREGROUND);
}

// -----------------------------------------------------------------------------
// 4. History Key, Edit Capture, Commit, Undo/Redo & External Drift
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, HistoryKeyEditCaptureCommitAndUndoRedoBranches)
{
    ScopedTempDir tmp{ "spectre_ws_hist_test" };
    const std::filesystem::path filePath{ tmp.m_dir / "code.txt" };
    writeDiskFile(filePath, "hello\n");

    rogue::Workspace ws{ tmp.m_dir.string(), makeNoopJjRunner() };
    rogue::User user{};
    ws.attachUser(&user);

    // historyKeyFor: named, unnamed ("[No Name]"), and empty path
    rogue::Buffer& unnamed{ ws.createBuffer("") };
    EXPECT_TRUE(ws.historyKeyFor(unnamed).starts_with("[Buffer@"));

    rogue::Buffer& buf{ ws.createBuffer(filePath.string()) };
    buf.m_data.insert("hello\n");
    ws.anchorBufferHistory(buf, true);
    ws.getActiveWindow().setDocument(buf);
    EXPECT_EQ(ws.historyKeyFor(buf), filePath.string());

    // appendEditCommand when inactive is a no-op; commitEditCapture when inactive/mismatched returns nullopt
    ws.appendEditCommand('z');
    EXPECT_FALSE(ws.commitEditCapture(buf).has_value());

    // beginEditCapture + appendEditCommand + commitEditCapture (unchanged -> nullopt)
    ws.beginEditCapture(buf, 0U, { 'i' });
    ws.appendEditCommand('a');
    EXPECT_FALSE(ws.commitEditCapture(unnamed).has_value()); // mismatched buffer
    EXPECT_FALSE(ws.commitEditCapture(buf).has_value());     // unchanged text

    // Switching beginEditCapture to a second buffer auto-commits pending edit on the first
    ws.beginEditCapture(buf, 5U, { 'a' });
    buf.m_data.moveCursor(5ULL);
    buf.m_data.insert(" world");
    buf.markModified();
    ws.beginEditCapture(unnamed, 0U, { 'i' });
    EXPECT_EQ(readDiskFile(filePath), "hello world\n");
    ws.commitEditCapture(unnamed);

    // Record a second change directly via commitBufferChange
    const std::string before2{ buf.m_data.toString() };
    buf.m_data.moveCursor(11ULL);
    buf.m_data.insert("!");
    buf.markModified();
    const auto id2{ ws.commitBufferChange(buf, before2, { '!' }) };
    ASSERT_TRUE(id2.has_value());
    EXPECT_EQ(readDiskFile(filePath), "hello world!\n");

    // Pending edit is flushed automatically by undoActiveBuffer
    ws.beginEditCapture(buf, 0U, { 'i' });
    buf.m_data.moveCursor(0ULL);
    buf.m_data.insert(">");
    buf.markModified();
    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "hello world!\n");
    EXPECT_EQ(readDiskFile(filePath), "hello world!\n");

    // Step undo backward through both edits
    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "hello world\n");
    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "hello\n");

    // Redo with invalid out-of-bounds child branch index fails cleanly
    EXPECT_FALSE(ws.redoActiveBuffer(99ULL));

    // Redo walks back forward and auto-saves
    EXPECT_TRUE(ws.redoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "hello world\n");
    EXPECT_EQ(readDiskFile(filePath), "hello world\n");

    // Unchanged commitBufferChange returns nullopt; external drift discards history cleanly
    EXPECT_FALSE(ws.commitBufferChange(buf, "hello world\n", { 'x' }).has_value());
    writeDiskFile(filePath, "externally tampered\n");
    EXPECT_EQ(
        ws.m_history.verifyOrDiscardExternalChanges(ws.historyKeyFor(buf), buf.m_data.toString(), filePath),
        rogue::DriftStatus::ExternalChangeDiscarded);
    EXPECT_FALSE(ws.undoActiveBuffer());
}

// -----------------------------------------------------------------------------
// 5. Auto-Save & Jujutsu Integration (jjNew / jjUndo)
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, AutoSaveHandlesVirtualUnmodifiedInvalidAndValidFiles)
{
    ScopedTempDir tmp{ "spectre_ws_autosave_test" };
    const std::filesystem::path validPath{ tmp.m_dir / "saved.txt" };
    const std::filesystem::path badPath{ tmp.m_dir / "missing_dir" / "cannot_write.txt" };

    rogue::Workspace ws{ tmp.m_dir.string(), makeNoopJjRunner() };

    // Virtual buffers never auto-save even when modified
    ws.getDefaultBuffer().markModified();
    EXPECT_FALSE(ws.autoSaveBuffer(ws.getDefaultBuffer()));

    rogue::Buffer& unnamed{ ws.createBuffer("[No Name]") };
    unnamed.markModified();
    EXPECT_FALSE(ws.autoSaveBuffer(unnamed));

    // Unmodified file-backed buffer returns false
    rogue::Buffer& fileBuf{ ws.createBuffer(validPath.string()) };
    fileBuf.m_modified = false;
    EXPECT_FALSE(ws.autoSaveBuffer(fileBuf));

    // Unwritable path returns false and leaves m_modified true
    rogue::Buffer& badBuf{ ws.createBuffer(badPath.string()) };
    badBuf.m_data.insert("data");
    badBuf.markModified();
    EXPECT_FALSE(ws.autoSaveBuffer(badBuf));
    EXPECT_TRUE(badBuf.m_modified);

    // Valid empty file (min = 0 bytes) saves cleanly
    fileBuf.markModified();
    EXPECT_TRUE(ws.autoSaveBuffer(fileBuf));
    EXPECT_FALSE(fileBuf.m_modified);
    EXPECT_EQ(readDiskFile(validPath), "");

    // autoSaveAllBuffers saves modified real files
    fileBuf.m_data.insert("auto saved content\n");
    fileBuf.markModified();
    ws.autoSaveAllBuffers();
    EXPECT_FALSE(fileBuf.m_modified);
    EXPECT_EQ(readDiskFile(validPath), "auto saved content\n");
}

TEST(WorkspaceTest, JjNewAndJjUndoCoverSuccessFailureReloadAndHistoryReset)
{
    ScopedTempDir tmp{ "spectre_ws_jj_test" };
    const std::filesystem::path trackedFile{ tmp.m_dir / "tracked.txt" };
    const std::filesystem::path missingFile{ tmp.m_dir / "deleted_on_disk.txt" };
    writeDiskFile(trackedFile, "v1\n");

    bool allowNew{ false };
    bool allowUndo{ false };

    auto mockJj = [&](const std::filesystem::path&, const std::vector<std::string>& args) -> rogue::JjCommandOutput
    {
        size_t idx{ 0ULL };
        if (!args.empty() && args[0] == "--ignore-working-copy") ++idx;
        if (idx >= args.size()) return rogue::JjCommandOutput{ 1, {} };

        if (args[idx] == "new")
        {
            if (!allowNew) return rogue::JjCommandOutput{ 1, {} };
            return rogue::JjCommandOutput{ 0, {} };
        }
        if (args[idx] == "undo")
        {
            if (!allowUndo) return rogue::JjCommandOutput{ 1, {} };
            // Simulate jj restoring CRLF content on disk
            writeDiskFile(trackedFile, "v1\r\n");
            return rogue::JjCommandOutput{ 0, {} };
        }
        return rogue::JjCommandOutput{ 1, {} };
    };

    rogue::Workspace ws{ tmp.m_dir.string(), mockJj };
    rogue::User user{};
    ws.attachUser(&user);

    rogue::Buffer& buf{ ws.createBuffer(trackedFile.string()) };
    buf.m_data.insert("v1\n");
    ws.anchorBufferHistory(buf, true);
    ws.getActiveWindow().setDocument(buf);

    // Also open a file that doesn't exist on disk to exercise jjUndo's unreadable-file skip branch
    ws.createBuffer(missingFile.string());

    // Edit buffer (leave dirty so jjNew must auto-save first)
    const std::string beforeEdit{ buf.m_data.toString() };
    buf.replaceText("v2_longer_text\n");
    ASSERT_TRUE(ws.commitBufferChange(buf, beforeEdit, { 'c' }).has_value());
    buf.replaceText("v2_dirty_text\n");
    buf.markModified();

    const std::string fileKey{ ws.historyKeyFor(buf) };

    // Failed jjNew still auto-saved dirty buffer but keeps existing history
    EXPECT_FALSE(ws.jjNew("msg"));
    EXPECT_EQ(readDiskFile(trackedFile), "v2_dirty_text\n");
    ASSERT_NE(ws.m_history.subtreeFor(fileKey), nullptr);
    EXPECT_EQ(ws.m_history.subtreeFor(fileKey)->m_changeCount, 1ULL);

    // Successful jjNew discards old history and re-anchors tracked files
    allowNew = true;
    EXPECT_TRUE(ws.jjNew("checkpoint"));
    EXPECT_EQ(ws.m_history.subtreeFor(fileKey)->m_changeCount, 0ULL);
    EXPECT_FALSE(ws.undoActiveBuffer());

    // Failed jjUndo returns false
    EXPECT_FALSE(ws.jjUndo());

    // Successful jjUndo reloads disk text (stripping \r), clamps cursor, discards history, syncs tags
    ws.getActiveWindow().m_cursorIndex = 100ULL;
    allowUndo = true;
    EXPECT_TRUE(ws.jjUndo());
    EXPECT_EQ(buf.m_data.toString(), "v1\n");
    EXPECT_FALSE(buf.m_modified);
    EXPECT_EQ(ws.m_history.subtreeFor(fileKey)->m_changeCount, 0ULL);
    EXPECT_LE(ws.getActiveWindow().m_cursorIndex, buf.m_data.logicalSize());
}

// -----------------------------------------------------------------------------
// 6. Forward Iterator, Z-Order, Render Regions & Buffer Instance Counting
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, IteratorOverlaysZOrderRenderRegionsAndBufferCounts)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };
    rogue::Buffer& b1{ ws.createBuffer("a.cpp") };
    rogue::Buffer& b2{ ws.createBuffer("b.cpp") };
    ws.getActiveWindow().setDocument(b1);

    rogue::Window* w1{ &ws.getActiveWindow() };
    rogue::Window* w2{ ws.splitActiveWindow(rogue::SplitDirection::Vertical, b1) };
    ASSERT_NE(w2, nullptr);

    // Add overlays with unsorted z-depths
    rogue::Window& ovHigh{ ws.m_overlays.emplace_back(b2) };
    ovHigh.m_depth = 5U;
    ovHigh.setBounds(1U, 1U, 10U, 5U, 5U);

    rogue::Window& ovMid{ ws.m_overlays.emplace_back(b1) };
    ovMid.m_depth = 2U;
    ovMid.setBounds(2U, 2U, 10U, 5U, 2U);

    // Default iterator dereferences to nullptr; advanceToValidOverlay clamps oversized index safely
    rogue::Workspace::iterator defaultIt{};
    EXPECT_EQ(*defaultIt, nullptr);
    defaultIt.advanceToValidOverlay();

    rogue::Workspace::iterator clampedIt{ &ws, nullptr, 999ULL };
    clampedIt.advanceToValidOverlay();
    EXPECT_EQ(clampedIt, ws.end());

    // Non-const & const iteration order: tiled leaves left-to-right, then overlays in order
    std::vector<rogue::Window*> visited{};
    for (auto it{ ws.begin() }; it != ws.end(); it++)
    {
        visited.push_back(*it);
        EXPECT_EQ(it.operator->(), *it);
    }
    ASSERT_EQ(visited.size(), 4ULL);
    EXPECT_EQ(visited[0], w1);
    EXPECT_EQ(visited[1], w2);
    EXPECT_EQ(visited[2], &ovHigh);
    EXPECT_EQ(visited[3], &ovMid);

    // Const iterator conversion & equality
    rogue::Workspace::const_iterator cit{ ws.begin() };
    EXPECT_EQ(cit, ws.cbegin());
    EXPECT_NE(cit, ws.cend());

    // countBufferInstances (pointer, reference, nullptr)
    EXPECT_EQ(ws.countBufferInstances(nullptr), 0ULL);
    EXPECT_EQ(ws.countBufferInstances(b1), 3ULL);
    EXPECT_EQ(ws.countBufferInstances(&b2), 1ULL);
    EXPECT_EQ(ws.countBufferInstances(ws.getDefaultBuffer()), 0ULL);

    // getWindowsSortedByZ preserves relative order within same depth
    std::vector<const rogue::Window*> sorted{};
    ws.getWindowsSortedByZ(sorted);
    ASSERT_EQ(sorted.size(), 4ULL);
    EXPECT_EQ(sorted[0], w1);
    EXPECT_EQ(sorted[1], w2);
    EXPECT_EQ(sorted[2], &ovMid);
    EXPECT_EQ(sorted[3], &ovHigh);

    // collectRenderRegions skips 0-sized windows before layout, includes all after layout
    std::vector<rogue::RenderRegion> preRegions{};
    ws.collectRenderRegions(preRegions);
    EXPECT_EQ(preRegions.size(), 2ULL); // Only the two overlays have non-zero bounds yet

    ws.calculateLayout(0U, 0U, 80U, 24U);
    std::vector<rogue::RenderRegion> postRegions{};
    ws.collectRenderRegions(postRegions);
    EXPECT_EQ(postRegions.size(), 4ULL);

    // Iteration when m_root == nullptr falls directly to overlays
    rogue::LayoutNode* savedRoot{ ws.m_root };
    ws.m_root = nullptr;
    size_t overlayOnlyCount{ 0ULL };
    for (const rogue::Window* w : std::as_const(ws))
    {
        ASSERT_NE(w, nullptr);
        ++overlayOnlyCount;
    }
    EXPECT_EQ(overlayOnlyCount, 2ULL);
    ws.m_root = savedRoot;
}

// -----------------------------------------------------------------------------
// 7. BSP Splits, Close Promotion Branches, Reset, Separators & Navigation
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, BspSplitCloseAllPromotionBranchesAndReset)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };
    rogue::Buffer& bLong{ ws.createBuffer("long.txt") };
    bLong.m_data.insert("0123456789");
    rogue::Buffer& bShort{ ws.createBuffer("short.txt") };
    bShort.m_data.insert("ab");

    rogue::Window* wRoot{ &ws.getActiveWindow() };
    wRoot->setDocument(bLong);
    wRoot->m_cursorIndex = 9ULL;

    // Cannot close root or nullptr
    EXPECT_FALSE(ws.closeWindow(nullptr));
    EXPECT_FALSE(ws.closeWindow(wRoot));
    EXPECT_EQ(ws.findNodeForWindow(nullptr, wRoot), nullptr);

    // Split with shorter buffer clamps new window cursor to bShort.logicalSize() (2)
    rogue::Window* wRight{ ws.splitActiveWindow(rogue::SplitDirection::Vertical, bShort) };
    ASSERT_NE(wRight, nullptr);
    EXPECT_EQ(wRight->m_cursorIndex, 2ULL);

    // Split wRight horizontally (creates 3 leaves: root -> [wRoot | (wRight / wBottomRight)])
    rogue::Window* wBottomRight{ ws.splitActiveWindow(rogue::SplitDirection::Horizontal) };
    ASSERT_NE(wBottomRight, nullptr);
    ws.calculateLayout(0U, 0U, 81U, 21U);

    // Close deeply nested non-active leaf (grandParent->m_second branch)
    ws.setActiveWindow(*wRoot);
    EXPECT_TRUE(ws.closeWindow(wBottomRight));
    EXPECT_EQ(ws.m_activeWindow, wRoot);

    // Re-split wRoot horizontally, then close nested leaf on grandParent->m_first branch
    rogue::Window* wBottomLeft{ ws.splitActiveWindow(rogue::SplitDirection::Horizontal, bShort) };
    ASSERT_NE(wBottomLeft, nullptr);
    EXPECT_TRUE(ws.closeWindow(wBottomLeft)); // closing active shifts focus to promoted sibling
    EXPECT_EQ(ws.m_activeWindow, wRoot);

    // Close wRoot when it is a direct child of root -> promotes sibling subtree into m_rootNode
    EXPECT_TRUE(ws.closeWindow(wRoot));
    EXPECT_TRUE(ws.m_root->isLeaf());
    EXPECT_EQ(ws.m_activeWindow, wRight);

    // resetLayoutToSingleWindow restores clean single root window
    ws.resetLayoutToSingleWindow(bLong);
    EXPECT_TRUE(ws.m_root->isLeaf());
    EXPECT_EQ(&ws.getActiveWindow().getDocument(), &bLong);

    // splitActiveWindow returns nullptr if m_root is null
    rogue::LayoutNode* savedRoot{ ws.m_root };
    ws.m_root = nullptr;
    EXPECT_EQ(ws.splitActiveWindow(rogue::SplitDirection::Vertical), nullptr);
    EXPECT_FALSE(ws.closeWindow(wRoot));
    ws.m_root = savedRoot;
}

TEST(WorkspaceTest, RenderSeparatorsDrawsVerticalHorizontalIntersectionsAndClipsSafely)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };
    constexpr uint32_t kCols{ 21U };
    constexpr uint32_t kRows{ 11U };

    // Single leaf: renderSeparators is a no-op
    rogue::ViewBuffer vb{};
    vb.resize(kCols * kRows);
    vb.clear(rogue::BACKGROUND);
    ws.renderSeparators(vb, kCols, kRows);
    EXPECT_EQ(vb.m_codepoints[5U * kCols + 10U], U' ');

    // Build 2x2 split: Vertical (col 10) then Horizontal on both halves (row 5)
    rogue::Window* wTL{ &ws.getActiveWindow() };
    rogue::Window* wTR{ ws.splitActiveWindow(rogue::SplitDirection::Vertical) };
    ASSERT_NE(wTR, nullptr);
    ws.splitActiveWindow(rogue::SplitDirection::Horizontal);
    ws.setActiveWindow(*wTL);
    ws.splitActiveWindow(rogue::SplitDirection::Horizontal);

    ws.calculateLayout(0U, 0U, kCols, kRows);

    // Pre-set bold bit on separator cells to confirm clearCellStyles clears it
    std::fill(vb.m_bold.begin(), vb.m_bold.end(), ~0ULL);
    ws.renderSeparators(vb, kCols, kRows);

    // Vertical separator at col 10, Horizontal separator at row 5, Intersection '+' at (row 5, col 10)
    EXPECT_EQ(vb.m_codepoints[0U * kCols + 10U], U'|');
    EXPECT_EQ(vb.m_codepoints[5U * kCols + 0U], U'-');
    EXPECT_EQ(vb.m_codepoints[5U * kCols + 10U], U'+');
    EXPECT_EQ(vb.m_foreground[5U * kCols + 10U], rogue::GUTTER_FOREGROUND);
    EXPECT_FALSE(hasAnyStyleBit(vb, 0U * kCols + 10U));
    EXPECT_FALSE(hasAnyStyleBit(vb, 5U * kCols + 0U));

    // Degenerate / clipped screen dimensions and empty ViewBuffer do not crash
    rogue::ViewBuffer emptyVb{};
    ws.renderSeparators(emptyVb, 0U, 0U);
    ws.renderSeparators(vb, 5U, 3U);
    ws.calculateLayout(0U, 0U, 1U, 1U);
    ws.calculateLayout(0U, 0U, 0U, 0U);
}

TEST(WorkspaceTest, FindWindowInDirectionCoversAllFourDirectionsTieBreakingAndGuards)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };
    EXPECT_EQ(ws.findWindowInDirection(nullptr, 0U, 0U, rogue::Direction::Left), nullptr);

    // Single window has no neighbors in any direction
    rogue::Window* wTL{ &ws.getActiveWindow() };
    ws.calculateLayout(0U, 0U, 41U, 21U);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 0U, 0U, rogue::Direction::Left), nullptr);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 0U, 0U, rogue::Direction::Right), nullptr);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 0U, 0U, rogue::Direction::Up), nullptr);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 0U, 0U, rogue::Direction::Down), nullptr);

    // 2x2 grid: wTL (0..19, 0..9), wBL (0..19, 11..20), wTR (21..40, 0..9), wBR (21..40, 11..20)
    rogue::Window* wTR{ ws.splitActiveWindow(rogue::SplitDirection::Vertical) };
    rogue::Window* wBR{ ws.splitActiveWindow(rogue::SplitDirection::Horizontal) };
    ws.setActiveWindow(*wTL);
    rogue::Window* wBL{ ws.splitActiveWindow(rogue::SplitDirection::Horizontal) };
    ws.calculateLayout(0U, 0U, 41U, 21U);

    // Overlay (depth > 0) must be ignored by directional navigation
    rogue::Window& overlay{ ws.m_overlays.emplace_back(ws.getDefaultBuffer()) };
    overlay.setBounds(21U, 0U, 20U, 10U, 1U);

    // From top-left
    EXPECT_EQ(ws.findWindowInDirection(wTL, 5U, 2U, rogue::Direction::Right), wTR);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 5U, 2U, rogue::Direction::Down), wBL);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 5U, 2U, rogue::Direction::Left), nullptr);
    EXPECT_EQ(ws.findWindowInDirection(wTL, 5U, 2U, rogue::Direction::Up), nullptr);

    // From bottom-right (including extreme cursor coords clamped safely)
    EXPECT_EQ(ws.findWindowInDirection(wBR, std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max(), rogue::Direction::Left), wBL);
    EXPECT_EQ(ws.findWindowInDirection(wBR, 25U, 15U, rogue::Direction::Up), wTR);

    // Cross-axis verification: top-right -> left hits wTL, bottom-left -> right hits wBR
    EXPECT_EQ(ws.findWindowInDirection(wTR, 25U, 3U, rogue::Direction::Left), wTL);
    EXPECT_EQ(ws.findWindowInDirection(wBL, 3U, 15U, rogue::Direction::Right), wBR);
}

// -----------------------------------------------------------------------------
// 8. Rendering Macro State Propagation & Default Help Buffer Reload
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, RenderWindowsPropagatesMacroStateAndHelpBufferPreservesTags)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };
    rogue::User user{};
    ws.attachUser(&user);

    ws.populateDefaultHelpBuffer();
    rogue::Buffer& helpBuf{ ws.getDefaultBuffer() };
    EXPECT_NE(helpBuf.m_data.toString().find("s + f|b"), std::string::npos);

    // Macro recording state propagates to tiled windows during renderWindows
    user.m_macros.toggleRecording(3U);
    ws.calculateLayout(0U, 0U, 80U, 24U);
    EXPECT_TRUE(ws.getActiveWindow().m_isRecordingMacro);
    EXPECT_EQ(ws.getActiveWindow().m_recordingSlot, 3U);

    // Tag + saved cursor (oversized -> clamped) survive repopulation
    user.toggleTag(helpBuf, 85ULL);
    ASSERT_FALSE(user.m_tags.empty());
    const uint32_t taggedLine{ user.m_tags.front().m_line };
    helpBuf.m_savedCursorOffset = 999999ULL;

    ws.populateDefaultHelpBuffer();
    user.syncTagsWithBuffers(ws.m_openBuffers, &helpBuf);

    EXPECT_TRUE(helpBuf.isLineTagged(taggedLine));
    EXPECT_EQ(helpBuf.m_savedCursorOffset, helpBuf.m_data.logicalSize());
    EXPECT_EQ(user.m_tags.front().m_buffer, &helpBuf);
}

TEST(WorkspaceMultiCursorTest, MultiCursorEditCaptureCommitsConsolidatedNodeAndHandlesEdgeCases)
{
    auto noopJj = [](const std::filesystem::path&, const std::vector<std::string>&) -> rogue::JjCommandOutput
    {
        return rogue::JjCommandOutput{ 1, {} };
    };
    rogue::Workspace ws{ ".", noopJj };
    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.replaceText("aa\nbb\ncc\n");
    ws.getActiveWindow().setDocument(buf);
    ws.anchorBufferHistory(buf, false);

    // Inactive / wrong-buffer commit & notify guards are safe no-ops
    ws.notifyMultiCursorInsert(0ULL, 1ULL);
    ws.notifyMultiCursorEraseBehind(0ULL, 0ULL, 1ULL);
    ws.notifyMultiCursorEraseAt(0ULL, 0ULL, 1ULL);
    std::optional<uint64_t> lastId{};
    EXPECT_EQ(ws.commitMultiCursorEditCapture(buf, &lastId), 0U);
    EXPECT_FALSE(lastId.has_value());

    // Valid multi-cursor insert across 3 lines
    // Initial offsets: 0 ("aa"), 3 ("bb"), 6 ("cc")
    ws.beginMultiCursorEditCapture(
        buf,
        buf.m_data.toString(),
        {
            rogue::CursorEditSpan{ 0ULL, 0ULL, 0ULL, 0ULL },
            rogue::CursorEditSpan{ 3ULL, 3ULL, 3ULL, 3ULL },
            rogue::CursorEditSpan{ 6ULL, 6ULL, 6ULL, 6ULL }
        },
        { 'i' });

    // Out-of-bounds spanIndex and zero-length notifications are safe no-ops
    ws.notifyMultiCursorInsert(99ULL, 2ULL);
    ws.notifyMultiCursorInsert(0ULL, 0ULL);
    ws.notifyMultiCursorEraseBehind(99ULL, 0ULL, 1ULL);
    ws.notifyMultiCursorEraseAt(99ULL, 0ULL, 1ULL);

    // Apply edits in descending offset order: insert "X" at 6, 3, 0 -> "Xaa\nXbb\nXcc\n"
    buf.m_data.moveCursor(6ULL);
    buf.m_data.insert("X");
    ws.notifyMultiCursorInsert(2ULL, 1ULL);

    buf.m_data.moveCursor(3ULL);
    buf.m_data.insert("X");
    ws.notifyMultiCursorInsert(1ULL, 1ULL);

    buf.m_data.moveCursor(0ULL);
    buf.m_data.insert("X");
    ws.notifyMultiCursorInsert(0ULL, 1ULL);

    ASSERT_EQ(buf.m_data.toString(), "Xaa\nXbb\nXcc\n");

    const size_t nodesBefore{ ws.m_history.m_nodes.size() };
    const auto committedId{ ws.commitEditCapture(buf) };
    EXPECT_TRUE(committedId.has_value());
    EXPECT_EQ(ws.m_history.m_nodes.size(), nodesBefore + 1ULL);
    EXPECT_TRUE(ws.getActiveWindow().m_undoBatchSizes.empty());

    // No-op capture (unchanged text) commits 0 nodes
    ws.beginMultiCursorEditCapture(
        buf,
        buf.m_data.toString(),
        {
            rogue::CursorEditSpan{ 0ULL, 0ULL, 0ULL, 0ULL },
            rogue::CursorEditSpan{ 4ULL, 4ULL, 4ULL, 4ULL }
        },
        { 'i' });
    EXPECT_EQ(ws.commitMultiCursorEditCapture(buf, &lastId), 0U);
    EXPECT_FALSE(lastId.has_value());

    // Overlapping spans coalesce and commit cleanly
    ws.beginMultiCursorEditCapture(
        buf,
        buf.m_data.toString(),
        {
            rogue::CursorEditSpan{ 0ULL, 2ULL, 0ULL, 2ULL },
            rogue::CursorEditSpan{ 1ULL, 3ULL, 1ULL, 3ULL }
        },
        { 'c' });
    EXPECT_EQ(ws.m_pendingEdit.m_spans.size(), 1ULL); // Coalesced
    buf.replaceText("Zaa\nXbb\nXcc\n");
    EXPECT_EQ(ws.commitMultiCursorEditCapture(buf, &lastId), 1U);
    EXPECT_TRUE(lastId.has_value());

    // Out-of-bounds span commits cleanly via commitBufferChange
    ws.beginMultiCursorEditCapture(
        buf,
        buf.m_data.toString(),
        {
            rogue::CursorEditSpan{ 0ULL, 1ULL, 0ULL, 1ULL },
            rogue::CursorEditSpan{ 500ULL, 600ULL, 500ULL, 600ULL }
        },
        { 'i' });
    buf.replaceText("Yaa\nXbb\nXcc\n");
    EXPECT_EQ(ws.commitMultiCursorEditCapture(buf, &lastId), 1U);
    EXPECT_TRUE(lastId.has_value());
}

TEST(WorkspaceMultiCursorTest, EraseBehindAndEraseAtSpanTrackingAndUndoRedoCursorShifting)
{
    auto noopJj = [](const std::filesystem::path&, const std::vector<std::string>&) -> rogue::JjCommandOutput
    {
        return rogue::JjCommandOutput{ 1, {} };
    };
    rogue::Workspace ws{ ".", noopJj };
    rogue::User user{};
    ws.attachUser(&user);

    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.replaceText("ab12\ncd34\n");
    rogue::Window& win{ ws.getActiveWindow() };
    win.setDocument(buf);
    ws.anchorBufferHistory(buf, false);

    // Primary at offset 2 ('1'), secondary at offset 7 ('3')
    win.m_cursorIndex = 2ULL;
    ASSERT_TRUE(win.addSecondaryCursor(7ULL, 2U));

    // Test EraseBehind (expanding before m_curBegin) and EraseAt (expanding past m_curEnd)
    ws.beginMultiCursorEditCapture(
        buf,
        buf.m_data.toString(),
        {
            rogue::CursorEditSpan{ 2ULL, 2ULL, 2ULL, 2ULL },
            rogue::CursorEditSpan{ 7ULL, 7ULL, 7ULL, 7ULL }
        },
        { 'i' });

    // Notify EraseBehind for span 1 (byte 6 = 'd') and span 0 (byte 1 = 'b')
    ws.notifyMultiCursorEraseBehind(1ULL, 6ULL, 1ULL);
    ws.notifyMultiCursorEraseBehind(0ULL, 1ULL, 1ULL);

    // Notify EraseAt for span 1 (byte 5 = '3') and span 0 (byte 1 = '1')
    ws.notifyMultiCursorEraseAt(1ULL, 5ULL, 1ULL);
    ws.notifyMultiCursorEraseAt(0ULL, 1ULL, 1ULL);

    buf.replaceText("a2\nc4\n");
    ASSERT_EQ(buf.m_data.toString(), "a2\nc4\n");
    win.m_cursorIndex = 1ULL;
    win.m_secondaryCursors[0].m_offset = 4ULL;

    EXPECT_EQ(ws.commitMultiCursorEditCapture(buf), 1U);

    // Single undo reverts the consolidated change and shifts multi-cursor offsets back cleanly
    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "ab12\ncd34\n");
    EXPECT_TRUE(win.hasMultipleCursors());
    EXPECT_LE(win.m_cursorIndex, buf.m_data.logicalSize());
    EXPECT_LE(win.m_secondaryCursors[0].m_offset, buf.m_data.logicalSize());

    // Single redo restores edited text
    EXPECT_TRUE(ws.redoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "a2\nc4\n");

    // Mode-aware reconcileCursors(): preserves overlapping cursor in Mode::MultiCursor, merges in Mode::Normal
    ASSERT_EQ(win.m_secondaryCursors.size(), 1ULL);
    win.m_secondaryCursors[0].m_offset = win.m_cursorIndex;
    user.m_mode = rogue::Mode::MultiCursor;
    ws.reconcileCursors();
    EXPECT_TRUE(win.m_isMultiCursorMode);
    EXPECT_EQ(win.m_secondaryCursors.size(), 1ULL);

    user.m_mode = rogue::Mode::Normal;
    ws.reconcileCursors();
    EXPECT_FALSE(win.m_isMultiCursorMode);
    EXPECT_TRUE(win.m_secondaryCursors.empty());
}

TEST(WorkspaceVisualModeTest, ReconcileCursorsSyncsVisualStateAndShiftsVisualAnchorsOnUndoRedo)
{
    auto noopJj = [](const std::filesystem::path&, const std::vector<std::string>&) -> rogue::JjCommandOutput
    {
        return rogue::JjCommandOutput{ 1, {} };
    };
    rogue::Workspace ws{ ".", noopJj };
    rogue::User user{};
    ws.attachUser(&user);

    rogue::Buffer& buf{ ws.createBuffer("[No Name]") };
    buf.replaceText("abcd\nefgh\n");
    rogue::Window& win1{ ws.getActiveWindow() };
    win1.setDocument(buf);
    ws.anchorBufferHistory(buf, false);

    rogue::Window* win2{ ws.splitActiveWindow(rogue::SplitDirection::Vertical, buf) };
    ASSERT_NE(win2, nullptr);

    // Active window (win2) enters Visual mode; win1 has stale visual flags -> reconcileCursors clears win1 only
    win1.m_isVisualMode = true;
    win1.m_isVisualLineMode = true;
    win2->enterVisualMode(true);
    win2->m_visualAnchor = 999ULL; // Out-of-bounds anchor should clamp
    user.m_mode = rogue::Mode::Visual;

    ws.reconcileCursors();
    EXPECT_FALSE(win1.m_isVisualMode);
    EXPECT_FALSE(win1.m_isVisualLineMode);
    EXPECT_TRUE(win2->m_isVisualMode);
    EXPECT_TRUE(win2->m_isVisualLineMode);
    EXPECT_EQ(win2->m_visualAnchor, buf.m_data.logicalSize());

    // Leaving Mode::Visual clears win2's visual flags on next reconcile
    user.m_mode = rogue::Mode::Normal;
    ws.reconcileCursors();
    EXPECT_FALSE(win2->m_isVisualMode);
    EXPECT_FALSE(win2->m_isVisualLineMode);

    // Multi-cursor undo/redo shifts both m_visualAnchor and secondary visual anchors
    win2->m_cursorIndex = 0ULL;
    win2->m_visualAnchor = 2ULL;
    ASSERT_TRUE(win2->addSecondaryCursor(5ULL, 0U));
    win2->m_secondaryCursors[0].m_visualAnchor = 7ULL;

    const std::string before{ buf.m_data.toString() };
    buf.replaceText("XXabcd\nefgh\n");
    ASSERT_TRUE(ws.commitBufferChange(buf, before, { 'i' }).has_value());
    win2->m_cursorIndex = 2ULL;
    win2->m_visualAnchor = 4ULL;
    win2->m_secondaryCursors[0].m_offset = 7ULL;
    win2->m_secondaryCursors[0].m_visualAnchor = 9ULL;

    EXPECT_TRUE(ws.undoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "abcd\nefgh\n");
    EXPECT_EQ(win2->m_visualAnchor, 2ULL);
    EXPECT_EQ(win2->m_secondaryCursors[0].m_visualAnchor, 7ULL);

    EXPECT_TRUE(ws.redoActiveBuffer());
    EXPECT_EQ(buf.m_data.toString(), "XXabcd\nefgh\n");
    EXPECT_EQ(win2->m_visualAnchor, 4ULL);
    EXPECT_EQ(win2->m_secondaryCursors[0].m_visualAnchor, 9ULL);
}

// -----------------------------------------------------------------------------
// 9. Agent Cooperative Edits, Confirmation State & Step Execution
// -----------------------------------------------------------------------------

TEST(WorkspaceTest, AgentStepOneEditAndConfirmationMetadataBranches)
{
    rogue::Workspace ws{ ".", makeNoopJjRunner() };
    rogue::Buffer& buf{ ws.createBuffer("agent_target.cpp") };
    buf.replaceText("hello world");
    buf.m_modified = false;

    rogue::Agent agent{};
    agent.m_id = 7U;
    agent.m_name = "refactor-bot";
    agent.m_roleName = "implementer";
    agent.m_systemPrompt = "Keep functions small.";
    agent.m_jjWorkspaceName = "agent-7-refactor-bot";

    EXPECT_FALSE(agent.hasPendingWork());
    EXPECT_FALSE(agent.hasPendingConfirmation());
    EXPECT_FALSE(agent.stepOneEdit());
    EXPECT_EQ(agent.m_state, rogue::AgentState::Idle);

    // Confirmation queue metadata
    agent.m_pendingConfirmations.push_back(rogue::AgentPendingAction{
        rogue::AgentPendingActionKind::FileWrite,
        "foo/bar.cpp",
        "",
        "",
        "int x = 1;\n",
        "Write foo/bar.cpp"
    });
    EXPECT_TRUE(agent.hasPendingConfirmation());

    // Queue edits: (1) null buffer (safe skip), (2) replace "world" -> "spectre", (3) delete "hello "
    agent.m_state = rogue::AgentState::Running;
    agent.m_pendingEdits.push_back(rogue::AgentEdit{ nullptr, 0ULL, 1ULL, "ignored" });
    agent.m_pendingEdits.push_back(rogue::AgentEdit{ &buf, 6ULL, 11ULL, "spectre" });
    agent.m_pendingEdits.push_back(rogue::AgentEdit{ &buf, 0ULL, 6ULL, "" });

    EXPECT_TRUE(agent.hasPendingWork());
    EXPECT_TRUE(agent.stepOneEdit()); // null buffer skipped, still has work
    EXPECT_EQ(agent.m_state, rogue::AgentState::Running);
    EXPECT_EQ(buf.m_data.toString(), "hello world");

    EXPECT_TRUE(agent.stepOneEdit()); // replace range
    EXPECT_EQ(buf.m_data.toString(), "hello spectre");
    EXPECT_TRUE(buf.m_modified);
    EXPECT_EQ(agent.m_state, rogue::AgentState::Running);

    EXPECT_TRUE(agent.stepOneEdit()); // delete-only range, queue empties -> Idle
    EXPECT_EQ(buf.m_data.toString(), "spectre");
    EXPECT_FALSE(agent.hasPendingWork());
    EXPECT_EQ(agent.m_state, rogue::AgentState::Idle);
}