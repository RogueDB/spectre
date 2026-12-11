#include "view/menu_view.h"

#include <algorithm>
#include <string>
#include <utf8proc.h>

#include "document/appearance.h"

namespace rogue
{
    namespace
    {
        constexpr uint32_t kMenuTabStopWidth{ 4U };

        [[nodiscard]] uint32_t getInputRowCount(const MenuModel& model) noexcept
        {
            return model.m_inputs.empty() ? 1U : static_cast<uint32_t>(model.m_inputs.size());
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
            if (row >= screenRows || col >= colLimit) return col;

            uint32_t currentCol{ col };
            size_t byteIdx{ 0ULL };

            while (byteIdx < text.size() && currentCol < colLimit)
            {
                char32_t cp{ U' ' };
                size_t cpBytes{ 1ULL };
                uint32_t cellWidth{ 1U };

                const uint8_t b0{ static_cast<uint8_t>(text[byteIdx]) };
                if (b0 == static_cast<uint8_t>('\t'))
                {
                    cp = U' ';
                    const uint32_t relCol{ (currentCol >= tabOriginCol) ? (currentCol - tabOriginCol) : currentCol };
                    cellWidth = kMenuTabStopWidth - (relCol % kMenuTabStopWidth);
                }
                else if (b0 < 0x80U)
                {
                    cp = (b0 < 0x20U || b0 == 0x7FU) ? U' ' : static_cast<char32_t>(b0);
                }
                else
                {
                    utf8proc_int32_t decoded{ 0 };
                    const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(text.data() + byteIdx) };
                    const utf8proc_ssize_t res{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(text.size() - byteIdx), &decoded) };
                    if (res > 0)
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

                if (b0 != static_cast<uint8_t>('\t') && cellWidth > 1U && (currentCol + cellWidth) > colLimit)
                {
                    break;
                }

                const uint32_t drawCells{ std::min(cellWidth, colLimit - currentCol) };
                for (uint32_t w{ 0U }; w < drawCells; ++w)
                {
                    const uint32_t idx{ (row * screenCols) + currentCol + w };
                    if (idx < buffer.m_codepoints.size())
                    {
                        buffer.m_codepoints[idx] = (w == 0U) ? cp : U' ';
                        buffer.m_foreground[idx] = fg;
                        buffer.m_background[idx] = bg;

                        const uint64_t bit{ 1ULL << (idx % 64ULL) };
                        const size_t word{ idx / 64ULL };
                        if (word < buffer.m_bold.size())
                        {
                            if (isBold) buffer.m_bold[word] |= bit;
                            else buffer.m_bold[word] &= ~bit;
                        }
                    }
                }

                currentCol += drawCells;
                byteIdx += cpBytes;
            }

            return currentCol;
        }

        void renderMenuOptionRow(
            ViewBuffer& buffer,
            const uint32_t screenCols,
            const uint32_t screenRows,
            const uint32_t row,
            const uint32_t x,
            const uint32_t limitCols,
            const MenuOption& opt,
            const bool isSelected,
            const uint32_t fg,
            const uint32_t fgDetail,
            const uint32_t bg) noexcept
        {
            const uint32_t textOrigin{ x + 2U };
            uint32_t nextCol{
                blitMenuSpan(buffer, screenCols, screenRows, row, x, x, isSelected ? "> " : "  ", fg, bg, isSelected, limitCols)
            };
            nextCol = blitMenuSpan(
                buffer, screenCols, screenRows, row, nextCol, textOrigin, opt.m_label, fg, bg, isSelected, limitCols);

            if (!opt.m_detail.empty() && nextCol < limitCols)
            {
                nextCol = blitMenuSpan(
                    buffer, screenCols, screenRows, row, nextCol, textOrigin, "\t", fgDetail, bg, isSelected, limitCols);
                blitMenuSpan(
                    buffer, screenCols, screenRows, row, nextCol, textOrigin, opt.m_detail, fgDetail, bg, isSelected, limitCols);
            }
        }

