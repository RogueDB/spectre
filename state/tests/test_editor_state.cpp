#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "platform/terminal.h"
#include "protocol/types.h"
#include "state/editor_state.h"

namespace rogue
{
    namespace
    {
        AsyncMenuRow makeMenuRow(
            std::string label,
            std::string detail,
            std::string targetPath,
            const size_t line,
            const size_t byteOffset,
            const size_t matchLength,
            const bool checked = true,
            const bool isDir = false,
            const bool isDisabled = false)
        {
            AsyncMenuRow row{};
            row.m_label = std::move(label);
            row.m_detail = std::move(detail);
            row.m_targetPath = std::move(targetPath);

            row.m_targetLine = line;
            row.m_targetByteOffset = byteOffset;
            row.m_matchLength = matchLength;
            row.m_checked = checked;

            row.m_isDirectory = isDir;
            row.m_isDisabled = isDisabled;
            return row;
        }
    }

    // =========================================================================
    // 1. InsertCaptureSession, OutboxSet & InboxSet
    // =========================================================================

    TEST(EditorStateTest, InsertCaptureSessionResetAndOutboxClear)
    {
        InsertCaptureSession session{};
        session.m_active = true;
        session.m_workspaceId = 7U;
        session.m_bufferId = 42U;

        session.m_modeTag = 'a';
        session.m_cursorBefore = 128ULL;
        session.m_deltas.push_back(UndoSpanDelta{ 10ULL, "old", "new" });

        session.reset();
        EXPECT_FALSE(session.m_active);
        EXPECT_EQ(session.m_workspaceId, kInvalidId);
        EXPECT_EQ(session.m_bufferId, kInvalidId);

        EXPECT_EQ(session.m_modeTag, 'i');
        EXPECT_EQ(session.m_cursorBefore, 0ULL);
        EXPECT_TRUE(session.m_deltas.empty());

        OutboxSet outboxes{};
        outboxes.clear();
        EXPECT_TRUE(outboxes.m_search.empty());
        EXPECT_TRUE(outboxes.m_storage.empty());

        EXPECT_TRUE(outboxes.m_analysis.empty());
        EXPECT_TRUE(outboxes.m_ai.empty());

        outboxes.m_search.push_back(SearchRequest{});
        outboxes.m_storage.push_back(StorageRequest{});
        outboxes.m_analysis.push_back(AnalysisRequest{});
        outboxes.m_ai.push_back(AiRequest{});

        outboxes.clear();
        EXPECT_TRUE(outboxes.m_search.empty());
        EXPECT_TRUE(outboxes.m_storage.empty());
        EXPECT_TRUE(outboxes.m_analysis.empty());

        EXPECT_TRUE(outboxes.m_ai.empty());
    }

