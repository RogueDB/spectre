#include "state/editor_state.h"

#include <algorithm>
#include <utility>

namespace rogue
{
    void OutboxSet::clear() noexcept
    {
        m_search.clear();
        m_storage.clear();
        m_analysis.clear();
        m_ai.clear();
    }

    void InboxSet::pushSearch(SearchCompletion msg, WakeSignal& wake)
    {
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            m_search.push_back(std::move(msg));
        }

        wake.notify();
    }

    void InboxSet::pushStorage(StorageCompletion msg, WakeSignal& wake)
    {
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            m_storage.push_back(std::move(msg));
        }

        wake.notify();
    }

    void InboxSet::pushAnalysis(AnalysisCompletion msg, WakeSignal& wake)
    {
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            m_analysis.push_back(std::move(msg));
        }

        wake.notify();
    }

    void InboxSet::pushAi(AiCompletion msg, WakeSignal& wake)
    {
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            m_ai.push_back(std::move(msg));
        }

        wake.notify();
    }

    void InboxSet::drainAll(
        std::vector<SearchCompletion>& outSearch,
        std::vector<StorageCompletion>& outStorage,
        std::vector<AnalysisCompletion>& outAnalysis,
        std::vector<AiCompletion>& outAi)
    {
        outSearch.clear();
        outStorage.clear();
        outAnalysis.clear();
        outAi.clear();

        std::lock_guard<std::mutex> lock{ m_mutex };
        outSearch.swap(m_search);
        outStorage.swap(m_storage);
        outAnalysis.swap(m_analysis);

        outAi.swap(m_ai);
    }

    BufferUndoTimeline& getOrCreateUndoTimeline(EditorState& state, const WorkspaceId wsId, const BufferId bufId)
    {
        for (BufferUndoTimeline& tl : state.m_undoTimelines)
        {
            if(tl.m_workspaceId == wsId && tl.m_bufferId == bufId)
            {
                return tl;
            }
        }
        BufferUndoTimeline& created{ state.m_undoTimelines.emplace_back() };

        created.m_workspaceId = wsId;
        created.m_bufferId = bufId;
        return created;
    }

    void syncMacroIndicatorToWindows(EditorState& state) noexcept
    {
        for (Workspace& ws : state.m_workspaces.m_workspaces)
        {
            for (Window& win : ws.m_windows)
            {
                win.m_isRecordingMacro = state.m_isRecordingMacro;
                win.m_recordingSlot = state.m_activeMacroSlot;
            }
        }
    }

    void populateMenuOptionsFromAsyncRows(MenuModel& surface, const std::span<const AsyncMenuRow> rows)
    {
        surface.m_options.clear();
        surface.m_options.reserve(rows.size());
        for (const AsyncMenuRow& r : rows)
        {
            surface.m_options.push_back(MenuOption{ .m_label = r.m_label, .m_detail = r.m_detail, .m_targetPath = r.m_targetPath, .m_targetLine = r.m_targetLine, .m_targetByteOffset = r.m_targetByteOffset, .m_entityId = r.m_entityId, .m_isDirectory = r.m_isDirectory, .m_isDisabled = r.m_isDisabled, .m_expandable = r.m_expandable, .m_toggleable = r.m_toggleable, .m_checked = r.m_checked });
        }

        surface.clampSelection();
    }

    void populateReplaceOptionsFromAsyncRows(MenuModel& surface, const std::span<const AsyncMenuRow> rows)
    {
        std::vector<ReplaceMatchItem> nextMatches{};
        nextMatches.reserve(rows.size());

        for (const AsyncMenuRow& r : rows)
        {
            bool enabled{ surface.m_allChecked };
            for (const ReplaceMatchItem& prev : surface.m_replaceMatches)
            {
                if(prev.m_targetPath == r.m_targetPath
                    && prev.m_byteOffset == r.m_targetByteOffset
                    && prev.m_matchLength == r.m_matchLength)
                {
                    enabled = prev.m_enabled;
                    break;
                }
            }

            nextMatches.push_back(ReplaceMatchItem{ .m_label = r.m_label, .m_detail = r.m_detail, .m_targetPath = r.m_targetPath, .m_line = r.m_targetLine, .m_byteOffset = r.m_targetByteOffset, .m_matchLength = r.m_matchLength, .m_enabled = enabled });
        }

        surface.m_replaceMatches = std::move(nextMatches);
        bool allOn{ true };
        for (const ReplaceMatchItem& item : surface.m_replaceMatches)
        {
            if(!item.m_enabled)
            {
                allOn = false;
                break;
            }
        }
        if(!surface.m_replaceMatches.empty())
        {
            surface.m_allChecked = allOn;
        }

        surface.m_options.clear();
        surface.m_options.reserve(1ULL + surface.m_replaceMatches.size());
        surface.m_options.push_back(MenuOption{ .m_label = std::string{ "[All] " } + (surface.m_allChecked ? "[x]" : "[ ]"), .m_detail = "Toggle all (" + std::to_string(surface.m_replaceMatches.size()) + " matches)", .m_toggleable = true, .m_checked = surface.m_allChecked });

        for(size_t i{ 0ULL }; i < surface.m_replaceMatches.size(); ++i)
        {
            const ReplaceMatchItem& m{ surface.m_replaceMatches[i] };
            const std::string mark{ m.m_enabled ? "[x]" : "[ ]" };
            surface.m_options.push_back(MenuOption{ .m_label = "[toggle] Match " + std::to_string(i) + " " + mark + " (" + m.m_label + ")", .m_detail = m.m_detail, .m_targetPath = m.m_targetPath, .m_targetLine = m.m_line, .m_targetByteOffset = m.m_byteOffset, .m_toggleable = true, .m_checked = m.m_enabled });
        }
        surface.clampSelection();
    }

    uint32_t processSearchCompletions(
        EditorState& state,
        const std::span<SearchCompletion> msgs,
        StagedInboxEffects& staged)
    {
        uint32_t damage{ DamageNone };
        MenuRuntimeState& menu{ state.m_menu };

        for (SearchCompletion& msg : msgs)
        {
            if(!menu.m_surface.m_visible || msg.m_menuGeneration != menu.m_generation)
            {
                continue;
            }

            if(!msg.m_discoveredFiles.empty())
            {
                menu.m_cachedFiles = std::move(msg.m_discoveredFiles);
            }

            if(msg.m_queryRevision != menu.m_queryRevision)
            {
                continue;
            }

            staged.m_hasMenuRows = true;
            staged.m_rowsAreReplace = msg.m_isReplaceList;
            staged.m_triggerPreview = true;
            staged.m_menuRows = std::move(msg.m_rows);

            damage |= DamageMenu;
        }

        return damage;
    }

    uint32_t processStorageCompletions(
        EditorState& state,
        OutboxSet& outboxes,
        const std::span<StorageCompletion> msgs,
        StagedInboxEffects& staged)
    {
        uint32_t damage{ DamageNone };
        MenuRuntimeState& menu{ state.m_menu };

        for (StorageCompletion& msg : msgs)
        {
            if(msg.m_kind == StorageRequestKind::LoadPreviewFile)
            {
                if(!menu.m_surface.m_visible
                    || msg.m_menuGeneration != menu.m_generation
                    || msg.m_ticket != menu.m_previewTicket)
                {
                    continue;
                }

                staged.m_hasScratch = true;
                staged.m_attachScratchToGraph = false;
                staged.m_scratchPath = std::move(msg.m_filePath);
                staged.m_scratchText = std::move(msg.m_text);

                staged.m_scratchFocusLine = msg.m_focusLine;

                staged.m_hasScratchHighlight = false;
                staged.m_hasScratchBg = false;
                staged.m_scratchBoldSpans.clear();

                damage |= DamageMenu;
                continue;
            }

            if(msg.m_kind == StorageRequestKind::QueryGraphRows)
            {
                if(!menu.m_graphSurface.m_visible || msg.m_menuGeneration != menu.m_generation)
                {
                    continue;
                }

                if(!msg.m_statusMessage.empty())
                {
                    menu.m_graphSurface.m_statusMessage = std::move(msg.m_statusMessage);
                }

                staged.m_hasGraphRows = true;
                staged.m_clearGraphPins = false;
                staged.m_graphHasPrefCursor = msg.m_hasPreferredCursor;
                staged.m_graphPrefCursorIdx = msg.m_preferredCursorIndex;

                staged.m_graphRows = std::move(msg.m_graphRows);

                staged.m_hasScratch = true;
                staged.m_attachScratchToGraph = true;
                staged.m_scratchPath = "[Graph Preview]";
                staged.m_scratchText = std::move(msg.m_text);

                staged.m_scratchFocusLine = msg.m_focusLine;

                staged.m_hasScratchHighlight = false;
                staged.m_hasScratchBg = false;
                staged.m_scratchBoldSpans.clear();

                damage |= DamageMenu;
                continue;
            }

            if(msg.m_kind == StorageRequestKind::QueryGraphPreview)
            {
                if(!menu.m_graphSurface.m_visible
                    || msg.m_menuGeneration != menu.m_generation
                    || msg.m_ticket != menu.m_previewTicket)
                {
                    continue;
                }

                staged.m_hasScratch = true;
                staged.m_attachScratchToGraph = true;
                staged.m_scratchPath = "[Graph Preview]";
                staged.m_scratchText = std::move(msg.m_text);

                staged.m_scratchFocusLine = msg.m_focusLine;

                staged.m_hasScratchHighlight = false;
                staged.m_hasScratchBg = false;
                staged.m_scratchBoldSpans.clear();

                damage |= DamageMenu;
                continue;
            }

            if(msg.m_kind == StorageRequestKind::HydrateBuffer || msg.m_kind == StorageRequestKind::SaveBuffer)
            {
                for (Workspace& ws : state.m_workspaces.m_workspaces)
                {
                    if(ws.m_id != msg.m_workspaceId) continue;

                    for (Buffer& b : ws.m_buffers)
                    {
                        if(b.m_id != msg.m_bufferId) continue;

                        if(msg.m_kind == StorageRequestKind::HydrateBuffer)
                        {
                            b.hydrateColdPayload(msg.m_text);
                            if(b.m_language != Language::None)
                            {
                                outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = b.m_id, .m_revision = b.m_revision, .m_language = b.m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = b.m_filePath, .m_sourceSnapshot = std::move(msg.m_text) });
                            }

                            damage |= DamageViewport | DamageStatusBar;
                        }
                        else if(msg.m_ok && b.m_revision == msg.m_revision)
                        {
                            b.m_modified = false;
                            damage |= DamageStatusBar;
                        }

                        break;
                    }
                }
                continue;
            }

            if(msg.m_kind == StorageRequestKind::ExecuteGraphOp
                || msg.m_kind == StorageRequestKind::RequestUndoStep
                || msg.m_kind == StorageRequestKind::RequestRedoStep)
            {
                if(msg.m_bufferMutated)
                {
                    staged.m_rewrites.push_back(PendingBufferRewrite{ .m_workspaceId = msg.m_workspaceId, .m_bufferId = msg.m_bufferId, .m_filePath = msg.m_filePath, .m_expectedRevision = 0ULL, .m_requireRevisionMatch = false, .m_queueSave = false, .m_newText = std::move(msg.m_text), .m_uniformCursorOffset = msg.m_restoredCursorOffset, .m_mappedCursors = {} });
                }

                if(menu.m_graphSurface.m_visible && msg.m_menuGeneration == menu.m_generation)
                {
                    menu.m_graphSurface.m_statusMessage = std::move(msg.m_statusMessage);
                    if(!msg.m_graphRows.empty())
                    {
                        staged.m_hasGraphRows = true;
                        staged.m_clearGraphPins = true;
                        staged.m_graphHasPrefCursor = msg.m_hasPreferredCursor;
                        staged.m_graphPrefCursorIdx = msg.m_preferredCursorIndex;

                        staged.m_graphRows = std::move(msg.m_graphRows);
                    }

                    damage |= DamageMenu;
                }
            }
        }

        return damage;
    }

    uint32_t applyParseBufferDeltaCompletion(EditorState& state, AnalysisCompletion& msg)
    {
        uint32_t damage{ DamageNone };
        MenuRuntimeState& menu{ state.m_menu };

        if(msg.m_workspaceId == kInvalidId && msg.m_bufferId == menu.m_previewScratch.m_id)
        {
            if(msg.m_revision == menu.m_previewScratch.m_revision && msg.m_hasHighlight)
            {
                menu.m_previewScratch.m_foregroundOffset = std::move(msg.m_highlight.m_foregroundOffset);
                menu.m_previewScratch.m_foreground = std::move(msg.m_highlight.m_foreground);
                menu.m_previewScratch.m_bold = std::move(msg.m_highlight.m_bold);
                menu.m_previewScratch.m_italic = std::move(msg.m_highlight.m_italic);

                damage |= DamageMenu;
            }

            return damage;
        }

        for (Workspace& ws : state.m_workspaces.m_workspaces)
        {
            if(ws.m_id != msg.m_workspaceId) continue;

            for (Buffer& buf : ws.m_buffers)
            {
                if(buf.m_id != msg.m_bufferId || buf.m_revision != msg.m_revision) continue;

                if(msg.m_hasHighlight)
                {
                    buf.m_foregroundOffset = std::move(msg.m_highlight.m_foregroundOffset);
                    buf.m_foreground = std::move(msg.m_highlight.m_foreground);
                    buf.m_bold = std::move(msg.m_highlight.m_bold);
                    buf.m_italic = std::move(msg.m_highlight.m_italic);

                    buf.applyTagBackgrounds();
                    damage |= DamageViewport;
                    if(menu.m_surface.m_visible && menu.m_surface.m_previewBuffer == &buf)
                    {
                        damage |= DamageMenu;
                    }
                }

                break;
            }

            if(msg.m_hasWindowMetrics)
            {
                for (Window& win : ws.m_windows)
                {
                    if(win.m_bufferId != msg.m_bufferId) continue;

                    win.m_duplicatePercent = msg.m_windowMetrics.m_duplicatePercent;
                    win.m_cyclomaticComplexity = msg.m_windowMetrics.m_fileComplexity;
                    win.m_inFunction = msg.m_windowMetrics.m_inFunction;
                    win.m_currentFunctionName = msg.m_windowMetrics.m_functionName;

                    win.m_functionComplexity = msg.m_windowMetrics.m_functionComplexity;
                    win.m_functionCallDepth = msg.m_windowMetrics.m_functionCallDepth;
                    win.m_functionCallDepthInfinite = msg.m_windowMetrics.m_functionCallDepthInfinite;
                    damage |= DamageStatusBar;
                }
            }
        }

        return damage;
    }

    uint32_t applyAsyncCompletionPopup(EditorState& state, AnalysisCompletion& msg)
    {
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        if(ws.m_id != msg.m_workspaceId) return DamageNone;

        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_id != msg.m_bufferId || buf->m_revision != msg.m_revision)
        {
            return DamageNone;
        }

        if(!msg.m_hasCompletions || msg.m_completions.m_items.empty())
        {
            if(state.m_completionPopup.m_active)
            {
                dismissCompletionPopup(state.m_completionPopup);
                return DamageViewport | DamageCursor;
            }

            return DamageNone;
        }

        CompletionResult res{};
        res.m_trigger = static_cast<decltype(res.m_trigger)>(msg.m_completions.m_triggerRaw);
        res.m_replaceStart = msg.m_completions.m_replaceStart;
        res.m_replaceEnd = msg.m_completions.m_replaceEnd;

        res.m_prefix = std::move(msg.m_completions.m_prefix);
        res.m_items.reserve(msg.m_completions.m_items.size());

        for (AsyncCompletionItem& item : msg.m_completions.m_items)
        {
            CompletionItem mapped{};
            mapped.m_label = std::move(item.m_label);
            mapped.m_insertText = std::move(item.m_insertText);
            mapped.m_ghostText = std::move(item.m_ghostText);

            mapped.m_detail = std::move(item.m_detail);
            mapped.m_ownerType = std::move(item.m_ownerType);
            mapped.m_filePath = std::move(item.m_filePath);
            mapped.m_kind = static_cast<decltype(mapped.m_kind)>(item.m_kindRaw);

            mapped.m_tier = static_cast<decltype(mapped.m_tier)>(item.m_tierRaw);
            mapped.m_score = item.m_score;
            mapped.m_inheritanceDepth = item.m_inheritanceDepth;
            mapped.m_fromLiveBuffer = item.m_fromLiveBuffer;

            res.m_items.push_back(std::move(mapped));
        }

        openCompletionPopup(state.m_completionPopup, std::move(res));
        return DamageViewport | DamageCursor;
    }

    uint32_t applySyncExternalIndexCompletion(EditorState& state, OutboxSet& outboxes, AnalysisCompletion& msg)
    {
        for (Workspace& ws : state.m_workspaces.m_workspaces)
        {
            if(ws.m_id == msg.m_workspaceId)
            {
                ws.m_externalDepStatuses = std::move(msg.m_externalStatuses);
                break;
            }
        }

        MenuRuntimeState& menu{ state.m_menu };
        if(menu.m_surface.m_visible && menu.m_surface.m_title.starts_with("External Dependencies"))
        {
            if(menu.m_onRefresh != nullptr)
            {
                menu.m_onRefresh(state, outboxes);
            }

            if(menu.m_onPreview != nullptr)
            {
                menu.m_onPreview(state, outboxes);
            }

            return DamageMenu;
        }

        return DamageNone;
    }

    uint32_t processAnalysisCompletions(
        EditorState& state,
        OutboxSet& outboxes,
        const std::span<AnalysisCompletion> msgs,
        StagedInboxEffects& staged)
    {
        uint32_t damage{ DamageNone };
        MenuRuntimeState& menu{ state.m_menu };

        for (AnalysisCompletion& msg : msgs)
        {
            if(msg.m_kind == AnalysisRequestKind::SyncExternalIndex)
            {
                damage |= applySyncExternalIndexCompletion(state, outboxes, msg);
                continue;
            }

            if(msg.m_kind == AnalysisRequestKind::ParseBufferDelta)
            {
                damage |= applyParseBufferDeltaCompletion(state, msg);
                continue;
            }

            if(msg.m_kind == AnalysisRequestKind::RequestCompletions)
            {
                damage |= applyAsyncCompletionPopup(state, msg);
                continue;
            }

            if(msg.m_kind == AnalysisRequestKind::FormatBufferOnCommit)
            {
                if(msg.m_formattedChanged)
                {
                    staged.m_rewrites.push_back(PendingBufferRewrite{ .m_workspaceId = msg.m_workspaceId, .m_bufferId = msg.m_bufferId, .m_filePath = {}, .m_expectedRevision = msg.m_revision, .m_requireRevisionMatch = true, .m_queueSave = true, .m_newText = std::move(msg.m_formattedText), .m_uniformCursorOffset = 0ULL, .m_mappedCursors = std::move(msg.m_mappedCursors) });
                }

                continue;
            }

            if(!menu.m_surface.m_visible
                || msg.m_menuGeneration != menu.m_generation
                || msg.m_queryRevision != menu.m_queryRevision)
            {
                continue;
            }

            if(msg.m_kind == AnalysisRequestKind::QueryAnalysisMenuRows)
            {
                staged.m_hasMenuRows = true;
                staged.m_rowsAreReplace = false;
                staged.m_triggerPreview = true;
                staged.m_menuRows = std::move(msg.m_rows);
            }
            else if(msg.m_kind == AnalysisRequestKind::QueryAnalysisPreview)
            {
                staged.m_hasScratch = true;
                staged.m_attachScratchToGraph = false;
                staged.m_scratchPath = "[Static Analysis]";
                staged.m_scratchText = std::move(msg.m_previewText);

                staged.m_scratchFocusLine = 0ULL;
                staged.m_hasScratchHighlight = msg.m_hasHighlight;
                staged.m_scratchHighlight = std::move(msg.m_highlight);
                staged.m_hasScratchBg = msg.m_hasBackgroundOverlay;

                staged.m_scratchBgOffset = std::move(msg.m_backgroundOffset);
                staged.m_scratchBg = std::move(msg.m_background);
                staged.m_scratchBoldSpans = std::move(msg.m_boldSpans);
            }

            damage |= DamageMenu;
        }

        return damage;
    }

    uint32_t applyFimCompletion(EditorState& state, OutboxSet& outboxes, AiCompletion& msg)
    {
        uint32_t damage{ DamageNone };

        for (Workspace& ws : state.m_workspaces.m_workspaces)
        {
            if(ws.m_id != msg.m_workspaceId) continue;

            Buffer* buf{ findWorkspaceBuffer(ws, msg.m_bufferId) };
            Window* activeWin{ findWorkspaceWindow(ws, ws.m_activeWindowId) };

            if(!buf || !activeWin || activeWin->m_bufferId != buf->m_id || buf->m_revision != msg.m_bufferRevision)
            {
                continue;
            }

            const size_t pos{ std::min(activeWin->m_cursorIndex, buf->m_data.logicalSize()) };
            const uint32_t editLine{ buf->lineNumberAtOffset(pos) };
            const bool atStart{ pos == 0ULL || buf->m_data[pos - 1ULL] == '\n' };

            buf->m_data.moveCursor(pos);
            buf->m_data.insert(msg.m_text);
            activeWin->m_cursorIndex = pos + msg.m_text.size();
            buf->recordEdit(pos, 0ULL, msg.m_text.size(), editLine, atStart, 0U, countNewlinesInSpan(msg.m_text));

            outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_language = buf->m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = buf->m_filePath, .m_deltas = buf->m_pendingDeltas });

            damage |= DamageViewport | DamageCursor | DamageStatusBar;
        }

        return damage;
    }

    uint32_t processAiCompletions(
        EditorState& state,
        OutboxSet& outboxes,
        const std::span<AiCompletion> msgs,
        StagedInboxEffects& staged)
    {
        uint32_t damage{ DamageNone };
        MenuRuntimeState& menu{ state.m_menu };

        for (AiCompletion& msg : msgs)
        {
            state.m_aiConfig.m_engineReady = msg.m_engineReady;
            if(!msg.m_roleNames.empty())
            {
                state.m_aiConfig.m_roleNames = std::move(msg.m_roleNames);
            }

            if(msg.m_kind == AiRequestKind::QueryActiveAgents
                && menu.m_surface.m_visible
                && msg.m_menuGeneration == menu.m_generation)
            {
                staged.m_hasMenuRows = true;
                staged.m_rowsAreReplace = false;
                staged.m_triggerPreview = false;
                staged.m_menuRows = std::move(msg.m_agentRows);

                damage |= DamageMenu;
            }
            else if(msg.m_kind == AiRequestKind::AskStream && !msg.m_text.empty())
            {
                Workspace& ws{ activeWorkspace(state.m_workspaces) };
                Buffer& resp{ createOrReuseBuffer(ws, "[AI Response]", false) };
                resp.m_isColdEvicted = false;
                resp.m_data.moveCursor(resp.m_data.logicalSize());

                resp.m_data.insert(msg.m_text);
                resp.m_modified = false;
                damage |= DamageViewport;
            }
            else if(msg.m_kind == AiRequestKind::CompleteFim && !msg.m_text.empty())
            {
                damage |= applyFimCompletion(state, outboxes, msg);
            }
        }

        return damage;
    }

    uint32_t applyStagedBufferRewrites(
        EditorState& state,
        OutboxSet& outboxes,
        const std::span<PendingBufferRewrite> rewrites)
    {
        uint32_t damage{ DamageNone };

        for (PendingBufferRewrite& rw : rewrites)
        {
            for (Workspace& ws : state.m_workspaces.m_workspaces)
            {
                if(ws.m_id != rw.m_workspaceId) continue;

                Buffer* target{ nullptr };
                for (Buffer& b : ws.m_buffers)
                {
                    if(b.m_id == rw.m_bufferId || (rw.m_bufferId == kInvalidId && !rw.m_filePath.empty() && b.m_filePath == rw.m_filePath))
                    {
                        target = &b;
                        break;
                    }
                }
                if(!target) break;

                if(rw.m_requireRevisionMatch && target->m_revision != rw.m_expectedRevision) break;

                target->replaceText(rw.m_newText, true);
                const size_t totalBytes{ target->m_data.logicalSize() };

                for (Window& w : ws.m_windows)
                {
                    if(w.m_bufferId != target->m_id) continue;

                    if(!rw.m_mappedCursors.empty())
                    {
                        if(w.m_id != ws.m_activeWindowId) continue;

                        std::vector<size_t> clampedMapped{};
                        clampedMapped.reserve(rw.m_mappedCursors.size());
                        for (const size_t rawOff : rw.m_mappedCursors)
                        {
                            size_t c{ std::min(rawOff, totalBytes) };
                            while(c > 0ULL && c < totalBytes && isUtf8Continuation(target->m_data[c]))
                            {
                                --c;
                            }

                            clampedMapped.push_back(c);
                        }

                        w.m_cursorIndex = clampedMapped[0];
                        for(size_t i{ 0ULL }; i < w.m_secondaryCursors.size() && (i + 1ULL) < clampedMapped.size(); ++i)
                        {
                            w.m_secondaryCursors[i].m_offset = clampedMapped[i + 1ULL];
                        }
                    }
                    else
                    {
                        size_t c{ std::min(rw.m_uniformCursorOffset, totalBytes) };
                        while(c > 0ULL && c < totalBytes && isUtf8Continuation(target->m_data[c]))
                        {
                            --c;
                        }

                        w.m_cursorIndex = c;
                    }
                }

                outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = target->m_id, .m_revision = target->m_revision, .m_language = target->m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = target->m_filePath, .m_sourceSnapshot = rw.m_newText });

                if(rw.m_queueSave && !target->m_filePath.empty() && target->m_filePath.front() != '[')
                {
                    outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::SaveBuffer, .m_workspaceId = ws.m_id, .m_bufferId = target->m_id, .m_revision = target->m_revision, .m_rootDir = ws.m_activeDirectory, .m_filePath = target->m_filePath, .m_payload = std::move(rw.m_newText) });
                }

                damage |= DamageViewport | DamageStatusBar | DamageCursor;
                break;
            }
        }

        return damage;
    }

    void commitStagedGraphAndMenuRows(EditorState& state, OutboxSet& outboxes, StagedInboxEffects& staged)
    {
        MenuRuntimeState& menu{ state.m_menu };

        if(staged.m_hasGraphRows && menu.m_graphSurface.m_visible)
        {
            if(staged.m_clearGraphPins)
            {
                menu.m_graphSurface.clearMarksAndPins();
            }

            menu.m_graphSurface.applyRowsPreservingMarks(
                staged.m_graphRows,
                staged.m_graphHasPrefCursor,
                staged.m_graphPrefCursorIdx);
        }

        if(staged.m_hasMenuRows && menu.m_surface.m_visible)
        {
            if(staged.m_rowsAreReplace)
            {
                populateReplaceOptionsFromAsyncRows(menu.m_surface, staged.m_menuRows);
            }
            else
            {
                populateMenuOptionsFromAsyncRows(menu.m_surface, staged.m_menuRows);
            }

            if(staged.m_triggerPreview && menu.m_onPreview != nullptr)
            {
                menu.m_onPreview(state, outboxes);
            }
        }
    }

    void commitStagedScratchPreview(EditorState& state, OutboxSet& outboxes, StagedInboxEffects& staged)
    {
        if(!staged.m_hasScratch) return;

        MenuRuntimeState& menu{ state.m_menu };

        menu.m_previewScratch.hydrateColdPayload(staged.m_scratchText);
        menu.m_previewScratch.m_data.moveCursor(0ULL);
        menu.m_previewScratch.setFilePath(staged.m_scratchPath);

        menu.m_previewScratch.m_foregroundOffset.clear();
        menu.m_previewScratch.m_foreground.clear();
        menu.m_previewScratch.m_backgroundOffset.clear();
        menu.m_previewScratch.m_background.clear();

        menu.m_previewScratch.m_bold.clear();
        menu.m_previewScratch.m_italic.clear();

        if(staged.m_hasScratchHighlight)
        {
            menu.m_previewScratch.m_foregroundOffset = std::move(staged.m_scratchHighlight.m_foregroundOffset);
            menu.m_previewScratch.m_foreground = std::move(staged.m_scratchHighlight.m_foreground);
        }

        if(staged.m_hasScratchBg)
        {
            menu.m_previewScratch.m_backgroundOffset = std::move(staged.m_scratchBgOffset);
            menu.m_previewScratch.m_background = std::move(staged.m_scratchBg);
        }

        for (const auto& [s, e] : staged.m_scratchBoldSpans)
        {
            menu.m_previewScratch.toggleBoldSpan(s, e);
        }

        if(!staged.m_hasScratchHighlight && menu.m_previewScratch.m_language != Language::None)
        {
            outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = kInvalidId, .m_bufferId = menu.m_previewScratch.m_id, .m_revision = menu.m_previewScratch.m_revision, .m_language = menu.m_previewScratch.m_language, .m_filePath = menu.m_previewScratch.m_filePath, .m_sourceSnapshot = std::move(staged.m_scratchText) });
        }

        if(staged.m_attachScratchToGraph && menu.m_graphSurface.m_visible)
        {
            menu.m_graphSurface.m_previewBuffer = &menu.m_previewScratch;
            menu.m_graphSurface.m_focusLine = staged.m_scratchFocusLine;
        }
        else if(!staged.m_attachScratchToGraph && menu.m_surface.m_visible)
        {
            menu.m_surface.m_previewBuffer = &menu.m_previewScratch;
            menu.m_surface.m_previewScrollOffset = 0U;
            menu.m_surface.m_previewScrollManual = false;
            menu.m_surface.m_previewHorizontalOffset = 0U;

            if(staged.m_scratchFocusLine > 0ULL
                && !menu.m_surface.m_options.empty()
                && menu.m_surface.m_selectedIndex < menu.m_surface.m_options.size())
            {
                menu.m_surface.m_options[menu.m_surface.m_selectedIndex].m_targetLine = staged.m_scratchFocusLine;
            }
        }
    }

    uint32_t applyAsyncInboxUpdates(EditorState& state, InboxSet& inboxes, OutboxSet& outboxes)
    {
        std::vector<SearchCompletion> searchMsgs{};
        std::vector<StorageCompletion> storageMsgs{};
        std::vector<AnalysisCompletion> analysisMsgs{};
        std::vector<AiCompletion> aiMsgs{};

        inboxes.drainAll(searchMsgs, storageMsgs, analysisMsgs, aiMsgs);

        StagedInboxEffects staged{};
        uint32_t damage{ DamageNone };

        damage |= processSearchCompletions(state, searchMsgs, staged);
        damage |= processStorageCompletions(state, outboxes, storageMsgs, staged);
        damage |= processAnalysisCompletions(state, outboxes, analysisMsgs, staged);
        damage |= processAiCompletions(state, outboxes, aiMsgs, staged);

        damage |= applyStagedBufferRewrites(state, outboxes, staged.m_rewrites);
        commitStagedGraphAndMenuRows(state, outboxes, staged);
        commitStagedScratchPreview(state, outboxes, staged);

        return damage;
    }
    
    LiveTerminalSession* findTerminalSession(EditorState& state, const WorkspaceId wsId, const BufferId bufId) noexcept
    {
        for (LiveTerminalSession& s : state.m_terminals)
        {
            if(s.m_workspaceId == wsId && s.m_bufferId == bufId)
            {
                return &s;
            }
        }
        return nullptr;
    }

    void syncTerminalSessionToBuffer(
        EditorState& state,
        LiveTerminalSession& session,
        const bool followCursorInActiveWindow)
    {
        for (Workspace& ws : state.m_workspaces.m_workspaces)
        {
            if(ws.m_id != session.m_workspaceId) continue;

            Buffer* buf{ findWorkspaceBuffer(ws, session.m_bufferId) };
            if(!buf) return;

            TerminalRenderedFrame frame{ session.m_screen.renderToFrame() };
            const size_t liveCursor{ frame.m_cursorByteOffset };
            applyTerminalFrameToBuffer(std::move(frame), *buf);

            const size_t maxBytes{ buf->m_data.logicalSize() };
            for (Window& w : ws.m_windows)
            {
                if(w.m_depth != 0U || w.m_bufferId != buf->m_id) continue;

                if(w.m_id != ws.m_activeWindowId || followCursorInActiveWindow)
                {
                    w.m_cursorIndex = std::min(liveCursor, maxBytes);
                    w.snapScrollOffset(*buf, w.m_cursorIndex);
                }
                else
                {
                    w.m_cursorIndex = std::min(w.m_cursorIndex, maxBytes);
                }
            }
            return;
        }
    }

    uint32_t drainLiveTerminalSessions(EditorState& state, const bool activeModeIsTerminalInsert)
    {
        uint32_t damage{ DamageNone };
        const WorkspaceId activeWsId{
            state.m_workspaces.m_workspaces.empty()
                ? kInvalidId
                : activeWorkspaceConst(state.m_workspaces).m_id
        };

        for(size_t idx{ 0ULL }; idx < state.m_terminals.size(); )
        {
            LiveTerminalSession& session{ state.m_terminals[idx] };
            bool changed{ false };

            for(const Workspace& ws : state.m_workspaces.m_workspaces)
            {
                if(ws.m_id != session.m_workspaceId) continue;

                for(const Window& w : ws.m_windows)
                {
                    if(w.m_depth != 0U || w.m_bufferId != session.m_bufferId) continue;

                    const uint32_t hRows{ w.m_showHeader ? 1U : 0U };
                    const uint32_t rows{ (w.m_height > hRows) ? (w.m_height - hRows) : 1U };
                    const uint32_t cols{ (w.m_width > w.m_gutterWidth) ? (w.m_width - w.m_gutterWidth) : 1U };
                    if(rows != session.m_screen.rows() || cols != session.m_screen.cols())
                    {
                        session.m_screen.resize(rows, cols);
                        changed = true;
                    }

                    break;
                }
            }

            session.m_readScratch.clear();
            if(session.m_process.readOutput(session.m_readScratch) > 0ULL)
            {
                session.m_screen.feed(session.m_readScratch);
                changed = true;
            }

            if(session.m_process.isStarted() && !session.m_process.isAlive())
            {
                const WorkspaceId exitedWsId{ session.m_workspaceId };
                const BufferId exitedBufId{ session.m_bufferId };

                for(Workspace& ws : state.m_workspaces.m_workspaces)
                {
                    if(ws.m_id != exitedWsId) continue;

                    ws.m_buffers.erase(std::remove_if(
                        ws.m_buffers.begin(),
                        ws.m_buffers.end(),
                        [exitedBufId](const Buffer& b) noexcept { return b.m_id == exitedBufId; }), ws.m_buffers.end());

                    Buffer& fallbackBuf{
                        ws.m_buffers.empty()
                            ? createOrReuseBuffer(ws, "[No Name]", false)
                            : ws.m_buffers.front()
                    };

                    for(Window& w : ws.m_windows)
                    {
                        if(w.m_bufferId == exitedBufId)
                        {
                            w.m_bufferId = fallbackBuf.m_id;
                            w.m_cursorIndex = 0ULL;
                            w.snapScrollOffset(fallbackBuf, 0ULL);
                        }
                    }

                    break;
                }

                session.m_process.terminate();
                state.m_terminals.erase(state.m_terminals.begin() + static_cast<std::ptrdiff_t>(idx));

                if(exitedWsId == activeWsId)
                {
                    damage |= DamageViewport | DamageStatusBar | DamageCursor;
                }

                continue;
            }

            if(changed)
            {
                syncTerminalSessionToBuffer(state, session, activeModeIsTerminalInsert);
                if(session.m_workspaceId == activeWsId)
                {
                    damage |= DamageViewport | DamageStatusBar | DamageCursor;
                }
            }

            ++idx;
        }
        return damage;
    }
    
    void queueCompletionRequest(EditorState& state, OutboxSet& outboxes)
    {
        if(state.m_workspaces.m_workspaces.empty()) return;

        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isColdEvicted || buf->m_isTerminal || buf->m_language == Language::None)
        {
            return;
        }

        const uint64_t ticket{ ++state.m_completionTicket };
        outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::RequestCompletions, .m_queryRevision = ticket, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_cursorOffset = win->m_cursorIndex, .m_language = buf->m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = buf->m_filePath, .m_sourceSnapshot = buf->m_data.toString() });
    }
}