#include "view/menu_view.h"

#include <algorithm>
#include <string>
#include <utf8proc.h>

#include "document/appearance.h"

namespace rogue
{
    uint32_t menuInputRowCount(const MenuModel& model) noexcept
    {
        return model.m_inputs.empty() ? 1U : static_cast<uint32_t>(model.m_inputs.size());
    }

    void fillMenuRect(
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const MenuRect rect,
        const uint32_t fg,
        const uint32_t bg) noexcept
    {
        const uint32_t endRow{ std::min(screenRows, rect.m_y + rect.m_height) };
        const uint32_t endCol{ std::min(screenCols, rect.m_x + rect.m_width) };

        for(uint32_t r{ rect.m_y }; r < endRow; ++r)
        {
            for(uint32_t c{ rect.m_x }; c < endCol; ++c)
            {
                const uint32_t idx{ (r * screenCols) + c };
                if(idx >= buffer.m_codepoints.size()) continue;

                buffer.m_codepoints[idx] = U' ';
                buffer.m_foreground[idx] = fg;
                buffer.m_background[idx] = bg;
                setCellStyleBit(buffer.m_bold, idx, false);

                setCellStyleBit(buffer.m_italic, idx, false);
                setCellStyleBit(buffer.m_underline, idx, false);
            }
        }
    }

