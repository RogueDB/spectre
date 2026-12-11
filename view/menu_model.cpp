#include "view/menu_model.h"

#include <algorithm>
#include <utf8proc.h>
#include <utility>

namespace rogue
{
    namespace
    {
        [[nodiscard]] uint32_t countBufferLines(const Buffer& buf) noexcept
        {
            const size_t total{ buf.m_data.logicalSize() };
            uint32_t lines{ 1U };
            for (size_t i{ 0ULL }; i < total; ++i)
            {
                if (buf.m_data[i] == '\n') ++lines;
            }
            return lines;
        }
    } // namespace

    void MenuModel::clampSelection() noexcept
    {
        if (m_options.empty())
        {
            m_selectedIndex = 0ULL;
            m_scrollOffset = 0ULL;
            return;
        }
        m_selectedIndex = std::min(m_selectedIndex, m_options.size() - 1UL);
        m_scrollOffset = std::min(m_scrollOffset, m_options.size() - 1UL);
    }

    void MenuModel::ensureSelectionVisible(const size_t visibleRows) noexcept
    {
        clampSelection();
        if (m_options.empty() || visibleRows == 0ULL) return;

        if (m_selectedIndex < m_scrollOffset)
        {
            m_scrollOffset = m_selectedIndex;
        }
        else if (m_selectedIndex >= (m_scrollOffset + visibleRows))
        {
            m_scrollOffset = m_selectedIndex - visibleRows + 1ULL;
        }

        const size_t maxScroll{ (m_options.size() > visibleRows) ? (m_options.size() - visibleRows) : 0ULL };
        m_scrollOffset = std::min(m_scrollOffset, maxScroll);
    }

    const MenuOption* MenuModel::selectedOption() const noexcept
    {
        return (m_selectedIndex < m_options.size()) ? &m_options[m_selectedIndex] : nullptr;
    }

    bool MenuModel::canFocusPreview() const noexcept
    {
        return m_showPreview && m_previewBuffer != nullptr;
    }

    bool MenuModel::focusPreview() noexcept
    {
        if (!canFocusPreview()) return false;
        m_focusInPreview = true;
        return true;
    }

    bool MenuModel::focusList() noexcept
    {
        if (!m_focusInPreview) return false;
        m_focusInPreview = false;
        return true;
    }

    void MenuModel::resetPreviewScroll() noexcept
    {
        m_previewScrollOffset = 0U;
        m_previewHorizontalOffset = 0U;
        m_previewScrollManual = false;
    }

    void MenuModel::scrollPreviewVertical(const int32_t delta, const uint32_t visibleRows) noexcept
    {
        if (!m_previewBuffer) return;

        m_previewScrollManual = true;
        const uint32_t totalLines{ countBufferLines(*m_previewBuffer) };
        const uint32_t maxScroll{
            (visibleRows > 0U && totalLines > visibleRows)
                ? (totalLines - visibleRows)
                : ((totalLines > 0U) ? (totalLines - 1U) : 0U)
        };

        const int64_t next{ static_cast<int64_t>(m_previewScrollOffset) + static_cast<int64_t>(delta) };
        m_previewScrollOffset = static_cast<uint32_t>(std::clamp<int64_t>(next, 0LL, static_cast<int64_t>(maxScroll)));
    }

    void MenuModel::scrollPreviewHorizontal(const int32_t delta) noexcept
    {
        const int64_t next{ static_cast<int64_t>(m_previewHorizontalOffset) + static_cast<int64_t>(delta) };
        m_previewHorizontalOffset = static_cast<uint32_t>(std::max<int64_t>(0LL, next));
    }

    void MenuModel::syncQueryFromActiveInput()
    {
        if (!m_focusInOptions && m_activeInputIndex < m_inputs.size())
        {
            m_query = m_inputs[m_activeInputIndex].m_value;
            return;
        }
        if (!m_inputs.empty())
        {
            m_query = m_inputs.front().m_value;
        }
    }

    std::string MenuModel::formatDualInputDisplay() const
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

    void MenuModel::configureDualInput(const std::string& sourceLabel, const std::string& targetLabel)
    {
        m_mode = InputMode::Insert;
        m_inputs.clear();
        m_inputs.push_back(MenuInputField{ sourceLabel, "source pattern or revision", "" });
        m_inputs.push_back(MenuInputField{ targetLabel, "target text or revision", "" });
        m_activeInputIndex = 0ULL;
        m_focusInOptions = false;
        m_focusInPreview = false;
        m_allChecked = true;
        m_replaceMatches.clear();
        m_options.clear();
        m_selectedIndex = 0ULL;
        m_scrollOffset = 0ULL;
        m_showPreview = true;
        resetPreviewScroll();
        syncQueryFromActiveInput();
    }

    std::string_view MenuModel::inputValue(const size_t idx) const noexcept
    {
        return (idx < m_inputs.size()) ? std::string_view{ m_inputs[idx].m_value } : std::string_view{};
    }

    std::string_view MenuModel::sourceValue() const noexcept
    {
        return inputValue(0ULL);
    }

    std::string_view MenuModel::targetValue() const noexcept
    {
        return inputValue(1ULL);
    }

    void MenuModel::setSourceValue(std::string val)
    {
        if (m_inputs.empty()) m_inputs.resize(1ULL);
        m_inputs[0].m_value = std::move(val);
        syncQueryFromActiveInput();
    }

    void MenuModel::setTargetValue(std::string val)
    {
        if (m_inputs.size() < 2ULL) m_inputs.resize(2ULL);
        m_inputs[1].m_value = std::move(val);
        syncQueryFromActiveInput();
    }

    std::string* MenuModel::activeInputValue() noexcept
    {
        if (m_focusInOptions || m_inputs.empty() || m_activeInputIndex >= m_inputs.size())
        {
            return nullptr;
        }
        return &m_inputs[m_activeInputIndex].m_value;
    }

    bool MenuModel::appendActiveInputChar(const char32_t cp)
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

    bool MenuModel::backspaceActiveInputChar() noexcept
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

    bool MenuModel::insertActiveInputNewline()
    {
        std::string* target{ activeInputValue() };
        if (!target) return false;
        target->push_back('\n');
        syncQueryFromActiveInput();
        return true;
    }

    bool MenuModel::advanceDualInputFocus() noexcept
    {
        if (m_focusInOptions) return false;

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
            m_scrollOffset = 0ULL;
            clampSelection();
        }
        syncQueryFromActiveInput();
        return true;
    }

    bool MenuModel::retreatDualInputFocus() noexcept
    {
        if (m_focusInOptions)
        {
            m_focusInOptions = false;
            m_focusInPreview = false;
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

    bool MenuModel::toggleOptionAtSelection() noexcept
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
        if (matchIdx >= m_replaceMatches.size()) return false;

        m_replaceMatches[matchIdx].m_enabled = !m_replaceMatches[matchIdx].m_enabled;
        m_allChecked = std::all_of(
            m_replaceMatches.begin(),
            m_replaceMatches.end(),
            [](const ReplaceMatchItem& item) noexcept { return item.m_enabled; });
        return true;
    }
}