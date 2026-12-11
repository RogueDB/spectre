#ifndef VIEW_MENU_MODEL_H
#define VIEW_MENU_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"

namespace rogue
{
    enum class InputMode : uint8_t
    {
        Insert,
        Normal
    };

    struct MenuInputField
    {
        std::string m_label{};
        std::string m_placeholder{};
        std::string m_value{};
    };

    struct ReplaceMatchItem
    {
        std::string m_label{};
        std::string m_detail{};
        std::string m_targetPath{};
        size_t m_line{ 0ULL };
        size_t m_byteOffset{ 0ULL };
        size_t m_matchLength{ 0ULL };
        bool m_enabled{ true };
    };

    struct MenuOption
    {
        std::string m_label{};      // Primary column (e.g., "window.cpp:42", "[All]", "[toggle] Match 0")
        std::string m_detail{};     // Secondary dimmed column (e.g., directory path or code snippet)
        std::string m_targetPath{}; // Underlying file path for opening/previewing
        size_t m_targetLine{ 0ULL };
        size_t m_targetByteOffset{ 0ULL };
        bool m_toggleable{ false };
        bool m_checked{ false };
    };

    // Pure UI/UX state shared by all menus — no inheritance, no rendering logic
    struct MenuModel
    {
        std::string m_title{};
        std::string m_emptyHint{ "(no matches)" };
        InputMode m_mode{ InputMode::Insert };
        std::string m_query{};
        std::vector<MenuOption> m_options{};
        size_t m_selectedIndex{ 0ULL };
        mutable size_t m_scrollOffset{ 0ULL };

        const Buffer* m_previewBuffer{ nullptr };
        bool m_showPreview{ true };
        bool m_highlightTargetLineBg{ false };
        bool m_focusInPreview{ false };
        mutable uint32_t m_previewScrollOffset{ 0U };
        mutable uint32_t m_previewScrollManual{ 0U };
        uint32_t m_previewHorizontalOffset{ 0U };

        // Dedicated dual-input bar fields (separate from m_options list)
        std::vector<MenuInputField> m_inputs{};
        size_t m_activeInputIndex{ 0ULL };
        bool m_focusInOptions{ false };
        bool m_allChecked{ true };
        std::vector<ReplaceMatchItem> m_replaceMatches{};

        void clampSelection() noexcept;
        void ensureSelectionVisible(size_t visibleRows) noexcept;
        [[nodiscard]] const MenuOption* selectedOption() const noexcept;

        // Preview pane focus & navigation
        [[nodiscard]] bool canFocusPreview() const noexcept;
        bool focusPreview() noexcept;
        bool focusList() noexcept;
        void resetPreviewScroll() noexcept;
        void scrollPreviewVertical(int32_t delta, uint32_t visibleRows = 0U) noexcept;
        void scrollPreviewHorizontal(int32_t delta) noexcept;

        // Dual-input bar helpers
        void syncQueryFromActiveInput();
        [[nodiscard]] std::string formatDualInputDisplay() const;
        void configureDualInput(const std::string& sourceLabel, const std::string& targetLabel);
        [[nodiscard]] std::string_view inputValue(size_t idx) const noexcept;
        [[nodiscard]] std::string_view sourceValue() const noexcept;
        [[nodiscard]] std::string_view targetValue() const noexcept;
        void setSourceValue(std::string val);
        void setTargetValue(std::string val);
        [[nodiscard]] std::string* activeInputValue() noexcept;
        bool appendActiveInputChar(char32_t cp);
        bool backspaceActiveInputChar() noexcept;
        bool insertActiveInputNewline();
        bool advanceDualInputFocus() noexcept;
        bool retreatDualInputFocus() noexcept;
        bool toggleOptionAtSelection() noexcept;
    };
}

#endif // VIEW_MENU_MODEL_H