#include "view/graph_menu_view.h"

#include <algorithm>
#include <string>
#include <utf8proc.h>

#include "document/appearance.h"

namespace rogue
{
    uint32_t blitGraphUtf8Span(
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t row,
        const uint32_t startCol,
        const std::string_view text,
        const uint32_t defaultFg,
        const uint32_t bg,
        const bool bold,
        const uint32_t colLimit,
        const bool styleUnicodeRails,
        const bool isRootRow,
        const bool isCursorRow) noexcept
    {
        const uint32_t limit{ std::min(screenCols, colLimit) };
        if(row >= screenRows || startCol >= limit || text.empty()) return startCol;

        uint32_t col{ startCol };
        size_t pos{ 0ULL };
        while(pos < text.size() && col < limit)
        {
            utf8proc_int32_t cp{ 0 };
            const utf8proc_ssize_t n{ utf8proc_iterate(
                reinterpret_cast<const utf8proc_uint8_t*>(text.data() + pos),
                static_cast<utf8proc_ssize_t>(text.size() - pos),
                &cp) };

            if(n <= 0 || cp < 0)
            {
                cp = static_cast<utf8proc_int32_t>(static_cast<uint8_t>(text[pos]));
                pos += 1ULL;
            }
            else
            {
                pos += static_cast<size_t>(n);
            }

            uint32_t width{ 1U };
            if(cp == U'\t')
            {
                width = 4U;
            }
            else if(cp >= 0x80)
            {
                const int32_t w{ utf8proc_charwidth(cp) };
                width = (w > 0) ? static_cast<uint32_t>(w) : 1U;
            }

            if((col + width) > limit) break;

            uint32_t fg{ defaultFg };
            if(styleUnicodeRails && !isCursorRow && cp >= 0x80)
            {
                fg = (cp == U'○') ? (isRootRow ? ACCENT_BLUE : FOREGROUND) : MUTED_FOREGROUND;
            }

            for(uint32_t w{ 0U }; w < width; ++w)
            {
                const uint32_t sc{ col + w };
                const uint32_t idx{ (row * screenCols) + sc };
                if(idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = (cp == U'\t' || w > 0U) ? U' ' : static_cast<char32_t>(cp);
                    buffer.m_foreground[idx] = fg;
                    buffer.m_background[idx] = bg;
                    setCellStyleBit(buffer.m_bold, idx, bold);

                    setCellStyleBit(buffer.m_italic, idx, false);
                    setCellStyleBit(buffer.m_underline, idx, false);
                }
            }
            col += width;
        }
        return col;
    }

    GraphPreviewLineKind classifyGraphPreviewLine(
        const Buffer& preview,
        const size_t lineStart,
        const size_t lineNum,
        const size_t focusLine,
        const bool showDiffPreview) noexcept
    {
        const size_t totalBytes{ preview.m_data.logicalSize() };
        if(showDiffPreview)
        {
            if((lineStart + 1ULL) < totalBytes
                && preview.m_data[lineStart] == '+'
                && preview.m_data[lineStart + 1ULL] == ' ')
            {
                return GraphPreviewLineKind::DiffAdd;
            }

            if((lineStart + 1ULL) < totalBytes
                && preview.m_data[lineStart] == '-'
                && preview.m_data[lineStart + 1ULL] == ' ')
            {
                return GraphPreviewLineKind::DiffDel;
            }

            return GraphPreviewLineKind::Normal;
        }

        if(focusLine > 0ULL && lineNum == focusLine)
        {
            return GraphPreviewLineKind::FocusLine;
        }

        return GraphPreviewLineKind::Normal;
    }

    uint32_t graphPreviewLineBackground(const GraphPreviewLineKind kind) noexcept
    {
        switch(kind)
        {
        case GraphPreviewLineKind::DiffAdd:   return DIFF_ADD_BG;
        case GraphPreviewLineKind::DiffDel:   return DIFF_DEL_BG;
        case GraphPreviewLineKind::FocusLine: return PREVIEW_HIGHLIGHT_BACKGROUND;
        case GraphPreviewLineKind::Normal:

        default:                              return BACKGROUND;
        }
    }

