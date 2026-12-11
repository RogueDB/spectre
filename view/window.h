#ifndef VIEW_WINDOW_H
#define VIEW_WINDOW_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "protocol/types.h"
#include "view/view_buffer.h"

namespace rogue
{
    inline constexpr uint32_t kTabStopWidth{ 4U };

    struct VisualRange
    {
        size_t m_begin{ 0ULL };
        size_t m_end{ 0ULL };

        [[nodiscard]] constexpr bool empty() const noexcept
        { return m_begin >= m_end; }
        [[nodiscard]] constexpr bool contains(const size_t offset) const noexcept
        {
            return offset >= m_begin && offset < m_end;
        }
    };

    struct SecondaryCursor
    {
        size_t m_offset{ 0ULL };
        uint32_t m_preferredColumn{ 0U };
        bool m_hasYank{ false };
        std::string m_yankText{};

        bool m_yankLinewise{ false };
        size_t m_visualAnchor{ 0ULL };
    };

    // Named helpers & comparators (zero anonymous functions in window.cpp)
    [[nodiscard]] char32_t sanitizeDisplayCodepoint(char32_t cp) noexcept;
    [[nodiscard]] uint32_t computeGlyphDisplayWidth(char32_t rawCodepoint, uint32_t currentColumn) noexcept;
    [[nodiscard]] size_t clampCodepointOffset(const Buffer& doc, size_t rawOffset) noexcept;
    [[nodiscard]] bool isOffsetInVisualRanges(std::span<const VisualRange> ranges, size_t offset) noexcept;

    [[nodiscard]] bool compareSecondaryCursorLess(const SecondaryCursor& a, const SecondaryCursor& b) noexcept;
    [[nodiscard]] bool compareSecondaryCursorOffsetLess(const SecondaryCursor& c, size_t offset) noexcept;

    class Window
    {
    public:
        Window() = default;
        Window(WindowId id, BufferId bufferId) noexcept;

        Window(Window&&) noexcept = default;
        Window& operator=(Window&&) noexcept = default;
        Window(const Window&) = delete;
        Window& operator=(const Window&) = delete;

        ~Window() = default;

        WindowId m_id{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };

        // Screen bounds & z-order
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_width{ 0U };
        uint32_t m_height{ 0U };

        uint32_t m_depth{ 0U };
        uint32_t m_gutterWidth{ 6U };

        // Primary viewport & cursor state (UTF-8 byte offset)
        uint32_t m_scrollOffset{ 0U };
        size_t m_cursorIndex{ 0ULL };
        uint32_t m_preferredColumn{ 0U };

        // Multi-cursor state
        std::vector<SecondaryCursor> m_secondaryCursors{};
        bool m_hasPrimaryYank{ false };
        std::string m_primaryYankText{};
        bool m_primaryYankLinewise{ false };

        std::vector<uint32_t> m_undoBatchSizes{};
        std::vector<uint32_t> m_redoBatchSizes{};
        bool m_multiCursorBadge{ false };

        // Selection state (driven by mode transition steps, never queried via Mode enum)
        size_t m_visualAnchor{ 0ULL };
        bool m_selectionActive{ false };
        bool m_selectionLinewise{ false };

        // Cached static-analysis metrics (populated on async AnalysisSnapshot arrival)
        float m_duplicatePercent{ 0.0f };
        uint32_t m_cyclomaticComplexity{ 0U };
        bool m_inFunction{ false };
        std::string m_currentFunctionName{};

        uint32_t m_functionComplexity{ 0U };
        uint32_t m_functionCallDepth{ 0U };
        bool m_functionCallDepthInfinite{ false };
        std::string m_searchMatchInfo{};

        ViewBuffer m_back{};
        bool m_isRecordingMacro{ false };
        uint32_t m_recordingSlot{ 0U };
        bool m_showHeader{ true };

        void bindBuffer(Buffer& prevDoc, Buffer& nextDoc) noexcept;
        void setBounds(uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t zIndex);

