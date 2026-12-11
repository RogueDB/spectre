#ifndef VIEW_GRAPH_MENU_VIEW_H
#define VIEW_GRAPH_MENU_VIEW_H

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "view/graph_menu_model.h"
#include "view/menu_view.h"
#include "view/view_buffer.h"

namespace rogue
{
    enum class GraphPreviewLineKind : uint8_t
    {
        Normal = 0,
        DiffAdd,
        DiffDel,
        FocusLine
    };

    // Leaf cell & line classification helpers (only called by section painters)
    uint32_t blitGraphUtf8Span(
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t row,
        uint32_t startCol,
        std::string_view text,
        uint32_t defaultFg,
        uint32_t bg,
        bool bold,
        uint32_t colLimit,
        bool styleUnicodeRails = false,
        bool isRootRow = false,
        bool isCursorRow = false) noexcept;
    [[nodiscard]] GraphPreviewLineKind classifyGraphPreviewLine(
        const Buffer& preview,
        size_t lineStart,
        size_t lineNum,
        size_t focusLine,
        bool showDiffPreview) noexcept;
    [[nodiscard]] uint32_t graphPreviewLineBackground(GraphPreviewLineKind kind) noexcept;

    // Disjoint section painters (never call one another -> zero directed diamonds)
    void paintGraphBackdropAndDividers(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        MenuRect rect,
        uint32_t sepCol) noexcept;
    void paintGraphHeaderAndLegend(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        MenuRect rect,
        uint32_t leftLimit,
        uint32_t fullLimit) noexcept;
    void paintGraphDagPane(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t x,
        uint32_t listStartY,
        uint32_t leftWidth,
        uint32_t leftLimit,
        size_t maxVisible) noexcept;
    void paintGraphPreviewPane(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        uint32_t previewX,
        uint32_t topY,
        uint32_t listStartY,
        uint32_t previewWidth,
        uint32_t rightLimit,
        size_t maxVisible) noexcept;
    void paintGraphStatusBar(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows,
        MenuRect rect,
        uint32_t fullLimit) noexcept;

    // Top-level presenter entry point called by Compositor::presentFrame
    void renderGraphMenuSurface(
        GraphMenuModel& model,
        ViewBuffer& buffer,
        uint32_t screenCols,
        uint32_t screenRows) noexcept;
}

#endif // VIEW_GRAPH_MENU_VIEW_H