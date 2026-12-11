#include "view/menu_model.h"

#include <algorithm>
#include <limits>
#include <utf8proc.h>

namespace rogue
{
    uint32_t countMenuPreviewLines(const Buffer& buf) noexcept
    {
        const size_t total{ buf.m_data.logicalSize() };
        uint32_t lines{ 1U };
        for(size_t i{ 0ULL }; i < total; ++i)
        {
            if(buf.m_data[i] == '\n') ++lines;
        }

        return lines;
    }

    bool appendCodepointUtf8(std::string& target, const char32_t cp)
	{
	    if(cp == 0 || (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU) return false;
	
	    utf8proc_uint8_t utf8Buf[4]{};
	    const utf8proc_ssize_t len{ utf8proc_encode_char(static_cast<utf8proc_int32_t>(cp), utf8Buf) };
	    if(len <= 0) return false;
	
	    target.append(reinterpret_cast<const char*>(utf8Buf), static_cast<size_t>(len));
	    return true;
	}

    bool popLastCodepointUtf8(std::string& target) noexcept
    {
        if(target.empty()) return false;

        while(!target.empty() && (static_cast<uint8_t>(target.back()) & 0xC0U) == 0x80U)
        {
            target.pop_back();
        }

        if(!target.empty())
        {
            target.pop_back();
        }

        return true;
    }

    void MenuModel::reset() noexcept
    {
        *this = MenuModel{};
    }

    void MenuModel::clampSelection() noexcept
    {
        if(m_options.empty())
        {
            m_selectedIndex = 0ULL;
            m_scrollOffset = 0ULL;
            return;
        }

        m_selectedIndex = std::min(m_selectedIndex, m_options.size() - 1UL);
        m_scrollOffset = std::min(m_scrollOffset, m_options.size() - 1UL);
    }

    void MenuModel::syncScrollToSelection(const size_t visibleRows) noexcept
    {
        clampSelection();
        if(m_options.empty() || visibleRows == 0ULL) return;

        if(m_selectedIndex < m_scrollOffset)
        {
            m_scrollOffset = m_selectedIndex;
        }
        else if(m_selectedIndex >= (m_scrollOffset + visibleRows))
        {
            m_scrollOffset = m_selectedIndex - visibleRows + 1ULL;
        }

        const size_t maxScroll{ (m_options.size() > visibleRows) ? (m_options.size() - visibleRows) : 0ULL };
        m_scrollOffset = std::min(m_scrollOffset, maxScroll);
    }

    void MenuModel::moveSelectionBy(const int64_t delta) noexcept
	{
	    if(m_options.empty() || delta == 0) return;
	
	    const size_t maxIdx{ m_options.size() - 1ULL };
	    if(delta > 0)
	    {
	        const size_t step{ static_cast<size_t>(delta) };
	        m_selectedIndex = (step >= maxIdx - m_selectedIndex) ? maxIdx : (m_selectedIndex + step);
	    }
	    else
	    {
	        const size_t step{ (delta == std::numeric_limits<int64_t>::min())
	            ? (maxIdx + 1ULL)
	            : static_cast<size_t>(-delta) };
	        m_selectedIndex = (step >= m_selectedIndex) ? 0ULL : (m_selectedIndex - step);
	    }
	}

    const MenuOption* MenuModel::selectedOption() const noexcept
    {
        return (m_selectedIndex < m_options.size()) ? &m_options[m_selectedIndex] : nullptr;
    }

    bool MenuModel::canFocusPreview() const noexcept
    {
        return m_showPreview && m_previewBuffer != nullptr;
    }

    void MenuModel::resetPreviewScroll() noexcept
    {
        m_previewScrollOffset = 0U;
        m_previewHorizontalOffset = 0U;
        m_previewScrollManual = false;
    }

    void MenuModel::syncAutoPreviewScroll(const size_t visibleRows) noexcept
    {
        if(m_previewScrollManual) return;

        if(m_previewBuffer && m_previewBuffer->m_filePath == "[Static Analysis]")
        {
            m_previewScrollOffset = 0U;
            return;
        }

        const MenuOption* sel{ selectedOption() };
        const size_t targetLine{ (sel && sel->m_targetLine > 0ULL) ? sel->m_targetLine : 0ULL };
        const size_t halfVisible{ visibleRows / 2ULL };
        const size_t startLine{ (targetLine > halfVisible) ? (targetLine - halfVisible) : 1ULL };

        m_previewScrollOffset = static_cast<uint32_t>(startLine - 1ULL);
    }

    void MenuModel::scrollPreviewVertical(const int32_t delta, const uint32_t visibleRows) noexcept
    {
        if(!m_previewBuffer) return;

        m_previewScrollManual = true;
        const uint32_t totalLines{ countMenuPreviewLines(*m_previewBuffer) };
        const uint32_t maxScroll{
            (visibleRows > 0U && totalLines > visibleRows)
                ? (totalLines - visibleRows)
                : ((totalLines > 0U) ? (totalLines - 1U) : 0U)
        };

        const int64_t next{ static_cast<int64_t>(m_previewScrollOffset) + static_cast<int32_t>(delta) };
        m_previewScrollOffset = static_cast<uint32_t>(std::clamp<int64_t>(next, 0LL, static_cast<int64_t>(maxScroll)));
    }

    void MenuModel::scrollPreviewHorizontal(const int32_t delta) noexcept
    {
        const int64_t next{ static_cast<int64_t>(m_previewHorizontalOffset) + static_cast<int64_t>(delta) };
        m_previewHorizontalOffset = static_cast<uint32_t>(std::max<int64_t>(0LL, next));
    }

    void MenuModel::configureDualInput(const std::string_view sourceLabel, const std::string_view targetLabel)
    {
        m_inputs.clear();
        m_inputs.push_back(MenuInputField{ std::string{ sourceLabel }, {} });
        m_inputs.push_back(MenuInputField{ std::string{ targetLabel }, {} });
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

    void MenuModel::syncQueryFromActiveInput()
    {
        if(!m_focusInOptions && m_activeInputIndex < m_inputs.size())
        {
            m_query = m_inputs[m_activeInputIndex].m_value;
        }
        else if(!m_inputs.empty())
        {
            m_query = m_inputs.front().m_value;
        }
    }

    std::string_view MenuModel::sourceValue() const noexcept
    {
        return !m_inputs.empty() ? std::string_view{ m_inputs[0].m_value } : std::string_view{};
    }

    std::string_view MenuModel::targetValue() const noexcept
    {
        return (m_inputs.size() >= 2ULL) ? std::string_view{ m_inputs[1].m_value } : std::string_view{};
    }

    bool MenuModel::appendInputChar(const char32_t cp)
    {
        if(m_inputs.empty())
        {
            return appendCodepointUtf8(m_query, cp);
        }

        if(m_focusInOptions || m_activeInputIndex >= m_inputs.size()) return false;

        const bool ok{ appendCodepointUtf8(m_inputs[m_activeInputIndex].m_value, cp) };
        if(ok) syncQueryFromActiveInput();

        return ok;
    }

    bool MenuModel::backspaceInputChar() noexcept
    {
        if(m_inputs.empty())
        {
            return popLastCodepointUtf8(m_query);
        }

        if(m_focusInOptions || m_activeInputIndex >= m_inputs.size()) return false;

        const bool ok{ popLastCodepointUtf8(m_inputs[m_activeInputIndex].m_value) };
        if(ok) syncQueryFromActiveInput();

        return ok;
    }

    bool MenuModel::toggleReplaceSelection() noexcept
    {
        if(m_selectedIndex >= m_options.size()) return false;

        if(m_selectedIndex == 0ULL)
        {
            m_allChecked = !m_allChecked;
            for (ReplaceMatchItem& item : m_replaceMatches)
            {
                item.m_enabled = m_allChecked;
            }

            return true;
        }

        const size_t matchIdx{ m_selectedIndex - 1ULL };
        if(matchIdx >= m_replaceMatches.size()) return false;

        m_replaceMatches[matchIdx].m_enabled = !m_replaceMatches[matchIdx].m_enabled;
        bool allOn{ true };
        for (const ReplaceMatchItem& item : m_replaceMatches)
        {
            if(!item.m_enabled)
            {
                allOn = false;
                break;
            }
        }
        m_allChecked = allOn;

        return true;
    }
}