        [[nodiscard]] constexpr uint32_t getLocalIndex(const uint32_t row, const uint32_t column) const noexcept
        {
            return (row * m_width) + column;
        }

        [[nodiscard]] constexpr uint32_t getTextWidth() const noexcept
        {
            return (m_width > m_gutterWidth) ? (m_width - m_gutterWidth) : 0U;
        }

        [[nodiscard]] constexpr uint32_t getTextHeight() const noexcept
        {
            if(!m_showHeader) return m_height;

            return (m_height > 1U) ? (m_height - 1U) : 0U;
        }

        // Multi-cursor operations
        [[nodiscard]] bool hasMultipleCursors() const noexcept
        { return !m_secondaryCursors.empty(); }
        [[nodiscard]] size_t totalCursorCount() const noexcept;
        [[nodiscard]] bool hasSecondaryCursorAt(size_t offset) const noexcept;

        bool addSecondaryCursor(const Buffer& doc, size_t offset, uint32_t preferredColumn = 0U);

        bool removeSecondaryCursorAt(size_t offset) noexcept;
        bool toggleSecondaryCursor(const Buffer& doc, size_t offset, uint32_t preferredColumn = 0U);
        void clearSecondaryCursors() noexcept;
        void clearPerCursorYanks() noexcept;

        void normalizeCursors(const Buffer& doc, bool mergeWithPrimary = true) noexcept;
        void snapToFirstCursor(const Buffer& doc) noexcept;

        // Selection operations
        void beginSelection(const Buffer& doc, bool linewise) noexcept;
        void clearSelection() noexcept;
        void swapSelectionAnchors() noexcept;
        [[nodiscard]] VisualRange computeVisualRange(
            const Buffer& doc,
            size_t anchor,
            size_t cursor,
            bool linewise) const noexcept;

        // Undo batch counters
        void invalidateCursorUndoBatches() noexcept;
        void recordUndoBatch(uint32_t editCount);
        [[nodiscard]] uint32_t consumeUndoBatchSize() noexcept;
        void pushRedoBatch(uint32_t editCount);

        [[nodiscard]] uint32_t consumeRedoBatchSize() noexcept;
        void pushUndoBatchFromRedo(uint32_t editCount);

        // Scroll & visual coordinate mapping
        void getCursorVisualPosition(
            const Buffer& doc,
            size_t cursorByteOffset,
            uint32_t& outVisualRow,
            uint32_t& outVisualColumn) const noexcept;
        [[nodiscard]] uint32_t getCursorVisualRow(const Buffer& doc, size_t cursorByteOffset) const noexcept;

        void snapScrollOffset(const Buffer& doc, size_t cursorByteOffset) noexcept;
        void centerScrollOffset(const Buffer& doc, size_t cursorByteOffset) noexcept;
        void computeCursorMetrics(
            const Buffer& doc,
            size_t& outCurrentLine,
            size_t& outTotalLines,
            size_t& outCurrentColumn,
            size_t& outTotalColumns) const noexcept;

        // Rendering into local ViewBuffer
        void render(const Buffer& doc, bool isActive, bool drawCursor = true);
        void renderHeader(const Buffer& doc, bool isActive);
        void clearHeaderRow(uint32_t headerForeground, uint32_t headerBackground) noexcept;
        uint32_t blitHeaderText(
            std::string_view text,
            uint32_t startColumn,
            uint32_t foregroundColor,
            uint32_t backgroundColor) noexcept;
        void clearDocumentBody() noexcept;

        void renderEmptyDocument(bool isLineOneTagged, bool drawCursor) noexcept;
        void renderLineNumber(uint32_t screenRow, size_t currentLineNumber, bool isContinuation) noexcept;
        void renderPhantomCursor(uint32_t screenRow, uint32_t visualColumn, bool isSecondary) noexcept;
        [[nodiscard]] size_t advanceToScrollOffset(
            const Buffer& doc,
            size_t scrollRows,
            size_t& outCurrentLineNumber,
            bool& outIsContinuation) const noexcept;
    };
}

#endif // VIEW_WINDOW_H