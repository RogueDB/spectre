#ifndef COMPLETION_POPUP_H
#define COMPLETION_POPUP_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "document/buffer.h"
#include "intelligence/completion_engine.h"

namespace rogue
{
    struct PopupRect
    {
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_width{ 0U };
        uint32_t m_height{ 0U };
        bool m_growUpward{ false };
    };

    struct CompletionPopupState
    {
        bool m_active{ false };
        CompletionResult m_result{};
        size_t m_selectedIndex{ 0ULL };
        size_t m_scrollOffset{ 0ULL };
        size_t m_maxVisibleRows{ 8ULL };
        bool m_growUpward{ false };
    };

    // Styled buffer rendering for overlay Window (syntax colors + full-row selection highlight)
    void renderCompletionPopupBuffer(
        const CompletionPopupState& state,
        size_t maxWidth,
        size_t visibleRows,
        Buffer& outBuffer);

    // Trigger & dismiss predicates
    [[nodiscard]] bool shouldAutoTriggerCompletion(
        char32_t insertedChar,
        std::string_view source,
        size_t cursorByteOffset) noexcept;
    [[nodiscard]] bool isCompletionDismissChar(char32_t ch) noexcept;

    // Formatting & geometry
    [[nodiscard]] std::string formatCompletionPopupRow(
        const CompletionItem& item,
        bool isSelected,
        size_t maxWidth);
    [[nodiscard]] std::string renderCompletionPopupText(
        const CompletionPopupState& state,
        size_t maxWidth);
    [[nodiscard]] PopupRect computeCompletionPopupRect(
        uint32_t anchorX,
        uint32_t anchorY,
        uint32_t layoutX,
        uint32_t layoutY,
        uint32_t layoutWidth,
        uint32_t layoutHeight,
        size_t itemCount,
        size_t contentWidth,
        size_t maxVisibleRows = 8ULL) noexcept;

    // Cursor coordinate helper
    void computeCursorLineAndColumn(
        const Buffer& buffer,
        size_t cursorByteOffset,
        uint32_t& outLine,
        uint32_t& outColumn) noexcept;

    // Popup lifecycle & buffer application (stays inside active beginEditCapture)
    void openCompletionPopup(CompletionPopupState& state, CompletionResult result);
    void dismissCompletionPopup(CompletionPopupState& state) noexcept;
    bool moveCompletionSelection(CompletionPopupState& state, int32_t delta) noexcept;
    [[nodiscard]] const CompletionItem* selectedCompletionItem(
        const CompletionPopupState& state) noexcept;
    bool applyCompletionToBuffer(
        Buffer& buffer,
        size_t& cursorByteOffset,
        const CompletionPopupState& state);
}

#endif // COMPLETION_POPUP_H