    TEST(EditorStateTest, InboxSetPushDrainAndConcurrency)
    {
        InboxSet inboxes{};
        WakeSignal wake{};

        std::vector<SearchCompletion> outSearch{};
        std::vector<StorageCompletion> outStorage{};
        std::vector<AnalysisCompletion> outAnalysis{};
        std::vector<AiCompletion> outAi{};

        // Empty drain leaves outputs empty
        inboxes.drainAll(outSearch, outStorage, outAnalysis, outAi);
        EXPECT_TRUE(outSearch.empty());
        EXPECT_TRUE(outStorage.empty());
        EXPECT_TRUE(outAnalysis.empty());

        EXPECT_TRUE(outAi.empty());

        // Single push per channel wakes signal and drains cleanly
        SearchCompletion sc{};
        sc.m_menuGeneration = 1ULL;
        inboxes.pushSearch(sc, wake);

        StorageCompletion st{};
        st.m_ticket = 2ULL;
        inboxes.pushStorage(st, wake);

        AnalysisCompletion an{};
        an.m_revision = 3ULL;
        inboxes.pushAnalysis(an, wake);

        AiCompletion ai{};
        ai.m_text = "hello";
        inboxes.pushAi(ai, wake);

        const uint8_t wakeReason{ waitForTerminalOrWake(wake) };
        EXPECT_NE(wakeReason & WakeAsync, 0U);

        inboxes.drainAll(outSearch, outStorage, outAnalysis, outAi);
        ASSERT_EQ(outSearch.size(), 1ULL);
        ASSERT_EQ(outStorage.size(), 1ULL);
        ASSERT_EQ(outAnalysis.size(), 1ULL);

        ASSERT_EQ(outAi.size(), 1ULL);
        EXPECT_EQ(outSearch[0].m_menuGeneration, 1ULL);
        EXPECT_EQ(outStorage[0].m_ticket, 2ULL);
        EXPECT_EQ(outAnalysis[0].m_revision, 3ULL);

        EXPECT_EQ(outAi[0].m_text, "hello");

        // Second drain is empty
        outSearch.clear();
        outStorage.clear();
        outAnalysis.clear();
        outAi.clear();

        inboxes.drainAll(outSearch, outStorage, outAnalysis, outAi);
        EXPECT_TRUE(outSearch.empty());
        EXPECT_TRUE(outStorage.empty());
        EXPECT_TRUE(outAnalysis.empty());

        EXPECT_TRUE(outAi.empty());

        // Multi-threaded concurrent pushes across all 4 channels
        constexpr size_t kPerThread{ 32ULL };
        std::thread t1{ [&]()
        {
            for(size_t i{ 0ULL }; i < kPerThread; ++i) inboxes.pushSearch(SearchCompletion{}, wake);
        } };

        std::thread t2{ [&]()
        {
            for(size_t i{ 0ULL }; i < kPerThread; ++i) inboxes.pushStorage(StorageCompletion{}, wake);
        } };

        std::thread t3{ [&]()
        {
            for(size_t i{ 0ULL }; i < kPerThread; ++i) inboxes.pushAnalysis(AnalysisCompletion{}, wake);
        } };

        std::thread t4{ [&]()
        {
            for(size_t i{ 0ULL }; i < kPerThread; ++i) inboxes.pushAi(AiCompletion{}, wake);
        } };

        t1.join();

        t2.join();
        t3.join();
        t4.join();

        inboxes.drainAll(outSearch, outStorage, outAnalysis, outAi);
        EXPECT_EQ(outSearch.size(), kPerThread);
        EXPECT_EQ(outStorage.size(), kPerThread);
        EXPECT_EQ(outAnalysis.size(), kPerThread);

        EXPECT_EQ(outAi.size(), kPerThread);
        wake.clear();
    }

    // =========================================================================
    // 2. Undo Timelines & Macro Indicator Sync
    // =========================================================================

    TEST(EditorStateTest, GetOrCreateUndoTimelineMinMaxAndUniqueness)
    {
        EditorState state{};
        constexpr uint32_t kMaxId{ std::numeric_limits<uint32_t>::max() };

        // Invalid IDs (0, 0)
        BufferUndoTimeline& tInvalid{ getOrCreateUndoTimeline(state, kInvalidId, kInvalidId) };
        EXPECT_EQ(tInvalid.m_workspaceId, kInvalidId);
        EXPECT_EQ(tInvalid.m_bufferId, kInvalidId);
        EXPECT_EQ(state.m_undoTimelines.size(), 1ULL);

        // Distinct (wsId, bufId) pairs create separate timelines
        BufferUndoTimeline& t11{ getOrCreateUndoTimeline(state, 1U, 1U) };
        t11.m_undoStack.push_back(UndoCommitRecord{ 0ULL, 5ULL, {} });

        BufferUndoTimeline& t12{ getOrCreateUndoTimeline(state, 1U, 2U) };
        BufferUndoTimeline& t21{ getOrCreateUndoTimeline(state, 2U, 1U) };
        BufferUndoTimeline& tMax{ getOrCreateUndoTimeline(state, kMaxId, kMaxId) };

        EXPECT_EQ(t12.m_workspaceId, 1U);
        EXPECT_EQ(t12.m_bufferId, 2U);
        EXPECT_EQ(t21.m_workspaceId, 2U);
        EXPECT_EQ(t21.m_bufferId, 1U);

        EXPECT_EQ(tMax.m_workspaceId, kMaxId);
        EXPECT_EQ(tMax.m_bufferId, kMaxId);
        EXPECT_EQ(state.m_undoTimelines.size(), 5ULL);

        // Existing lookup returns the same timeline with preserved stack
        BufferUndoTimeline& t11Again{ getOrCreateUndoTimeline(state, 1U, 1U) };
        EXPECT_EQ(t11Again.m_undoStack.size(), 1ULL);
        EXPECT_EQ(t11Again.m_undoStack[0].m_cursorAfter, 5ULL);
        EXPECT_EQ(state.m_undoTimelines.size(), 5ULL);
    }