        void renderInputRows(
            const MenuModel& model,
            ViewBuffer& buffer,
            const uint32_t screenCols,
            const uint32_t screenRows,
            const uint32_t startY,
            const uint32_t x,
            const uint32_t limitCols,
            const uint32_t bg) noexcept
        {
            const uint32_t count{ getInputRowCount(model) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const uint32_t row{ startY + i };
                if (row >= screenRows) break;

                std::string value{};
                bool isActiveField{ false };
                if (model.m_inputs.empty())
                {
                    value = model.m_query;
                    isActiveField = (model.m_mode == InputMode::Insert);
                }
                else
                {
                    value = model.m_inputs[i].m_value;
                    isActiveField = (!model.m_focusInOptions &&
                                     model.m_mode == InputMode::Insert &&
                                     static_cast<size_t>(i) == model.m_activeInputIndex);
                }

                const std::string lineText{ "> " + value + (isActiveField ? "_" : "") };
                const uint32_t fg{ (!model.m_inputs.empty() && static_cast<size_t>(i) == model.m_activeInputIndex && !model.m_focusInOptions)
                    ? ACCENT_YELLOW
                    : (model.m_inputs.empty() ? ACCENT_YELLOW : FOREGROUND) };
                blitMenuText(buffer, screenCols, screenRows, row, x, lineText, fg, bg, true, limitCols);
            }
        }

