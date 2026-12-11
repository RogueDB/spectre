#include "view/graph_menu_model.h"

#include <algorithm>

namespace rogue
{
    uint32_t countGraphPreviewLines(const Buffer& buf) noexcept
    {
        const size_t total{ buf.m_data.logicalSize() };
        uint32_t lines{ 1U };
        for(size_t i{ 0ULL }; i < total; ++i)
        {
            if(buf.m_data[i] == '\n') ++lines;
        }

        return lines;
    }

    size_t graphRowVisualHeight(const GraphRow& row) noexcept
    {
        return row.m_connectorRail.empty() ? 1ULL : 2ULL;
    }

    size_t findGraphDiffFocusLine(const Buffer& preview) noexcept
    {
        const size_t totalBytes{ preview.m_data.logicalSize() };
        size_t lineStart{ 0ULL };
        size_t lineNum{ 1ULL };
        size_t firstDelLine{ 0ULL };

        while(lineStart < totalBytes)
        {
            size_t lineEnd{ lineStart };
            while(lineEnd < totalBytes && preview.m_data[lineEnd] != '\n')
            {
                ++lineEnd;
            }

            const size_t lineLen{ lineEnd - lineStart };
            if(lineLen >= 2ULL && preview.m_data[lineStart] == '+' && preview.m_data[lineStart + 1ULL] == ' ')
            {
                return lineNum;
            }

            if(firstDelLine == 0ULL
                && lineLen >= 2ULL
                && preview.m_data[lineStart] == '-'
                && preview.m_data[lineStart + 1ULL] == ' ')
            {
                firstDelLine = lineNum;
            }

            if(lineEnd >= totalBytes) break;

            lineStart = lineEnd + 1ULL;
            ++lineNum;
        }
        return firstDelLine;
    }

    void GraphMenuModel::reset() noexcept
    {
        *this = GraphMenuModel{};
    }

    void GraphMenuModel::clampCursor() noexcept
    {
        if(m_rows.empty())
        {
            m_cursor = 0ULL;
            m_scrollRowIndex = 0ULL;
            return;
        }

        m_cursor = std::min(m_cursor, m_rows.size() - 1UL);
        m_scrollRowIndex = std::min(m_scrollRowIndex, m_cursor);
        m_fileKey = m_rows[m_cursor].m_fileKey;
    }

    void GraphMenuModel::moveCursorBy(const int64_t delta) noexcept
    {
        if(m_rows.empty() || delta == 0) return;

        const size_t maxIdx{ m_rows.size() - 1ULL };
        if(delta > 0)
        {
            const size_t step{ static_cast<size_t>(delta) };
            m_cursor = (step >= maxIdx - m_cursor) ? maxIdx : (m_cursor + step);
        }
        else
        {
            const size_t step{ (delta == std::numeric_limits<int64_t>::min())
                ? (maxIdx + 1ULL)
                : static_cast<size_t>(-delta) };
            m_cursor = (step >= m_cursor) ? 0ULL : (m_cursor - step);
        }

        m_fileKey = m_rows[m_cursor].m_fileKey;
        resetPreviewScroll();
    }

    void GraphMenuModel::syncScrollToCursor(const size_t maxVisibleLines) noexcept
    {
        clampCursor();
        if(m_rows.empty() || maxVisibleLines == 0ULL) return;

        if(m_cursor < m_scrollRowIndex)
        {
            m_scrollRowIndex = m_cursor;
            return;
        }

        size_t occupiedLines{ 0ULL };
        for(size_t i{ m_scrollRowIndex }; i <= m_cursor; ++i)
        {
            occupiedLines += std::min(graphRowVisualHeight(m_rows[i]), maxVisibleLines);
        }

        while(occupiedLines > maxVisibleLines && m_scrollRowIndex < m_cursor)
        {
            occupiedLines -= std::min(graphRowVisualHeight(m_rows[m_scrollRowIndex]), maxVisibleLines);
            ++m_scrollRowIndex;
        }
    }