    uint32_t blitMenuSpan(
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t row,
        const uint32_t col,
        const uint32_t tabOriginCol,
        const std::string_view text,
        const uint32_t fg,
        const uint32_t bg,
        const bool isBold,
        const uint32_t maxCol) noexcept
    {
        const uint32_t colLimit{ std::min(screenCols, maxCol) };
        if(row >= screenRows || col >= colLimit) return col;

        uint32_t currentCol{ col };
        size_t byteIdx{ 0ULL };

        while(byteIdx < text.size() && currentCol < colLimit)
        {
            char32_t cp{ U' ' };
            size_t cpBytes{ 1ULL };
            uint32_t cellWidth{ 1U };

            const uint8_t b0{ static_cast<uint8_t>(text[byteIdx]) };
            if(b0 == static_cast<uint8_t>('\t'))
            {
                cp = U' ';
                const uint32_t relCol{ (currentCol >= tabOriginCol) ? (currentCol - tabOriginCol) : currentCol };
                cellWidth = kMenuTabStopWidth - (relCol % kMenuTabStopWidth);
            }
            else if(b0 < 0x80U)
            {
                cp = (b0 < 0x20U || b0 == 0x7FU) ? U' ' : static_cast<char32_t>(b0);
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

            if(b0 != static_cast<uint8_t>('\t') && cellWidth > 1U && (currentCol + cellWidth) > colLimit)
            {
                break;
            }

            const uint32_t drawCells{ std::min(cellWidth, colLimit - currentCol) };
            for(uint32_t w{ 0U }; w < drawCells; ++w)
            {
                const uint32_t idx{ (row * screenCols) + currentCol + w };
                if(idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = (w == 0U) ? cp : U' ';
                    buffer.m_foreground[idx] = fg;
                    buffer.m_background[idx] = bg;
                    setCellStyleBit(buffer.m_bold, idx, isBold);

                    setCellStyleBit(buffer.m_italic, idx, false);
                    setCellStyleBit(buffer.m_underline, idx, false);
                }
            }

            currentCol += drawCells;
            byteIdx += cpBytes;
        }
        return currentCol;
    }

    void paintMenuHeaderAndInputs(
        const MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t x,
        const uint32_t y,
        const uint32_t limitCols,
        const uint32_t titleBg,
        const uint32_t inputBg) noexcept
    {
        const std::string titleText{ " [" + model.m_title + "] " + model.m_modeBadge };
        const uint32_t titleFg{ model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_BLUE };
        (void)blitMenuSpan(
            buffer,
            screenCols,
            screenRows,
            y,
            x,
            x,
            titleText,
            titleFg,
            titleBg,
            !model.m_focusInPreview,
            limitCols);

        const uint32_t inputCount{ menuInputRowCount(model) };
        const uint32_t rowWidth{ (limitCols > x) ? (limitCols - x) : 0U };

        for(uint32_t i{ 0U }; i < inputCount; ++i)
        {
            const uint32_t row{ y + 1U + i };
            if(row >= screenRows) break;

            fillMenuRect(buffer, screenCols, screenRows, MenuRect{ x, row, rowWidth, 1U }, FOREGROUND, inputBg);

            std::string lineText{ "> " };
            bool isFocusedInput{ false };
            if(model.m_inputs.empty())
            {
                lineText += model.m_query;
                isFocusedInput = model.m_showInputCaret && !model.m_focusInPreview;
            }
            else
            {
                lineText += model.m_inputs[i].m_label + ": " + model.m_inputs[i].m_value;
                isFocusedInput = model.m_showInputCaret &&
                                 !model.m_focusInOptions &&
                                 !model.m_focusInPreview &&
                                 (static_cast<size_t>(i) == model.m_activeInputIndex);
            }

            if(isFocusedInput) lineText.push_back('_');

            const uint32_t fg{ isFocusedInput ? ACCENT_YELLOW : FOREGROUND };
            (void)blitMenuSpan(buffer, screenCols, screenRows, row, x, x, lineText, fg, inputBg, true, limitCols);
        }
    }

    void paintMenuDividers(
        const MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const MenuRect rect,
        const uint32_t sepRowOffset,
        const uint32_t sepCol,
        const bool hasVerticalSplit) noexcept
    {
        const uint32_t sepY{ rect.m_y + sepRowOffset };
        const uint32_t endCol{ std::min(screenCols, rect.m_x + rect.m_width) };
        if(sepY < screenRows)
        {
            for(uint32_t sc{ rect.m_x }; sc < endCol; ++sc)
            {
                const uint32_t idx{ (sepY * screenCols) + sc };
                if(idx >= buffer.m_codepoints.size()) continue;

                buffer.m_codepoints[idx] = (hasVerticalSplit && sc == sepCol) ? U'+' : U'-';
                buffer.m_foreground[idx] = GUTTER_FOREGROUND;
            }
        }

        if(!hasVerticalSplit || sepCol >= screenCols) return;

        const uint32_t endRow{ std::min(screenRows, rect.m_y + rect.m_height) };
        const uint32_t vFg{ model.m_focusInPreview ? ACCENT_GREEN : GUTTER_FOREGROUND };
        for(uint32_t sr{ rect.m_y }; sr < endRow; ++sr)
        {
            if(sr == sepY) continue;

            const uint32_t idx{ (sr * screenCols) + sepCol };
            if(idx >= buffer.m_codepoints.size()) continue;

            buffer.m_codepoints[idx] = U'|';
            buffer.m_foreground[idx] = vFg;
        }
    }

    void paintMenuOptionsList(
        const MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t x,
        const uint32_t startRow,
        const uint32_t paneWidth,
        const uint32_t limitCols,
        const size_t maxVisible,
        const uint32_t baseBg) noexcept
    {
        if(maxVisible == 0ULL) return;

        if(model.m_options.empty())
        {
            (void)blitMenuSpan(
                buffer,
                screenCols,
                screenRows,
                startRow,
                x + 2U,
                x + 2U,
                model.m_emptyHint,
                ACCENT_BLUE,
                baseBg,
                false,
                limitCols);
            return;
        }

        for(size_t i{ 0ULL }; i < maxVisible; ++i)
        {
            const size_t optIdx{ model.m_scrollOffset + i };
            if(optIdx >= model.m_options.size()) break;

            const uint32_t row{ startRow + static_cast<uint32_t>(i) };
            if(row >= screenRows) break;

            const MenuOption& opt{ model.m_options[optIdx] };
            const bool isSelected{ optIdx == model.m_selectedIndex };
            const uint32_t bg{
                isSelected ? (model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_GREEN) : baseBg
            };

            const uint32_t fg{
                isSelected ? BACKGROUND : (opt.m_isDisabled ? MUTED_FOREGROUND : FOREGROUND)
            };
            const uint32_t fgDetail{ isSelected ? ACCENT_GREY : ACCENT_BLUE };

            fillMenuRect(buffer, screenCols, screenRows, MenuRect{ x, row, paneWidth, 1U }, fg, bg);

            const uint32_t textOrigin{ x + 2U };
            uint32_t nextCol{ blitMenuSpan(
                buffer,
                screenCols,
                screenRows,
                row,
                x,
                x,
                isSelected ? "> " : "  ",
                fg,
                bg,
                isSelected,
                limitCols) };

            nextCol = blitMenuSpan(
                buffer,
                screenCols,
                screenRows,
                row,
                nextCol,
                textOrigin,
                opt.m_label,
                fg,
                bg,
                isSelected,
                limitCols);

            if(!opt.m_detail.empty() && nextCol < limitCols)
            {
                nextCol = blitMenuSpan(
                    buffer,
                    screenCols,
                    screenRows,
                    row,
                    nextCol,
                    textOrigin,
                    "\t",
                    fgDetail,
                    bg,
                    isSelected,
                    limitCols);
                (void)blitMenuSpan(
                    buffer,
                    screenCols,
                    screenRows,
                    row,
                    nextCol,
                    textOrigin,
                    opt.m_detail,
                    fgDetail,
                    bg,
                    isSelected,
                    limitCols);
            }
        }
    }

    void paintMenuPreviewPane(
        const MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t previewX,
        const uint32_t topY,
        const uint32_t listStartRow,
        const uint32_t previewWidth,
        const uint32_t rightLimitCols,
        const size_t maxVisible) noexcept
    {
        const MenuOption* sel{ model.selectedOption() };
        std::string previewTitle{ " [Preview] " };
        if(sel && !sel->m_targetPath.empty())
        {
            previewTitle = " [Preview: " + sel->m_targetPath;
            if(sel->m_targetLine > 0ULL)
            {
                previewTitle += ":" + std::to_string(sel->m_targetLine);
            }

            previewTitle += "] ";
        }
        else if(sel && !sel->m_label.empty())
        {
            previewTitle = " [Preview: " + sel->m_label + "] ";
        }

        if(model.m_focusInPreview)
        {
            previewTitle += "-- PREVIEW --";
        }

        const uint32_t titleFg{ model.m_focusInPreview ? ACCENT_GREEN : ACCENT_BLUE };
        (void)blitMenuSpan(
            buffer,
            screenCols,
            screenRows,
            topY,
            previewX,
            previewX,
            previewTitle,
            titleFg,
            BACKGROUND,
            true,
            rightLimitCols);

        const Buffer* preview{ model.m_previewBuffer };
        if(!preview || preview->m_data.logicalSize() == 0ULL || previewWidth == 0U)
        {
            (void)blitMenuSpan(
                buffer,
                screenCols,
                screenRows,
                listStartRow,
                previewX + 2U,
                previewX + 2U,
                "(no preview)",
                ACCENT_BLUE,
                BACKGROUND,
                false,
                rightLimitCols);
            return;
        }

        const size_t totalBytes{ preview->m_data.logicalSize() };
        const size_t targetLine{ (sel && sel->m_targetLine > 0ULL) ? sel->m_targetLine : 0ULL };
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
            uint32_t screenR{ listStartRow + static_cast<uint32_t>(visualRow) };
            if(screenR >= screenRows) break;

            const bool isMatchLine{ targetLine > 0ULL && thisLineNum == targetLine };
            const bool highlightBg{ isMatchLine && model.m_highlightTargetLineBg };
            const bool highlightFallback{ isMatchLine && !model.m_highlightTargetLineBg };
            const uint32_t rowBg{ highlightBg ? PREVIEW_HIGHLIGHT_BACKGROUND : BACKGROUND };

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
                const size_t charByteOffset{ byteIdx };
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
                    spanWidth = kMenuTabStopWidth - ((hScroll > 0U ? virtualCol : col) % kMenuTabStopWidth);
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
                        screenR = listStartRow + static_cast<uint32_t>(visualRow);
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

                    spanWidth = std::min(kMenuTabStopWidth - (col % kMenuTabStopWidth), previewWidth - col);
                }
                else if(col > 0U && (col + spanWidth) > previewWidth)
                {
                    ++visualRow;
                    screenR = listStartRow + static_cast<uint32_t>(visualRow);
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

                const uint32_t u32Off{ static_cast<uint32_t>(charByteOffset) };
                const uint32_t rawFg{ preview->getForeground(u32Off) };
                const uint32_t baseFg{ (rawFg == 0U) ? FOREGROUND : rawFg };
                const uint32_t fg{ (highlightFallback && baseFg == FOREGROUND) ? ACCENT_YELLOW : baseFg };

                const uint32_t rawBg{ preview->getBackground(u32Off) };
                const uint32_t cellBg{ (rawBg != BACKGROUND) ? rawBg : rowBg };

                const bool bold{ preview->isBold(u32Off) || highlightFallback };
                const bool italic{ preview->isItalic(u32Off) };
                const bool under{ preview->isUnderline(u32Off) };

                for(uint32_t w{ 0U }; w < spanWidth; ++w)
                {
                    if((col + w) >= previewWidth || (previewX + col + w) >= screenCols) continue;

                    const uint32_t idx{ (screenR * screenCols) + previewX + col + w };
                    if(idx >= buffer.m_codepoints.size()) continue;

                    buffer.m_codepoints[idx] = (cp == U'\t' || w > 0U) ? U' ' : cp;
                    buffer.m_foreground[idx] = fg;
                    buffer.m_background[idx] = cellBg;
                    setCellStyleBit(buffer.m_bold, idx, bold);

                    setCellStyleBit(buffer.m_italic, idx, italic);
                    setCellStyleBit(buffer.m_underline, idx, under);
                }
                col += spanWidth;
            }

            if(outOfRows) break;

            ++visualRow;
        }
    }

    void renderMenuSurface(
        MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows) noexcept
    {
        if(!model.m_visible || screenCols < 4U || screenRows < 4U) return;

        MenuRect rect{ 0U, 0U, screenCols, screenRows };
        const bool narrowBox{ !model.m_showPreview || screenCols < 50U };
        if(!model.m_showPreview)
        {
            rect.m_width = (screenCols > 4U) ? (screenCols - 4U) : screenCols;
            rect.m_height = std::min((screenRows > 4U) ? (screenRows - 4U) : screenRows, 18U);
            rect.m_x = (screenCols > rect.m_width) ? ((screenCols - rect.m_width) / 2U) : 0U;
            rect.m_y = (screenRows > rect.m_height) ? ((screenRows - rect.m_height) / 3U) : 0U;
        }

        const uint32_t inputRows{ menuInputRowCount(model) };
        const uint32_t sepRowOffset{ 1U + inputRows };
        const uint32_t listStartOffset{ sepRowOffset + 1U };
        if(rect.m_width < 4U || rect.m_height <= listStartOffset) return;

        const size_t maxVisible{ static_cast<size_t>(rect.m_height - listStartOffset) };
        model.syncScrollToSelection(maxVisible);
        model.syncAutoPreviewScroll(maxVisible);

        if(narrowBox)
        {
            const uint32_t maxCols{ std::min(screenCols, rect.m_x + rect.m_width) };
            fillMenuRect(buffer, screenCols, screenRows, rect, FOREGROUND, BAR_BACKGROUND);
            paintMenuHeaderAndInputs(
                model,
                buffer,
                screenCols,
                screenRows,
                rect.m_x,
                rect.m_y,
                maxCols,
                BAR_BACKGROUND,
                BACKGROUND);

            paintMenuDividers(model, buffer, screenCols, screenRows, rect, sepRowOffset, 0U, false);
            paintMenuOptionsList(
                model,
                buffer,
                screenCols,
                screenRows,
                rect.m_x,
                rect.m_y + listStartOffset,
                rect.m_width,
                maxCols,
                maxVisible,
                BAR_BACKGROUND);

            return;
        }

        const uint32_t leftWidth{ rect.m_width / 2U };
        const uint32_t sepCol{ rect.m_x + leftWidth };
        const uint32_t previewX{ sepCol + 1U };
        const uint32_t previewWidth{ rect.m_width - leftWidth - 1U };

        const uint32_t leftLimitCols{ std::min(screenCols, sepCol) };
        const uint32_t rightLimitCols{ std::min(screenCols, previewX + previewWidth) };

        fillMenuRect(buffer, screenCols, screenRows, rect, FOREGROUND, BACKGROUND);
        paintMenuHeaderAndInputs(
            model,
            buffer,
            screenCols,
            screenRows,
            rect.m_x,
            rect.m_y,
            leftLimitCols,
            BACKGROUND,
            BACKGROUND);
        paintMenuDividers(model, buffer, screenCols, screenRows, rect, sepRowOffset, sepCol, true);

        paintMenuOptionsList(
            model,
            buffer,
            screenCols,
            screenRows,
            rect.m_x,
            rect.m_y + listStartOffset,
            leftWidth,
            leftLimitCols,
            maxVisible,
            BACKGROUND);
        paintMenuPreviewPane(
            model,
            buffer,
            screenCols,
            screenRows,
            previewX,
            rect.m_y,
            rect.m_y + listStartOffset,
            previewWidth,
            rightLimitCols,
            maxVisible);
    }
}