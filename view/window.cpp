#include "view/window.h"

#include <algorithm>
#include <cstdio>
#include <utility>
#include <utf8proc.h>

#include "document/appearance.h"

namespace rogue
{
    char32_t sanitizeDisplayCodepoint(const char32_t cp) noexcept
    {
        if(cp == U'\t' || cp == U'\n' || cp == U'\r') return cp;

        if(cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU) || (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU)
        {
            return 0xFFFDU;
        }

        if(cp < 0x7FU) return cp;

        if((cp >= 0xFDD0U && cp <= 0xFDEFU) || (cp & 0xFFFEU) == 0xFFFEU)
        {
            return 0xFFFDU;
        }

        const auto cat{ utf8proc_category(static_cast<utf8proc_int32_t>(cp)) };
        switch(cat)
        {
        case UTF8PROC_CATEGORY_CC:
        case UTF8PROC_CATEGORY_CF:
        case UTF8PROC_CATEGORY_CS:
        case UTF8PROC_CATEGORY_CN:

        case UTF8PROC_CATEGORY_MN:
        case UTF8PROC_CATEGORY_MC:
        case UTF8PROC_CATEGORY_ME:
        case UTF8PROC_CATEGORY_ZL:

        case UTF8PROC_CATEGORY_ZP:
                return 0xFFFDU;
        default:
                break;
        }

        return (utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) > 0) ? cp : 0xFFFDU;
    }

    uint32_t computeGlyphDisplayWidth(const char32_t rawCodepoint, const uint32_t currentColumn) noexcept
    {
        if(rawCodepoint == U'\t')
        {
            return kTabStopWidth - (currentColumn % kTabStopWidth);
        }

        const char32_t cp{ sanitizeDisplayCodepoint(rawCodepoint) };
        if(cp < 0x80U) return 1U;

        const int32_t width{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) };
        return (width > 0) ? static_cast<uint32_t>(width) : 1U;
    }

    size_t clampCodepointOffset(const Buffer& doc, const size_t rawOffset) noexcept
    {
        const size_t totalBytes{ doc.m_data.logicalSize() };
        size_t clamped{ std::min(rawOffset, totalBytes) };
        if(clamped < totalBytes && isUtf8Continuation(doc.m_data[clamped]))
        {
            clamped = doc.m_data.prevCodepointOffset(clamped);
        }

        return clamped;
    }

    bool isOffsetInVisualRanges(const std::span<const VisualRange> ranges, const size_t offset) noexcept
    {
        for (const VisualRange& r : ranges)
        {
            if(r.contains(offset)) return true;
        }

        return false;
    }

    bool compareSecondaryCursorLess(const SecondaryCursor& a, const SecondaryCursor& b) noexcept
    {
        return a.m_offset < b.m_offset;
    }

    bool compareSecondaryCursorOffsetLess(const SecondaryCursor& c, const size_t offset) noexcept
    {
        return c.m_offset < offset;
    }

    Window::Window(const WindowId id, const BufferId bufferId) noexcept
        : m_id(id)
        , m_bufferId(bufferId)
    {
    }

    void Window::bindBuffer(Buffer& prevDoc, Buffer& nextDoc) noexcept
    {
        if(m_bufferId == nextDoc.m_id)
        {
            normalizeCursors(nextDoc, !m_multiCursorBadge);
            nextDoc.m_data.moveCursor(m_cursorIndex);
            return;
        }

        prevDoc.m_savedCursorOffset = std::min(m_cursorIndex, prevDoc.m_data.logicalSize());
        prevDoc.m_savedScrollOffset = m_scrollOffset;
        prevDoc.m_savedPreferredColumn = m_preferredColumn;

        clearSecondaryCursors();
        invalidateCursorUndoBatches();
        m_multiCursorBadge = false;
        clearSelection();

        m_bufferId = nextDoc.m_id;
        m_cursorIndex = clampCodepointOffset(nextDoc, nextDoc.m_savedCursorOffset);
        m_visualAnchor = m_cursorIndex;
        m_scrollOffset = nextDoc.m_savedScrollOffset;

        m_preferredColumn = nextDoc.m_savedPreferredColumn;
        nextDoc.m_data.moveCursor(m_cursorIndex);
    }

    void Window::setBounds(
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height,
        const uint32_t zIndex)
    {
        m_x = x;
        m_y = y;
        m_width = width;
        m_height = height;

        m_depth = zIndex;
        m_back.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
    }

    size_t Window::totalCursorCount() const noexcept
    {
        return m_secondaryCursors.size() + (hasSecondaryCursorAt(m_cursorIndex) ? 0ULL : 1ULL);
    }

    bool Window::hasSecondaryCursorAt(const size_t offset) const noexcept
    {
        const auto it{ std::lower_bound(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            offset,
            &compareSecondaryCursorOffsetLess) };
        return it != m_secondaryCursors.end() && it->m_offset == offset;
    }

    bool Window::addSecondaryCursor(const Buffer& doc, const size_t offset, const uint32_t preferredColumn)
    {
        const size_t clamped{ clampCodepointOffset(doc, offset) };
        const auto it{ std::lower_bound(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            clamped,
            &compareSecondaryCursorOffsetLess) };

        if(it != m_secondaryCursors.end() && it->m_offset == clamped)
        {
            return false;
        }

        m_secondaryCursors.insert(it, SecondaryCursor{ clamped, preferredColumn, false, {}, false, clamped });
        invalidateCursorUndoBatches();
        return true;
    }

    bool Window::removeSecondaryCursorAt(const size_t offset) noexcept
    {
        const auto it{ std::lower_bound(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            offset,
            &compareSecondaryCursorOffsetLess) };
        if(it == m_secondaryCursors.end() || it->m_offset != offset)
        {
            return false;
        }

        m_secondaryCursors.erase(it);
        invalidateCursorUndoBatches();
        return true;
    }

    bool Window::toggleSecondaryCursor(const Buffer& doc, const size_t offset, const uint32_t preferredColumn)
    {
        if(removeSecondaryCursorAt(offset)) return false;

        addSecondaryCursor(doc, offset, preferredColumn);
        return true;
    }

    void Window::clearSecondaryCursors() noexcept
    {
        if(!m_secondaryCursors.empty())
        {
            m_secondaryCursors.clear();
            invalidateCursorUndoBatches();
        }

        clearPerCursorYanks();
    }

    void Window::clearPerCursorYanks() noexcept
    {
        m_hasPrimaryYank = false;
        m_primaryYankText.clear();
        m_primaryYankLinewise = false;
        for (SecondaryCursor& c : m_secondaryCursors)
        {
            c.m_hasYank = false;
            c.m_yankText.clear();
            c.m_yankLinewise = false;
        }
    }

    void Window::normalizeCursors(const Buffer& doc, const bool mergeWithPrimary) noexcept
    {
        m_cursorIndex = clampCodepointOffset(doc, m_cursorIndex);
        m_visualAnchor = clampCodepointOffset(doc, m_visualAnchor);
        for (SecondaryCursor& c : m_secondaryCursors)
        {
            c.m_offset = clampCodepointOffset(doc, c.m_offset);
            c.m_visualAnchor = clampCodepointOffset(doc, c.m_visualAnchor);
        }

        if(m_secondaryCursors.empty()) return;

        const size_t beforeCount{ m_secondaryCursors.size() };
        std::sort(m_secondaryCursors.begin(), m_secondaryCursors.end(), &compareSecondaryCursorLess);

        size_t writeIdx{ 0ULL };
        for(size_t readIdx{ 0ULL }; readIdx < m_secondaryCursors.size(); ++readIdx)
        {
            SecondaryCursor& cur{ m_secondaryCursors[readIdx] };
            if(mergeWithPrimary && cur.m_offset == m_cursorIndex)
            {
                if(!m_hasPrimaryYank && cur.m_hasYank)
                {
                    m_hasPrimaryYank = true;
                    m_primaryYankText = std::move(cur.m_yankText);
                    m_primaryYankLinewise = cur.m_yankLinewise;
                }

                continue;
            }

            if(writeIdx > 0ULL && m_secondaryCursors[writeIdx - 1ULL].m_offset == cur.m_offset)
            {
                continue;
            }

            if(writeIdx != readIdx)
            {
                m_secondaryCursors[writeIdx] = std::move(cur);
            }

            ++writeIdx;
        }
        m_secondaryCursors.resize(writeIdx);

        if(m_secondaryCursors.size() != beforeCount)
        {
            invalidateCursorUndoBatches();
        }
    }

    void Window::snapToFirstCursor(const Buffer& doc) noexcept
    {
        normalizeCursors(doc, false);
        if(!m_secondaryCursors.empty())
        {
            SecondaryCursor first{ std::move(m_secondaryCursors.front()) };
            m_secondaryCursors.erase(m_secondaryCursors.begin());

            m_cursorIndex = first.m_offset;
            m_preferredColumn = first.m_preferredColumn;
            m_hasPrimaryYank = first.m_hasYank;
            m_primaryYankText = std::move(first.m_yankText);

            m_primaryYankLinewise = first.m_yankLinewise;
            m_visualAnchor = first.m_visualAnchor;
        }

        centerScrollOffset(doc, m_cursorIndex);
    }

    void Window::beginSelection(const Buffer& doc, const bool linewise) noexcept
    {
        normalizeCursors(doc, true);
        m_selectionActive = true;
        m_selectionLinewise = linewise;
        m_visualAnchor = m_cursorIndex;

        for (SecondaryCursor& c : m_secondaryCursors)
        {
            c.m_visualAnchor = c.m_offset;
        }
    }

    void Window::clearSelection() noexcept
    {
        m_selectionActive = false;
        m_selectionLinewise = false;
    }

    void Window::swapSelectionAnchors() noexcept
    {
        if(!m_selectionActive) return;

        std::swap(m_cursorIndex, m_visualAnchor);
        for (SecondaryCursor& c : m_secondaryCursors)
        {
            std::swap(c.m_offset, c.m_visualAnchor);
        }
    }

    VisualRange Window::computeVisualRange(
        const Buffer& doc,
        const size_t anchor,
        const size_t cursor,
        const bool linewise) const noexcept
    {
        const GapBuffer& data{ doc.m_data };
        const size_t totalBytes{ data.logicalSize() };
        if(totalBytes == 0ULL) return VisualRange{ 0ULL, 0ULL };

        const size_t clampedAnchor{ clampCodepointOffset(doc, anchor) };
        const size_t clampedCursor{ clampCodepointOffset(doc, cursor) };
        const size_t lo{ std::min(clampedAnchor, clampedCursor) };
        const size_t hi{ std::max(clampedAnchor, clampedCursor) };

        if(linewise)
        {
            size_t begin{ lo };
            while(begin > 0ULL && data[begin - 1ULL] != '\n') --begin;

            size_t end{ hi };
            while(end < totalBytes && data[end] != '\n') ++end;
            if(end < totalBytes && data[end] == '\n') ++end;

            return VisualRange{ begin, end };
        }

        if(hi >= totalBytes) return VisualRange{ lo, totalBytes };

        const size_t nextCp{ data.nextCodepointOffset(hi) };
        const size_t end{ (nextCp > hi) ? nextCp : std::min(hi + 1UL, totalBytes) };
        return VisualRange{ lo, end };
    }

    void Window::invalidateCursorUndoBatches() noexcept
    {
        m_undoBatchSizes.clear();
        m_redoBatchSizes.clear();
    }

    void Window::recordUndoBatch(const uint32_t editCount)
    {
        if(editCount == 0U) return;

        m_undoBatchSizes.push_back(editCount);
        m_redoBatchSizes.clear();
    }

    uint32_t Window::consumeUndoBatchSize() noexcept
    {
        if(m_undoBatchSizes.empty()) return 1U;

        const uint32_t count{ m_undoBatchSizes.back() };
        m_undoBatchSizes.pop_back();
        return (count == 0U) ? 1U : count;
    }

    void Window::pushRedoBatch(const uint32_t editCount)
    {
        if(editCount > 0U) m_redoBatchSizes.push_back(editCount);
    }

    uint32_t Window::consumeRedoBatchSize() noexcept
    {
        if(m_redoBatchSizes.empty()) return 1U;

        const uint32_t count{ m_redoBatchSizes.back() };
        m_redoBatchSizes.pop_back();
        return (count == 0U) ? 1U : count;
    }

    void Window::pushUndoBatchFromRedo(const uint32_t editCount)
    {
        if(editCount > 0U) m_undoBatchSizes.push_back(editCount);
    }

    void Window::getCursorVisualPosition(
        const Buffer& doc,
        const size_t cursorByteOffset,
        uint32_t& outVisualRow,
        uint32_t& outVisualColumn) const noexcept
    {
        outVisualRow = 0U;
        outVisualColumn = 0U;

        const GapBuffer& data{ doc.m_data };
        const size_t totalBytes{ data.logicalSize() };
        const size_t clampedCursor{ std::min(cursorByteOffset, totalBytes) };
        const uint32_t usableWidth{ getTextWidth() };

        uint32_t visualRow{ 0U };
        uint32_t rowWidth{ 0U };
        size_t byteOffset{ 0ULL };

        while(byteOffset < clampedCursor)
        {
            size_t nextOffset{ byteOffset };
            const char32_t cp{ data.codepointAt(byteOffset, &nextOffset) };
            const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

            if(cp == U'\n')
            {
                ++visualRow;
                rowWidth = 0U;
                byteOffset = step;
                continue;
            }

            if(cp == U'\r')
            {
                byteOffset = step;
                continue;
            }

            const uint32_t displayWidth{ computeGlyphDisplayWidth(cp, rowWidth) };
            if(usableWidth > 0U && (rowWidth + displayWidth) > usableWidth)
            {
                ++visualRow;
                rowWidth = 0U;
            }

            rowWidth += displayWidth;
            byteOffset = step;
        }

        if(usableWidth > 0U)
        {
            if(byteOffset < totalBytes)
            {
                const char32_t cursorCp{ data.codepointAt(byteOffset, nullptr) };
                if(cursorCp != U'\n' && cursorCp != U'\r')
                {
                    if(rowWidth + computeGlyphDisplayWidth(cursorCp, rowWidth) > usableWidth)
                    {
                        ++visualRow;
                        rowWidth = 0U;
                    }
                }
                else if(rowWidth >= usableWidth)
                {
                    ++visualRow;
                    rowWidth = 0U;
                }
            }
            else if(rowWidth >= usableWidth)
            {
                ++visualRow;
                rowWidth = 0U;
            }
        }

        outVisualRow = visualRow;
        outVisualColumn = rowWidth;
    }

    uint32_t Window::getCursorVisualRow(const Buffer& doc, const size_t cursorByteOffset) const noexcept
    {
        if(getTextWidth() == 0U) return 0U;

        uint32_t row{ 0U };
        uint32_t col{ 0U };
        getCursorVisualPosition(doc, cursorByteOffset, row, col);
        return row;
    }

    void Window::snapScrollOffset(const Buffer& doc, const size_t cursorByteOffset) noexcept
    {
        const uint32_t textH{ getTextHeight() };
        if(textH == 0U) return;

        const uint32_t row{ getCursorVisualRow(doc, cursorByteOffset) };
        if(row < m_scrollOffset)
        {
            m_scrollOffset = row;
        }
        else if(row >= m_scrollOffset + textH)
        {
            m_scrollOffset = (row - textH) + 1U;
        }
    }

    void Window::centerScrollOffset(const Buffer& doc, const size_t cursorByteOffset) noexcept
    {
        const uint32_t textH{ getTextHeight() };
        if(textH == 0U) return;

        const uint32_t row{ getCursorVisualRow(doc, cursorByteOffset) };
        const uint32_t halfH{ textH / 2U };
        m_scrollOffset = (row > halfH) ? (row - halfH) : 0U;
    }

    void Window::computeCursorMetrics(
        const Buffer& doc,
        size_t& outCurrentLine,
        size_t& outTotalLines,
        size_t& outCurrentColumn,
        size_t& outTotalColumns) const noexcept
    {
        outCurrentLine = 1ULL;
        outTotalLines = 1ULL;
        outCurrentColumn = 1ULL;
        outTotalColumns = 1ULL;

        const GapBuffer& data{ doc.m_data };
        const size_t totalBytes{ data.logicalSize() };
        const size_t clampedCursor{ std::min(m_cursorIndex, totalBytes) };
        size_t lineStartOffset{ 0ULL };

        for(size_t i{ 0ULL }; i < totalBytes; ++i)
        {
            if(data[i] == '\n')
            {
                if(i < clampedCursor)
                {
                    ++outCurrentLine;
                    lineStartOffset = i + 1ULL;
                }

                ++outTotalLines;
            }
        }

        size_t scanOffset{ lineStartOffset };
        size_t cpCol{ 1ULL };
        while(scanOffset < totalBytes && data[scanOffset] != '\n')
        {
            if(scanOffset == clampedCursor)
            {
                outCurrentColumn = cpCol;
            }

            const size_t nextOffset{ data.nextCodepointOffset(scanOffset) };
            scanOffset = (nextOffset > scanOffset) ? nextOffset : (scanOffset + 1ULL);
            ++cpCol;
        }

        if(clampedCursor >= scanOffset)
        {
            outCurrentColumn = cpCol;
        }

        outTotalColumns = cpCol;
    }

    void Window::clearHeaderRow(const uint32_t headerForeground, const uint32_t headerBackground) noexcept
    {
        if(m_width == 0U) return;

        std::fill(m_back.m_codepoints.begin(), m_back.m_codepoints.begin() + m_width, U' ');
        std::fill(m_back.m_foreground.begin(), m_back.m_foreground.begin() + m_width, headerForeground);
        std::fill(m_back.m_background.begin(), m_back.m_background.begin() + m_width, headerBackground);

        const size_t endWordIndex{ (static_cast<size_t>(m_width) + 63ULL) / 64ULL };
        for(size_t wordIndex{ 0ULL }; wordIndex < endWordIndex; ++wordIndex)
        {
            uint64_t mask{ 0ULL };
            if(wordIndex == endWordIndex - 1ULL)
            {
                const uint64_t endBit{ m_width % 64U };
                if(endBit != 0ULL) mask |= ~((1ULL << endBit) - 1ULL);
            }

            m_back.m_bold[wordIndex] &= mask;
            m_back.m_italic[wordIndex] &= mask;
            m_back.m_underline[wordIndex] &= mask;
        }
    }

    uint32_t Window::blitHeaderText(
        const std::string_view text,
        const uint32_t startColumn,
        const uint32_t foregroundColor,
        const uint32_t backgroundColor) noexcept
    {
        uint32_t col{ startColumn };
        size_t byteIdx{ 0ULL };

        while(byteIdx < text.size() && col < m_width)
        {
            char32_t cp{ U' ' };
            size_t cpBytes{ 1ULL };
            uint32_t cellWidth{ 1U };

            const uint8_t b0{ static_cast<uint8_t>(text[byteIdx]) };
            if(b0 < 0x80U)
            {
                cp = static_cast<char32_t>(b0);
            }
            else
            {
                utf8proc_int32_t decoded{ 0 };
                const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(text.data() + byteIdx) };
                const utf8proc_ssize_t res{
                    utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(text.size() - byteIdx), &decoded)
                };

                if(res > 0)
                {
                    cp = static_cast<char32_t>(decoded);
                    cpBytes = static_cast<size_t>(res);
                    const int32_t w{ utf8proc_charwidth(decoded) };
                    cellWidth = (w > 0) ? static_cast<uint32_t>(w) : 1U;
                }
                else
                {
                    cp = 0xFFFDU;
                }
            }

            if(cellWidth > 1U && (col + cellWidth) > m_width) break;

            const uint32_t idx{ getLocalIndex(0U, col) };
            m_back.m_codepoints[idx] = cp;
            m_back.m_foreground[idx] = foregroundColor;
            m_back.m_background[idx] = backgroundColor;

            for(uint32_t w{ 1U }; w < cellWidth && (col + w) < m_width; ++w)
            {
                const uint32_t padIdx{ getLocalIndex(0U, col + w) };
                m_back.m_codepoints[padIdx] = U' ';
                m_back.m_foreground[padIdx] = foregroundColor;
                m_back.m_background[padIdx] = backgroundColor;
            }

            col += cellWidth;
            byteIdx += cpBytes;
        }
        return col;
    }

    void Window::renderHeader(const Buffer& doc, const bool isActive)
    {
        if(m_width == 0U || m_height == 0U) return;

        const uint32_t headerBg{ isActive ? BAR_BACKGROUND : BACKGROUND };
        const uint32_t headerFg{ isActive ? FOREGROUND : GUTTER_FOREGROUND };
        clearHeaderRow(headerFg, headerBg);

        size_t curLine{ 1ULL };
        size_t totLines{ 1ULL };
        size_t curCol{ 1ULL };
        size_t totCols{ 1ULL };

        computeCursorMetrics(doc, curLine, totLines, curCol, totCols);

        std::string leftStr{ doc.m_displayName };
        if(doc.m_modified) leftStr += "*";

        if(doc.m_isColdEvicted) leftStr += " [COLD]";

        if(m_selectionActive) leftStr += m_selectionLinewise ? " [V-LINE]" : " [VIS]";

        if(m_multiCursorBadge) leftStr += " [MC]";

        if(!m_secondaryCursors.empty())
        {
            const size_t activeCount{ m_multiCursorBadge ? m_secondaryCursors.size() : totalCursorCount() };
            leftStr += " [" + std::to_string(activeCount) + "x]";
        }

        if(m_isRecordingMacro)
        {
            leftStr += " [REC @" + std::to_string(m_recordingSlot) + "]";
        }

        leftStr += " | Line " + std::to_string(curLine) + ":" + std::to_string(totLines) +
                   " | Col " + std::to_string(curCol) + ":" + std::to_string(totCols);

        char rightBuf[128]{};
        if(m_inFunction)
        {
            if(m_functionCallDepthInfinite)
            {
                std::snprintf(
                    rightBuf,
                    sizeof(rightBuf),
                    "Dup %.1f%% | Cyc %u | Depth inf",
                    m_duplicatePercent,
                    m_functionComplexity);
            }
            else
            {
                std::snprintf(
                    rightBuf,
                    sizeof(rightBuf),
                    "Dup %.1f%% | Cyc %u | Depth %u",
                    m_duplicatePercent,
                    m_functionComplexity,
                    m_functionCallDepth);
            }
        }
        else
        {
            std::snprintf(
                rightBuf,
                sizeof(rightBuf),
                "Dup %.1f%% | Cyc %u",
                m_duplicatePercent,
                m_cyclomaticComplexity);
        }

        const std::string_view rightStr{ rightBuf };

        const uint32_t endLeftCol{ blitHeaderText(leftStr, 0U, isActive ? ACCENT_GREEN : headerFg, headerBg) };
        uint32_t startRightCol{ m_width };
        if(m_width > rightStr.size())
        {
            startRightCol = static_cast<uint32_t>(m_width - rightStr.size());
            blitHeaderText(rightStr, startRightCol, isActive ? ACCENT_YELLOW : headerFg, headerBg);
        }

        if(!m_searchMatchInfo.empty() && m_width > m_searchMatchInfo.size())
        {
            uint32_t startMid{ static_cast<uint32_t>((m_width - m_searchMatchInfo.size()) / 2U) };
            if(startMid < endLeftCol + 1U) startMid = endLeftCol + 1U;

            if(startMid + m_searchMatchInfo.size() <= startRightCol)
            {
                blitHeaderText(m_searchMatchInfo, startMid, ACCENT_BLUE, headerBg);
            }
        }
    }

    void Window::clearDocumentBody() noexcept
    {
        const uint32_t firstRow{ m_showHeader ? 1U : 0U };
        if(m_height <= firstRow || m_width == 0U) return;

        const size_t startIdx{ static_cast<size_t>(firstRow) * static_cast<size_t>(m_width) };
        const size_t endIdx{ static_cast<size_t>(m_width) * static_cast<size_t>(m_height) };

        std::fill(m_back.m_codepoints.begin() + startIdx, m_back.m_codepoints.begin() + endIdx, U' ');
        std::fill(m_back.m_foreground.begin() + startIdx, m_back.m_foreground.begin() + endIdx, FOREGROUND);
        std::fill(m_back.m_background.begin() + startIdx, m_back.m_background.begin() + endIdx, BACKGROUND);

        const size_t startWord{ startIdx / 64ULL };
        const size_t endWord{ (endIdx + 63ULL) / 64ULL };

        for(size_t w{ startWord }; w < endWord; ++w)
        {
            uint64_t mask{ 0ULL };
            if(w == startWord && (startIdx % 64ULL) != 0ULL)
            {
                mask |= ((1ULL << (startIdx % 64ULL)) - 1ULL);
            }

            if(w == endWord - 1ULL && (endIdx % 64ULL) != 0ULL)
            {
                mask |= ~((1ULL << (endIdx % 64ULL)) - 1ULL);
            }

            m_back.m_bold[w] &= mask;
            m_back.m_italic[w] &= mask;
            m_back.m_underline[w] &= mask;
        }
    }

    void Window::renderEmptyDocument(const bool isLineOneTagged, const bool drawCursor) noexcept
    {
        const uint32_t firstRow{ m_showHeader ? 1U : 0U };
        if(m_height <= firstRow) return;

        if(isLineOneTagged)
        {
            for(uint32_t c{ m_gutterWidth }; c < m_width; ++c)
            {
                m_back.m_background[getLocalIndex(firstRow, c)] = TAG_BACKGROUND;
            }
        }

        renderLineNumber(firstRow, 1ULL, false);
        if(drawCursor)
        {
            renderPhantomCursor(firstRow, 0U, false);
        }
    }

    void Window::renderLineNumber(
        const uint32_t screenRow,
        const size_t currentLineNumber,
        const bool isContinuation) noexcept
    {
    	if(screenRow >= m_height) return;

        if(m_gutterWidth <= 1U || isContinuation) return;

        char digits[24]{};
        const int len{ std::snprintf(digits, sizeof(digits), "%zu", currentLineNumber) };
        if(len <= 0) return;

        const uint32_t uLen{ static_cast<uint32_t>(len) };
        const uint32_t pad{ (m_gutterWidth > uLen + 1U) ? (m_gutterWidth - uLen - 1U) : 0U };

        for(uint32_t i{ 0U }; i < uLen && (pad + i) < m_gutterWidth; ++i)
        {
            const uint32_t gutterIdx{ getLocalIndex(screenRow, pad + i) };
            m_back.m_codepoints[gutterIdx] = static_cast<char32_t>(digits[i]);
            m_back.m_foreground[gutterIdx] = GUTTER_FOREGROUND;
        }
    }

    void Window::renderPhantomCursor(
        const uint32_t screenRow,
        const uint32_t visualColumn,
        const bool isSecondary) noexcept
    {
    	if(screenRow >= m_height) return;

        if(m_gutterWidth + visualColumn < m_width)
        {
            const uint32_t idx{ getLocalIndex(screenRow, m_gutterWidth + visualColumn) };
            m_back.m_codepoints[idx] = U' ';
            m_back.m_foreground[idx] = BACKGROUND;
            m_back.m_background[idx] = isSecondary ? ACCENT_BLUE : FOREGROUND;
        }
    }

    size_t Window::advanceToScrollOffset(
        const Buffer& doc,
        const size_t scrollRows,
        size_t& outCurrentLineNumber,
        bool& outIsContinuation) const noexcept
    {
        const GapBuffer& data{ doc.m_data };
        const size_t totalBytes{ data.logicalSize() };
        const uint32_t usableWidth{ getTextWidth() };

        outCurrentLineNumber = 1ULL;
        outIsContinuation = false;
        if(usableWidth == 0U) return 0ULL;

        size_t byteOffset{ 0ULL };
        size_t skippedRows{ 0ULL };

        while(byteOffset < totalBytes && skippedRows < scrollRows)
        {
            uint32_t rowWidth{ 0U };
            while(byteOffset < totalBytes)
            {
                size_t nextOffset{ byteOffset };
                const char32_t cp{ data.codepointAt(byteOffset, &nextOffset) };
                const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

                if(cp == U'\n')
                {
                    byteOffset = step;
                    ++outCurrentLineNumber;
                    outIsContinuation = false;
                    break;
                }

                if(cp == U'\r')
                {
                    byteOffset = step;
                    continue;
                }

                const uint32_t displayWidth{ computeGlyphDisplayWidth(cp, rowWidth) };
                if(rowWidth + displayWidth > usableWidth)
                {
                    outIsContinuation = true;
                    break;
                }

                rowWidth += displayWidth;
                byteOffset = step;
            }
            ++skippedRows;
        }
        return byteOffset;
    }

    void Window::render(const Buffer& doc, const bool isActive, const bool drawCursor)
    {
        if(m_width == 0U || m_height == 0U) return;

        const uint32_t firstBodyRow{ m_showHeader ? 1U : 0U };
        if(m_showHeader)
        {
            renderHeader(doc, isActive);
        }

        if(m_height <= firstBodyRow) return;

        clearDocumentBody();

        const GapBuffer& data{ doc.m_data };
        const size_t totalBytes{ data.logicalSize() };
        const uint32_t textHeight{ getTextHeight() };
        const uint32_t usableWidth{ getTextWidth() };

        if(totalBytes == 0ULL)
        {
            renderEmptyDocument(doc.isLineTagged(1U), drawCursor);
            return;
        }

        if(usableWidth == 0U) return;

        std::vector<VisualRange> visualRanges{};
        if(m_selectionActive && drawCursor)
        {
            visualRanges.reserve(1ULL + m_secondaryCursors.size());
            visualRanges.push_back(computeVisualRange(doc, m_visualAnchor, m_cursorIndex, m_selectionLinewise));
            for (const SecondaryCursor& sc : m_secondaryCursors)
            {
                visualRanges.push_back(computeVisualRange(doc, sc.m_visualAnchor, sc.m_offset, m_selectionLinewise));
            }
        }

        size_t currentLineNumber{ 1ULL };
        bool isContinuation{ false };
        size_t byteOffset{ advanceToScrollOffset(doc, m_scrollOffset, currentLineNumber, isContinuation) };

        const bool hasTrailingNewline{ data[totalBytes - 1ULL] == '\n' };
        bool trailingLineRendered{ false };

        for(uint32_t displayRow{ 0U }; displayRow < textHeight; ++displayRow)
        {
            const uint32_t screenRow{ firstBodyRow + displayRow };
            renderLineNumber(screenRow, currentLineNumber, isContinuation);

            const bool isTaggedRow{ doc.isLineTagged(static_cast<uint32_t>(currentLineNumber)) };
            const bool isVisualLineRow{
                m_selectionActive && m_selectionLinewise &&
                byteOffset < totalBytes && isOffsetInVisualRanges(visualRanges, byteOffset)
            };

            if(isTaggedRow || isVisualLineRow)
            {
                const uint32_t rowBg{ isVisualLineRow ? BAR_BACKGROUND : TAG_BACKGROUND };
                for(uint32_t c{ m_gutterWidth }; c < m_width; ++c)
                {
                    m_back.m_background[getLocalIndex(screenRow, c)] = rowBg;
                }
            }

            uint32_t visualColumn{ 0U };
            bool rowFilled{ false };

            while(byteOffset < totalBytes)
            {
                const size_t charByteOffset{ byteOffset };
                size_t nextOffset{ byteOffset };
                const char32_t cp{ data.codepointAt(byteOffset, &nextOffset) };
                const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

                if(cp == U'\n')
                {
                    const bool hasCursorHere{
                        drawCursor && (charByteOffset == m_cursorIndex || hasSecondaryCursorAt(charByteOffset))
                    };
                    if(hasCursorHere && visualColumn >= usableWidth)
                    {
                        isContinuation = true;
                        rowFilled = true;
                        break;
                    }

                    if(drawCursor && charByteOffset == m_cursorIndex)
                    {
                        renderPhantomCursor(screenRow, visualColumn, false);
                    }
                    else if(drawCursor && hasSecondaryCursorAt(charByteOffset))
                    {
                        renderPhantomCursor(screenRow, visualColumn, true);
                    }
                    else if(m_selectionActive
                        && isOffsetInVisualRanges(visualRanges, charByteOffset)
                        && (m_gutterWidth + visualColumn) < m_width)
                    {
                        m_back.m_background[getLocalIndex(screenRow, m_gutterWidth + visualColumn)] = BAR_BACKGROUND;
                    }

                    byteOffset = step;
                    ++currentLineNumber;
                    isContinuation = false;
                    rowFilled = true;

                    break;
                }

                if(cp == U'\r')
                {
                    byteOffset = step;
                    continue;
                }

                const uint32_t displayWidth{ computeGlyphDisplayWidth(cp, visualColumn) };
                if(visualColumn + displayWidth > usableWidth)
                {
                    isContinuation = true;
                    rowFilled = true;
                    break;
                }

                const bool isPrimaryHere{ drawCursor && charByteOffset == m_cursorIndex };
                const bool isSecondaryHere{ drawCursor && !isPrimaryHere && hasSecondaryCursorAt(charByteOffset) };
                const bool isSelected{ m_selectionActive && isOffsetInVisualRanges(visualRanges, charByteOffset) };
                const uint32_t u32Off{ static_cast<uint32_t>(charByteOffset) };

                const uint32_t baseFg{ doc.getForeground(u32Off) };
                const uint32_t baseBg{ doc.getBackground(u32Off) };
                const bool isBold{ doc.isBold(u32Off) };
                const bool isItalic{ doc.isItalic(u32Off) };

                const bool isUnderline{ doc.isUnderline(u32Off) };

                uint32_t resolvedBg{ (baseBg != BACKGROUND) ? baseBg : (isTaggedRow ? TAG_BACKGROUND : BACKGROUND) };
                if(isSelected) resolvedBg = BAR_BACKGROUND;

                const char32_t renderCp{ (cp == U'\t') ? U' ' : sanitizeDisplayCodepoint(cp) };
                for(uint32_t w{ 0U }; w < displayWidth; ++w)
                {
                    const uint32_t textCol{ m_gutterWidth + visualColumn + w };
                    if(textCol >= m_width) continue;

                    const uint32_t cellIdx{ getLocalIndex(screenRow, textCol) };
                    m_back.m_codepoints[cellIdx] = (w > 0U) ? U' ' : renderCp;

                    const bool paintCursor{ (cp != U'\t' || w == 0U) };
                    if(isPrimaryHere && paintCursor)
                    {
                        m_back.m_foreground[cellIdx] = BACKGROUND;
                        m_back.m_background[cellIdx] = FOREGROUND;
                    }
                    else if(isSecondaryHere && paintCursor)
                    {
                        m_back.m_foreground[cellIdx] = BACKGROUND;
                        m_back.m_background[cellIdx] = ACCENT_BLUE;
                    }
                    else
                    {
                        m_back.m_foreground[cellIdx] = baseFg;
                        m_back.m_background[cellIdx] = resolvedBg;
                    }

                    setCellStyleBit(m_back.m_bold, cellIdx, isBold);
                    setCellStyleBit(m_back.m_italic, cellIdx, isItalic);
                    setCellStyleBit(m_back.m_underline, cellIdx, isUnderline);
                }

                visualColumn += displayWidth;
                byteOffset = step;
            }

            if(byteOffset == totalBytes && !rowFilled && drawCursor)
            {
                const bool hasCursorAtEof{
                    byteOffset == m_cursorIndex || hasSecondaryCursorAt(byteOffset)
                };
                if(hasCursorAtEof && visualColumn >= usableWidth && (displayRow + 1U < textHeight))
                {
                    isContinuation = true;
                    continue;
                }

                if(byteOffset == m_cursorIndex)
                {
                    renderPhantomCursor(screenRow, visualColumn, false);
                }
                else if(hasSecondaryCursorAt(byteOffset))
                {
                    renderPhantomCursor(screenRow, visualColumn, true);
                }
            }

            if(byteOffset >= totalBytes && !isContinuation)
            {
                if(rowFilled && hasTrailingNewline && !trailingLineRendered && (displayRow + 1U < textHeight))
                {
                    trailingLineRendered = true;
                    continue;
                }

                break;
            }
        }
    }
}