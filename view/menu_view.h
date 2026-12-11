#ifndef VIEW_MENU_VIEW_H
#define VIEW_MENU_VIEW_H

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "view/menu_model.h"
#include "view/view_buffer.h"

namespace rogue
{
    inline constexpr uint32_t kMenuTabStopWidth{ 4U };

    struct MenuRect
    {
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_width{ 0U };
        uint32_t m_height{ 0U };
    };

    // Leaf cell primitives
    [[nodiscard]] uint32_t menuInputRowCount(const MenuModel& model) noexcept;
    void fillMenuRect(
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        MenuRect rect,
        uint32_t fg,
        uint32_t bg) noexcept;
    uint32_t blitMenuSpan(
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t row,
        uint32_t col,
        uint32_t tabOriginCol,
        std::string_view text,
        uint32_t fg,
        uint32_t bg,
        bool isBold,
        uint32_t maxCol) noexcept;

    // Disjoint section painters (no cross-calls between section painters)
    void paintMenuHeaderAndInputs(
        const MenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t x,
        uint32_t y,
        uint32_t limitCols,
        uint32_t titleBg,
        uint32_t inputBg) noexcept;
    void paintMenuDividers(
        const MenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        MenuRect rect,
        uint32_t sepRowOffset,
        uint32_t sepCol,
        bool hasVerticalSplit) noexcept;
    void paintMenuOptionsList(
        const MenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t x,
        uint32_t startRow,
        uint32_t paneWidth,
        uint32_t limitCols,
        size_t maxVisible,
        uint32_t baseBg) noexcept;
    void paintMenuPreviewPane(
        const MenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t previewX,
        uint32_t topY,
        uint32_t listStartRow,
        uint32_t previewWidth,
        uint32_t rightLimitCols,
        size_t maxVisible) noexcept;

    // Entry point called by Compositor::presentFrame
    void renderMenuSurface(MenuModel& model, ViewBuffer& buffer, uint32_t screenCols, uint32_t screenRows) noexcept;
}

#endif // VIEW_MENU_VIEW_H