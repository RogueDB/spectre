#include "driver/boot_modes.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

#include "completion/completion_popup.h"
#include "document/appearance.h"
#include "driver/graph_modes.h"
#include "driver/menu_modes.h"
#include "driver/terminal_modes.h"
#include "editing/motion.h"
#include "editing/operations.h"

namespace rogue
{
    CursorHighlight computeActiveCursorHighlight(const Workspace& ws, const uint32_t cursorColor) noexcept
    {
        CursorHighlight hl{};
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        const uint32_t headerRows{ (win && win->m_showHeader) ? 1U : 0U };

        if(!win || !doc || win->m_width <= win->m_gutterWidth || win->m_height <= headerRows)
        {
            return hl;
        }

        uint32_t visRow{ 0U };
        uint32_t visCol{ 0U };
        win->getCursorVisualPosition(*doc, win->m_cursorIndex, visRow, visCol);
        if(visRow < win->m_scrollOffset) return hl;

        const uint32_t displayRow{ visRow - win->m_scrollOffset };
        const uint32_t usableWidth{ win->getTextWidth() };
        if(displayRow >= win->getTextHeight() || usableWidth == 0U) return hl;

        const uint32_t screenRow{ win->m_y + headerRows + displayRow };
        const uint32_t screenCol{ win->m_x + win->m_gutterWidth + std::min(visCol, usableWidth - 1U) };

        for (const Window& ov : ws.m_windows)
        {
            if(ov.m_depth > win->m_depth
                && ov.m_width > 0U
                && ov.m_height > 0U
                && screenCol >= ov.m_x
                && screenCol < (ov.m_x + ov.m_width)
                && screenRow >= ov.m_y
                && screenRow < (ov.m_y + ov.m_height))
            {
                return hl;
            }
        }

        hl.m_visible = true;
        hl.m_screenRow = screenRow;
        hl.m_screenCol = screenCol;
        hl.m_bgColor = cursorColor;

        return hl;
    }

    bool isNonRepeatableModeStep(const StepFn step) noexcept
    {
        return step == &stepNoop ||
               step == &stepQuit ||
               step == &stepCreateTerminal ||
               step == &stepToggleMacroRecord ||
               step == &stepRequestExecuteMacro ||
               step == &stepRequestRepeatLast ||
               step == &stepOpenSelectMacro ||
               step == &stepOpenWorkspaceDir ||
               step == &stepCloseActiveWorkspace ||
               step == &stepOpenRenameWorkspace ||
               step == &stepSwitchWorkspaceNumber ||
               step == &stepTogglePreviousWorkspace ||
               step == &stepPreviousWorkspace ||
               step == &stepNextWorkspace ||
               step == &stepOpenExternalDeps;
    }

    bool tryActivateTerminalInsert(EditorState& state, StepOutcome& outOutcome) noexcept
    {
        if(state.m_workspaces.m_workspaces.empty()) return false;

        const size_t wsIdx{
            std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL)
        };
        Workspace& ws{ state.m_workspaces.m_workspaces[wsIdx] };

