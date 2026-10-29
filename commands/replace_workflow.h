#ifndef COMMANDS_REPLACE_WORKFLOW_H
#define COMMANDS_REPLACE_WORKFLOW_H

#include <string>
#include <string_view>
#include <vector>

#include "actor/input.h"
#include "actor/user.h"
#include "compositor/compositor.h"
#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "view/menu_model.h"
#include "workspace/workspace.h"

namespace rogue
{
    [[nodiscard]] bool isReplaceMenuSource(const MenuSession& session) noexcept;

    void openReplaceMenu(
        Compositor& compositor,
        User& user,
        MenuSession& session,
        ActiveMenuSource source,
        Buffer& scratchPreview);

    void toggleReplaceSelection(MenuSession& session);

    void applyReplacementsToText(
        std::string& text,
        const std::vector<const ReplaceMatchItem*>& enabledItems,
        std::string_view replacement);

    void executeReplaceWorkflow(
        Compositor& compositor,
        MenuSession& session,
        Workspace& ws,
        User& user);

    // Populates scratchPreview for an active Replace match; returns false when no match preview applies
    [[nodiscard]] bool refreshReplacePreview(Compositor& compositor, Buffer& scratchPreview);

    // Handles all Replace menu navigation, input editing, and execution
    void handleReplaceMenuCommand(
        Compositor& compositor,
        const MultiCommand& cmd,
        Buffer& scratchPreview);
}

#endif // COMMANDS_REPLACE_WORKFLOW_H