    void paintGraphBackdropAndDividers(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const MenuRect rect,
        const uint32_t sepCol) noexcept
    {
        fillMenuRect(buffer, screenCols, screenRows, rect, FOREGROUND, BACKGROUND);
        fillMenuRect(
            buffer,
            screenCols,
            screenRows,
            MenuRect{ rect.m_x, rect.m_y + 1U, rect.m_width, 1U },
            MUTED_FOREGROUND,
            BAR_BACKGROUND);
        fillMenuRect(
            buffer,
            screenCols,
            screenRows,
            MenuRect{ rect.m_x, rect.m_y + rect.m_height - 1U, rect.m_width, 1U },
            ACCENT_GREEN,
            BAR_BACKGROUND);

        const uint32_t topSepY{ rect.m_y + 2U };
        const uint32_t bottomSepY{ rect.m_y + rect.m_height - 2U };
        const uint32_t endCol{ std::min(screenCols, rect.m_x + rect.m_width) };

        for(uint32_t sc{ rect.m_x }; sc < endCol; ++sc)
        {
            if(topSepY < screenRows)
            {
                const uint32_t idx{ (topSepY * screenCols) + sc };
                if(idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = (sc == sepCol) ? U'+' : U'-';
                    buffer.m_foreground[idx] = GUTTER_FOREGROUND;
                }
            }

            if(bottomSepY < screenRows)
            {
                const uint32_t idx{ (bottomSepY * screenCols) + sc };
                if(idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = (sc == sepCol) ? U'+' : U'-';
                    buffer.m_foreground[idx] = GUTTER_FOREGROUND;
                }
            }
        }

        if(sepCol >= screenCols) return;

        const uint32_t vFg{ model.m_focusInPreview ? ACCENT_GREEN : GUTTER_FOREGROUND };
        for(uint32_t r{ 3U }; (r + 2U) < rect.m_height && (rect.m_y + r) < screenRows; ++r)
        {
            const uint32_t idx{ ((rect.m_y + r) * screenCols) + sepCol };
            if(idx < buffer.m_codepoints.size())
            {
                buffer.m_codepoints[idx] = U'|';
                buffer.m_foreground[idx] = vFg;
            }
        }
    }

    void paintGraphHeaderAndLegend(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const MenuRect rect,
        const uint32_t leftLimit,
        const uint32_t fullLimit) noexcept
    {
        const std::string titleText{ " [" + model.m_title + "]" };
        const uint32_t listTitleFg{ model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_BLUE };
        (void)blitGraphUtf8Span(
            buffer,
            screenCols,
            screenRows,
            rect.m_y,
            rect.m_x,
            titleText,
            listTitleFg,
            BACKGROUND,
            !model.m_focusInPreview,
            leftLimit);

        const std::string filterPrefix{
            (model.m_showFilterCaret ? " [FILTER> " : " [/]Filter: ") +
            (model.m_fileFilterQuery.empty() ? "*" : model.m_fileFilterQuery) +
            (model.m_showFilterCaret ? "_] " : " ")
        };
        const std::string legend{
            filterPrefix + "| [Enter]Rewind [r]Replay [s]Split [m]Merge [x/X]Mark [a/b]Pin [v]Diff"
        };

        const uint32_t barFg{ model.m_showFilterCaret ? ACCENT_GREEN : MUTED_FOREGROUND };
        (void)blitGraphUtf8Span(
            buffer,
            screenCols,
            screenRows,
            rect.m_y + 1U,
            rect.m_x,
            legend,
            barFg,
            BAR_BACKGROUND,
            model.m_showFilterCaret,
            fullLimit);
    }