    TEST(EditorStateTest, SyncMacroIndicatorToWindowsBranches)
    {
        EditorState state{};

        // No workspaces / not recording
        state.m_isRecordingMacro = false;
        state.m_activeMacroSlot = 0U;
        syncMacroIndicatorToWindows(state);

        // Recording with min slot, max valid slot, and out-of-range slot
        state.m_isRecordingMacro = true;
        state.m_activeMacroSlot = 0U;
        syncMacroIndicatorToWindows(state);

        state.m_activeMacroSlot = static_cast<uint32_t>(EditorState::kMacroSlotCount - 1ULL);
        syncMacroIndicatorToWindows(state);

        state.m_activeMacroSlot = std::numeric_limits<uint32_t>::max();
        syncMacroIndicatorToWindows(state);
    }

    // =========================================================================
    // 3. Menu & Replace Option Population
    // =========================================================================

    TEST(EditorStateTest, PopulateMenuAndReplaceOptionsFromAsyncRows)
    {
        MenuModel surface{};

        // Empty spans
        populateMenuOptionsFromAsyncRows(surface, {});
        populateReplaceOptionsFromAsyncRows(surface, {});

        // Valid mixed rows (file, directory, disabled, checked/unchecked)
        const std::array<AsyncMenuRow, 3> rows{{
            makeMenuRow("src/main.cpp", "line 10", "src/main.cpp", 10ULL, 120ULL, 4ULL, true, false, false),
            makeMenuRow("src/dir/", "dir", "src/dir", 0ULL, 0ULL, 0ULL, false, true, false),
            makeMenuRow("disabled", "note", "", 0ULL, 0ULL, 0ULL, false, false, true)
        }};

        populateMenuOptionsFromAsyncRows(surface, rows);
        populateReplaceOptionsFromAsyncRows(surface, rows);

        // Clearing back to empty
        populateMenuOptionsFromAsyncRows(surface, {});
        populateReplaceOptionsFromAsyncRows(surface, {});
    }

    // =========================================================================
    // 4. Async Inbox Application (Empty, Stale & Valid Branches)
    // =========================================================================

