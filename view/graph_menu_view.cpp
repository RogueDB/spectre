#include "view/graph_menu_view.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utf8proc.h>

#include "document/appearance.h"
#include "document/buffer.h"
#include "view/menu_view.h"

namespace rogue
{
    namespace
    {
        constexpr uint32_t DIFF_ADD_BG{ 0x172E20U };
        constexpr uint32_t DIFF_DEL_BG{ 0x331B1DU };

        enum class PreviewLineKind : uint8_t
        {
            Normal,
            DiffAdd,
            DiffDel,
            FocusLine
        };

        void setCellBold(ViewBuffer& buffer, const uint32_t idx, const bool bold) noexcept
        {
            const size_t word{ static_cast<size_t>(idx) >> 6ULL };
            const uint64_t bit{ 1ULL << (idx & 63U) };
            if (word < buffer.m_bold.size())
            {
                if (bold) buffer.m_bold[word] |= bit;
                else buffer.m_bold[word] &= ~bit;
            }
        }

        uint32_t blitUtf8Span(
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
            const bool styleUnicodeRails = false,
            const bool isRootRow = false,
            const bool isCursorRow = false) noexcept
        {
            if (row >= screenRows || startCol >= colLimit || text.empty()) return startCol;

            uint32_t col{ startCol };
            size_t pos{ 0ULL };
            while (pos < text.size() && col < colLimit)
            {
                utf8proc_int32_t cp{ 0 };
                const utf8proc_ssize_t n{ utf8proc_iterate(
                    reinterpret_cast<const utf8proc_uint8_t*>(text.data() + pos),
                    static_cast<utf8proc_ssize_t>(text.size() - pos),
                    &cp) };

                if (n <= 0 || cp < 0)
                {
                    cp = static_cast<utf8proc_int32_t>(static_cast<uint8_t>(text[pos]));
                    pos += 1ULL;
                }
                else
                {
                    pos += static_cast<size_t>(n);
                }

                uint32_t width{ 1U };
                if (cp == U'\t') width = 4U;
                else if (cp >= 0x80)
                {
                    const int32_t w{ utf8proc_charwidth(cp) };
                    width = (w > 0) ? static_cast<uint32_t>(w) : 1U;
                }

                if ((col + width) > colLimit) break;

                uint32_t fg{ defaultFg };
                if (styleUnicodeRails && !isCursorRow && cp >= 0x80)
                {
                    fg = (cp == U'○') ? (isRootRow ? ACCENT_BLUE : FOREGROUND) : MUTED_FOREGROUND;
                }

                for (uint32_t w{ 0U }; w < width; ++w)
                {
                    const uint32_t sc{ col + w };
                    if (sc < screenCols)
                    {
                        const uint32_t idx{ (row * screenCols) + sc };
                        if (idx < buffer.m_codepoints.size())
                        {
                            buffer.m_codepoints[idx] = (cp == U'\t' || w > 0U)
                                ? U' '
                                : static_cast<char32_t>(cp);
                            buffer.m_foreground[idx] = fg;
                            buffer.m_background[idx] = bg;
                            setCellBold(buffer, idx, bold);
                        }
                    }
                }
                col += width;
            }
            return col;
        }

        [[nodiscard]] size_t computeRowDisplayHeight(const GraphRow& row) noexcept
        {
            return row.m_connectorRail.empty() ? 1ULL : 2ULL;
        }

        [[nodiscard]] size_t computeFirstVisibleRow(
            const GraphMenuModel& model,
            const size_t maxVisible) noexcept
        {
            if (model.m_rows.empty() || maxVisible == 0ULL || model.m_cursor >= model.m_rows.size())
            {
                return 0ULL;
            }

            const size_t cursorHeight{
                std::min<size_t>(computeRowDisplayHeight(model.m_rows[model.m_cursor]), maxVisible)
            };

            size_t totalLines{ cursorHeight };
            size_t firstIdx{ model.m_cursor };
            while (firstIdx > 0ULL)
            {
                const size_t prevHeight{ computeRowDisplayHeight(model.m_rows[firstIdx - 1ULL]) };
                if ((totalLines + prevHeight) > maxVisible) break;
                totalLines += prevHeight;
                --firstIdx;
            }
            return firstIdx;
        }