    void GraphMenuModel::syncAutoPreviewScroll(const size_t maxVisibleLines) noexcept
    {
        if(m_previewScrollManual || !m_previewBuffer || maxVisibleLines == 0ULL) return;

        const GraphRow* active{ cursorRow() };
        const size_t totalLines{ static_cast<size_t>(countGraphPreviewLines(*m_previewBuffer)) };
        size_t focus{ 0ULL };

        if(m_showDiffPreview)
        {
            focus = findGraphDiffFocusLine(*m_previewBuffer);
        }
        else if(active && !active->m_isRoot && m_focusLine > 0ULL)
        {
            focus = std::min(m_focusLine, totalLines);
        }

        const size_t halfVisible{ maxVisibleLines / 2ULL };
        size_t startLine{ (focus > halfVisible) ? (focus - halfVisible) : 1ULL };
        if(totalLines > maxVisibleLines && (startLine + maxVisibleLines - 1ULL) > totalLines)
        {
            startLine = (totalLines - maxVisibleLines) + 1ULL;
        }

        m_previewScrollOffset = static_cast<uint32_t>(startLine - 1ULL);
    }

    void GraphMenuModel::applyRowsPreservingMarks(
        const std::span<const AsyncGraphRow> incoming,
        const bool hasPreferredCursor,
        const size_t preferredCursorIdx)
    {
        const uint64_t prevNodeId{ cursorRow() ? cursorRow()->m_nodeId : 0ULL };
        const bool hadCursor{ cursorRow() != nullptr };

        std::vector<uint64_t> markedIds{};
        for (const GraphRow& oldRow : m_rows)
        {
            if(oldRow.m_selected) markedIds.push_back(oldRow.m_nodeId);
        }

        m_rows.assign(incoming.begin(), incoming.end());
        for (GraphRow& r : m_rows)
        {
            if(std::find(markedIds.begin(), markedIds.end(), r.m_nodeId) != markedIds.end())
            {
                r.m_selected = true;
            }
        }

        if(m_rows.empty())
        {
            m_cursor = 0ULL;
            m_scrollRowIndex = 0ULL;
            return;
        }

        if(hasPreferredCursor && preferredCursorIdx < m_rows.size())
        {
            m_cursor = preferredCursorIdx;
        }
        else if(hadCursor)
        {
            for(size_t i{ 0ULL }; i < m_rows.size(); ++i)
            {
                if(m_rows[i].m_nodeId == prevNodeId)
                {
                    m_cursor = i;
                    break;
                }
            }
        }

        clampCursor();
    }

    const GraphRow* GraphMenuModel::cursorRow() const noexcept
    {
        return (m_cursor < m_rows.size()) ? &m_rows[m_cursor] : nullptr;
    }

    bool GraphMenuModel::canFocusPreview() const noexcept
    {
        return m_previewBuffer != nullptr;
    }

    void GraphMenuModel::toggleCursorMark() noexcept
    {
        if(m_cursor < m_rows.size())
        {
            m_rows[m_cursor].m_selected = !m_rows[m_cursor].m_selected;
        }
    }

    void GraphMenuModel::clearMarksAndPins() noexcept
    {
        m_anchorA = 0ULL;
        m_anchorB = 0ULL;
        m_hasAnchorA = false;
        m_hasAnchorB = false;

        for (GraphRow& r : m_rows)
        {
            r.m_selected = false;
        }
    }

    void GraphMenuModel::pinAnchorA() noexcept
    {
        if(const GraphRow* cur{ cursorRow() })
        {
            m_anchorA = cur->m_nodeId;
            m_hasAnchorA = true;
        }
    }

    void GraphMenuModel::pinAnchorB() noexcept
    {
        if(const GraphRow* cur{ cursorRow() })
        {
            m_anchorB = cur->m_nodeId;
            m_hasAnchorB = true;
        }
    }

    std::vector<uint64_t> GraphMenuModel::collectSelectedNodeIdsForCurrentFile() const
    {
        std::vector<uint64_t> ids{};
        const GraphRow* cur{ cursorRow() };
        if(!cur) return ids;

        for(size_t rev{ m_rows.size() }; rev > 0ULL; --rev)
        {
            const GraphRow& r{ m_rows[rev - 1ULL] };
            if(r.m_selected && r.m_fileKey == cur->m_fileKey)
            {
                ids.push_back(r.m_nodeId);
            }
        }
        return ids;
    }

    void GraphMenuModel::resetPreviewScroll() noexcept
    {
        m_previewScrollOffset = 0U;
        m_previewHorizontalOffset = 0U;
        m_previewScrollManual = false;
    }

    void GraphMenuModel::scrollPreviewVertical(const int32_t delta, const uint32_t visibleRows) noexcept
    {
        if(!m_previewBuffer) return;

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