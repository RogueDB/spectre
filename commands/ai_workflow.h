#ifndef COMMANDS_AI_WORKFLOW_H
#define COMMANDS_AI_WORKFLOW_H

#include "actor/input.h"
#include "actor/user.h"
#include "compositor/compositor.h"
#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "view/window.h"
#include "workspace/workspace.h"

namespace rogue
{
    [[nodiscard]] bool isAiMenuSource(const MenuSession& session) noexcept;

    [[nodiscard]] bool refreshAiMenuPreview(Compositor& compositor, Buffer& scratchPreview);
    bool acceptAiMenu(Compositor& compositor, Buffer& scratchPreview);
    [[nodiscard]] bool handleAiMenuAction(
        Compositor& compositor,
        const MultiCommand& cmd,
        Buffer& scratchPreview);

    [[nodiscard]] bool executeAiEditorCommand(
        Compositor& compositor,
        Workspace& ws,
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        Buffer& scratchPreview);

    void reloadAiConfigIfNeeded(
        Compositor& compositor,
        Workspace& ws,
        const Buffer& savedBuf);
}

#endif // COMMANDS_AI_WORKFLOW_H