        [[nodiscard]] size_t countTotalLines(const Buffer& buf) noexcept
        {
            const size_t totalBytes{ buf.m_data.logicalSize() };
            size_t lines{ 1ULL };
            for (size_t i{ 0ULL }; i < totalBytes; ++i)
            {
                if (buf.m_data[i] == U'\n')
                {
                    ++lines;
                }
            }
            return lines;
        }

        [[nodiscard]] size_t findDiffFocusLine(const Buffer& preview) noexcept
        {
            const size_t totalBytes{ preview.m_data.logicalSize() };
            size_t lineStart{ 0ULL };
            size_t lineNum{ 1ULL };
            size_t firstDelLine{ 0ULL };

            while (lineStart < totalBytes)
            {
                size_t lineEnd{ lineStart };
                while (lineEnd < totalBytes && preview.m_data[lineEnd] != U'\n')
                {
                    ++lineEnd;
                }

                const size_t lineLen{ lineEnd - lineStart };
                if (lineLen >= 2ULL && preview.m_data[lineStart] == U'+' && preview.m_data[lineStart + 1ULL] == U' ')
                {
                    return lineNum;
                }
                if (firstDelLine == 0ULL && lineLen >= 2ULL &&
                    preview.m_data[lineStart] == U'-' && preview.m_data[lineStart + 1ULL] == U' ')
                {
                    firstDelLine = lineNum;
                }

                if (lineEnd >= totalBytes) break;
                lineStart = lineEnd + 1ULL;
                ++lineNum;
            }

            return firstDelLine;
        }

        [[nodiscard]] size_t findBufferFocusLine(
            const GraphMenuModel& model,
            const Buffer& preview,
            const GraphRow* active) noexcept
        {
            if (!active || active->m_isRoot || model.m_focusLine == 0ULL) return 0ULL;
            const size_t totalLines{ countTotalLines(preview) };
            return std::min(model.m_focusLine, totalLines);
        }

        [[nodiscard]] PreviewLineKind classifyPreviewLine(
            const Buffer& preview,
            const size_t lineStart,
            const size_t lineNum,
            const size_t focusLine,
            const bool showDiffPreview) noexcept
        {
            const size_t totalBytes{ preview.m_data.logicalSize() };
            if (showDiffPreview)
            {
                if ((lineStart + 1ULL) < totalBytes &&
                    preview.m_data[lineStart] == U'+' &&
                    preview.m_data[lineStart + 1ULL] == U' ')
                {
                    return PreviewLineKind::DiffAdd;
                }
                if ((lineStart + 1ULL) < totalBytes &&
                    preview.m_data[lineStart] == U'-' &&
                    preview.m_data[lineStart + 1ULL] == U' ')
                {
                    return PreviewLineKind::DiffDel;
                }
                return PreviewLineKind::Normal;
            }

            if (focusLine > 0ULL && lineNum == focusLine)
            {
                return PreviewLineKind::FocusLine;
            }
            return PreviewLineKind::Normal;
        }

        [[nodiscard]] uint32_t backgroundForPreviewLine(const PreviewLineKind kind) noexcept
        {
            switch (kind)
            {
                case PreviewLineKind::DiffAdd:
                    return DIFF_ADD_BG;
                case PreviewLineKind::DiffDel:
                    return DIFF_DEL_BG;
                case PreviewLineKind::FocusLine:
                    return PREVIEW_HIGHLIGHT_BACKGROUND;
                case PreviewLineKind::Normal:
                default:
                    return BACKGROUND;
            }
        }
    } // namespace

    void renderGraphMenu(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows) noexcept
    {
        const uint32_t width{ (screenCols > 4U) ? (screenCols - 4U) : screenCols };
        const uint32_t height{ (screenRows > 2U) ? (screenRows - 2U) : screenRows };
        const uint32_t x{ (screenCols > width) ? (screenCols - width) / 2U : 0U };
        const uint32_t y{ (screenRows > height) ? (screenRows - height) / 2U : 0U };
        renderGraphMenu(model, buffer, screenCols, screenRows, x, y, width, height);
    }

