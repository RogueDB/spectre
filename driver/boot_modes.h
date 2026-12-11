#ifndef DRIVER_BOOT_MODES_H
#define DRIVER_BOOT_MODES_H

#include "input/input.h"
#include "protocol/types.h"
#include "state/editor_state.h"
#include "view/compositor.h"

namespace rogue
{
    [[nodiscard]] CursorHighlight computeActiveCursorHighlight(const Workspace& ws, uint32_t cursorColor) noexcept;
    [[nodiscard]] bool isNonRepeatableModeStep(StepFn step) noexcept;

    // Mode lifecycle & transitions
    StepOutcome stepNoop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepQuit(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepNormalEscapeClearCursors(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepInsertEscapeCommit(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepEnterInsertHere(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepEnterInsertAppend(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepEnterInsertLineStart(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepEnterInsertNewlineBelow(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepEnterVisualChar(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepEnterVisualLine(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepVisualToggleCharOrExit(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepVisualToggleLineOrExit(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepExitVisualToNormal(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepEnterMultiCursorMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepExitMultiCursorMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMcToggleCursorAtPrimary(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    // Lockstep Motions (Normal & Visual) + Operator-Aware Motion Dispatcher
    StepOutcome stepMotionOrOp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args, MotionKind kind);
    StepOutcome stepMotLeft(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotRight(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotUp(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMotDown(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotWordNext(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotWordPrev(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotWordEndNext(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMotWordEndPrev(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotLineStart(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotLineEnd(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotTopFile(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMotBottomFile(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotBlockMatch(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotFindFwd(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMotFindBwd(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepOpInnerContext(EditorState& s, OutboxSet& o, const CommandArgs& a);

    // Roaming Primary Motions (Isolated kMultiCursorMode ONLY)
    StepOutcome stepMcMotLeft(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotRight(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotUp(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotDown(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMcMotWordNext(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotWordPrev(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotWordEndNext(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotWordEndPrev(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMcMotLineStart(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotLineEnd(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotBottomFile(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotBlockMatch(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMcMotFindFwd(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcMotFindBwd(EditorState& s, OutboxSet& o, const CommandArgs& a);

    // Add-Cursor Directional Steps (H/J/K/L)
    StepOutcome stepAddCursorLeft(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepAddCursorRight(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepAddCursorUp(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepAddCursorDown(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepMcAddCursorLeft(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcAddCursorRight(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcAddCursorUp(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepMcAddCursorDown(EditorState& s, OutboxSet& o, const CommandArgs& a);

    // Text Mutations, Visual Operations, Undo/Redo, Bookmarks, Macros, FIM
    StepOutcome stepDeleteCharAt(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepDeleteCharBehind(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepDeleteLine(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepYankLine(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepPasteAfter(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepPasteBefore(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepUndo(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepRedo(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepInsertCodepoint(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepInsertNewline(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepInsertBackspace(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepInsertDelete(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepVisualSwapAnchor(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepVisualInnerContext(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepVisualDelete(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepVisualYank(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepVisualChange(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepVisualPaste(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepToggleTag(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepUntagLine(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepJumpToTagSlot(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepToggleMacroRecord(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepRequestExecuteMacro(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepRequestRepeatLast(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepAgentCompleteFim(EditorState& s, OutboxSet& o, const CommandArgs& a);

    // Window & Workspace steps
    StepOutcome stepSplitVertical(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepSplitHorizontal(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepCloseActiveWindow(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepCloseActiveBuffer(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepCloseActiveWorkspace(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTogglePreviousWorkspace(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepPreviousWorkspace(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepNextWorkspace(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepSwitchWorkspaceNumber(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepFocusLeft(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepFocusRight(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepFocusUp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepFocusDown(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    // Menu opener steps
    StepOutcome stepOpenFindFile(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenFindBuffer(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenSearchBuffer(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenFindContentBuffers(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepOpenFindContentFiles(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenReplaceInBuffer(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenReplaceInBuffers(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenReplaceInFiles(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepOpenSelectTag(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenSelectMacro(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenNewFile(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenWorkspaceDir(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepOpenRenameWorkspace(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenRenameTerminal(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenSymbolLookup(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenDiagnostics(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepOpenCodeAnalysis(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenHistoryGraph(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenJjLog(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenJjDiff(EditorState& s, OutboxSet& o, const CommandArgs& a);

    StepOutcome stepOpenAgentAsk(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenAgentSpawn(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenAgentReview(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenAiSettings(EditorState& s, OutboxSet& o, const CommandArgs& a);
    
    // Add inside namespace rogue in v2/driver/boot_modes.h:
    [[nodiscard]] bool tryActivateTerminalInsert(EditorState& state, StepOutcome& outOutcome) noexcept;
    StepOutcome stepAgentTerminateActive(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepAgentConfirmActive(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepAgentDenyActive(EditorState& s, OutboxSet& o, const CommandArgs& a);
    
    StepOutcome stepInsertTabOrAcceptCompletion(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepInsertUpOrPopupPrev(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepInsertDownOrPopupNext(EditorState& s, OutboxSet& o, const CommandArgs& a);
    StepOutcome stepOpenExternalDeps(EditorState& s, OutboxSet& o, const CommandArgs& a);

    extern const Mode kNormalMode;
    extern const Mode kInsertMode;
    extern const Mode kVisualMode;
    extern const Mode kMultiCursorMode;
}

#endif // DRIVER_BOOT_MODES_H