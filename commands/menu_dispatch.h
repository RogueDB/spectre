#ifndef MENU_DISPATCH_H
#define MENU_DISPATCH_H

#include "actor/input.h"
#include "compositor/compositor.h"
#include "document/buffer.h"

namespace rogue
{
    void refreshGraphMenuPreview(Compositor& compositor);
    void openHistoryMenu(Compositor& compositor);
    void openJjDiffMenu(Compositor& compositor);
    void openJjLogMenu(Compositor& compositor);

    void refreshPreviewForMenu(Compositor& compositor, Buffer& scratchPreview);
    void acceptActiveMenu(Compositor& compositor, Buffer& scratchPreview);
    void handleMenuCommand(Compositor& compositor, const MultiCommand& cmd, Buffer& scratchPreview);
}

#endif // MENU_DISPATCH_H
