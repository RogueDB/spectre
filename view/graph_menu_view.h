#ifndef VIEW_GRAPH_MENU_VIEW_H
#define VIEW_GRAPH_MENU_VIEW_H

#include <cstdint>

#include "graph_menu_model.h"
#include "view_buffer.h"

namespace rogue
{
    void renderGraphMenu(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows) noexcept;

    void renderGraphMenu(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height) noexcept;
}

#endif // VIEW_GRAPH_MENU_VIEW_H
