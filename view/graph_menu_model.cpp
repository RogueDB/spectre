#include "view/graph_menu_model.h"

#include <algorithm>

namespace rogue
{
    namespace
    {
        [[nodiscard]] uint32_t countGraphPreviewLines(const Buffer& buf) noexcept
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

    bool GraphMenuModel::canFocusPreview() const noexcept
    {
        return m_previewBuffer != nullptr;
    }

    bool GraphMenuModel::focusPreview() noexcept
    {
        if (!canFocusPreview()) return false;
        m_focusInPreview = true;
        return true;
    }

    bool GraphMenuModel::focusList() noexcept
    {
        if (!m_focusInPreview) return false;
        m_focusInPreview = false;
        return true;
    }

    void GraphMenuModel::resetPreviewScroll() noexcept
    {
        m_previewScrollOffset = 0U;
        m_previewHorizontalOffset = 0U;
        m_previewScrollManual = false;
    }

    void GraphMenuModel::scrollPreviewVertical(const int32_t delta, const uint32_t visibleRows) noexcept
    {
        if (!m_previewBuffer) return;

        m_previewScrollManual = true;
        const uint32_t totalLines{ countGraphPreviewLines(*m_previewBuffer) };
        const uint32_t maxScroll{
            (visibleRows > 0U && totalLines > visibleRows)
                ? (totalLines - visibleRows)
                : ((totalLines > 0U) ? (totalLines - 1U) : 0U)
        };

        const int64_t next{ static_cast<int64_t>(m_previewScrollOffset) + static_cast<int64_t>(delta) };
        m_previewScrollOffset = static_cast<uint32_t>(std::clamp<int64_t>(next, 0LL, static_cast<int64_t>(maxScroll)));
    }

    void GraphMenuModel::scrollPreviewHorizontal(const int32_t delta) noexcept
    {
        const int64_t next{ static_cast<int64_t>(m_previewHorizontalOffset) + static_cast<int64_t>(delta) };
        m_previewHorizontalOffset = static_cast<uint32_t>(std::max<int64_t>(0LL, next));
    }
}