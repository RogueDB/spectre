#ifndef VIEW_GRAPH_MENU_MODEL_H
#define VIEW_GRAPH_MENU_MODEL_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "document/buffer.h"
#include "protocol/types.h"

namespace rogue
{
    using GraphRow = AsyncGraphRow;

    [[nodiscard]] uint32_t countGraphPreviewLines(const Buffer& buf) noexcept;
    [[nodiscard]] size_t graphRowVisualHeight(const GraphRow& row) noexcept;
    [[nodiscard]] size_t findGraphDiffFocusLine(const Buffer& preview) noexcept;

    struct GraphMenuModel
    {
        bool m_visible{ false };
        GraphBackendKind m_backend{ GraphBackendKind::LocalHistory };
        std::string m_title{};
        std::string m_fileKey{};

        std::string m_fileFilterQuery{};
        bool m_showFilterCaret{ false };
        std::string m_statusMessage{};
        bool m_showDiffPreview{ true };

        std::vector<GraphRow> m_rows{};
        size_t m_cursor{ 0ULL };
        size_t m_scrollRowIndex{ 0ULL };

        uint64_t m_anchorA{ 0ULL };
        uint64_t m_anchorB{ 0ULL };
        bool m_hasAnchorA{ false };
        bool m_hasAnchorB{ false };

        const Buffer* m_previewBuffer{ nullptr };
        size_t m_focusLine{ 0ULL };
        bool m_focusInPreview{ false };
        uint32_t m_previewScrollOffset{ 0U };

        bool m_previewScrollManual{ false };
        uint32_t m_previewHorizontalOffset{ 0U };

        void reset() noexcept;
        void clampCursor() noexcept;
        void moveCursorBy(int64_t delta) noexcept;
        void syncScrollToCursor(size_t maxVisibleLines) noexcept;

        void syncAutoPreviewScroll(size_t maxVisibleLines) noexcept;
        void applyRowsPreservingMarks(
            std::span<const AsyncGraphRow> incoming,
            bool hasPreferredCursor,
            size_t preferredCursorIdx);

        [[nodiscard]] const GraphRow* cursorRow() const noexcept;
        [[nodiscard]] bool canFocusPreview() const noexcept;

        void toggleCursorMark() noexcept;
        void clearMarksAndPins() noexcept;
        void pinAnchorA() noexcept;
        void pinAnchorB() noexcept;

        [[nodiscard]] std::vector<uint64_t> collectSelectedNodeIdsForCurrentFile() const;

        void resetPreviewScroll() noexcept;
        void scrollPreviewVertical(int32_t delta, uint32_t visibleRows = 0U) noexcept;
        void scrollPreviewHorizontal(int32_t delta) noexcept;
    };
}

#endif // VIEW_GRAPH_MENU_MODEL_H