    TEST(EditorStateTest, ApplyAsyncInboxUpdatesEmptyStaleAndValid)
    {
        EditorState state{};
        InboxSet inboxes{};
        OutboxSet outboxes{};
        WakeSignal wake{};

        // 1) Empty inboxes -> DamageNone
        EXPECT_EQ(applyAsyncInboxUpdates(state, inboxes, outboxes), DamageNone);

        state.m_menu.m_generation = 10ULL;
        state.m_menu.m_queryRevision = 5ULL;
        state.m_menu.m_previewTicket = 7ULL;

        // 2) Hidden menu (m_visible == false) drops incoming SearchCompletion
        {
            state.m_menu.m_surface.m_visible = false;
            SearchCompletion hiddenSearch{};
            hiddenSearch.m_kind = SearchRequestKind::ListWorkspaceFiles;
            hiddenSearch.m_menuGeneration = 10ULL;

            hiddenSearch.m_queryRevision = 5ULL;
            hiddenSearch.m_discoveredFiles = { "hidden.cpp" };
            inboxes.pushSearch(hiddenSearch, wake);

            EXPECT_EQ(applyAsyncInboxUpdates(state, inboxes, outboxes), DamageNone);
            EXPECT_TRUE(state.m_menu.m_cachedFiles.empty());
        }

        // Open menu & graph surfaces for active-path tests
        state.m_menu.m_surface.m_visible = true;
        state.m_menu.m_graphSurface.m_visible = true;

        // 3) Stale SearchCompletion (wrong generation) is ignored even when visible
        {
            SearchCompletion staleSearch{};
            staleSearch.m_kind = SearchRequestKind::ListWorkspaceFiles;
            staleSearch.m_menuGeneration = 9ULL;
            staleSearch.m_queryRevision = 5ULL;

            staleSearch.m_discoveredFiles = { "stale.cpp" };
            inboxes.pushSearch(staleSearch, wake);

            EXPECT_EQ(applyAsyncInboxUpdates(state, inboxes, outboxes), DamageNone);
            EXPECT_TRUE(state.m_menu.m_cachedFiles.empty());
        }

        // 4) Matching SearchCompletion updates cached files & menu options
        {
            SearchCompletion freshSearch{};
            freshSearch.m_kind = SearchRequestKind::ListWorkspaceFiles;
            freshSearch.m_menuGeneration = 10ULL;
            freshSearch.m_queryRevision = 5ULL;

            freshSearch.m_discoveredFiles = { "src/a.cpp", "src/b.cpp" };
            freshSearch.m_rows = {
                makeMenuRow("src/a.cpp", "", "src/a.cpp", 0ULL, 0ULL, 0ULL)
            };

            inboxes.pushSearch(freshSearch, wake);

            const uint32_t dmg{ applyAsyncInboxUpdates(state, inboxes, outboxes) };
            EXPECT_NE(dmg & DamageMenu, 0U);
            EXPECT_EQ(state.m_menu.m_cachedFiles.size(), 2ULL);
            EXPECT_EQ(state.m_menu.m_surface.m_options.size(), 1ULL);
        }

        // 5) Replace list SearchCompletion branch
        {
            SearchCompletion replaceSearch{};
            replaceSearch.m_kind = SearchRequestKind::ScanReplaceFiles;
            replaceSearch.m_menuGeneration = 10ULL;
            replaceSearch.m_queryRevision = 5ULL;

            replaceSearch.m_isReplaceList = true;
            replaceSearch.m_rows = {
                makeMenuRow("src/a.cpp:1", "foo", "src/a.cpp", 1ULL, 0ULL, 3ULL, true)
            };

            inboxes.pushSearch(replaceSearch, wake);

            const uint32_t dmg{ applyAsyncInboxUpdates(state, inboxes, outboxes) };
            EXPECT_NE(dmg & DamageMenu, 0U);
            EXPECT_EQ(state.m_menu.m_surface.m_replaceMatches.size(), 1ULL);
        }

        // 6) StorageCompletion: LoadPreviewFile (stale ticket vs matching ticket)
        {
            StorageCompletion stalePrev{};
            stalePrev.m_kind = StorageRequestKind::LoadPreviewFile;
            stalePrev.m_menuGeneration = 10ULL;
            stalePrev.m_ticket = 6ULL;

            stalePrev.m_text = "stale preview";
            inboxes.pushStorage(stalePrev, wake);
            EXPECT_EQ(applyAsyncInboxUpdates(state, inboxes, outboxes), DamageNone);

            StorageCompletion freshPrev{};
            freshPrev.m_kind = StorageRequestKind::LoadPreviewFile;
            freshPrev.m_menuGeneration = 10ULL;
            freshPrev.m_ticket = 7ULL;

            freshPrev.m_ok = true;
            freshPrev.m_filePath = "src/main.cpp";
            freshPrev.m_text = "int main() { return 0; }\n";
            inboxes.pushStorage(freshPrev, wake);

            const uint32_t dmg{ applyAsyncInboxUpdates(state, inboxes, outboxes) };
            EXPECT_NE(dmg & DamageMenu, 0U);
            EXPECT_EQ(state.m_menu.m_surface.m_previewBuffer, &state.m_menu.m_previewScratch);
        }

        // 7) StorageCompletion: QueryGraphRows
        {
            StorageCompletion graphRows{};
            graphRows.m_kind = StorageRequestKind::QueryGraphRows;
            graphRows.m_menuGeneration = 10ULL;
            graphRows.m_ok = true;

            AsyncGraphRow r{};
            r.m_nodeId = 1ULL;
            r.m_isRoot = true;
            r.m_isCurrent = true;

            r.m_summary = "root";
            graphRows.m_graphRows.push_back(r);
            graphRows.m_hasPreferredCursor = true;
            graphRows.m_preferredCursorIndex = 0ULL;

            inboxes.pushStorage(graphRows, wake);

            const uint32_t dmg{ applyAsyncInboxUpdates(state, inboxes, outboxes) };
            EXPECT_NE(dmg & DamageMenu, 0U);
            EXPECT_EQ(state.m_menu.m_graphSurface.m_previewBuffer, &state.m_menu.m_previewScratch);
        }

        // 8) AnalysisCompletion: QueryAnalysisMenuRows
        {
            AnalysisCompletion menuAn{};
            menuAn.m_kind = AnalysisRequestKind::QueryAnalysisMenuRows;
            menuAn.m_menuGeneration = 10ULL;
            menuAn.m_queryRevision = 5ULL;

            menuAn.m_rows = { makeMenuRow("Metric", "0%", "", 0ULL, 0ULL, 0ULL) };
            inboxes.pushAnalysis(menuAn, wake);

            const uint32_t dmg{ applyAsyncInboxUpdates(state, inboxes, outboxes) };
            EXPECT_NE(dmg & DamageMenu, 0U);
        }

        // 9) AiCompletion: ReloadConfig updates m_aiConfig.m_engineReady & m_roleNames
        {
            AiCompletion aiCfg{};
            aiCfg.m_kind = AiRequestKind::ReloadConfig;
            aiCfg.m_engineReady = true;
            aiCfg.m_roleNames = { "architect", "reviewer" };

            inboxes.pushAi(aiCfg, wake);

            (void)applyAsyncInboxUpdates(state, inboxes, outboxes);
            EXPECT_TRUE(state.m_aiConfig.m_engineReady);
            ASSERT_EQ(state.m_aiConfig.m_roleNames.size(), 2ULL);
            EXPECT_EQ(state.m_aiConfig.m_roleNames[0], "architect");
        }

        wake.clear();
    }