        Window* activeWin{ nullptr };
        for (Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                activeWin = &w;
                break;
            }
        }
        if(!activeWin) return false;

        for (const Buffer& b : ws.m_buffers)
        {
            if(b.m_id == activeWin->m_bufferId && b.m_isTerminal)
            {
                activeWin->m_secondaryCursors.clear();
                activeWin->m_selectionActive = false;
                activeWin->m_selectionLinewise = false;
                activeWin->m_cursorIndex = std::min(b.m_savedCursorOffset, b.m_data.logicalSize());

                activeWin->snapScrollOffset(b, activeWin->m_cursorIndex);
                outOutcome = StepOutcome{
                    .m_hotSwapMode = &kTerminalInsertMode,
                    .m_damage = DamageViewport | DamageStatusBar | DamageCursor,
                    .m_quit = false
                };
                return true;
            }
        }
        return false;
    }

    StepOutcome stepNoop(EditorState&, OutboxSet&, const CommandArgs&)
    { return StepOutcome{}; }

    StepOutcome stepQuit(EditorState&, OutboxSet&, const CommandArgs&)
    { return StepOutcome{ nullptr, DamageNone, true }; }

    StepOutcome stepNormalEscapeClearCursors(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        if(Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) })
        {
            if(win->hasMultipleCursors())
            {
                win->clearSecondaryCursors();
                return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
            }
        }

        return StepOutcome{};
    }

    StepOutcome stepEnterInsertHere(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        StepOutcome termOut{};
        if(tryActivateTerminalInsert(state, termOut)) return termOut;

        beginInsertSession(state, 'i');
        return StepOutcome{ &kInsertMode, DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepEnterInsertAppend(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        StepOutcome termOut{};
        if(tryActivateTerminalInsert(state, termOut)) return termOut;

        beginInsertSession(state, 'a');
        return StepOutcome{ &kInsertMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepEnterInsertLineStart(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        StepOutcome termOut{};
        if(tryActivateTerminalInsert(state, termOut)) return termOut;

        beginInsertSession(state, 'I');
        return StepOutcome{ &kInsertMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepEnterInsertNewlineBelow(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        StepOutcome termOut{};
        if(tryActivateTerminalInsert(state, termOut)) return termOut;

        (void)applyInsertNewlineBelowAndBegin(state);
        return StepOutcome{ &kInsertMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepEnterVisualChar(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(win && doc) win->beginSelection(*doc, false);

        return StepOutcome{ &kVisualMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepEnterVisualLine(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(win && doc) win->beginSelection(*doc, true);

        return StepOutcome{ &kVisualMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepVisualToggleCharOrExit(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        if(!win) return StepOutcome{};

        if(!win->m_selectionLinewise)
        {
            win->clearSelection();
            return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
        }

        win->m_selectionLinewise = false;
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar, false };
    }

    StepOutcome stepVisualToggleLineOrExit(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        if(!win) return StepOutcome{};

        if(win->m_selectionLinewise)
        {
            win->clearSelection();
            return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
        }

        win->m_selectionLinewise = true;
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar, false };
    }

    StepOutcome stepExitVisualToNormal(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        if(Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) })
        {
            win->clearSelection();
        }

        return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepEnterMultiCursorMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc) return StepOutcome{};

        win->clearSelection();
        if(win->hasMultipleCursors())
        {
            const bool hadYank{ win->m_hasPrimaryYank };
            std::string yankTxt{ win->m_primaryYankText };
            const bool yankLw{ win->m_primaryYankLinewise };

            (void)win->addSecondaryCursor(*doc, win->m_cursorIndex, win->m_preferredColumn);
            for (SecondaryCursor& sc : win->m_secondaryCursors)
            {
                if(sc.m_offset == win->m_cursorIndex)
                {
                    sc.m_hasYank = hadYank;
                    sc.m_yankText = std::move(yankTxt);
                    sc.m_yankLinewise = yankLw;
                    break;
                }
            }
        }

        win->m_multiCursorBadge = true;
        return StepOutcome{ &kMultiCursorMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepExitMultiCursorMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(win && doc)
        {
            win->m_multiCursorBadge = false;
            win->snapToFirstCursor(*doc);
            win->m_preferredColumn = computeVisualColumn(doc->m_data, win->m_cursorIndex);
        }

        return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcToggleCursorAtPrimary(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc) return StepOutcome{};

        (void)win->toggleSecondaryCursor(*doc, win->m_cursorIndex, win->m_preferredColumn);
        win->normalizeCursors(*doc, false);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    // --- Lockstep & Operator Motion Steps ---
    StepOutcome stepMotionOrOp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args, const MotionKind kind)
    {
        if(args.m_op != OperatorKind::None)
        {
            bool enterInsert{ false };
            (void)applyOperatorWithMotion(state, outboxes, args.m_op, kind, args.m_count, args.m_char, enterInsert);
            return StepOutcome{
                .m_hotSwapMode = enterInsert ? &kInsertMode : nullptr,
                .m_damage = DamageViewport | DamageStatusBar | DamageCursor,
                .m_quit = false
            };
        }

        const bool moved{ applyLockstepMotion(activeWorkspace(state.m_workspaces), kind, args.m_count, args.m_char) };
        return StepOutcome{ nullptr, moved ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepMotLeft(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::Left); }

    StepOutcome stepMotRight(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::Right); }

    StepOutcome stepMotUp(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::Up); }

    StepOutcome stepMotDown(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::Down); }

    StepOutcome stepMotWordNext(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::WordStartNext); }

    StepOutcome stepMotWordPrev(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::WordStartPrev); }

    StepOutcome stepMotWordEndNext(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::WordEndNext); }

    StepOutcome stepMotWordEndPrev(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::WordEndPrev); }

    StepOutcome stepMotLineStart(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::LineStart); }

    StepOutcome stepMotLineEnd(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::LineEnd); }

    StepOutcome stepMotTopFile(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::TopFile); }

    StepOutcome stepMotBottomFile(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::BottomFile); }

    StepOutcome stepMotBlockMatch(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::BlockMatch); }

    StepOutcome stepMotFindFwd(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::FindCharForward); }

    StepOutcome stepMotFindBwd(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::FindCharBackward); }

    StepOutcome stepOpInnerContext(EditorState& s, OutboxSet& o, const CommandArgs& a)
    { return stepMotionOrOp(s, o, a, MotionKind::InnerContext); }

    // --- Roaming Primary Motion Steps (kMultiCursorMode) ---
    StepOutcome stepMcMotLeft(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::Left, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotRight(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::Right, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotUp(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::Up, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotDown(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::Down, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotWordNext(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::WordStartNext, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotWordPrev(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::WordStartPrev, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotWordEndNext(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::WordEndNext, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotWordEndPrev(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::WordEndPrev, a.m_count, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotLineStart(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::LineStart, 1U, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotLineEnd(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::LineEnd, 1U, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotBottomFile(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::BottomFile, 1U, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotBlockMatch(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        (void)applyRoamingPrimaryMotion(activeWorkspace(s.m_workspaces), MotionKind::BlockMatch, 1U, 0);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotFindFwd(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(
            activeWorkspace(s.m_workspaces),
            MotionKind::FindCharForward,
            a.m_count,
            a.m_char);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepMcMotFindBwd(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        (void)applyRoamingPrimaryMotion(
            activeWorkspace(s.m_workspaces),
            MotionKind::FindCharBackward,
            a.m_count,
            a.m_char);
        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    // --- Add Cursor Directional Steps ---
    StepOutcome stepAddCursorLeft(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Left, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepAddCursorRight(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Right, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepAddCursorUp(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Up, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepAddCursorDown(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Down, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepMcAddCursorLeft(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Left, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepMcAddCursorRight(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Right, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepMcAddCursorUp(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Up, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepMcAddCursorDown(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyAddCursorDirection(activeWorkspace(s.m_workspaces), MotionKind::Down, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    // --- Mutations, Visual Ops, Undo/Redo, Bookmarks, Macros, FIM & Agent Controls ---
    StepOutcome stepDeleteCharAt(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyDeleteChars(s, o, a.m_count, false, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepDeleteCharBehind(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyDeleteChars(s, o, a.m_count, true, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepDeleteLine(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyDeleteOrYankLines(s, o, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepYankLine(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        (void)applyDeleteOrYankLines(s, o, a.m_count, false);
        return StepOutcome{ nullptr, DamageStatusBar, false };
    }

    StepOutcome stepPasteAfter(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyPasteOperation(s, o, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepPasteBefore(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyPasteOperation(s, o, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepUndo(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyUndoOrRedoOperation(s, o, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepRedo(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyUndoOrRedoOperation(s, o, a.m_count, true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    // --- Insert Mode + Completion Popup Steps ---
    StepOutcome stepInsertEscapeCommit(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        dismissCompletionPopup(state.m_completionPopup);
        state.m_completionPopup.m_parameterHints.clear();
        commitInsertSessionOnEscape(state, outboxes);
        return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepInsertCodepoint(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        if(a.m_char == 0) return StepOutcome{};

        std::string utf8{};
        if(!appendCodepointUtf8(utf8, a.m_char)) return StepOutcome{};

        const bool ok{ applyInsertStreamText(s, o, utf8, false) };
        if(!ok) return StepOutcome{};

        const Workspace& ws{ activeWorkspaceConst(s.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(win && buf)
        {
            s.m_completionPopup.m_parameterHints.syncWithBufferAndCursor(buf->m_id, buf->m_data, win->m_cursorIndex);

            if(isCompletionDismissChar(a.m_char))
            {
                dismissCompletionPopup(s.m_completionPopup);
            }
            else
            {
                const size_t cur{ std::min(win->m_cursorIndex, buf->m_data.logicalSize()) };
                const size_t tailStart{ (cur > 2ULL) ? (cur - 2ULL) : 0ULL };
                const std::string tail{ extractGapByteSlice(buf->m_data, tailStart, cur) };
                if(shouldAutoTriggerCompletion(a.m_char, tail))
                {
                    queueCompletionRequest(s, o);
                }
            }
        }

        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepInsertNewline(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        if(s.m_completionPopup.m_active)
        {
            return stepInsertTabOrAcceptCompletion(s, o, CommandArgs{});
        }

        const bool ok{ applyInsertStreamText(s, o, "\n", true) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepInsertBackspace(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        const bool ok{ applyInsertStreamErase(s, o, 1U, true) };
        if(!ok) return StepOutcome{};

        const Workspace& ws{ activeWorkspaceConst(s.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(win && buf)
        {
            s.m_completionPopup.m_parameterHints.syncWithBufferAndCursor(buf->m_id, buf->m_data, win->m_cursorIndex);
            if(s.m_completionPopup.m_active)
            {
                queueCompletionRequest(s, o);
            }
        }

        return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepInsertDelete(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        const bool ok{ applyInsertStreamErase(s, o, a.m_count, false) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepInsertTabOrAcceptCompletion(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        if(!s.m_completionPopup.m_active)
        {
            CommandArgs tabArgs{ a };
            tabArgs.m_char = U'\t';
            return stepInsertCodepoint(s, o, tabArgs);
        }

        Workspace& ws{ activeWorkspace(s.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf) return StepOutcome{};

        UndoSpanDelta delta{};
        if(applyCompletionToBuffer(*buf, win->m_cursorIndex, s.m_completionPopup, &delta))
        {
            dismissCompletionPopup(s.m_completionPopup);
            win->snapScrollOffset(*buf, win->m_cursorIndex);
            o.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_language = buf->m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = buf->m_filePath, .m_sourceSnapshot = buf->m_data.toString() });
            return StepOutcome{ nullptr, DamageViewport | DamageStatusBar | DamageCursor, false };
        }

        return StepOutcome{};
    }

    StepOutcome stepInsertUpOrPopupPrev(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        if(s.m_completionPopup.m_active)
        {
            (void)moveCompletionSelection(s.m_completionPopup, -1);
            return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
        }

        return stepMotUp(s, o, a);
    }

    StepOutcome stepInsertDownOrPopupNext(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        if(s.m_completionPopup.m_active)
        {
            (void)moveCompletionSelection(s.m_completionPopup, 1);
            return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
        }

        return stepMotDown(s, o, a);
    }

    StepOutcome stepVisualSwapAnchor(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(s.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc) return StepOutcome{};

        win->swapSelectionAnchors();
        win->m_preferredColumn = computeVisualColumn(doc->m_data, win->m_cursorIndex);
        win->snapScrollOffset(*doc, win->m_cursorIndex);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepVisualInnerContext(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ applyVisualSelectionInnerContext(activeWorkspace(s.m_workspaces)) };
        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepVisualDelete(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        bool enterIns{ false };
        (void)applyVisualSelectionOperation(s, o, OperatorKind::Delete, false, 1U, enterIns);
        return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepVisualYank(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        bool enterIns{ false };
        (void)applyVisualSelectionOperation(s, o, OperatorKind::Yank, false, 1U, enterIns);
        return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepVisualChange(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        bool enterIns{ false };
        (void)applyVisualSelectionOperation(s, o, OperatorKind::ChangeForward, false, 1U, enterIns);
        return StepOutcome{ enterIns ? &kInsertMode : &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepVisualPaste(EditorState& s, OutboxSet& o, const CommandArgs& a)
    {
        bool enterIns{ false };
        (void)applyVisualSelectionOperation(s, o, OperatorKind::Delete, true, a.m_count, enterIns);
        return StepOutcome{ &kNormalMode, DamageViewport | DamageStatusBar | DamageCursor, false };
    }

    StepOutcome stepToggleTag(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ applyBookmarkTagToggle(s, false) };
        return StepOutcome{ nullptr, ok ? DamageViewport : DamageNone, false };
    }

    StepOutcome stepUntagLine(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ applyBookmarkTagToggle(s, true) };
        return StepOutcome{ nullptr, ok ? DamageViewport : DamageNone, false };
    }

    StepOutcome stepJumpToTagSlot(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        const bool ok{ applyJumpToBookmarkSlot(s, a.m_count) };
        return StepOutcome{ nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepToggleMacroRecord(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        if(s.m_isRecordingMacro)
        {
            s.m_isRecordingMacro = false;
            if(!s.m_macros[s.m_activeMacroSlot].m_chords.empty())
            {
                s.m_lastRepeatWasMacro = true;
            }
        }
        else
        {
            const uint32_t slot{ a.m_count % static_cast<uint32_t>(EditorState::kMacroSlotCount) };
            s.m_activeMacroSlot = slot;
            s.m_macros[slot].m_chords.clear();
            s.m_macros[slot].m_stepLabels.clear();

            s.m_isRecordingMacro = true;
        }

        syncMacroIndicatorToWindows(s);
        return StepOutcome{ nullptr, DamageStatusBar, false };
    }

    StepOutcome stepRequestExecuteMacro(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        s.m_activeMacroSlot = a.m_count % static_cast<uint32_t>(EditorState::kMacroSlotCount);
        s.m_pendingReplayCount = 1U;
        s.m_pendingReplayIsMacro = true;
        s.m_lastRepeatWasMacro = true;

        return StepOutcome{};
    }

    StepOutcome stepRequestRepeatLast(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        s.m_pendingReplayCount = std::max(1U, a.m_count);
        s.m_pendingReplayIsMacro = s.m_lastRepeatWasMacro;
        return StepOutcome{};
    }

    StepOutcome stepAgentCompleteFim(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        const Workspace& ws{ activeWorkspaceConst(s.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isColdEvicted || buf->m_isTerminal) return StepOutcome{};

        const size_t total{ buf->m_data.logicalSize() };
        const size_t cur{ std::min(win->m_cursorIndex, total) };
        const size_t windowBytes{ static_cast<size_t>(s.m_aiConfig.m_fimWindowBytes) };

        size_t pStart{ (cur > windowBytes) ? (cur - windowBytes) : 0ULL };
        while(pStart < cur && isUtf8Continuation(buf->m_data[pStart])) ++pStart;

        size_t sEnd{ std::min(total, cur + windowBytes) };
        while(sEnd > cur && sEnd < total && isUtf8Continuation(buf->m_data[sEnd])) --sEnd;

        o.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::CompleteFim, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_bufferRevision = buf->m_revision, .m_language = buf->m_language, .m_cursorOffset = cur, .m_rootDir = ws.m_activeDirectory, .m_filePath = buf->m_filePath, .m_fimPrefix = extractGapByteSlice(
            buf->m_data,
            pStart,
            cur), .m_fimSuffix = extractGapByteSlice(
            buf->m_data,
            cur,
            sEnd) });
        return StepOutcome{};
    }

    StepOutcome stepAgentTerminateActive(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        const Workspace& ws{ activeWorkspaceConst(s.m_workspaces) };
        o.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::TerminateAgent, .m_workspaceId = ws.m_id, .m_rootDir = ws.m_activeDirectory });
        return StepOutcome{};
    }

    StepOutcome stepAgentConfirmActive(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        const Workspace& ws{ activeWorkspaceConst(s.m_workspaces) };
        o.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::ConfirmAgentAction, .m_workspaceId = ws.m_id, .m_rootDir = ws.m_activeDirectory });
        return StepOutcome{};
    }

    StepOutcome stepAgentDenyActive(EditorState& s, OutboxSet& o, const CommandArgs&)
    {
        const Workspace& ws{ activeWorkspaceConst(s.m_workspaces) };
        o.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::DenyAgentAction, .m_workspaceId = ws.m_id, .m_rootDir = ws.m_activeDirectory });
        return StepOutcome{};
    }

    // --- Window & Workspace Steps ---
    StepOutcome stepSplitVertical(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ splitActiveWindow(activeWorkspace(s.m_workspaces), SplitDirection::Vertical) != nullptr };
        return StepOutcome{ nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepSplitHorizontal(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ splitActiveWindow(activeWorkspace(s.m_workspaces), SplitDirection::Horizontal) != nullptr };
        return StepOutcome{ nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepCloseActiveWindow(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(s.m_workspaces) };
        const bool ok{ closeWindowInWorkspace(ws, ws.m_activeWindowId) };
        return StepOutcome{ nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepCloseActiveBuffer(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(s.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        const BufferId closingId{ win ? win->m_bufferId : kInvalidId };
        const bool ok{ win && closeBufferInWorkspace(ws, closingId) };

        if(ok)
        {
            for(size_t i{ 0ULL }; i < s.m_terminals.size(); ++i)
            {
                if(s.m_terminals[i].m_workspaceId == ws.m_id && s.m_terminals[i].m_bufferId == closingId)
                {
                    s.m_terminals.erase(s.m_terminals.begin() + static_cast<ptrdiff_t>(i));
                    break;
                }
            }
        }

        return StepOutcome{ nullptr, ok ? (DamageViewport | DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepCloseActiveWorkspace(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const WorkspaceId closingWsId{ activeWorkspaceConst(s.m_workspaces).m_id };
        const bool ok{ closeWorkspaceAt(s.m_workspaces, s.m_workspaces.m_activeIndex) };
        if(ok)
        {
            size_t writeIdx{ 0ULL };
            for(size_t readIdx{ 0ULL }; readIdx < s.m_terminals.size(); ++readIdx)
            {
                if(s.m_terminals[readIdx].m_workspaceId != closingWsId)
                {
                    if(writeIdx != readIdx) s.m_terminals[writeIdx] = std::move(s.m_terminals[readIdx]);

                    ++writeIdx;
                }
            }
            s.m_terminals.resize(writeIdx);
        }

        return StepOutcome{ ok ? &kNormalMode : nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepTogglePreviousWorkspace(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ togglePreviousWorkspace(s.m_workspaces) };
        return StepOutcome{ ok ? &kNormalMode : nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepPreviousWorkspace(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ cycleActiveWorkspace(s.m_workspaces, -1) };
        return StepOutcome{ ok ? &kNormalMode : nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepNextWorkspace(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ cycleActiveWorkspace(s.m_workspaces, 1) };
        return StepOutcome{ ok ? &kNormalMode : nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepSwitchWorkspaceNumber(EditorState& s, OutboxSet&, const CommandArgs& a)
    {
        if(a.m_count == 0U) return StepOutcome{};

        const bool ok{ switchActiveWorkspace(s.m_workspaces, static_cast<size_t>(a.m_count - 1U)) };
        return StepOutcome{ ok ? &kNormalMode : nullptr, ok ? DamageFull : DamageNone, false };
    }

    StepOutcome stepFocusLeft(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ focusWindowInDirection(activeWorkspace(s.m_workspaces), FocusDirection::Left) };
        return StepOutcome{ nullptr, ok ? (DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepFocusRight(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ focusWindowInDirection(activeWorkspace(s.m_workspaces), FocusDirection::Right) };
        return StepOutcome{ nullptr, ok ? (DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepFocusUp(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ focusWindowInDirection(activeWorkspace(s.m_workspaces), FocusDirection::Up) };
        return StepOutcome{ nullptr, ok ? (DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    StepOutcome stepFocusDown(EditorState& s, OutboxSet&, const CommandArgs&)
    {
        const bool ok{ focusWindowInDirection(activeWorkspace(s.m_workspaces), FocusDirection::Down) };
        return StepOutcome{ nullptr, ok ? (DamageStatusBar | DamageCursor) : DamageNone, false };
    }

    // --- Menu Opener Steps ---
    StepOutcome stepOpenFindFile(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openFindFileMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenFindBuffer(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openFindBufferMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenSearchBuffer(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openSearchBufferMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenFindContentBuffers(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openFindContentBuffersMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenFindContentFiles(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openFindContentFilesMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenReplaceInBuffer(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openReplaceInBufferMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenReplaceInBuffers(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openReplaceInBuffersMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenReplaceInFiles(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openReplaceInFilesMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenSelectTag(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openSelectTagMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenSelectMacro(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openSelectMacroMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenNewFile(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openNewFileMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenWorkspaceDir(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openWorkspaceDirMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenRenameWorkspace(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openRenameWorkspaceMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenRenameTerminal(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openRenameTerminalMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenSymbolLookup(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openSymbolLookupMenu(s, o, &kNormalMode, false); }

    StepOutcome stepOpenDiagnostics(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openSymbolLookupMenu(s, o, &kNormalMode, true); }

    StepOutcome stepOpenCodeAnalysis(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openCodeAnalysisMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenHistoryGraph(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openHistoryGraphMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenJjLog(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openJjLogMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenJjDiff(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openJjDiffMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenAgentAsk(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openAgentAskMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenAgentSpawn(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openAgentSpawnMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenAgentReview(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openAgentReviewMenu(s, o, &kNormalMode); }

    StepOutcome stepOpenAiSettings(EditorState& s, OutboxSet& o, const CommandArgs&)
    { return openAiSettingsMenu(s, o, &kNormalMode); }

	StepOutcome stepOpenExternalDeps(EditorState& s, OutboxSet& o, const CommandArgs&)
{ return openExternalDepsMenu(s, o, &kNormalMode); }

    // =========================================================================
    // Static Flat Recipes & 4 Isolated Editor Mode Descriptors
    // =========================================================================

    static constexpr std::array<StepFn, 1> kRNoop{{ &stepNoop }};
    static constexpr std::array<StepFn, 1> kRQuit{{ &stepQuit }};
    static constexpr std::array<StepFn, 1> kRNormEsc{{ &stepNormalEscapeClearCursors }};
    static constexpr std::array<StepFn, 1> kRInsEsc{{ &stepInsertEscapeCommit }};

    static constexpr std::array<StepFn, 1> kRInsI{{ &stepEnterInsertHere }};
    static constexpr std::array<StepFn, 1> kRInsA{{ &stepEnterInsertAppend }};
    static constexpr std::array<StepFn, 1> kRInsShiftI{{ &stepEnterInsertLineStart }};
    static constexpr std::array<StepFn, 1> kRInsShiftA{{ &stepEnterInsertNewlineBelow }};

    static constexpr std::array<StepFn, 1> kRVisChar{{ &stepEnterVisualChar }};
    static constexpr std::array<StepFn, 1> kRVisLine{{ &stepEnterVisualLine }};
    static constexpr std::array<StepFn, 1> kRVisTogChar{{ &stepVisualToggleCharOrExit }};
    static constexpr std::array<StepFn, 1> kRVisTogLine{{ &stepVisualToggleLineOrExit }};

    static constexpr std::array<StepFn, 1> kRVisEsc{{ &stepExitVisualToNormal }};

    static constexpr std::array<StepFn, 1> kRMcEnter{{ &stepEnterMultiCursorMode }};
    static constexpr std::array<StepFn, 1> kRMcExit{{ &stepExitMultiCursorMode }};
    static constexpr std::array<StepFn, 1> kRMcToggle{{ &stepMcToggleCursorAtPrimary }};

    static constexpr std::array<StepFn, 1> kRMotLeft{{ &stepMotLeft }};
    static constexpr std::array<StepFn, 1> kRMotRight{{ &stepMotRight }};
    static constexpr std::array<StepFn, 1> kRMotUp{{ &stepMotUp }};
    static constexpr std::array<StepFn, 1> kRMotDown{{ &stepMotDown }};

    static constexpr std::array<StepFn, 1> kRMotW{{ &stepMotWordNext }};
    static constexpr std::array<StepFn, 1> kRMotShiftW{{ &stepMotWordPrev }};
    static constexpr std::array<StepFn, 1> kRMotE{{ &stepMotWordEndNext }};
    static constexpr std::array<StepFn, 1> kRMotShiftE{{ &stepMotWordEndPrev }};

    static constexpr std::array<StepFn, 1> kRMot0{{ &stepMotLineStart }};
    static constexpr std::array<StepFn, 1> kRMotEnd{{ &stepMotLineEnd }};
    static constexpr std::array<StepFn, 1> kRMotTop{{ &stepMotTopFile }};
    static constexpr std::array<StepFn, 1> kRMotBot{{ &stepMotBottomFile }};

    static constexpr std::array<StepFn, 1> kRMotBlock{{ &stepMotBlockMatch }};
    static constexpr std::array<StepFn, 1> kRMotFindF{{ &stepMotFindFwd }};
    static constexpr std::array<StepFn, 1> kRMotFindB{{ &stepMotFindBwd }};
    static constexpr std::array<StepFn, 1> kROpInner{{ &stepOpInnerContext }};

    static constexpr std::array<StepFn, 1> kRMcLeft{{ &stepMcMotLeft }};
    static constexpr std::array<StepFn, 1> kRMcRight{{ &stepMcMotRight }};
    static constexpr std::array<StepFn, 1> kRMcUp{{ &stepMcMotUp }};
    static constexpr std::array<StepFn, 1> kRMcDown{{ &stepMcMotDown }};

    static constexpr std::array<StepFn, 1> kRMcW{{ &stepMcMotWordNext }};
    static constexpr std::array<StepFn, 1> kRMcShiftW{{ &stepMcMotWordPrev }};
    static constexpr std::array<StepFn, 1> kRMcE{{ &stepMcMotWordEndNext }};
    static constexpr std::array<StepFn, 1> kRMcShiftE{{ &stepMcMotWordEndPrev }};

    static constexpr std::array<StepFn, 1> kRMc0{{ &stepMcMotLineStart }};
    static constexpr std::array<StepFn, 1> kRMcEnd{{ &stepMcMotLineEnd }};
    static constexpr std::array<StepFn, 1> kRMcBot{{ &stepMcMotBottomFile }};
    static constexpr std::array<StepFn, 1> kRMcBlock{{ &stepMcMotBlockMatch }};

    static constexpr std::array<StepFn, 1> kRMcFindF{{ &stepMcMotFindFwd }};
    static constexpr std::array<StepFn, 1> kRMcFindB{{ &stepMcMotFindBwd }};

    static constexpr std::array<StepFn, 1> kRAddCurL{{ &stepAddCursorLeft }};
    static constexpr std::array<StepFn, 1> kRAddCurR{{ &stepAddCursorRight }};
    static constexpr std::array<StepFn, 1> kRAddCurU{{ &stepAddCursorUp }};
    static constexpr std::array<StepFn, 1> kRAddCurD{{ &stepAddCursorDown }};

    static constexpr std::array<StepFn, 1> kRMcAddL{{ &stepMcAddCursorLeft }};
    static constexpr std::array<StepFn, 1> kRMcAddR{{ &stepMcAddCursorRight }};
    static constexpr std::array<StepFn, 1> kRMcAddU{{ &stepMcAddCursorUp }};
    static constexpr std::array<StepFn, 1> kRMcAddD{{ &stepMcAddCursorDown }};

    static constexpr std::array<StepFn, 1> kRDelAt{{ &stepDeleteCharAt }};
    static constexpr std::array<StepFn, 1> kRDelBehind{{ &stepDeleteCharBehind }};
    static constexpr std::array<StepFn, 1> kRDelLine{{ &stepDeleteLine }};
    static constexpr std::array<StepFn, 1> kRYankLine{{ &stepYankLine }};

    static constexpr std::array<StepFn, 1> kRPasteA{{ &stepPasteAfter }};
    static constexpr std::array<StepFn, 1> kRPasteB{{ &stepPasteBefore }};
    static constexpr std::array<StepFn, 1> kRUndo{{ &stepUndo }};
    static constexpr std::array<StepFn, 1> kRRedo{{ &stepRedo }};

    static constexpr std::array<StepFn, 1> kRInsChar{{ &stepInsertCodepoint }};
    static constexpr std::array<StepFn, 1> kRInsNl{{ &stepInsertNewline }};
    static constexpr std::array<StepFn, 1> kRInsBs{{ &stepInsertBackspace }};
    static constexpr std::array<StepFn, 1> kRInsDel{{ &stepInsertDelete }};

    static constexpr std::array<StepFn, 1> kRInsTab{{ &stepInsertTabOrAcceptCompletion }};
    static constexpr std::array<StepFn, 1> kRInsUp{{ &stepInsertUpOrPopupPrev }};
    static constexpr std::array<StepFn, 1> kRInsDown{{ &stepInsertDownOrPopupNext }};

    static constexpr std::array<StepFn, 1> kRVisSwap{{ &stepVisualSwapAnchor }};
    static constexpr std::array<StepFn, 1> kRVisInner{{ &stepVisualInnerContext }};
    static constexpr std::array<StepFn, 1> kRVisDel{{ &stepVisualDelete }};
    static constexpr std::array<StepFn, 1> kRVisYank{{ &stepVisualYank }};

    static constexpr std::array<StepFn, 1> kRVisChg{{ &stepVisualChange }};
    static constexpr std::array<StepFn, 1> kRVisPaste{{ &stepVisualPaste }};

    static constexpr std::array<StepFn, 1> kRTagTog{{ &stepToggleTag }};
    static constexpr std::array<StepFn, 1> kRTagOff{{ &stepUntagLine }};
    static constexpr std::array<StepFn, 1> kRTagJump{{ &stepJumpToTagSlot }};

    static constexpr std::array<StepFn, 1> kRMacroRec{{ &stepToggleMacroRecord }};
    static constexpr std::array<StepFn, 1> kRMacroExec{{ &stepRequestExecuteMacro }};
    static constexpr std::array<StepFn, 1> kRRepeat{{ &stepRequestRepeatLast }};

    static constexpr std::array<StepFn, 1> kRAgentFim{{ &stepAgentCompleteFim }};
    static constexpr std::array<StepFn, 1> kRAgentTerm{{ &stepAgentTerminateActive }};
    static constexpr std::array<StepFn, 1> kRAgentYes{{ &stepAgentConfirmActive }};
    static constexpr std::array<StepFn, 1> kRAgentNo{{ &stepAgentDenyActive }};

    static constexpr std::array<StepFn, 1> kRCreateTerm{{ &stepCreateTerminal }};

    static constexpr std::array<StepFn, 1> kRSplitV{{ &stepSplitVertical }};
    static constexpr std::array<StepFn, 1> kRSplitH{{ &stepSplitHorizontal }};
    static constexpr std::array<StepFn, 1> kRCloseWin{{ &stepCloseActiveWindow }};
    static constexpr std::array<StepFn, 1> kRCloseBuf{{ &stepCloseActiveBuffer }};

    static constexpr std::array<StepFn, 1> kRCloseWs{{ &stepCloseActiveWorkspace }};
    static constexpr std::array<StepFn, 1> kRTogPrevWs{{ &stepTogglePreviousWorkspace }};
    static constexpr std::array<StepFn, 1> kRPrevWs{{ &stepPreviousWorkspace }};
    static constexpr std::array<StepFn, 1> kRNextWs{{ &stepNextWorkspace }};

    static constexpr std::array<StepFn, 1> kRSwitchWsN{{ &stepSwitchWorkspaceNumber }};

    static constexpr std::array<StepFn, 1> kRFocL{{ &stepFocusLeft }};
    static constexpr std::array<StepFn, 1> kRFocR{{ &stepFocusRight }};
    static constexpr std::array<StepFn, 1> kRFocU{{ &stepFocusUp }};
    static constexpr std::array<StepFn, 1> kRFocD{{ &stepFocusDown }};

    static constexpr std::array<StepFn, 1> kRFindFile{{ &stepOpenFindFile }};
    static constexpr std::array<StepFn, 1> kRFindBuf{{ &stepOpenFindBuffer }};
    static constexpr std::array<StepFn, 1> kRSearchBuf{{ &stepOpenSearchBuffer }};
    static constexpr std::array<StepFn, 1> kRFindCBufs{{ &stepOpenFindContentBuffers }};

    static constexpr std::array<StepFn, 1> kRFindCFiles{{ &stepOpenFindContentFiles }};
    static constexpr std::array<StepFn, 1> kRRepBuf{{ &stepOpenReplaceInBuffer }};
    static constexpr std::array<StepFn, 1> kRRepBufs{{ &stepOpenReplaceInBuffers }};
    static constexpr std::array<StepFn, 1> kRRepFiles{{ &stepOpenReplaceInFiles }};

    static constexpr std::array<StepFn, 1> kRSelTag{{ &stepOpenSelectTag }};
    static constexpr std::array<StepFn, 1> kRSelMacro{{ &stepOpenSelectMacro }};
    static constexpr std::array<StepFn, 1> kRNewFile{{ &stepOpenNewFile }};
    static constexpr std::array<StepFn, 1> kRWsDir{{ &stepOpenWorkspaceDir }};

    static constexpr std::array<StepFn, 1> kRRenWs{{ &stepOpenRenameWorkspace }};
    static constexpr std::array<StepFn, 1> kRRenTerm{{ &stepOpenRenameTerminal }};
    static constexpr std::array<StepFn, 1> kRSymLook{{ &stepOpenSymbolLookup }};
    static constexpr std::array<StepFn, 1> kRDiag{{ &stepOpenDiagnostics }};

    static constexpr std::array<StepFn, 1> kRCodeAnal{{ &stepOpenCodeAnalysis }};
    static constexpr std::array<StepFn, 1> kRHistGraph{{ &stepOpenHistoryGraph }};
    static constexpr std::array<StepFn, 1> kRJjLog{{ &stepOpenJjLog }};
    static constexpr std::array<StepFn, 1> kRJjDiff{{ &stepOpenJjDiff }};

    static constexpr std::array<StepFn, 1> kRAgentAsk{{ &stepOpenAgentAsk }};
    static constexpr std::array<StepFn, 1> kRAgentSpw{{ &stepOpenAgentSpawn }};
    static constexpr std::array<StepFn, 1> kRAgentRev{{ &stepOpenAgentReview }};
    static constexpr std::array<StepFn, 1> kRAiSet{{ &stepOpenAiSettings }};

    static constexpr std::array<StepFn, 1> kRExtDeps{{ &stepOpenExternalDeps }};

    // --- Shared Leader & Prefix Sub-Tables ---
	static constexpr std::array<KeyEntry, 8> kGlobalSubTable{{
	    { U'q', kRQuit },
	    { U'n', kRNewFile },
	    { U'a', kRCodeAnal },
	    { U'e', kRExtDeps },
	    { U't', kRCreateTerm },
	    { U'T', kRRenTerm },
	    { U'h', kRJjLog },
	    { U'd', kRJjDiff },
	}};

    static constexpr std::array<KeyEntry, 10> kWindowSubTable{{
        { U'v', kRSplitV },
        { U'h', kRSplitH },
        { U'c', kRCloseWin },
        { U'b', kRCloseBuf },
        { U'n', kRWsDir },
        { U'N', kRCloseWs },
        { U'r', kRRenWs },
        { U'w', kRTogPrevWs },
        { U'[', kRPrevWs },
        { U']', kRNextWs },
    }};

    static constexpr std::array<KeyEntry, 5> kSearchSubTable{{
        { U'f', kRFindFile },
        { U'b', kRFindBuf },
        { U's', kRSearchBuf },
        { U'c', kRFindCBufs },
        { U'a', kRFindCFiles },
    }};

    static constexpr std::array<KeyEntry, 3> kReplaceSubTable{{
        { U's', kRRepBuf },
        { U'c', kRRepBufs },
        { U'a', kRRepFiles },
    }};

    static constexpr std::array<KeyEntry, 8> kAgentSubTable{{
        { U'a', kRAgentAsk },
        { U'c', kRAgentFim },
        { U'g', kRAgentSpw },
        { U't', kRAgentTerm },
        { U'y', kRAgentYes },
        { U'n', kRAgentNo },
        { U'r', kRAgentRev },
        { U's', kRAiSet },
    }};

    static constexpr std::array<PrefixEntry, 2> kSpaceSubPrefixes{{
        { U';', kGlobalSubTable },
        { U'w', kWindowSubTable },
    }};

    static constexpr std::array<KeyEntry, 1> kCountedSpaceBindings{{
        { U'w', kRSwitchWsN },
    }};

    static constexpr std::array<KeyEntry, 6> kSpaceDirectTable{{
        { KeyEscape, kRNoop },
        { U't',      kRSelTag },
        { U'.',      kRSelMacro },
        { U'u',      kRHistGraph },
        { U'h',      kRSymLook },
        { U'H',      kRDiag },
    }};

    static constexpr std::array<PrefixEntry, 4> kModalPrefixes{{
        { U' ', kSpaceDirectTable },
        { U's', kSearchSubTable },
        { U'r', kReplaceSubTable },
        { U'm', kAgentSubTable },
    }};

    // --- 1. Isolated Normal Mode ---
    static constexpr std::array<KeyEntry, 2> kNormalCharArgs{{
        { U'f', kRMotFindF },
        { U'F', kRMotFindB },
    }};

    static constexpr std::array<KeyEntry, 3> kNormalCountedOverrides{{
        { U't', kRTagJump },
        { U'.', kRMacroExec },
        { U'>', kRMacroRec },
    }};

    static constexpr std::array<OperatorEntry, 4> kNormalOperators{{
        { U'd', OperatorKind::Delete,         kRDelLine },
        { U'c', OperatorKind::ChangeForward,  {} },
        { U'C', OperatorKind::ChangeBackward, {} },
        { U'y', OperatorKind::Yank,           kRYankLine },
    }};

    static constexpr std::array<KeyEntry, 14> kNormalOperatorMotions{{
        { U'w', kRMotW },
        { U'W', kRMotShiftW },
        { U'e', kRMotE },
        { U'E', kRMotShiftE },
        { U'h', kRMotLeft },
        { U'j', kRMotDown },
        { U'k', kRMotUp },
        { U'l', kRMotRight },
        { U'0', kRMot0 },
        { U'$', kRMotEnd },
        { U'g', kRMotTop },
        { U'G', kRMotBot },
        { U'%', kRMotBlock },
        { U'i', kROpInner },
    }};

    static constexpr std::array<KeyEntry, 54> kNormalDirect{{
        { KeyEscape,         kRNormEsc },
        { KeyEnter,          kRMotDown },
        { U'i',              kRInsI },
        { U'a',              kRInsA },
        { U'I',              kRInsShiftI },
        { U'A',              kRInsShiftA },
        { U'v',              kRVisChar },
        { U'V',              kRVisLine },
        { U'b',              kRMcEnter },
        { U'h',              kRMotLeft },
        { U'j',              kRMotDown },
        { U'k',              kRMotUp },
        { U'l',              kRMotRight },
        { KeyLeft,           kRMotLeft },
        { KeyDown,           kRMotDown },
        { KeyUp,             kRMotUp },
        { KeyRight,          kRMotRight },
        { KeyHome,           kRMot0 },
        { KeyEnd,            kRMotEnd },
        { U'w',              kRMotW },
        { U'W',              kRMotShiftW },
        { U'e',              kRMotE },
        { U'E',              kRMotShiftE },
        { U'$',              kRMotEnd },
        { U'%',              kRMotBlock },
        { U'g',              kRMotTop },
        { U'G',              kRMotBot },
        { U'H',              kRAddCurL },
        { U'J',              kRAddCurD },
        { U'K',              kRAddCurU },
        { U'L',              kRAddCurR },
        { U'x',              kRDelAt },
        { KeyDelete,         kRDelAt },
        { U'X',              kRDelBehind },
        { U'p',              kRPasteA },
        { U'P',              kRPasteB },
        { U'u',              kRUndo },
        { U'U',              kRRedo },
        { U't',              kRTagTog },
        { U'T',              kRTagOff },
        { U'.',              kRRepeat },
        { U'/',              kRSearchBuf },
        { U'c' | KeyModCtrl, kRYankLine },
        { U'h' | KeyModCtrl, kRFocL },
        { U'l' | KeyModCtrl, kRFocR },
        { U'k' | KeyModCtrl, kRFocU },
        { U'j' | KeyModCtrl, kRFocD },
        { KeyLineFeed,       kRFocD },
        { U'h' | KeyModAlt,  kRFocL },
        { U'l' | KeyModAlt,  kRFocR },
        { U'k' | KeyModAlt,  kRFocU },
        { U'j' | KeyModAlt,  kRFocD },
        { KeyBackspace,      kRFocL },
        { KeyTab,            kRNoop },
    }};

    const Mode kNormalMode{
        .m_name = "NORMAL",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_onZeroNoCount = kRMot0,
            .m_direct = kNormalDirect,
            .m_countedDirect = kNormalCountedOverrides,
            .m_charArg = kNormalCharArgs,
            .m_prefixes = kModalPrefixes,
            .m_subPrefixes = kSpaceSubPrefixes,
            .m_countedSub = kCountedSpaceBindings,
            .m_operators = kNormalOperators,
            .m_motions = kNormalOperatorMotions,
        }
    };

    // --- 2. Isolated Insert Mode ---
    static constexpr std::array<KeyEntry, 16> kInsertDirect{{
        { KeyEscape,         kRInsEsc },
        { KeyEnter,          kRInsNl },
        { KeyBackspace,      kRInsBs },
        { KeyDelete,         kRInsDel },
        { KeyTab,            kRInsTab },
        { KeyLeft,           kRMotLeft },
        { KeyRight,          kRMotRight },
        { KeyUp,             kRInsUp },
        { KeyDown,           kRInsDown },
        { KeyHome,           kRMot0 },
        { KeyEnd,            kRMotEnd },
        { U'c' | KeyModCtrl, kRYankLine },
        { U'h' | KeyModCtrl, kRFocL },
        { U'l' | KeyModCtrl, kRFocR },
        { U'k' | KeyModCtrl, kRFocU },
        { U'j' | KeyModCtrl, kRFocD },
    }};

    const Mode kInsertMode{
        .m_name = "INSERT",
        .m_cursorStyle = 1U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeDirectStream,
        .m_map = ChordMap{
            .m_onUnmappedPrintable = kRInsChar,
            .m_direct = kInsertDirect,
        }
    };

    // --- 3. Isolated Visual Mode (Operators fire immediately — zero pending operator state) ---
    static constexpr std::array<KeyEntry, 45> kVisualDirect{{
        { KeyEscape,         kRVisEsc },
        { KeyEnter,          kRMotDown },
        { U'v',              kRVisTogChar },
        { U'V',              kRVisTogLine },
        { U'o',              kRVisSwap },
        { U'i',              kRVisInner },
        { U'd',              kRVisDel },
        { U'x',              kRVisDel },
        { U'X',              kRVisDel },
        { KeyDelete,         kRVisDel },
        { U'y',              kRVisYank },
        { U'c' | KeyModCtrl, kRVisYank },
        { U'c',              kRVisChg },
        { U'C',              kRVisChg },
        { U'p',              kRVisPaste },
        { U'P',              kRVisPaste },
        { U'b',              kRMcEnter },
        { U'h',              kRMotLeft },
        { U'j',              kRMotDown },
        { U'k',              kRMotUp },
        { U'l',              kRMotRight },
        { KeyLeft,           kRMotLeft },
        { KeyDown,           kRMotDown },
        { KeyUp,             kRMotUp },
        { KeyRight,          kRMotRight },
        { KeyHome,           kRMot0 },
        { KeyEnd,            kRMotEnd },
        { U'w',              kRMotW },
        { U'W',              kRMotShiftW },
        { U'e',              kRMotE },
        { U'E',              kRMotShiftE },
        { U'$',              kRMotEnd },
        { U'%',              kRMotBlock },
        { U'g',              kRMotTop },
        { U'G',              kRMotBot },
        { U'/',              kRSearchBuf },
        { U'h' | KeyModCtrl, kRFocL },
        { U'l' | KeyModCtrl, kRFocR },
        { U'k' | KeyModCtrl, kRFocU },
        { U'j' | KeyModCtrl, kRFocD },
        { KeyLineFeed,       kRFocD },
        { U'h' | KeyModAlt,  kRFocL },
        { U'l' | KeyModAlt,  kRFocR },
        { U'k' | KeyModAlt,  kRFocU },
        { U'j' | KeyModAlt,  kRFocD },
    }};

    const Mode kVisualMode{
        .m_name = "VISUAL",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_BLUE,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_onZeroNoCount = kRMot0,
            .m_direct = kVisualDirect,
            .m_charArg = kNormalCharArgs,
            .m_prefixes = kModalPrefixes,
            .m_subPrefixes = kSpaceSubPrefixes,
            .m_countedSub = kCountedSpaceBindings,
        }
    };

    // --- 4. Isolated Multi-Cursor Roaming Mode (100% separated from Normal/Visual) ---
    static constexpr std::array<KeyEntry, 2> kMcCharArgs{{
        { U'f', kRMcFindF },
        { U'F', kRMcFindB },
    }};

    static constexpr std::array<KeyEntry, 33> kMultiCursorDirect{{
        { KeyEscape,         kRMcExit },
        { KeyEnter,          kRMcDown },
        { U'g',              kRMcToggle },
        { U'h',              kRMcLeft },
        { U'j',              kRMcDown },
        { U'k',              kRMcUp },
        { U'l',              kRMcRight },
        { KeyLeft,           kRMcLeft },
        { KeyDown,           kRMcDown },
        { KeyUp,             kRMcUp },
        { KeyRight,          kRMcRight },
        { KeyHome,           kRMc0 },
        { KeyEnd,            kRMcEnd },
        { U'w',              kRMcW },
        { U'W',              kRMcShiftW },
        { U'e',              kRMcE },
        { U'E',              kRMcShiftE },
        { U'$',              kRMcEnd },
        { U'%',              kRMcBlock },
        { U'G',              kRMcBot },
        { U'H',              kRMcAddL },
        { U'J',              kRMcAddD },
        { U'K',              kRMcAddU },
        { U'L',              kRMcAddR },
        { U'h' | KeyModCtrl, kRFocL },
        { U'l' | KeyModCtrl, kRFocR },
        { U'k' | KeyModCtrl, kRFocU },
        { U'j' | KeyModCtrl, kRFocD },
        { KeyLineFeed,       kRFocD },
        { U'h' | KeyModAlt,  kRFocL },
        { U'l' | KeyModAlt,  kRFocR },
        { U'k' | KeyModAlt,  kRFocU },
        { U'j' | KeyModAlt,  kRFocD },
    }};

    const Mode kMultiCursorMode{
        .m_name = "MULTICURSOR",
        .m_cursorStyle = 0U,
        .m_cursorColor = FOREGROUND,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_onZeroNoCount = kRMc0,
            .m_direct = kMultiCursorDirect,
            .m_charArg = kMcCharArgs,
            .m_prefixes = kModalPrefixes,
            .m_subPrefixes = kSpaceSubPrefixes,
            .m_countedSub = kCountedSpaceBindings,
        }
    };
}