        void renderNarrowMenuBox(
            const MenuModel& model,
            ViewBuffer& buffer,
            const uint32_t screenCols,
            const uint32_t screenRows,
            const uint32_t x,
            const uint32_t y,
            const uint32_t width,
            const uint32_t height) noexcept
        {
            if (width < 4U || height < 4U || screenCols == 0U || screenRows == 0U) return;

            const uint32_t maxCols{ std::min(screenCols, x + width) };
            const uint32_t inputRows{ getInputRowCount(model) };
            const uint32_t sepRowOffset{ 1U + inputRows };
            const uint32_t listStartOffset{ sepRowOffset + 1U };

            for (uint32_t r{ 0U }; r < height && (y + r) < screenRows; ++r)
            {
                for (uint32_t c{ 0U }; c < width && (x + c) < screenCols; ++c)
                {
                    const uint32_t idx{ ((y + r) * screenCols) + x + c };
                    if (idx < buffer.m_codepoints.size())
                    {
                        buffer.m_codepoints[idx] = U' ';
                        buffer.m_foreground[idx] = FOREGROUND;
                        buffer.m_background[idx] = BAR_BACKGROUND;
                    }
                }
            }

            const std::string titleText{ " [" + model.m_title + "] " +
                                         (model.m_mode == InputMode::Insert ? "-- INSERT --" : "-- NORMAL --") };
            blitMenuText(buffer, screenCols, screenRows, y, x, titleText, ACCENT_BLUE, BAR_BACKGROUND, true, maxCols);

            renderInputRows(model, buffer, screenCols, screenRows, y + 1U, x, maxCols, BACKGROUND);

            const uint32_t sepY{ y + sepRowOffset };
            for (uint32_t c{ 0U }; c < width && (x + c) < screenCols; ++c)
            {
                const uint32_t idx{ (sepY * screenCols) + x + c };
                if (sepY < screenRows && idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = U'-';
                    buffer.m_foreground[idx] = GUTTER_FOREGROUND;
                }
            }

            const size_t maxVisible{ (height > listStartOffset) ? static_cast<size_t>(height - listStartOffset) : 0ULL };
            if (maxVisible == 0ULL) return;

            if (model.m_options.empty())
            {
                blitMenuText(buffer, screenCols, screenRows, y + listStartOffset, x + 2U, model.m_emptyHint, ACCENT_BLUE, BAR_BACKGROUND, false, maxCols);
                return;
            }

            const size_t scrollOffset{ (model.m_selectedIndex >= maxVisible)
                ? (model.m_selectedIndex - maxVisible + 1ULL)
                : 0ULL };

            for (size_t i{ 0ULL }; i < maxVisible; ++i)
            {
                const size_t optIdx{ scrollOffset + i };
                if (optIdx >= model.m_options.size()) break;

                const uint32_t row{ y + listStartOffset + static_cast<uint32_t>(i) };
                if (row >= screenRows) break;

                const MenuOption& opt{ model.m_options[optIdx] };
                const bool isSelected{ optIdx == model.m_selectedIndex };
                const uint32_t fg{ isSelected ? BACKGROUND : FOREGROUND };
                const uint32_t fgDetail{ isSelected ? ACCENT_GREY : ACCENT_BLUE };
                const uint32_t bg{ isSelected ? ACCENT_GREEN : BAR_BACKGROUND };

                for (uint32_t c{ 0U }; c < width && (x + c) < screenCols; ++c)
                {
                    const uint32_t idx{ (row * screenCols) + x + c };
                    if (idx < buffer.m_codepoints.size())
                    {
                        buffer.m_codepoints[idx] = U' ';
                        buffer.m_foreground[idx] = fg;
                        buffer.m_background[idx] = bg;
                    }
                }

                renderMenuOptionRow(buffer, screenCols, screenRows, row, x, maxCols, opt, isSelected, fg, fgDetail, bg);
            }
        }
    }

    void blitMenuText(
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t row,
        const uint32_t col,
        const std::string_view text,
        const uint32_t fg,
        const uint32_t bg,
        const bool isBold,
        const uint32_t maxCol) noexcept
    {
        (void)blitMenuSpan(buffer, screenCols, screenRows, row, col, col, text, fg, bg, isBold, maxCol);
    }

    void renderMenu(
        const MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows) noexcept
    {
        if (!model.m_showPreview)
        {
            const uint32_t width{ (screenCols > 4U) ? (screenCols - 4U) : screenCols };
            const uint32_t height{ std::min(screenRows > 4U ? screenRows - 4U : screenRows, 18U) };
            const uint32_t x{ (screenCols > width) ? (screenCols - width) / 2U : 0U };
            const uint32_t y{ (screenRows > height) ? (screenRows - height) / 3U : 0U };
            renderMenu(model, buffer, screenCols, screenRows, x, y, width, height);
            return;
        }

        renderMenu(model, buffer, screenCols, screenRows, 0U, 0U, screenCols, screenRows);
    }

    void renderMenu(
        const MenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height) noexcept
    {
        if (width < 4U || height < 4U || screenCols == 0U || screenRows == 0U) return;

        if (!model.m_showPreview || width < 50U)
        {
            renderNarrowMenuBox(model, buffer, screenCols, screenRows, x, y, width, height);
            return;
        }

        const uint32_t inputRows{ getInputRowCount(model) };
        const uint32_t sepRowOffset{ 1U + inputRows };
        const uint32_t listStartOffset{ sepRowOffset + 1U };
        if (height <= listStartOffset) return;

        // Fill popup background
        for (uint32_t r{ 0U }; r < height && (y + r) < screenRows; ++r)
        {
            for (uint32_t c{ 0U }; c < width && (x + c) < screenCols; ++c)
            {
                const uint32_t idx{ ((y + r) * screenCols) + x + c };
                if (idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = U' ';
                    buffer.m_foreground[idx] = FOREGROUND;
                    buffer.m_background[idx] = BACKGROUND;
                }
            }
        }

        const uint32_t leftWidth{ width / 2U };
        const uint32_t sepCol{ x + leftWidth };
        const uint32_t previewX{ sepCol + 1U };
        const uint32_t previewWidth{ width - leftWidth - 1U };
        const uint32_t leftLimitCols{ std::min(screenCols, sepCol) };
        const uint32_t rightLimitCols{ std::min(screenCols, previewX + previewWidth) };

        // Section 1: Title & Stacked Input Prompts (> source / > target)
        const std::string titleText{ " [" + model.m_title + "] " +
                                     (model.m_mode == InputMode::Insert ? "-- INSERT --" : "-- NORMAL --") };
        const uint32_t listTitleFg{ model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_BLUE };
        blitMenuText(buffer, screenCols, screenRows, y, x, titleText, listTitleFg, BACKGROUND, !model.m_focusInPreview, leftLimitCols);

        renderInputRows(model, buffer, screenCols, screenRows, y + 1U, x, leftLimitCols, BACKGROUND);

        // Separators
        const uint32_t sepY{ y + sepRowOffset };
        for (uint32_t c{ 0U }; c < width && (x + c) < screenCols; ++c)
        {
            const uint32_t sc{ x + c };
            const uint32_t idx{ (sepY * screenCols) + sc };
            if (sepY < screenRows && idx < buffer.m_codepoints.size())
            {
                buffer.m_codepoints[idx] = (sc == sepCol) ? U'+' : U'-';
                buffer.m_foreground[idx] = GUTTER_FOREGROUND;
            }
        }

        for (uint32_t r{ 0U }; r < height && (y + r) < screenRows; ++r)
        {
            if (r == sepRowOffset || sepCol >= screenCols) continue;
            const uint32_t idx{ ((y + r) * screenCols) + sepCol };
            if (idx < buffer.m_codepoints.size())
            {
                buffer.m_codepoints[idx] = U'|';
                buffer.m_foreground[idx] = model.m_focusInPreview ? ACCENT_GREEN : GUTTER_FOREGROUND;
            }
        }

        // Section 2: Options List (edge-only scrolling persisted in model.m_scrollOffset)
        const size_t maxVisible{ static_cast<size_t>(height - listStartOffset) };
        size_t scrollOffset{ model.m_scrollOffset };
        if (model.m_selectedIndex < scrollOffset)
        {
            scrollOffset = model.m_selectedIndex;
        }
        else if (maxVisible > 0ULL && model.m_selectedIndex >= (scrollOffset + maxVisible))
        {
            scrollOffset = model.m_selectedIndex - maxVisible + 1ULL;
        }
        if (model.m_options.size() > maxVisible)
        {
            scrollOffset = std::min(scrollOffset, model.m_options.size() - maxVisible);
        }
        else
        {
            scrollOffset = 0ULL;
        }
        model.m_scrollOffset = scrollOffset;

        if (model.m_options.empty())
        {
            blitMenuText(buffer, screenCols, screenRows, y + listStartOffset, x + 2U, model.m_emptyHint, ACCENT_BLUE, BACKGROUND, false, leftLimitCols);
        }
        else
        {
            for (size_t i{ 0ULL }; i < maxVisible; ++i)
            {
                const size_t optIdx{ scrollOffset + i };
                if (optIdx >= model.m_options.size()) break;

                const uint32_t row{ y + listStartOffset + static_cast<uint32_t>(i) };
                if (row >= screenRows) break;

                const MenuOption& opt{ model.m_options[optIdx] };
                const bool isSelected{ optIdx == model.m_selectedIndex };
                const uint32_t bg{ isSelected ? (model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_GREEN) : BACKGROUND };
                const uint32_t fg{ isSelected ? BACKGROUND : FOREGROUND };
                const uint32_t fgDetail{ isSelected ? ACCENT_GREY : ACCENT_BLUE };

                for (uint32_t c{ 0U }; c < leftWidth && (x + c) < screenCols; ++c)
                {
                    buffer.m_background[(row * screenCols) + x + c] = bg;
                }

                renderMenuOptionRow(buffer, screenCols, screenRows, row, x, leftLimitCols, opt, isSelected, fg, fgDetail, bg);
            }
        }

        // Section 3: Preview Pane (Scrollable Read-Only View, Preserving Per-Byte Styles)
        const MenuOption* sel{ model.selectedOption() };
        std::string previewTitle{ " [Preview] " };
        if (sel && !sel->m_targetPath.empty())
        {
            previewTitle = " [Preview: " + sel->m_targetPath;
            if (sel->m_targetLine > 0ULL)
            {
                previewTitle += ":" + std::to_string(sel->m_targetLine);
            }
            previewTitle += "] ";
        }
        else if (sel && !sel->m_label.empty())
        {
            previewTitle = " [Preview: " + sel->m_label + "] ";
        }
        if (model.m_focusInPreview)
        {
            previewTitle += "-- PREVIEW --";
        }
        const uint32_t previewTitleFg{ model.m_focusInPreview ? ACCENT_GREEN : ACCENT_BLUE };
        blitMenuText(buffer, screenCols, screenRows, y, previewX, previewTitle, previewTitleFg, BACKGROUND, true, rightLimitCols);

        const Buffer* preview{ model.m_previewBuffer };
        if (preview && preview->m_data.logicalSize() > 0ULL && previewWidth > 0U)
        {
            const size_t totalBytes{ preview->m_data.logicalSize() };
            const size_t targetLine{ (sel && sel->m_targetLine > 0ULL) ? sel->m_targetLine : 0ULL };
            const uint32_t halfVisible{ static_cast<uint32_t>(maxVisible / 2U) };
            const size_t startLine{
                model.m_previewScrollManual
                    ? (static_cast<size_t>(model.m_previewScrollOffset) + 1ULL)
                    : ((targetLine > halfVisible) ? (targetLine - halfVisible) : 1ULL)
            };
            if (!model.m_previewScrollManual)
            {
                model.m_previewScrollOffset = static_cast<uint32_t>(startLine - 1ULL);
            }

            const uint32_t hScroll{ model.m_previewHorizontalOffset };

            size_t byteIdx{ 0ULL };
            size_t currentLineNum{ 1ULL };
            while (byteIdx < totalBytes && currentLineNum < startLine)
            {
                if (preview->m_data[byteIdx] == '\n')
                {
                    ++currentLineNum;
                }
                ++byteIdx;
            }

            auto fillPreviewRowBg = [&](const uint32_t rowY, const uint32_t bgColor) noexcept
            {
                if (bgColor == BACKGROUND || rowY >= screenRows) return;
                for (uint32_t c{ 0U }; c < previewWidth && (previewX + c) < screenCols; ++c)
                {
                    const uint32_t bgIdx{ (rowY * screenCols) + previewX + c };
                    if (bgIdx < buffer.m_background.size())
                    {
                        buffer.m_background[bgIdx] = bgColor;
                    }
                }
            };

            size_t visualRow{ 0ULL };
            while (visualRow < maxVisible && byteIdx < totalBytes)
            {
                const size_t thisLineNum{ currentLineNum };
                uint32_t screenR{ y + listStartOffset + static_cast<uint32_t>(visualRow) };
                if (screenR >= screenRows) break;

                const bool isMatchLine{ targetLine > 0ULL && thisLineNum == targetLine };
                const bool highlightBg{ isMatchLine && model.m_highlightTargetLineBg };
                const bool highlightFallback{ isMatchLine && !model.m_highlightTargetLineBg };
                const uint32_t rowBg{ highlightBg ? PREVIEW_HIGHLIGHT_BACKGROUND : BACKGROUND };

                fillPreviewRowBg(screenR, rowBg);

                uint32_t col{ 0U };
                uint32_t virtualCol{ 0U };
                bool outOfRows{ false };

                while (byteIdx < totalBytes)
                {
                    const size_t charByteOffset{ byteIdx };
                    size_t nextByteIdx{ byteIdx };
                    const char32_t cp{ preview->m_data.codepointAt(byteIdx, &nextByteIdx) };
                    byteIdx = (nextByteIdx > byteIdx) ? nextByteIdx : (byteIdx + 1ULL);

                    if (cp == U'\n')
                    {
                        ++currentLineNum;
                        break;
                    }
                    if (cp == U'\r') continue;

                    uint32_t spanWidth{ 1U };
                    if (cp == U'\t')
                    {
                        spanWidth = kMenuTabStopWidth - ((hScroll > 0U ? virtualCol : col) % kMenuTabStopWidth);
                    }
                    else if (cp >= 0x80U)
                    {
                        const int32_t w{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) };
                        spanWidth = (w > 0) ? static_cast<uint32_t>(w) : 1U;
                    }

                    // When horizontally scrolled, clip instead of soft-wrapping
                    if (hScroll > 0U)
                    {
                        const uint32_t nextVirtualCol{ virtualCol + spanWidth };
                        if (nextVirtualCol <= hScroll)
                        {
                            virtualCol = nextVirtualCol;
                            continue;
                        }
                        if (virtualCol < hScroll)
                        {
                            spanWidth = nextVirtualCol - hScroll;
                            virtualCol = nextVirtualCol;
                        }
                        else
                        {
                            virtualCol = nextVirtualCol;
                        }
                        if (col >= previewWidth) continue;
                        spanWidth = std::min(spanWidth, previewWidth - col);
                    }
                    else if (cp == U'\t')
                    {
                        if (col >= previewWidth)
                        {
                            ++visualRow;
                            screenR = y + listStartOffset + static_cast<uint32_t>(visualRow);
                            if (visualRow >= maxVisible || screenR >= screenRows)
                            {
                                outOfRows = true;
                                break;
                            }
                            col = 0U;
                            fillPreviewRowBg(screenR, rowBg);
                        }
                        spanWidth = std::min(kMenuTabStopWidth - (col % kMenuTabStopWidth), previewWidth - col);
                    }
                    else if (col > 0U && (col + spanWidth) > previewWidth)
                    {
                        ++visualRow;
                        screenR = y + listStartOffset + static_cast<uint32_t>(visualRow);
                        if (visualRow >= maxVisible || screenR >= screenRows)
                        {
                            outOfRows = true;
                            break;
                        }
                        col = 0U;
                        fillPreviewRowBg(screenR, rowBg);
                    }

                    const uint32_t rawFg{ preview->getForeground(static_cast<uint32_t>(charByteOffset)) };
                    const uint32_t baseFg{ (rawFg == 0U) ? FOREGROUND : rawFg };
                    const uint32_t fg{ (highlightFallback && baseFg == FOREGROUND) ? ACCENT_YELLOW : baseFg };

                    const uint32_t rawBg{ preview->getBackground(static_cast<uint32_t>(charByteOffset)) };
                    const uint32_t cellBg{ (rawBg != BACKGROUND) ? rawBg : rowBg };

                    const bool bold{ preview->isBold(static_cast<uint32_t>(charByteOffset)) || highlightFallback };
                    const bool italic{ preview->isItalic(static_cast<uint32_t>(charByteOffset)) };
                    const bool underline{ preview->isUnderline(static_cast<uint32_t>(charByteOffset)) };

                    for (uint32_t w{ 0U }; w < spanWidth; ++w)
                    {
                        if ((col + w) < previewWidth && (previewX + col + w) < screenCols)
                        {
                            const uint32_t idx{ (screenR * screenCols) + previewX + col + w };
                            if (idx < buffer.m_codepoints.size())
                            {
                                buffer.m_codepoints[idx] = (cp == U'\t' || w > 0U) ? U' ' : cp;
                                buffer.m_foreground[idx] = fg;
                                buffer.m_background[idx] = cellBg;

                                const size_t word{ idx / 64ULL };
                                const uint64_t bit{ 1ULL << (idx % 64ULL) };

                                if (word < buffer.m_bold.size())
                                {
                                    if (bold) buffer.m_bold[word] |= bit;
                                    else buffer.m_bold[word] &= ~bit;
                                }
                                if (word < buffer.m_italic.size())
                                {
                                    if (italic) buffer.m_italic[word] |= bit;
                                    else buffer.m_italic[word] &= ~bit;
                                }
                                if (word < buffer.m_underline.size())
                                {
                                    if (underline) buffer.m_underline[word] |= bit;
                                    else buffer.m_underline[word] &= ~bit;
                                }
                            }
                        }
                    }
                    col += spanWidth;
                }

                if (outOfRows) break;
                ++visualRow;
            }
        }
        else
        {
            blitMenuText(buffer, screenCols, screenRows, y + listStartOffset, previewX + 2U, "(no preview)", ACCENT_BLUE, BACKGROUND, false, rightLimitCols);
        }
    }
}
