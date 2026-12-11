#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "completion/completion_popup.h"
#include "driver/boot_modes.h"
#include "driver/terminal_modes.h"
#include "input/input.h"
#include "platform/terminal.h"
#include "protocol/types.h"
#include "state/editor_state.h"
#include "view/compositor.h"
#include "workers/worker_pool.h"
#include "workspace/session.h"
#include "workspace/workspace.h"

namespace rogue
{
    void executeChordSteps(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode*& activeMode,
        ChordContext& chordCtx,
        ActionRecipe steps,
        const CommandArgs& args,
        uint32_t& frameDamage,
        bool& running);
    void renderDirtyScene(Compositor& compositor, EditorState& state, const Mode& activeMode, uint32_t damage);

    void executeChordSteps(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode*& activeMode,
        ChordContext& chordCtx,
        const ActionRecipe steps,
        const CommandArgs& args,
        uint32_t& frameDamage,
        bool& running)
    {
        for (const StepFn step : steps)
        {
            const StepOutcome out{ step(state, outboxes, args) };
            frameDamage |= out.m_damage;
            if(out.m_hotSwapMode != nullptr)
            {
                activeMode = out.m_hotSwapMode;
                chordCtx.reset();
            }

            if(out.m_quit)
            {
                running = false;
                break;
            }
        }
    }

    void renderDirtyScene(Compositor& compositor, EditorState& state, const Mode& activeMode, const uint32_t damage)
    {
        if(damage == DamageNone) return;

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        std::vector<const Window*> windowsByZ{};
        prepareWorkspaceRenderScene(ws, windowsByZ, damage);

        const CursorHighlight cursorHl{ computeActiveCursorHighlight(ws, activeMode.m_cursorColor) };

        if(const Window* activeWin{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) })
        {
            if(const Buffer* activeBuf{ findWorkspaceBufferConst(ws, activeWin->m_bufferId) })
            {
                state.m_completionPopup.m_parameterHints.syncWithBufferAndCursor(
                    activeBuf->m_id,
                    activeBuf->m_data,
                    activeWin->m_cursorIndex);
            }
        }

        if(cursorHl.m_visible && !state.m_menu.m_surface.m_visible && !state.m_menu.m_graphSurface.m_visible)
        {
            const uint32_t topY{ compositor.contentTopRow() };
            const uint32_t areaH{ compositor.contentHeight() };
            const bool hasCompletionPopup{
                state.m_completionPopup.m_active && !state.m_completionPopup.m_result.m_items.empty()
            };

            // 1. Auto-complete suggestions: below the line being typed on
            if(hasCompletionPopup)
            {
                size_t maxContentWidth{ 28ULL };
                for (const CompletionItem& item : state.m_completionPopup.m_result.m_items)
                {
                    const size_t w{ 12ULL + item.m_label.size() + item.m_detail.size() };
                    if(w > maxContentWidth) maxContentWidth = w;
                }

                const PopupRect rect{ computeCompletionPopupRect(
                    cursorHl.m_screenCol,
                    cursorHl.m_screenRow + 1U,
                    0U,
                    topY,
                    compositor.m_columns,
                    areaH,
                    state.m_completionPopup.m_result.m_items.size(),
                    maxContentWidth,
                    state.m_completionPopup.m_maxVisibleRows) };

                if(rect.m_width > 0U && rect.m_height > 0U)
                {
                    state.m_completionPopup.m_growUpward = rect.m_growUpward;
                    renderCompletionPopupBuffer(
                        state.m_completionPopup,
                        rect.m_width,
                        rect.m_height,
                        state.m_completionPopupBuf);

                    Window& w{ state.m_completionPopupWin };
                    w.setBounds(rect.m_x, rect.m_y, rect.m_width, rect.m_height, 1U);
                    w.m_showHeader = false;
                    w.m_gutterWidth = 0U;

                    w.m_scrollOffset = 0U;
                    w.render(state.m_completionPopupBuf, false, false);
                    windowsByZ.push_back(&w);
                }
            }

            // 2. Function definition (parameter hint): above the line while inside '()'
            if(const ParameterHintFrame* hint{ state.m_completionPopup.m_parameterHints.activeFrame() })
            {
                const uint32_t rowsAbove{ (cursorHl.m_screenRow > topY) ? (cursorHl.m_screenRow - topY) : 0U };
                PopupRect rect{ computeParameterHintPopupRect(
                    *hint,
                    cursorHl.m_screenCol,
                    cursorHl.m_screenRow,
                    0U,
                    topY,
                    compositor.m_columns,
                    areaH) };

                if(rowsAbove > 0U)
                {
                    rect.m_height = std::min(rect.m_height, rowsAbove);
                    rect.m_y = cursorHl.m_screenRow - rect.m_height;
                }
                else if(!hasCompletionPopup && (cursorHl.m_screenRow + 1U) < (topY + areaH))
                {
                    rect.m_y = cursorHl.m_screenRow + 1U;
                    rect.m_height = std::min(rect.m_height, (topY + areaH) - rect.m_y);
                }
                else
                {
                    rect.m_width = 0U;
                    rect.m_height = 0U;
                }

                if(rect.m_width > 0U && rect.m_height > 0U)
                {
                    renderParameterHintPopupBuffer(*hint, rect.m_width, rect.m_height, state.m_paramHintBuf);

                    Window& w{ state.m_paramHintWin };
                    w.setBounds(rect.m_x, rect.m_y, rect.m_width, rect.m_height, 2U);
                    w.m_showHeader = false;
                    w.m_gutterWidth = 0U;

                    w.m_scrollOffset = 0U;
                    w.render(state.m_paramHintBuf, false, false);
                    windowsByZ.push_back(&w);
                }
            }
        }