    void paintGraphDagPane(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t x,
        const uint32_t listStartY,
        const uint32_t leftWidth,
        const uint32_t leftLimit,
        const size_t maxVisible) noexcept
    {
        if(maxVisible == 0ULL) return;

        if(model.m_rows.empty())
        {
            (void)blitGraphUtf8Span(
                buffer,
                screenCols,
                screenRows,
                listStartY,
                x + 2U,
                "(no history entries)",
                ACCENT_BLUE,
                BACKGROUND,
                false,
                leftLimit);
            return;
        }

        size_t visualLine{ 0ULL };
        for(size_t rowIdx{ model.m_scrollRowIndex }; rowIdx < model.m_rows.size() && visualLine < maxVisible; ++rowIdx)
        {
            const uint32_t screenR{ listStartY + static_cast<uint32_t>(visualLine) };
            if(screenR >= screenRows) break;

            const GraphRow& row{ model.m_rows[rowIdx] };
            const bool isCursor{ rowIdx == model.m_cursor };
            const uint32_t bg{ isCursor ? (model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_GREEN) : BACKGROUND };
            const uint32_t fg{ isCursor ? BACKGROUND : FOREGROUND };

            const uint32_t rowFg{ (!isCursor && row.m_isCurrent) ? ACCENT_YELLOW : fg };
            const bool bold{ isCursor || row.m_isCurrent };

            fillMenuRect(buffer, screenCols, screenRows, MenuRect{ x, screenR, leftWidth, 1U }, rowFg, bg);

            std::string badges{};
            if(row.m_selected) badges += "[*]";

            if(model.m_hasAnchorA && model.m_anchorA == row.m_nodeId) badges += "[A]";

            if(model.m_hasAnchorB && model.m_anchorB == row.m_nodeId) badges += "[B]";

            if(!badges.empty()) badges.push_back(' ');

            const std::string_view cursorPrefix{ isCursor ? "> " : "  " };
            const std::string detail{ row.m_revisionId + " " + badges + row.m_summary };

            uint32_t curCol{
                blitGraphUtf8Span(buffer, screenCols, screenRows, screenR, x, cursorPrefix, rowFg, bg, bold, leftLimit)
            };
            curCol = blitGraphUtf8Span(
                buffer,
                screenCols,
                screenRows,
                screenR,
                curCol,
                row.m_graphRail,
                rowFg,
                bg,
                bold,
                leftLimit,
                true,
                row.m_isRoot,
                isCursor);
            (void)blitGraphUtf8Span(
                buffer,
                screenCols,
                screenRows,
                screenR,
                curCol,
                detail,
                rowFg,
                bg,
                bold,
                leftLimit);

            ++visualLine;

            if(!row.m_connectorRail.empty() && visualLine < maxVisible)
            {
                const uint32_t connScreenR{ listStartY + static_cast<uint32_t>(visualLine) };
                if(connScreenR >= screenRows) break;

                const uint32_t connCol{
                    blitGraphUtf8Span(
                        buffer,
                        screenCols,
                        screenRows,
                        connScreenR,
                        x,
                        "  ",
                        MUTED_FOREGROUND,
                        BACKGROUND,
                        false,
                        leftLimit)
                };
                (void)blitGraphUtf8Span(
                    buffer,
                    screenCols,
                    screenRows,
                    connScreenR,
                    connCol,
                    row.m_connectorRail,
                    MUTED_FOREGROUND,
                    BACKGROUND,
                    false,
                    leftLimit);
                ++visualLine;
            }
        }
    }

