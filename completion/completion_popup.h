#ifndef COMPLETION_COMPLETION_POPUP_H
#define COMPLETION_COMPLETION_POPUP_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "completion/completion_engine.h"
#include "document/buffer.h"
#include "protocol/types.h"

namespace rogue
{
    inline constexpr size_t kMaxParamHintWidth{ 120ULL };
    inline constexpr size_t kMaxParamHintRows{ 4ULL };

    struct PopupRect
    {
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_width{ 0U };
        uint32_t m_height{ 0U };

        bool m_growUpward{ false };
    };

    struct CompletionKindStyle
    {
        uint32_t m_badgeFg{ 0U };
        uint32_t m_labelFg{ 0U };
        bool m_labelItalic{ false };
    };

    struct ParameterHintFrame
    {
        std::string m_functionName{};
        std::string m_parameters{};
        BufferId m_bufferId{ kInvalidId };
        size_t m_parenBegin{ SIZE_MAX };
    };

    struct ParameterHintStack
    {
        std::vector<ParameterHintFrame> m_frames{};

        [[nodiscard]] bool empty() const noexcept
        { return m_frames.empty(); }
        [[nodiscard]] const ParameterHintFrame* activeFrame() const noexcept
        {
            return m_frames.empty() ? nullptr : &m_frames.back();
        }

        void clear() noexcept;
        void pushOrReplace(ParameterHintFrame frame);
        void syncWithBufferAndCursor(BufferId bufferId, const GapBuffer& data, size_t cursorByteOffset) noexcept;
    };

    struct CompletionPopupState
    {
        bool m_active{ false };
        CompletionResult m_result{};
        ParameterHintStack m_parameterHints{};
        size_t m_selectedIndex{ 0ULL };

        size_t m_scrollOffset{ 0ULL };
        size_t m_maxVisibleRows{ 8ULL };
        bool m_growUpward{ false };
    };

    // Named helpers & comparators (zero anonymous functions)
    [[nodiscard]] CompletionKindStyle styleForCompletionKind(SymbolKind kind) noexcept;
    [[nodiscard]] bool compareParamHintFrameLess(const ParameterHintFrame& a, const ParameterHintFrame& b) noexcept;
    [[nodiscard]] size_t countMatchedPrefixBytes(std::string_view label, std::string_view prefix) noexcept;
    [[nodiscard]] bool matchesFunctionCallAtGapOffset(
        const GapBuffer& data,
        size_t openParenOffset,
        std::string_view fnName) noexcept;

    [[nodiscard]] size_t findMatchingCloseParenInGap(const GapBuffer& data, size_t openParenOffset) noexcept;
    [[nodiscard]] std::vector<std::string> wrapParameterHintLines(const ParameterHintFrame& frame, size_t maxContentCols);

    // Trigger & dismiss predicates
    [[nodiscard]] bool shouldAutoTriggerCompletion(char32_t insertedChar, std::string_view tailBeforeCursor) noexcept;
    [[nodiscard]] bool isCompletionDismissChar(char32_t ch) noexcept;

    // Geometry & overlay Buffer rendering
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
    void renderCompletionPopupBuffer(
        const CompletionPopupState& state,
        size_t maxWidth,
        size_t visibleRows,
        Buffer& outBuffer);

    [[nodiscard]] PopupRect computeParameterHintPopupRect(
        const ParameterHintFrame& frame,
        uint32_t anchorX,
        uint32_t anchorY,
        uint32_t layoutX,
        uint32_t layoutY,
        uint32_t layoutWidth,
        uint32_t layoutHeight);
    void renderParameterHintPopupBuffer(
        const ParameterHintFrame& frame,
        size_t maxWidth,
        size_t maxRows,
        Buffer& outBuffer);

    // Popup lifecycle & incremental delta buffer application
    void openCompletionPopup(CompletionPopupState& state, CompletionResult result);
    void dismissCompletionPopup(CompletionPopupState& state) noexcept;
    bool moveCompletionSelection(CompletionPopupState& state, int32_t delta) noexcept;
    [[nodiscard]] const CompletionItem* selectedCompletionItem(const CompletionPopupState& state) noexcept;

    bool applyCompletionToBuffer(
        Buffer& buffer,
        size_t& cursorByteOffset,
        CompletionPopupState& state,
        UndoSpanDelta* outUndoDelta = nullptr);
}

#endif // COMPLETION_COMPLETION_POPUP_H