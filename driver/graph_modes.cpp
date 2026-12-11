#include "driver/graph_modes.h"

#include <algorithm>
#include <array>

#include "document/appearance.h"
#include "view/menu_model.h"

namespace rogue
{
    void queueGraphRowsQuery(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        const Buffer* buf{ findWorkspaceBufferConst(ws, menu.m_targetBufferId) };
        ++menu.m_previewTicket;

        const bool isLocal{ menu.m_graphSurface.m_backend == GraphBackendKind::LocalHistory };
        std::string payload{
            isLocal
                ? (buf ? buf->m_data.toString() : std::string{})
                : menu.m_graphSurface.m_fileFilterQuery
        };

        outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::QueryGraphRows, .m_graphBackend = menu.m_graphSurface.m_backend, .m_menuGeneration = menu.m_generation, .m_ticket = menu.m_previewTicket, .m_workspaceId = ws.m_id, .m_bufferId = menu.m_targetBufferId, .m_filePath = buf ? buf->m_filePath : ws.m_activeDirectory, .m_payload = std::move(payload), .m_graphDiffView = menu.m_graphSurface.m_showDiffPreview });
    }

    void queueGraphPreviewQuery(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const GraphRow* cur{ menu.m_graphSurface.cursorRow() };
        if(!cur) return;

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Buffer* buf{ findWorkspaceBufferByPath(ws, cur->m_fileKey) };
        if(!buf) buf = findWorkspaceBufferConst(ws, menu.m_targetBufferId);

        ++menu.m_previewTicket;

        const bool isLocal{ menu.m_graphSurface.m_backend == GraphBackendKind::LocalHistory };
        std::string payload{
            isLocal
                ? (buf ? buf->m_data.toString() : std::string{})
                : cur->m_revisionId
        };

        outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::QueryGraphPreview, .m_graphBackend = menu.m_graphSurface.m_backend, .m_menuGeneration = menu.m_generation, .m_ticket = menu.m_previewTicket, .m_workspaceId = ws.m_id, .m_bufferId = menu.m_targetBufferId, .m_filePath = cur->m_fileKey, .m_payload = std::move(payload), .m_cursorNodeId = cur->m_nodeId, .m_graphDiffView = menu.m_graphSurface.m_showDiffPreview });
    }

    void queueGraphMutationOp(EditorState& state, OutboxSet& outboxes, const GraphOpKind op)
    {
        MenuRuntimeState& menu{ state.m_menu };
        if(menu.m_graphSurface.m_backend != GraphBackendKind::LocalHistory)
        {
            menu.m_graphSurface.m_statusMessage = "Mutation operations apply to local file history.";
            return;
        }

        const GraphRow* cur{ menu.m_graphSurface.cursorRow() };
        if(!cur) return;

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Buffer* buf{ findWorkspaceBufferByPath(ws, cur->m_fileKey) };
        if(!buf) buf = findWorkspaceBufferConst(ws, menu.m_targetBufferId);

        outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::ExecuteGraphOp, .m_graphBackend = GraphBackendKind::LocalHistory, .m_graphOp = op, .m_menuGeneration = menu.m_generation, .m_workspaceId = ws.m_id, .m_bufferId = buf ? buf->m_id : menu.m_targetBufferId, .m_filePath = cur->m_fileKey, .m_payload = buf ? buf->m_data.toString() : std::string{}, .m_cursorNodeId = cur->m_nodeId, .m_anchorA = menu.m_graphSurface.m_anchorA, .m_anchorB = menu.m_graphSurface.m_anchorB, .m_hasAnchorA = menu.m_graphSurface.m_hasAnchorA, .m_hasAnchorB = menu.m_graphSurface.m_hasAnchorB, .m_graphDiffView = menu.m_graphSurface.m_showDiffPreview, .m_selectedNodeIds = menu.m_graphSurface.collectSelectedNodeIdsForCurrentFile() });
    }

    StepOutcome openHistoryGraphMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const Workspace& ws{ state.m_workspaces.m_workspaces[wsIdx] };

        BufferId activeBufId{ ws.m_helpBufferId };
        std::string initialFileKey{};
        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                activeBufId = w.m_bufferId;
                break;
            }
        }
        for (const Buffer& b : ws.m_buffers)
        {
            if(b.m_id == activeBufId)
            {
                initialFileKey = b.m_filePath;
                break;
            }
        }

        ++menu.m_generation;
        ++menu.m_queryRevision;
        menu.m_surface.reset();
        menu.m_graphSurface.reset();

        menu.m_previewScratch.clear();

        menu.m_returnEditorMode = returnMode;
        menu.m_inputMode = &kGraphFilterMode;
        menu.m_listMode = &kGraphListMode;
        menu.m_targetBufferId = activeBufId;

        menu.m_graphSurface.m_visible = true;
        menu.m_graphSurface.m_backend = GraphBackendKind::LocalHistory;
        menu.m_graphSurface.m_title = "History Tree";
        menu.m_graphSurface.m_fileKey = std::move(initialFileKey);

        menu.m_graphSurface.m_previewBuffer = &menu.m_previewScratch;

        queueGraphRowsQuery(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kGraphListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openJjLogMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const std::string repoDir{ state.m_workspaces.m_workspaces[wsIdx].m_resolvedDirectory };

        ++menu.m_generation;
        menu.m_surface.reset();
        menu.m_graphSurface.reset();
        menu.m_previewScratch.clear();

        menu.m_returnEditorMode = returnMode;
        menu.m_inputMode = &kGraphFilterMode;
        menu.m_listMode = &kGraphListMode;
        menu.m_targetBufferId = kInvalidId;

        menu.m_graphSurface.m_visible = true;
        menu.m_graphSurface.m_backend = GraphBackendKind::JujutsuLog;
        menu.m_graphSurface.m_title = "jj log: " + repoDir;
        menu.m_graphSurface.m_previewBuffer = &menu.m_previewScratch;

        queueGraphRowsQuery(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kGraphListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openJjDiffMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_generation;
        menu.m_surface.reset();
        menu.m_graphSurface.reset();

        menu.m_previewScratch.clear();

        menu.m_returnEditorMode = returnMode;
        menu.m_inputMode = &kGraphFilterMode;
        menu.m_listMode = &kGraphListMode;
        menu.m_targetBufferId = kInvalidId;

        menu.m_graphSurface.m_visible = true;
        menu.m_graphSurface.m_backend = GraphBackendKind::JujutsuDiff;
        menu.m_graphSurface.m_title = "jj diff (@)";
        menu.m_graphSurface.m_statusMessage = "Showing working-copy diff against jj parent commit.";

        menu.m_graphSurface.m_previewBuffer = &menu.m_previewScratch;

        queueGraphRowsQuery(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kGraphListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphNoop(EditorState&, OutboxSet&, const CommandArgs&)
    {
        return StepOutcome{};
    }

    StepOutcome stepGraphClose(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        const Mode* back{ state.m_menu.m_returnEditorMode };
        ++state.m_menu.m_generation;
        state.m_menu.m_graphSurface.reset();
        state.m_menu.m_surface.reset();

        state.m_menu.m_previewScratch.clear();
        return StepOutcome{ .m_hotSwapMode = back, .m_damage = DamageFull, .m_quit = false };
    }

    StepOutcome stepGraphEnterFilterMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.m_focusInPreview = false;
        state.m_menu.m_graphSurface.m_showFilterCaret = true;
        return StepOutcome{ .m_hotSwapMode = &kGraphFilterMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphExitFilterMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.m_showFilterCaret = false;
        return StepOutcome{ .m_hotSwapMode = &kGraphListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphEnterPreviewMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        if(!state.m_menu.m_graphSurface.canFocusPreview()) return StepOutcome{};

        state.m_menu.m_graphSurface.m_focusInPreview = true;
        return StepOutcome{ .m_hotSwapMode = &kGraphPreviewMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphExitPreviewMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        GraphMenuModel& g{ state.m_menu.m_graphSurface };
        g.m_focusInPreview = false;
        const Mode* target{ g.m_showFilterCaret ? &kGraphFilterMode : &kGraphListMode };
        return StepOutcome{ .m_hotSwapMode = target, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphFilterAppendChar(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        if(!appendCodepointUtf8(state.m_menu.m_graphSurface.m_fileFilterQuery, args.m_char))
        {
            return StepOutcome{};
        }

        state.m_menu.m_graphSurface.m_cursor = 0ULL;
        state.m_menu.m_graphSurface.m_scrollRowIndex = 0ULL;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphFilterBackspace(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        if(!popLastCodepointUtf8(state.m_menu.m_graphSurface.m_fileFilterQuery))
        {
            return StepOutcome{};
        }

        state.m_menu.m_graphSurface.m_cursor = 0ULL;
        state.m_menu.m_graphSurface.m_scrollRowIndex = 0ULL;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphQueryRows(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        queueGraphRowsQuery(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphQueryPreview(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        queueGraphPreviewQuery(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphMoveDown(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int64_t step{ static_cast<int64_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_graphSurface.moveCursorBy(step);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphMoveUp(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int64_t step{ static_cast<int64_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_graphSurface.moveCursorBy(-step);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphMoveTop(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.m_cursor = 0ULL;
        state.m_menu.m_graphSurface.clampCursor();
        state.m_menu.m_graphSurface.resetPreviewScroll();
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphMoveBottom(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        GraphMenuModel& g{ state.m_menu.m_graphSurface };
        if(!g.m_rows.empty())
        {
            g.m_cursor = g.m_rows.size() - 1ULL;
            g.clampCursor();
            g.resetPreviewScroll();
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphToggleMark(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.toggleCursorMark();
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphClearMarksAndPins(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.clearMarksAndPins();
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPinA(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.pinAnchorA();
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPinB(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.pinAnchorB();
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphToggleDiffPreview(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.m_showDiffPreview = !state.m_menu.m_graphSurface.m_showDiffPreview;
        state.m_menu.m_graphSurface.resetPreviewScroll();
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphRewind(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        queueGraphMutationOp(state, outboxes, GraphOpKind::Rewind);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphReplay(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        queueGraphMutationOp(state, outboxes, GraphOpKind::Replay);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphMerge(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        queueGraphMutationOp(state, outboxes, GraphOpKind::Merge);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphSplit(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        queueGraphMutationOp(state, outboxes, GraphOpKind::Split);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPreviewScrollDown(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_graphSurface.scrollPreviewVertical(delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPreviewScrollUp(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_graphSurface.scrollPreviewVertical(-delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPreviewScrollRight(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count) * 4U) };
        state.m_menu.m_graphSurface.scrollPreviewHorizontal(delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPreviewScrollLeft(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count) * 4U) };
        state.m_menu.m_graphSurface.scrollPreviewHorizontal(-delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPreviewScrollTop(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.m_previewScrollManual = true;
        state.m_menu.m_graphSurface.m_previewScrollOffset = 0U;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepGraphPreviewScrollBottom(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_graphSurface.scrollPreviewVertical(1000000);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    // =========================================================================
    // Isolated Graph Mode Recipes & Chord Tables
    // =========================================================================

    static constexpr std::array<StepFn, 1> kGrNoop{{ &stepGraphNoop }};
    static constexpr std::array<StepFn, 1> kGrClose{{ &stepGraphClose }};
    static constexpr std::array<StepFn, 1> kGrToFilter{{ &stepGraphEnterFilterMode }};
    static constexpr std::array<StepFn, 1> kGrExitFilter{{ &stepGraphExitFilterMode }};

    static constexpr std::array<StepFn, 1> kGrToPreview{{ &stepGraphEnterPreviewMode }};
    static constexpr std::array<StepFn, 1> kGrExitPreview{{ &stepGraphExitPreviewMode }};

    static constexpr std::array<StepFn, 2> kGrFilterType{{ &stepGraphFilterAppendChar, &stepGraphQueryRows }};
    static constexpr std::array<StepFn, 2> kGrFilterBack{{ &stepGraphFilterBackspace, &stepGraphQueryRows }};

    static constexpr std::array<StepFn, 2> kGrDown{{ &stepGraphMoveDown, &stepGraphQueryPreview }};
    static constexpr std::array<StepFn, 2> kGrUp{{ &stepGraphMoveUp, &stepGraphQueryPreview }};
    static constexpr std::array<StepFn, 2> kGrTop{{ &stepGraphMoveTop, &stepGraphQueryPreview }};
    static constexpr std::array<StepFn, 2> kGrBottom{{ &stepGraphMoveBottom, &stepGraphQueryPreview }};

    static constexpr std::array<StepFn, 1> kGrToggleMark{{ &stepGraphToggleMark }};
    static constexpr std::array<StepFn, 1> kGrClearMarks{{ &stepGraphClearMarksAndPins }};
    static constexpr std::array<StepFn, 1> kGrPinA{{ &stepGraphPinA }};
    static constexpr std::array<StepFn, 1> kGrPinB{{ &stepGraphPinB }};

    static constexpr std::array<StepFn, 2> kGrToggleDiff{{ &stepGraphToggleDiffPreview, &stepGraphQueryPreview }};

    static constexpr std::array<StepFn, 1> kGrRewind{{ &stepGraphRewind }};
    static constexpr std::array<StepFn, 1> kGrReplay{{ &stepGraphReplay }};
    static constexpr std::array<StepFn, 1> kGrMerge{{ &stepGraphMerge }};
    static constexpr std::array<StepFn, 1> kGrSplit{{ &stepGraphSplit }};

    static constexpr std::array<StepFn, 1> kGrPrevDown{{ &stepGraphPreviewScrollDown }};
    static constexpr std::array<StepFn, 1> kGrPrevUp{{ &stepGraphPreviewScrollUp }};
    static constexpr std::array<StepFn, 1> kGrPrevRight{{ &stepGraphPreviewScrollRight }};
    static constexpr std::array<StepFn, 1> kGrPrevLeft{{ &stepGraphPreviewScrollLeft }};

    static constexpr std::array<StepFn, 1> kGrPrevTop{{ &stepGraphPreviewScrollTop }};
    static constexpr std::array<StepFn, 1> kGrPrevBottom{{ &stepGraphPreviewScrollBottom }};

    static constexpr std::array<KeyEntry, 1> kGrGlobalSub{{ { U'q', kGrClose } }};
    static constexpr std::array<PrefixEntry, 1> kGrSpaceSub{{ { U';', kGrGlobalSub } }};
    static constexpr std::array<KeyEntry, 1> kGrSpaceDirect{{ { KeyEscape, kGrNoop } }};
    static constexpr std::array<PrefixEntry, 1> kGrPrefixes{{ { U' ', kGrSpaceDirect } }};

    // 1. Graph DAG List Mode (# + j|k count movement, x/X marks, a/b pins, v diff, r/m/s ops)
    static constexpr std::array<KeyEntry, 23> kGraphListDirect{{
        { KeyEscape,         kGrClose },
        { U'q',              kGrClose },
        { KeyEnter,          kGrRewind },
        { U'j',              kGrDown },
        { U'k',              kGrUp },
        { KeyDown,           kGrDown },
        { KeyUp,             kGrUp },
        { U'j' | KeyModCtrl, kGrDown },
        { KeyLineFeed,       kGrDown },
        { U'k' | KeyModCtrl, kGrUp },
        { U'g',              kGrTop },
        { U'G',              kGrBottom },
        { U'x',              kGrToggleMark },
        { U'X',              kGrClearMarks },
        { U'a',              kGrPinA },
        { U'b',              kGrPinB },
        { U'v',              kGrToggleDiff },
        { U'r',              kGrReplay },
        { U'm',              kGrMerge },
        { U's',              kGrSplit },
        { U'i',              kGrToFilter },
        { U'/',              kGrToFilter },
        { U'l' | KeyModCtrl, kGrToPreview },
    }};

    const Mode kGraphListMode{
        .m_name = "GRAPH-NORMAL",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kGraphListDirect,
            .m_prefixes = kGrPrefixes,
            .m_subPrefixes = kGrSpaceSub
        }
    };

    // 2. Graph Filter Input Mode
    static constexpr std::array<KeyEntry, 4> kGraphFilterDirect{{
        { KeyEscape,         kGrExitFilter },
        { KeyEnter,          kGrExitFilter },
        { KeyBackspace,      kGrFilterBack },
        { U'l' | KeyModCtrl, kGrToPreview },
    }};

    const Mode kGraphFilterMode{
        .m_name = "GRAPH-FILTER",
        .m_cursorStyle = 1U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeDirectStream,
        .m_map = ChordMap{
            .m_onUnmappedPrintable = kGrFilterType,
            .m_direct = kGraphFilterDirect
        }
    };

    // 3. Graph Preview Scroll Mode
    static constexpr std::array<KeyEntry, 16> kGraphPreviewDirect{{
        { KeyEscape,         kGrExitPreview },
        { U'h' | KeyModCtrl, kGrExitPreview },
        { U'h' | KeyModAlt,  kGrExitPreview },
        { U'j',              kGrPrevDown },
        { U'k',              kGrPrevUp },
        { U'l',              kGrPrevRight },
        { U'h',              kGrPrevLeft },
        { KeyDown,           kGrPrevDown },
        { KeyUp,             kGrPrevUp },
        { KeyRight,          kGrPrevRight },
        { KeyLeft,           kGrPrevLeft },
        { U'j' | KeyModCtrl, kGrPrevDown },
        { KeyLineFeed,       kGrPrevDown },
        { U'k' | KeyModCtrl, kGrPrevUp },
        { U'g',              kGrPrevTop },
        { U'G',              kGrPrevBottom },
    }};

    const Mode kGraphPreviewMode{
        .m_name = "GRAPH-PREVIEW",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kGraphPreviewDirect,
            .m_prefixes = kGrPrefixes,
            .m_subPrefixes = kGrSpaceSub
        }
    };
}