    void paintGraphPreviewPane(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t previewX,
        const uint32_t topY,
        const uint32_t listStartY,
        const uint32_t previewWidth,
        const uint32_t rightLimit,
        const size_t maxVisible) noexcept
    {
        const GraphRow* active{ model.cursorRow() };
        std::string previewTitle{ model.m_showDiffPreview ? " [Diff Preview" : " [State Preview" };
        if(active && !active->m_revisionId.empty())
        {
            previewTitle += ": " + active->m_revisionId;
        }

        previewTitle += "] ";
        if(model.m_focusInPreview) previewTitle += "-- PREVIEW --";

        const uint32_t previewTitleFg{ model.m_focusInPreview ? ACCENT_GREEN : ACCENT_BLUE };
        (void)blitGraphUtf8Span(
            buffer,
            screenCols,
            screenRows,
            topY,
            previewX,
            previewTitle,
            previewTitleFg,
            BACKGROUND,
            true,
            rightLimit);

        const Buffer* preview{ model.m_previewBuffer };
        if(!preview || preview->m_data.logicalSize() == 0ULL || maxVisible == 0ULL || previewWidth == 0U)
        {
            (void)blitGraphUtf8Span(
                buffer,
                screenCols,
                screenRows,
                listStartY,
                previewX + 2U,
                "(no preview)",
                ACCENT_BLUE,
                BACKGROUND,
                false,
                rightLimit);
            return;
        }

        const size_t totalBytes{ preview->m_data.logicalSize() };
        const size_t totalLines{ static_cast<size_t>(countGraphPreviewLines(*preview)) };
        const size_t focusLine{
            model.m_showDiffPreview
                ? findGraphDiffFocusLine(*preview)
                : ((active && !active->m_isRoot && model.m_focusLine > 0ULL) ? std::min(model.m_focusLine, totalLines) : 0ULL)
        };

        const size_t startLine{ static_cast<size_t>(model.m_previewScrollOffset) + 1ULL };
        const uint32_t hScroll{ model.m_previewHorizontalOffset };

        size_t byteIdx{ 0ULL };
        size_t currentLineNum{ 1ULL };
        while(byteIdx < totalBytes && currentLineNum < startLine)
        {
            if(preview->m_data[byteIdx] == '\n') ++currentLineNum;

            ++byteIdx;
        }

        size_t visualRow{ 0ULL };
        while(visualRow < maxVisible && byteIdx < totalBytes)
        {
            const size_t thisLineNum{ currentLineNum };
            const size_t thisLineStart{ byteIdx };
            uint32_t screenR{ listStartY + static_cast<uint32_t>(visualRow) };
            if(screenR >= screenRows) break;

            const GraphPreviewLineKind lineKind{
                classifyGraphPreviewLine(*preview, thisLineStart, thisLineNum, focusLine, model.m_showDiffPreview)
            };
            const uint32_t rowBg{ graphPreviewLineBackground(lineKind) };

            if(rowBg != BACKGROUND)
            {
                fillMenuRect(
                    buffer,
                    screenCols,
                    screenRows,
                    MenuRect{ previewX, screenR, previewWidth, 1U },
                    FOREGROUND,
                    rowBg);
            }

            uint32_t col{ 0U };
            uint32_t virtualCol{ 0U };
            bool outOfRows{ false };

            while(byteIdx < totalBytes)
            {
                const size_t charOffset{ byteIdx };
                size_t nextByteIdx{ byteIdx };
                const char32_t cp{ preview->m_data.codepointAt(byteIdx, &nextByteIdx) };
                byteIdx = (nextByteIdx > byteIdx) ? nextByteIdx : (byteIdx + 1ULL);

                if(cp == U'\n')
                {
                    ++currentLineNum;
                    break;
                }

                if(cp == U'\r') continue;

                uint32_t spanWidth{ 1U };
                if(cp == U'\t')
                {
                    spanWidth = 4U;
                }
                else if(cp >= 0x80U)
                {
                    const int32_t w{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) };
                    spanWidth = (w > 0) ? static_cast<uint32_t>(w) : 1U;
                }

                if(hScroll > 0U)
                {
                    const uint32_t nextVirtualCol{ virtualCol + spanWidth };
                    if(nextVirtualCol <= hScroll)
                    {
                        virtualCol = nextVirtualCol;
                        continue;
                    }

                    if(virtualCol < hScroll)
                    {
                        spanWidth = nextVirtualCol - hScroll;
                    }

                    virtualCol = nextVirtualCol;
                    if(col >= previewWidth) continue;

                    spanWidth = std::min(spanWidth, previewWidth - col);
                }
                else if(cp == U'\t')
                {
                    if(col >= previewWidth)
                    {
                        ++visualRow;
                        screenR = listStartY + static_cast<uint32_t>(visualRow);
                        if(visualRow >= maxVisible || screenR >= screenRows)
                        {
                            outOfRows = true;
                            break;
                        }

                        col = 0U;
                        if(rowBg != BACKGROUND)
                        {
                            fillMenuRect(
                                buffer,
                                screenCols,
                                screenRows,
                                MenuRect{ previewX, screenR, previewWidth, 1U },
                                FOREGROUND,
                                rowBg);
                        }
                    }

                    spanWidth = std::min<uint32_t>(4U, previewWidth - col);
                }
                else if(col > 0U && (col + spanWidth) > previewWidth)
                {
                    ++visualRow;
                    screenR = listStartY + static_cast<uint32_t>(visualRow);
                    if(visualRow >= maxVisible || screenR >= screenRows)
                    {
                        outOfRows = true;
                        break;
                    }

                    col = 0U;
                    if(rowBg != BACKGROUND)
                    {
                        fillMenuRect(
                            buffer,
                            screenCols,
                            screenRows,
                            MenuRect{ previewX, screenR, previewWidth, 1U },
                            FOREGROUND,
                            rowBg);
                    }
                }

                const uint32_t u32Off{ static_cast<uint32_t>(charOffset) };
                const uint32_t rawFg{ preview->getForeground(u32Off) };
                uint32_t fg{ (rawFg == 0U) ? FOREGROUND : rawFg };
                if(lineKind == GraphPreviewLineKind::DiffAdd && (rawFg == 0U || rawFg == FOREGROUND))
                {
                    fg = ACCENT_GREEN;
                }
                else if(lineKind == GraphPreviewLineKind::DiffDel && (rawFg == 0U || rawFg == FOREGROUND))
                {
                    fg = ACCENT_RED;
                }

                for(uint32_t w{ 0U }; w < spanWidth; ++w)
                {
                    if((col + w) >= previewWidth || (previewX + col + w) >= screenCols) continue;

                    const uint32_t idx{ (screenR * screenCols) + previewX + col + w };
                    if(idx < buffer.m_codepoints.size())
                    {
                        buffer.m_codepoints[idx] = (cp == U'\t' || w > 0U) ? U' ' : cp;
                        buffer.m_foreground[idx] = fg;
                        buffer.m_background[idx] = rowBg;
                        setCellStyleBit(buffer.m_bold, idx, preview->isBold(u32Off));

                        setCellStyleBit(buffer.m_italic, idx, preview->isItalic(u32Off));
                        setCellStyleBit(buffer.m_underline, idx, preview->isUnderline(u32Off));
                    }
                }
                col += spanWidth;
            }

            if(outOfRows) break;

            ++visualRow;
        }
    }

    void paintGraphStatusBar(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const MenuRect rect,
        const uint32_t fullLimit) noexcept
    {
        const uint32_t statusY{ rect.m_y + rect.m_height - 1U };
        if(statusY >= screenRows) return;

        const std::string statusLine{
            model.m_statusMessage.empty()
                ? (" File: " + model.m_fileKey + " | Nodes: " + std::to_string(model.m_rows.size()))
                : (" " + model.m_statusMessage)
        };
        (void)blitGraphUtf8Span(
            buffer,
            screenCols,
            screenRows,
            statusY,
            rect.m_x,
            statusLine,
            ACCENT_GREEN,
            BAR_BACKGROUND,
            true,
            fullLimit);
    }

    void renderGraphMenuSurface(
        GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows) noexcept
    {
        if(!model.m_visible || screenCols < 20U || screenRows < 6U) return;

        const uint32_t width{ (screenCols > 4U) ? (screenCols - 4U) : screenCols };
        const uint32_t height{ (screenRows > 2U) ? (screenRows - 2U) : screenRows };
        const uint32_t x{ (screenCols > width) ? ((screenCols - width) / 2U) : 0U };
        const uint32_t y{ (screenRows > height) ? ((screenRows - height) / 2U) : 0U };

        if(width < 20U || height < 6U) return;

        const MenuRect rect{ x, y, width, height };
        const uint32_t leftWidth{ width / 2U };
        const uint32_t sepCol{ x + leftWidth };
        const uint32_t previewX{ sepCol + 1U };

        const uint32_t previewWidth{ width - leftWidth - 1U };
        const uint32_t leftLimit{ std::min(screenCols, sepCol) };
        const uint32_t rightLimit{ std::min(screenCols, previewX + previewWidth) };
        const uint32_t fullLimit{ std::min(screenCols, x + width) };

        const uint32_t listStartY{ y + 3U };
        const size_t maxVisible{ (height > 5U) ? static_cast<size_t>(height - 5U) : 0ULL };

        model.syncScrollToCursor(maxVisible);
        model.syncAutoPreviewScroll(maxVisible);

        paintGraphBackdropAndDividers(model, buffer, screenCols, screenRows, rect, sepCol);
        paintGraphHeaderAndLegend(model, buffer, screenCols, screenRows, rect, leftLimit, fullLimit);
        paintGraphDagPane(model, buffer, screenCols, screenRows, x, listStartY, leftWidth, leftLimit, maxVisible);
        paintGraphPreviewPane(
            model,
            buffer,
            screenCols,
            screenRows,
            previewX,
            y,
            listStartY,
            previewWidth,
            rightLimit,
            maxVisible);

        paintGraphStatusBar(model, buffer, screenCols, screenRows, rect, fullLimit);
    }
}