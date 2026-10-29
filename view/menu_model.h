#ifndef VIEW_MENU_MODEL_H
#define VIEW_MENU_MODEL_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utf8proc.h>
#include <utility>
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

        const Buffer* m_previewBuffer{ nullptr };
        bool m_showPreview{ true };
        bool m_highlightTargetLineBg{ false };

        // Dedicated dual-input bar fields (separate from m_options list)
        std::vector<MenuInputField> m_inputs{};
        size_t m_activeInputIndex{ 0ULL };
        bool m_focusInOptions{ false };
        bool m_allChecked{ true };
        std::vector<ReplaceMatchItem> m_replaceMatches{};

        void clampSelection() noexcept
        {
            m_selectedIndex = m_options.empty()
                ? 0ULL
                : (m_selectedIndex < m_options.size() ? m_selectedIndex : (m_options.size() - 1ULL));
        }

        [[nodiscard]] const MenuOption* selectedOption() const noexcept
        {
            return (m_selectedIndex < m_options.size()) ? &m_options[m_selectedIndex] : nullptr;
        }

        void syncQueryFromActiveInput()
        {
            if (!m_focusInOptions && m_activeInputIndex < m_inputs.size())
            {
                m_query = m_inputs[m_activeInputIndex].m_value;
            }
            else if (!m_inputs.empty())
            {
                m_query = m_inputs.front().m_value;
            }
        }

        [[nodiscard]] std::string formatDualInputDisplay() const
        {
            std::string out{};
            for (size_t i{ 0ULL }; i < m_inputs.size(); ++i)
            {
                if (i > 0ULL) out.push_back('\n');
                out += "> ";
                out += m_inputs[i].m_label;
                out += ": ";
                out += m_inputs[i].m_value;
            }
            return out;
        }

        void configureDualInput(const std::string& sourceLabel, const std::string& targetLabel)
        {
            m_mode = InputMode::Insert;
            m_inputs.clear();
            m_inputs.push_back(MenuInputField{ sourceLabel, "source pattern or revision", "" });
            m_inputs.push_back(MenuInputField{ targetLabel, "target text or revision", "" });
            m_activeInputIndex = 0ULL;
            m_focusInOptions = false;
            m_allChecked = true;
            m_replaceMatches.clear();
            m_options.clear();
            m_selectedIndex = 0ULL;
            m_showPreview = true;
            syncQueryFromActiveInput();
        }

        [[nodiscard]] std::string_view inputValue(const size_t idx) const noexcept
        {
            return (idx < m_inputs.size()) ? std::string_view{ m_inputs[idx].m_value } : std::string_view{};
        }

        [[nodiscard]] std::string_view sourceValue() const noexcept
        {
            return inputValue(0ULL);
        }

        [[nodiscard]] std::string_view targetValue() const noexcept
        {
            return inputValue(1ULL);
        }

        void setSourceValue(std::string val)
        {
            if (m_inputs.empty())
            {
                m_inputs.resize(1ULL);
            }
            m_inputs[0].m_value = std::move(val);
            syncQueryFromActiveInput();
        }

        void setTargetValue(std::string val)
        {
            if (m_inputs.size() < 2ULL)
            {
                m_inputs.resize(2ULL);
            }
            m_inputs[1].m_value = std::move(val);
            syncQueryFromActiveInput();
        }

        [[nodiscard]] std::string* activeInputValue() noexcept
        {
            if (m_focusInOptions || m_inputs.empty() || m_activeInputIndex >= m_inputs.size())
            {
                return nullptr;
            }
            return &m_inputs[m_activeInputIndex].m_value;
        }

        bool appendActiveInputChar(const char32_t cp)
        {
            std::string* target{ activeInputValue() };
            if (!target || cp == 0) return false;

            utf8proc_uint8_t utf8Buf[4];
            const auto len{ utf8proc_encode_char(static_cast<utf8proc_int32_t>(cp), utf8Buf) };
            if (len <= 0) return false;

            target->append(reinterpret_cast<const char*>(utf8Buf), static_cast<size_t>(len));
            syncQueryFromActiveInput();
            return true;
        }

        bool backspaceActiveInputChar() noexcept
        {
            std::string* target{ activeInputValue() };
            if (!target || target->empty()) return false;

            while (!target->empty() && (static_cast<uint8_t>(target->back()) & 0xC0U) == 0x80U)
            {
                target->pop_back();
            }
            if (!target->empty()) target->pop_back();
            syncQueryFromActiveInput();
            return true;
        }

        bool insertActiveInputNewline()
        {
            std::string* target{ activeInputValue() };
            if (!target) return false;
            target->push_back('\n');
            syncQueryFromActiveInput();
            return true;
        }

        bool advanceDualInputFocus() noexcept
        {
            if (!m_focusInOptions)
            {
                if (m_activeInputIndex + 1ULL < m_inputs.size())
                {
                    ++m_activeInputIndex;
                    m_mode = InputMode::Insert;
                }
                else
                {
                    m_focusInOptions = true;
                    m_mode = InputMode::Normal;
                    m_selectedIndex = 0ULL;
                    clampSelection();
                }
                syncQueryFromActiveInput();
                return true;
            }
            return false;
        }

        bool retreatDualInputFocus() noexcept
        {
            if (m_focusInOptions)
            {
                m_focusInOptions = false;
                m_activeInputIndex = m_inputs.empty() ? 0ULL : (m_inputs.size() - 1ULL);
                m_mode = InputMode::Insert;
                syncQueryFromActiveInput();
                return true;
            }
            if (m_activeInputIndex > 0ULL)
            {
                --m_activeInputIndex;
                m_mode = InputMode::Insert;
                syncQueryFromActiveInput();
                return true;
            }
            return false;
        }

        bool toggleOptionAtSelection() noexcept
        {
            if (m_selectedIndex >= m_options.size()) return false;

            if (m_selectedIndex == 0ULL)
            {
                m_allChecked = !m_allChecked;
                for (ReplaceMatchItem& item : m_replaceMatches)
                {
                    item.m_enabled = m_allChecked;
                }
                return true;
            }

            const size_t matchIdx{ m_selectedIndex - 1ULL };
            if (matchIdx < m_replaceMatches.size())
            {
                m_replaceMatches[matchIdx].m_enabled = !m_replaceMatches[matchIdx].m_enabled;
                m_allChecked = std::all_of(
                    m_replaceMatches.begin(),
                    m_replaceMatches.end(),
                    [](const ReplaceMatchItem& item) { return item.m_enabled; });
                return true;
            }

            return false;
        }
    };
}

#endif // VIEW_MENU_MODEL_H
