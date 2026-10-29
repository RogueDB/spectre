#ifndef EDITOR_COMMANDS_H
#define EDITOR_COMMANDS_H

#include <cstdint>
#include <vector>

#include "actor/input.h"
#include "actor/user.h"
#include "compositor/compositor.h"
#include "document/buffer.h"
#include "view/window.h"
#include "workspace/workspace.h"

namespace rogue
{
    void executeOperatorSpanCommand(
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        Workspace* ws = nullptr);

    void replayMacroSteps(
        Compositor& compositor,
        const std::vector<MultiCommand>& steps,
        uint32_t repeatCount,
        bool& running,
        Buffer& scratchPreview);

    bool executeMacroAndRepeatCommand(
        Compositor& compositor,
        const MultiCommand& cmd,
        bool& running,
        Buffer& scratchPreview);

    bool executeMenuAndTagCommand(
        Compositor& compositor,
        Workspace& ws,
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        Buffer& scratchPreview);

    bool executeWindowAndModeCommand(
        Compositor& compositor,
        Workspace& ws,
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        bool& running);

    void executeMutationAndMotionCommand(
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        Workspace* ws = nullptr);

    void executeEditorCommand(
        Compositor& compositor,
        const MultiCommand& cmd,
        bool& running,
        Buffer& scratchPreview);
}

#endif // EDITOR_COMMANDS_H
