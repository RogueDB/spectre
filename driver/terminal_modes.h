#ifndef DRIVER_TERMINAL_MODES_H
#define DRIVER_TERMINAL_MODES_H

#include "input/input.h"
#include "protocol/types.h"
#include "state/editor_state.h"

namespace rogue
{
    void updateTerminalPromptForCdCommand(LiveTerminalSession& session, std::string_view rawCommand);

    StepOutcome stepCreateTerminal(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermExitToNormal(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermAppendChar(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermCommitLine(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepTermBackspace(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermDelete(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermCursorLeft(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermCursorRight(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepTermCursorHome(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermCursorEnd(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermHistoryUp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepTermHistoryDown(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepTermInterrupt(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    extern const Mode kTerminalInsertMode;
}

#endif // DRIVER_TERMINAL_MODES_H