    // =========================================================================
    // 5. Live Terminal Sessions & Completion Requests
    // =========================================================================

    TEST(EditorStateTest, FindSyncAndDrainLiveTerminalSessions)
    {
        EditorState state{};

        // Empty list -> nullptr and DamageNone
        EXPECT_EQ(findTerminalSession(state, kInvalidId, kInvalidId), nullptr);
        EXPECT_EQ(findTerminalSession(state, 1U, 1U), nullptr);
        EXPECT_EQ(drainLiveTerminalSessions(state, false), DamageNone);
        EXPECT_EQ(drainLiveTerminalSessions(state, true), DamageNone);

        // Add two inactive terminal sessions
        state.m_terminals.emplace_back();
        state.m_terminals.back().m_workspaceId = 1U;
        state.m_terminals.back().m_bufferId = 10U;

        state.m_terminals.emplace_back();
        state.m_terminals.back().m_workspaceId = 2U;
        state.m_terminals.back().m_bufferId = 20U;

        EXPECT_EQ(findTerminalSession(state, 1U, 20U), nullptr);
        EXPECT_EQ(findTerminalSession(state, 2U, 10U), nullptr);
        EXPECT_EQ(findTerminalSession(state, 1U, 10U), &state.m_terminals[0]);
        EXPECT_EQ(findTerminalSession(state, 2U, 20U), &state.m_terminals[1]);

        // Syncing a session whose workspace/buffer doesn't exist is a safe no-op
        syncTerminalSessionToBuffer(state, state.m_terminals[0], false);
        syncTerminalSessionToBuffer(state, state.m_terminals[0], true);

        // Draining inactive sessions returns cleanly without blocking
        (void)drainLiveTerminalSessions(state, false);
        (void)drainLiveTerminalSessions(state, true);
    }

    TEST(EditorStateTest, QueueCompletionRequestNoActiveWorkspace)
    {
        EditorState state{};
        OutboxSet outboxes{};

        // With no active workspace/buffer, queueing a completion request is a safe no-op
        queueCompletionRequest(state, outboxes);
        EXPECT_TRUE(outboxes.m_analysis.empty());
    }
}