        std::vector<WorkspaceTabView> tabs{};
        buildWorkspaceTabViews(state.m_workspaces, tabs);

        const FrameSceneView scene{
            .m_workspaces = tabs,
            .m_activeWorkspaceIndex = state.m_workspaces.m_activeIndex,
            .m_windowsByZ = windowsByZ,
            .m_separators = ws.m_separators,
            .m_cursor = cursorHl,
            .m_activeMenu = state.m_menu.m_surface.m_visible ? &state.m_menu.m_surface : nullptr,
            .m_activeGraphMenu = state.m_menu.m_graphSurface.m_visible ? &state.m_menu.m_graphSurface : nullptr
        };

        compositor.presentFrame(scene, damage);
    }
}

int main()
{
    using namespace rogue;

    TerminalGuard term{};
    term.enable();

    WakeSignal asyncWake{};
    Compositor compositor{};
    EditorState state{};
    InboxSet inboxes{};

    OutboxSet outboxes{};

    state.m_termSize = queryTerminalSize();
    compositor.resize(state.m_termSize.m_rows, state.m_termSize.m_cols);

    const std::filesystem::path rootSessionPath{ kDefaultSessionRelativePath };
    const SessionLoadResult loadRes{ loadSessionFromDisk(
        state.m_workspaces,
        rootSessionPath,
        0U,
        compositor.contentTopRow(),
        compositor.m_columns,
        compositor.contentHeight()) };

    state.m_swapCapsEsc = loadRes.m_swapCapsEsc;
    if(state.m_swapCapsEsc)
    {
        term.enableCapsEscSwap();
    }

    WorkerPool workers{
        inboxes,
        asyncWake,
        activeWorkspaceConst(state.m_workspaces).m_activeDirectory
    };
    workers.start();

    // Queue initial async syntax highlighting & metrics pass for all visible restored buffers
    for (const Workspace& ws : state.m_workspaces.m_workspaces)
    {
        for (const Buffer& buf : ws.m_buffers)
        {
            if(!buf.m_isColdEvicted && buf.m_language != Language::None)
            {
                outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf.m_id, .m_revision = buf.m_revision, .m_language = buf.m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = buf.m_filePath, .m_sourceSnapshot = buf.m_data.toString() });
            }
        }
    }
    workers.submitOutboxes(outboxes);

    const Mode* activeMode{ &kNormalMode };
    ChordContext chordCtx{};

    renderDirtyScene(compositor, state, *activeMode, DamageFull);

    std::string pendingBytes{};
    std::array<char, 4096> readBuf{};

    for(bool running{ true }; running; )
    {
        const uint8_t wakeMask{ waitForTerminalOrWake(asyncWake) };
        uint32_t frameDamage{ DamageNone };

        if((wakeMask & WakeResize) != 0U)
        {
            state.m_termSize = queryTerminalSize();
            compositor.resize(state.m_termSize.m_rows, state.m_termSize.m_cols);
            resizeWorkspaceSetViewport(
                state.m_workspaces,
                0U,
                compositor.contentTopRow(),
                compositor.m_columns,
                compositor.contentHeight());
            frameDamage |= DamageFull;
        }

        if((wakeMask & WakeInput) != 0U)
        {
            const size_t n{ drainTerminalInput(readBuf.data(), readBuf.size()) };
            if(n > 0ULL)
            {
                pendingBytes.append(readBuf.data(), n);
                std::string_view view{ pendingBytes };

                while(running && !view.empty())
                {
                    const DecodedKey dk{ decodeNextKey(view, state.m_inBracketedPaste) };
                    if(dk.m_status == DecodeStatus::NeedMoreBytes) break;

                    if(dk.m_status != DecodeStatus::TokenReady) continue;

                    const ResolvedRecipe rec{ activeMode->m_route(activeMode->m_map, chordCtx, dk.m_key) };
                    if(!rec) continue;

                    const Mode* modeBefore{ activeMode };
                    const bool wasRecording{ state.m_isRecordingMacro };
                    const bool skipRecord{ isNonRepeatableModeStep(rec.m_steps.front()) };

                    executeChordSteps(
                        state,
                        outboxes,
                        activeMode,
                        chordCtx,
                        rec.m_steps,
                        rec.m_args,
                        frameDamage,
                        running);

                    if(!skipRecord
                        && !state.m_isReplayingMacro
                        && activeMode != &kTerminalInsertMode
                        && modeBefore != &kTerminalInsertMode
                        && !state.m_menu.m_surface.m_visible
                        && !state.m_menu.m_graphSurface.m_visible)
                    {
                        if(wasRecording && state.m_isRecordingMacro)
                        {
                            MacroSlot& slot{ state.m_macros[state.m_activeMacroSlot] };
                            slot.m_chords.push_back(RecordedChord{ rec.m_steps, rec.m_args });
                            slot.m_stepLabels.emplace_back(modeBefore->m_name);
                        }

                        if(modeBefore == &kInsertMode)
                        {
                            state.m_lastRepeatableAction.push_back(RecordedChord{ rec.m_steps, rec.m_args });
                        }
                        else if(activeMode == &kInsertMode)
                        {
                            state.m_lastRepeatableAction.clear();
                            state.m_lastRepeatableAction.push_back(RecordedChord{ rec.m_steps, rec.m_args });
                            state.m_lastRepeatWasMacro = false;
                        }
                        else if(rec.m_args.m_op != OperatorKind::None
                            || rec.m_args.m_count > 1U
                            || rec.m_steps.front() == &stepDeleteCharAt
                            || rec.m_steps.front() == &stepDeleteCharBehind
                            || rec.m_steps.front() == &stepDeleteLine
                            || rec.m_steps.front() == &stepPasteAfter
                            || rec.m_steps.front() == &stepPasteBefore
                            || rec.m_steps.front() == &stepVisualDelete
                            || rec.m_steps.front() == &stepVisualPaste)
                        {
                            state.m_lastRepeatableAction.clear();
                            state.m_lastRepeatableAction.push_back(RecordedChord{ rec.m_steps, rec.m_args });
                            state.m_lastRepeatWasMacro = false;
                        }
                    }

                    if(state.m_pendingReplayCount > 0U && !state.m_isReplayingMacro)
                    {
                        const uint32_t reps{ state.m_pendingReplayCount };
                        const bool useMacro{ state.m_pendingReplayIsMacro };
                        state.m_pendingReplayCount = 0U;

                        const std::vector<RecordedChord> chords{
                            useMacro
                                ? state.m_macros[state.m_activeMacroSlot].m_chords
                                : state.m_lastRepeatableAction
                        };

                        state.m_isReplayingMacro = true;
                        for(uint32_t r{ 0U }; r < reps && running; ++r)
                        {
                            for (const RecordedChord& ch : chords)
                            {
                                if(!running) break;

                                executeChordSteps(
                                    state,
                                    outboxes,
                                    activeMode,
                                    chordCtx,
                                    ch.m_steps,
                                    ch.m_args,
                                    frameDamage,
                                    running);
                            }
                        }
                        state.m_isReplayingMacro = false;
                    }
                }

                pendingBytes.erase(0ULL, pendingBytes.size() - view.size());
            }
        }

        if((wakeMask & WakeAsync) != 0U || !state.m_terminals.empty())
        {
            frameDamage |= drainLiveTerminalSessions(state, activeMode == &kTerminalInsertMode);
            frameDamage |= applyAsyncInboxUpdates(state, inboxes, outboxes);
        }

        enrichAndCoalesceOutboxes(state, outboxes);
        workers.submitOutboxes(outboxes);
        workers.syncWatchedTerminalPipes(state);

        if(frameDamage != DamageNone && running)
        {
            renderDirtyScene(compositor, state, *activeMode, frameDamage);
        }
    }

    workers.stop();

    const SessionSnapshot exitSnapshot{
        captureSessionSnapshot(state.m_workspaces, rootSessionPath, state.m_swapCapsEsc)
    };
    (void)writeSessionSnapshotToDisk(exitSnapshot);

    return 0;
}