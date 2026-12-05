#ifndef WINDOW_H
#define WINDOW_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "document/buffer.h"
#include "view/view_buffer.h"

namespace rogue
{
    struct VisualRange
    {
        size_t m_begin{ 0ULL };
        size_t m_end{ 0ULL };

        [[nodiscard]] constexpr bool empty() const noexcept { return m_begin >= m_end; }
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

    struct GhostTextScope
    {
        std::string m_text{};
        size_t m_parenBegin{ static_cast<size_t>(-1) };
        size_t m_parenEnd{ static_cast<size_t>(-1) };
    };

    class Window
    {
    public:
        // Enforce non-null buffer guarantee at compile time
        Window() = delete;
        explicit Window(Buffer& initialDocument) noexcept
            : m_document(&initialDocument) {}

        // Value semantics for stack allocation
        Window(Window&&) noexcept = default;
        Window& operator=(Window&&) noexcept = default;

        // Disallow copying to prevent duplicate ViewBuffers
        Window(const Window&) = delete;
        Window& operator=(const Window&) = delete;

        ~Window() = default;

        // Document Binding & Infallible Accessors
        [[nodiscard]] Buffer& getDocument() noexcept { return *m_document; }
        [[nodiscard]] const Buffer& getDocument() const noexcept { return *m_document; }
        void setDocument(Buffer& newDocument) noexcept;

        // Layout & Depth
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_width{ 0U };
        uint32_t m_height{ 0U };
        uint32_t m_depth{ 0U };

        uint32_t m_gutterWidth{ 6U };

        // Viewport & Primary Cursor State (UTF-8 byte offset for primary/roaming cursor)
        uint32_t m_scrollOffset{ 0U };
        size_t m_cursorIndex{ 0ULL };
        uint32_t m_preferredColumn{ 0U };

        // Multi-Cursor State & Per-Cursor Clipboard / Undo Batching
        std::vector<SecondaryCursor> m_secondaryCursors{};
        bool m_hasPrimaryYank{ false };
        std::string m_primaryYankText{};
        bool m_primaryYankLinewise{ false };
        std::vector<uint32_t> m_undoBatchSizes{};
        std::vector<uint32_t> m_redoBatchSizes{};
        bool m_isMultiCursorMode{ false };

        // Visual Selection State (shared across primary & secondary cursors)
        size_t m_visualAnchor{ 0ULL };
        bool m_isVisualMode{ false };
        bool m_isVisualLineMode{ false };

        // Window Metrics (updated from Compositor's RepoAnalysisState)
        float m_duplicatePercent{ 0.0f };
        uint32_t m_cyclomaticComplexity{ 0U };
        bool m_inFunction{ false };
        std::string m_currentFunctionName{};
        uint32_t m_functionComplexity{ 0U };
        uint32_t m_functionCallDepth{ 0U };
        bool m_functionCallDepthInfinite{ false };
        std::string m_searchMatchInfo{};

        // Metrics cache keys (avoid re-scanning on unchanged frames)
        uint64_t m_metricsGeneration{ 0ULL };
        const Buffer* m_metricsBuffer{ nullptr };
        size_t m_metricsCursorOffset{ static_cast<size_t>(-1) };

        ViewBuffer m_back{};
        bool m_isRecordingMacro{ false };
        uint32_t m_recordingSlot{ 0U };
        bool m_showHeader{ true };

        // --- Multi-Cursor Helpers ---
        [[nodiscard]] bool hasMultipleCursors() const noexcept { return !m_secondaryCursors.empty(); }
        [[nodiscard]] size_t totalCursorCount() const noexcept;
        [[nodiscard]] bool hasSecondaryCursorAt(size_t offset) const noexcept;
        bool addSecondaryCursor(size_t offset, uint32_t preferredColumn = 0U);
        bool removeSecondaryCursorAt(size_t offset) noexcept;
        bool toggleSecondaryCursor(size_t offset, uint32_t preferredColumn = 0U);
        void clearSecondaryCursors() noexcept;
        void clearPerCursorYanks() noexcept;
        void normalizeCursors(bool mergeWithPrimary = true) noexcept;
        void snapToFirstCursor() noexcept;

        // --- Visual Mode Helpers ---
        void enterVisualMode(bool linewise) noexcept;
        void exitVisualMode() noexcept;
        void swapVisualAnchors() noexcept;
        [[nodiscard]] VisualRange computeVisualRange(size_t anchor, size_t cursor, bool linewise) const noexcept;
        [[nodiscard]] bool isOffsetVisuallySelected(size_t byteOffset) const noexcept;

        // --- Ephemeral Multi-Cursor Undo/Redo Batch Tracking ---
        void invalidateCursorUndoBatches() noexcept;
        void recordUndoBatch(uint32_t editCount);
        [[nodiscard]] uint32_t consumeUndoBatchSize() noexcept;
        void pushRedoBatch(uint32_t editCount);
        [[nodiscard]] uint32_t consumeRedoBatchSize() noexcept;
        void pushUndoBatchFromRedo(uint32_t editCount);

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
            if (!m_showHeader) return m_height;
            return (m_height > 1U) ? (m_height - 1U) : 0U;
        }

        [[nodiscard]] uint32_t getCursorVisualRow(size_t cursorByteOffset) const;
        void getCursorVisualPosition(const size_t cursorByteOffset, uint32_t& outVisualRow, uint32_t& outVisualColumn) const;

        void snapScrollOffset(size_t cursorByteOffset) noexcept;
        void centerScrollOffset(size_t cursorByteOffset) noexcept;

        void renderHeader(bool isActive);
        void render(size_t scrollOffset, size_t cursorByteOffset, bool isActive = false);

        void clearHeaderRow(uint32_t headerForeground, uint32_t headerBackground);
        [[nodiscard]] std::string resolveDisplayPath() const;

        void computeCursorMetrics(size_t& outCurrentLine, size_t& outTotalLines, size_t& outCurrentColumn, size_t& outTotalColumns) const;
        [[nodiscard]] uint32_t getCursorLineNumber() const noexcept;

        uint32_t blitHeaderText(std::string_view text, uint32_t startColumn, uint32_t foregroundColor, uint32_t backgroundColor);

        // Individual isolated components for testing and readability
        void clearDocumentBody();
        void renderEmptyDocument();
        void renderLineNumber(uint32_t screenRow, size_t currentLineNumber, bool isContinuation);
        void renderPhantomCursor(uint32_t screenRow, uint32_t visualColumn, bool isSecondary = false);
        [[nodiscard]] size_t advanceToScrollOffset(size_t scrollOffset, size_t& outCurrentLineNumber, bool& outIsContinuation) const;

        // Ghost Text Scopes (supports nested calls inside parentheses)
        void setGhostText(
            std::string text,
            size_t ghostOffset,
            size_t parenBegin,
            size_t parenEnd);
        void pushGhostTextScope(
            std::string text,
            size_t parenBegin,
            size_t parenEnd);
        void clearGhostText() noexcept;
        void notifyBufferEdit(
            size_t editOffset,
            size_t erasedBytes,
            size_t insertedBytes) noexcept;
        void syncGhostTextWithCursor(size_t cursorOffset) noexcept;

    private:
        Buffer* m_document;
        std::vector<GhostTextScope> m_ghostTextStack{};
    };
}

#endif // WINDOW_H