#ifndef VIEW_MENU_VIEW_H
#define VIEW_MENU_VIEW_H

#include <cstdint>
#include <string_view>

#include "view/menu_model.h"
#include "view/view_buffer.h"

namespace rogue
{
    void blitMenuText(
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t row,
        uint32_t col,
        std::string_view text,
        uint32_t fg,
        uint32_t bg,
        bool isBold = false,
        uint32_t maxCol = 0xFFFFFFFFU) noexcept;

    // Single shared renderer for all menus (narrow box when width < 50 or !showPreview, 3-pane split otherwise)
    void renderMenu(
        const MenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows) noexcept;

    void renderMenu(
        const MenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height) noexcept;
}

#endif // VIEW_MENU_VIEW_H
