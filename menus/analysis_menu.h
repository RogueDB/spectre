#ifndef MENUS_ANALYSIS_MENU_H
#define MENUS_ANALYSIS_MENU_H

#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "workspace/workspace.h"

namespace rogue
{
    void refreshCodeAnalysisPreview(Workspace& ws, MenuSession& session, Buffer& scratchPreview);
    void saveCodeAnalysisViewState(const MenuSession& session, CodeAnalysisViewState& outState);
    void restoreCodeAnalysisSelection(MenuSession& session, const CodeAnalysisViewState& state);
}

#endif // MENUS_ANALYSIS_MENU_H