    void renderGraphMenu(
        const GraphMenuModel& model,
        ViewBuffer& buffer,
        const uint32_t screenCols,
        const uint32_t screenRows,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height) noexcept
    {
        if (width < 20U || height < 6U || screenCols == 0U || screenRows == 0U) return;

        // Fill popup area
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
        const uint32_t leftLimit{ std::min(screenCols, sepCol) };
        const uint32_t rightLimit{ std::min(screenCols, previewX + previewWidth) };
        const uint32_t fullLimit{ std::min(screenCols, x + width) };

        // Row 0: Title + Focus Indicator
        const std::string titleText{ " [" + model.m_title + "]" };
        const uint32_t listTitleFg{ model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_BLUE };
        blitMenuText(buffer, screenCols, screenRows, y, x, titleText, listTitleFg, BACKGROUND, !model.m_focusInPreview, leftLimit);

        // Row 1: Fuzzy File Filter + Action Keybinding Strip
        const std::string filterPrefix{
            (model.m_filterMode ? " [FILTER> " : " [/]Filter: ") +
            (model.m_fileFilterQuery.empty() ? "*" : model.m_fileFilterQuery) +
            (model.m_filterMode ? "_] " : " ")
        };
        const std::string legend{
            filterPrefix + "| [Enter]Rewind [r]Replay [s]Split [m]Merge [x/X]Mark [a/b]Pin [v]Diff"
        };
        const uint32_t barFg{ model.m_filterMode ? ACCENT_GREEN : MUTED_FOREGROUND };
        blitMenuText(buffer, screenCols, screenRows, y + 1U, x, legend, barFg, BAR_BACKGROUND, model.m_filterMode, fullLimit);

        // Row 2 & Bottom Horizontal Divider + Vertical Pane Divider
        const uint32_t topSepY{ y + 2U };
        const uint32_t bottomSepY{ y + height - 2U };
        const uint32_t statusY{ y + height - 1U };

        for (uint32_t c{ 0U }; c < width && (x + c) < screenCols; ++c)
        {
            const uint32_t sc{ x + c };
            if (topSepY < screenRows)
            {
                const uint32_t idx{ (topSepY * screenCols) + sc };
                if (idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = (sc == sepCol) ? U'+' : U'-';
                    buffer.m_foreground[idx] = GUTTER_FOREGROUND;
                }
            }
            if (bottomSepY < screenRows)
            {
                const uint32_t idx{ (bottomSepY * screenCols) + sc };
                if (idx < buffer.m_codepoints.size())
                {
                    buffer.m_codepoints[idx] = (sc == sepCol) ? U'+' : U'-';
                    buffer.m_foreground[idx] = GUTTER_FOREGROUND;
                }
            }
        }

        for (uint32_t r{ 3U }; r + 2U < height && (y + r) < screenRows; ++r)
        {
            if (sepCol >= screenCols) break;
            const uint32_t idx{ ((y + r) * screenCols) + sepCol };
            if (idx < buffer.m_codepoints.size())
            {
                buffer.m_codepoints[idx] = U'|';
                buffer.m_foreground[idx] = model.m_focusInPreview ? ACCENT_GREEN : GUTTER_FOREGROUND;
            }
        }

        // Left Pane: DAG Graph Rows + Branch Connector Rails
        const uint32_t listStartY{ y + 3U };
        const size_t maxVisible{ (height > 5U) ? static_cast<size_t>(height - 5U) : 0ULL };

        if (model.m_rows.empty())
        {
            blitMenuText(buffer, screenCols, screenRows, listStartY, x + 2U, "(no history entries)", ACCENT_BLUE, BACKGROUND, false, leftLimit);
        }
        else if (maxVisible > 0ULL)
        {
            const size_t firstRowIdx{ computeFirstVisibleRow(model, maxVisible) };
            size_t visualLine{ 0ULL };

            for (size_t rowIdx{ firstRowIdx }; rowIdx < model.m_rows.size() && visualLine < maxVisible; ++rowIdx)
            {
                const uint32_t screenR{ listStartY + static_cast<uint32_t>(visualLine) };
                if (screenR >= screenRows) break;

                const GraphRow& row{ model.m_rows[rowIdx] };
                const bool isCursor{ rowIdx == model.m_cursor };
                const uint32_t bg{ isCursor ? (model.m_focusInPreview ? GUTTER_FOREGROUND : ACCENT_GREEN) : BACKGROUND };
                const uint32_t fg{ isCursor ? BACKGROUND : FOREGROUND };
                const uint32_t rowFg{ (!isCursor && row.m_isCurrent) ? ACCENT_YELLOW : fg };
                const bool bold{ isCursor || row.m_isCurrent };

                for (uint32_t c{ 0U }; c < leftWidth && (x + c) < screenCols; ++c)
                {
                    const uint32_t idx{ (screenR * screenCols) + x + c };
                    if (idx < buffer.m_background.size()) buffer.m_background[idx] = bg;
                }

                std::string badges{};
                if (row.m_selected) badges += "[*]";
                if (model.m_anchorA == row.m_nodeId) badges += "[A]";
                if (model.m_anchorB == row.m_nodeId) badges += "[B]";
                if (!badges.empty()) badges.push_back(' ');

                const std::string_view cursorPrefix{ isCursor ? "> " : "  " };
                const std::string detail{ row.m_revisionId + " " + badges + row.m_summary };

                uint32_t curCol{
                    blitUtf8Span(buffer, screenCols, screenRows, screenR, x, cursorPrefix, rowFg, bg, bold, leftLimit)
                };
                curCol = blitUtf8Span(
                    buffer, screenCols, screenRows, screenR, curCol,
                    row.m_graphRail, rowFg, bg, bold, leftLimit,
                    true, row.m_isRoot, isCursor);
                blitUtf8Span(buffer, screenCols, screenRows, screenR, curCol, detail, rowFg, bg, bold, leftLimit);

                ++visualLine;

                if (!row.m_connectorRail.empty() && visualLine < maxVisible)
                {
                    const uint32_t connScreenR{ listStartY + static_cast<uint32_t>(visualLine) };
                    if (connScreenR >= screenRows) break;

                    const uint32_t connCol{
                        blitUtf8Span(buffer, screenCols, screenRows, connScreenR, x, "  ", MUTED_FOREGROUND, BACKGROUND, false, leftLimit)
                    };
                    blitUtf8Span(
                        buffer, screenCols, screenRows, connScreenR, connCol,
                        row.m_connectorRail, MUTED_FOREGROUND, BACKGROUND, false, leftLimit);
                    ++visualLine;
                }
            }
        }

        // Right Pane: Preview Header & Scrollable Read-Only Buffer Content
        const GraphRow* active{ model.cursorRow() };
        std::string previewTitle{ model.m_showDiffPreview ? " [Diff Preview" : " [State Preview" };
        if (active) previewTitle += ": " + active->m_revisionId;
        previewTitle += "] ";
        if (model.m_focusInPreview) previewTitle += "-- PREVIEW --";
        const uint32_t previewTitleFg{ model.m_focusInPreview ? ACCENT_GREEN : ACCENT_BLUE };
        blitMenuText(buffer, screenCols, screenRows, y, previewX, previewTitle, previewTitleFg, BACKGROUND, true, rightLimit);

        const Buffer* preview{ model.m_previewBuffer };
        if (preview && preview->m_data.logicalSize() > 0ULL && maxVisible > 0ULL && previewWidth > 0U)
        {
            const size_t totalBytes{ preview->m_data.logicalSize() };
            const size_t focusLine{ model.m_showDiffPreview
                ? findDiffFocusLine(*preview)
                : findBufferFocusLine(model, *preview, active) };

            const size_t totalLines{ countTotalLines(*preview) };
            const size_t halfVisible{ maxVisible / 2ULL };

            size_t autoStartLine{ 1ULL };
            if (focusLine > halfVisible)
            {
                autoStartLine = focusLine - halfVisible;
            }
            if (totalLines > maxVisible && (autoStartLine + maxVisible - 1ULL) > totalLines)
            {
                autoStartLine = (totalLines - maxVisible) + 1ULL;
            }

            const size_t startLine{
                model.m_previewScrollManual
                    ? (static_cast<size_t>(model.m_previewScrollOffset) + 1ULL)
                    : autoStartLine
            };
            if (!model.m_previewScrollManual)
            {
                model.m_previewScrollOffset = static_cast<uint32_t>(autoStartLine - 1ULL);
            }
            const uint32_t hScroll{ model.m_previewHorizontalOffset };

            size_t byteIdx{ 0ULL };
            size_t currentLineNum{ 1ULL };
            while (byteIdx < totalBytes && currentLineNum < startLine)
            {
                if (preview->m_data[byteIdx] == U'\n')
                {
                    ++currentLineNum;
                }
                ++byteIdx;
            }

            auto fillGraphPreviewRowBg = [&](const uint32_t rowY, const uint32_t bgColor) noexcept
            {
                if (bgColor == BACKGROUND || rowY >= screenRows) return;
                for (uint32_t c{ 0U }; c < previewWidth && (previewX + c) < screenCols; ++c)
                {
                    const uint32_t idx{ (rowY * screenCols) + previewX + c };
                    if (idx < buffer.m_background.size())
                    {
                        buffer.m_background[idx] = bgColor;
                    }
                }
            };

            size_t visualRow{ 0ULL };
            while (visualRow < maxVisible && byteIdx < totalBytes)
            {
                const size_t thisLineNum{ currentLineNum };
                const size_t thisLineStart{ byteIdx };
                uint32_t screenR{ listStartY + static_cast<uint32_t>(visualRow) };
                if (screenR >= screenRows) break;

                const PreviewLineKind lineKind{
                    classifyPreviewLine(*preview, thisLineStart, thisLineNum, focusLine, model.m_showDiffPreview)
                };
                const uint32_t rowBg{ backgroundForPreviewLine(lineKind) };
                fillGraphPreviewRowBg(screenR, rowBg);

                uint32_t col{ 0U };
                uint32_t virtualCol{ 0U };
                bool outOfRows{ false };

                while (byteIdx < totalBytes)
                {
                    const size_t charOffset{ byteIdx };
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
                        spanWidth = 4U;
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
                        }
                        virtualCol = nextVirtualCol;
                        if (col >= previewWidth) continue;
                        spanWidth = std::min(spanWidth, previewWidth - col);
                    }
                    else if (cp == U'\t')
                    {
                        if (col >= previewWidth)
                        {
                            ++visualRow;
                            screenR = listStartY + static_cast<uint32_t>(visualRow);
                            if (visualRow >= maxVisible || screenR >= screenRows)
                            {
                                outOfRows = true;
                                break;
                            }
                            col = 0U;
                            fillGraphPreviewRowBg(screenR, rowBg);
                        }
                        spanWidth = std::min<uint32_t>(4U, previewWidth - col);
                    }
                    else if (col > 0U && (col + spanWidth) > previewWidth)
                    {
                        ++visualRow;
                        screenR = listStartY + static_cast<uint32_t>(visualRow);
                        if (visualRow >= maxVisible || screenR >= screenRows)
                        {
                            outOfRows = true;
                            break;
                        }
                        col = 0U;
                        fillGraphPreviewRowBg(screenR, rowBg);
                    }

                    const uint32_t rawFg{ preview->getForeground(static_cast<uint32_t>(charOffset)) };
                    uint32_t fg{ (rawFg == 0U) ? FOREGROUND : rawFg };
                    if (lineKind == PreviewLineKind::DiffAdd && rawFg == 0U) fg = ACCENT_GREEN;
                    else if (lineKind == PreviewLineKind::DiffDel && rawFg == 0U) fg = ACCENT_RED;

                    for (uint32_t w{ 0U }; w < spanWidth; ++w)
                    {
                        if ((col + w) < previewWidth && (previewX + col + w) < screenCols)
                        {
                            const uint32_t idx{ (screenR * screenCols) + previewX + col + w };
                            if (idx < buffer.m_codepoints.size())
                            {
                                buffer.m_codepoints[idx] = (cp == U'\t' || w > 0U) ? U' ' : cp;
                                buffer.m_foreground[idx] = fg;
                                buffer.m_background[idx] = rowBg;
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
            blitMenuText(buffer, screenCols, screenRows, listStartY, previewX + 2U, "(no preview)", ACCENT_BLUE, BACKGROUND, false, rightLimit);
        }

        // Bottom Status Bar: Action feedback / Conflict / Drift message
        if (statusY < screenRows)
        {
            const std::string statusLine{
                model.m_statusMessage.empty()
                    ? (" File: " + model.m_fileKey + " | Nodes: " + std::to_string(model.m_rows.size()))
                    : (" " + model.m_statusMessage)
            };
            blitMenuText(buffer, screenCols, screenRows, statusY, x, statusLine, ACCENT_GREEN, BAR_BACKGROUND, true, fullLimit);
        }
    }
}
