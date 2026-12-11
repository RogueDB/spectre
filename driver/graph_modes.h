#ifndef DRIVER_GRAPH_MODES_H
#define DRIVER_GRAPH_MODES_H

#include "input/input.h"
#include "protocol/types.h"
#include "state/editor_state.h"

namespace rogue
{
    void queueGraphRowsQuery(EditorState& state, OutboxSet& outboxes);
    void queueGraphPreviewQuery(EditorState& state, OutboxSet& outboxes);
    void queueGraphMutationOp(EditorState& state, OutboxSet& outboxes, GraphOpKind op);

    // Openers for History Tree (Space + u), Jujutsu Log (Space + ; + h), and Jujutsu Diff (Space + ; + d)
    [[nodiscard]] StepOutcome openHistoryGraphMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openJjLogMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openJjDiffMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);

    // Flat steps (call depth 1, zero step-to-step calls, zero anonymous functions)
    StepOutcome stepGraphNoop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphClose(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphEnterFilterMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphExitFilterMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphEnterPreviewMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphExitPreviewMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphFilterAppendChar(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphFilterBackspace(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphQueryRows(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphQueryPreview(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphMoveDown(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphMoveUp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphMoveTop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphMoveBottom(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphToggleMark(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphClearMarksAndPins(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphPinA(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphPinB(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphToggleDiffPreview(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphRewind(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphReplay(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphMerge(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphSplit(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphPreviewScrollDown(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphPreviewScrollUp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphPreviewScrollRight(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphPreviewScrollLeft(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphPreviewScrollTop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphPreviewScrollBottom(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    extern const Mode kGraphListMode;
    extern const Mode kGraphFilterMode;
    extern const Mode kGraphPreviewMode;
}

#endif // DRIVER_GRAPH_MODES_H