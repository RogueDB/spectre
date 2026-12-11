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
    struct MenuInputField
    {
        std::string m_label{};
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
        std::string m_label{};
        std::string m_detail{};
        std::string m_targetPath{};
        size_t m_targetLine{ 0ULL };

        size_t m_targetByteOffset{ 0ULL };
        uint64_t m_entityId{ 0ULL };
        bool m_isDirectory{ false };
        bool m_isDisabled{ false };

        bool m_expandable{ false };
        bool m_toggleable{ false };
        bool m_checked{ false };
    };

    [[nodiscard]] uint32_t countMenuPreviewLines(const Buffer& buf) noexcept;
    bool appendCodepointUtf8(std::string& target, char32_t cp);
    bool popLastCodepointUtf8(std::string& target) noexcept;

    struct MenuModel
    {
        bool m_visible{ false };
        std::string m_title{};
        std::string m_modeBadge{ "-- INSERT --" };
        std::string m_emptyHint{ "(no matches)" };

        std::string m_query{};

        std::vector<MenuOption> m_options{};
        size_t m_selectedIndex{ 0ULL };
        size_t m_scrollOffset{ 0ULL };

        const Buffer* m_previewBuffer{ nullptr };
        bool m_showPreview{ true };
        bool m_highlightTargetLineBg{ false };
        bool m_focusInPreview{ false };

        bool m_showInputCaret{ true };
        uint32_t m_previewScrollOffset{ 0U };
        bool m_previewScrollManual{ false };
        uint32_t m_previewHorizontalOffset{ 0U };

        // Dual-input replace fields
        std::vector<MenuInputField> m_inputs{};
        size_t m_activeInputIndex{ 0ULL };
        bool m_focusInOptions{ false };
        bool m_allChecked{ true };

        std::vector<ReplaceMatchItem> m_replaceMatches{};

        void reset() noexcept;
        void clampSelection() noexcept;
        void syncScrollToSelection(size_t visibleRows) noexcept;
        void moveSelectionBy(int64_t delta) noexcept;

        [[nodiscard]] const MenuOption* selectedOption() const noexcept;

        // Preview pane scroll helpers
        [[nodiscard]] bool canFocusPreview() const noexcept;
        void resetPreviewScroll() noexcept;
        void syncAutoPreviewScroll(size_t visibleRows) noexcept;
        void scrollPreviewVertical(int32_t delta, uint32_t visibleRows = 0U) noexcept;

        void scrollPreviewHorizontal(int32_t delta) noexcept;

        // Dual-input helpers
        void configureDualInput(std::string_view sourceLabel, std::string_view targetLabel);
        void syncQueryFromActiveInput();
        [[nodiscard]] std::string_view sourceValue() const noexcept;
        [[nodiscard]] std::string_view targetValue() const noexcept;

        bool appendInputChar(char32_t cp);
        bool backspaceInputChar() noexcept;
        bool toggleReplaceSelection() noexcept;
    };
}

#endif // VIEW_MENU_MODEL_H