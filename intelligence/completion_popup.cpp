#include "intelligence/completion_popup.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <utility>
#include <utf8proc.h>

#include "document/appearance.h"
#include "intelligence/symbol_lookup.h"

namespace rogue
{
    namespace
    {
        constexpr size_t kMaxParamHintWidth{ 120ULL };
        constexpr size_t kMaxParamHintRows{ 4ULL };

        struct KindStyle
        {
            uint32_t m_badgeFg{ MUTED_FOREGROUND };
            uint32_t m_labelFg{ FOREGROUND };
            bool m_labelItalic{ false };
        };

        [[nodiscard]] constexpr KindStyle styleForSymbolKind(const SymbolKind kind) noexcept
        {
            switch (kind)
            {
                case SymbolKind::Function:
                case SymbolKind::MemberFunction:
                    return KindStyle{ SYNTAX_STORAGE, SYNTAX_FUNCTION, false };
                case SymbolKind::MemberVariable:
                    return KindStyle{ SYNTAX_DIRECTIVE, SYNTAX_MEMBER, false };
                case SymbolKind::Parameter:
                    return KindStyle{ SYNTAX_STORAGE, SYNTAX_PARAMETER, true };
                case SymbolKind::LocalVariable:
                    return KindStyle{ MUTED_FOREGROUND, FOREGROUND, false };
                case SymbolKind::ClassOrStruct:
                    return KindStyle{ SYNTAX_KEYWORD, SYNTAX_TYPE, false };
                case SymbolKind::Namespace:
                    return KindStyle{ SYNTAX_STORAGE, SYNTAX_NAMESPACE, false };
                case SymbolKind::EnumConstant:
                    return KindStyle{ SYNTAX_DIRECTIVE, SYNTAX_CONSTANT, false };
                case SymbolKind::Unknown:
                default:
                    return KindStyle{ MUTED_FOREGROUND, FOREGROUND, false };
            }
        }

        void appendFgRun(Buffer& buf, const uint32_t startByte, const uint32_t endByte, const uint32_t color)
        {
            if (startByte >= endByte) return;
            if (!buf.m_foregroundOffset.empty())
            {
                if (buf.m_foreground.back() == color) return;
                if (buf.m_foregroundOffset.back() == startByte)
                {
                    buf.m_foreground.back() = color;
                    return;
                }
            }
            buf.m_foregroundOffset.push_back(startByte);
            buf.m_foreground.push_back(color);
        }

        void appendBgRun(Buffer& buf, const uint32_t startByte, const uint32_t endByte, const uint32_t color)
        {
            if (startByte >= endByte) return;
            if (!buf.m_backgroundOffset.empty())
            {
                if (buf.m_background.back() == color) return;
                if (buf.m_backgroundOffset.back() == startByte)
                {
                    buf.m_background.back() = color;
                    return;
                }
            }
            buf.m_backgroundOffset.push_back(startByte);
            buf.m_background.push_back(color);
        }

        [[nodiscard]] size_t matchedPrefixBytes(const std::string_view label, const std::string_view prefix) noexcept
        {
            const size_t limit{ std::min(label.size(), prefix.size()) };
            size_t matched{ 0ULL };
            while (matched < limit &&
                   std::tolower(static_cast<unsigned char>(label[matched])) ==
                   std::tolower(static_cast<unsigned char>(prefix[matched])))
            {
                ++matched;
            }
            return matched;
        }

        [[nodiscard]] bool matchesFunctionCallAt(
            const Buffer& buffer,
            const size_t openParenOffset,
            const std::string_view fnName) noexcept
        {
            const auto& data = buffer.m_data;
            const size_t totalBytes{ data.logicalSize() };
            if (openParenOffset >= totalBytes || data[openParenOffset] != '(')
            {
                return false;
            }
            if (fnName.empty())
            {
                return true;
            }
            if (openParenOffset < fnName.size())
            {
                return false;
            }
            const size_t nameStart{ openParenOffset - fnName.size() };
            for (size_t i{ 0ULL }; i < fnName.size(); ++i)
            {
                if (data[nameStart + i] != fnName[i])
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] size_t findMatchingCloseParen(const Buffer& buffer, const size_t openParenOffset) noexcept
        {
            const auto& data = buffer.m_data;
            const size_t totalBytes{ data.logicalSize() };
            if (openParenOffset >= totalBytes || data[openParenOffset] != '(')
            {
                return static_cast<size_t>(-1);
            }

            auto hasClosingQuoteOnLine = [&](const size_t quotePos, const char quoteChar) noexcept -> bool
            {
                for (size_t j{ quotePos + 1ULL }; j < totalBytes; ++j)
                {
                    const char c{ data[j] };
                    if (c == '\n' || c == '\r') return false;
                    if (c == '\\')
                    {
                        ++j;
                        continue;
                    }
                    if (c == quoteChar) return true;
                }
                return false;
            };

            int32_t depth{ 1 };
            for (size_t i{ openParenOffset + 1ULL }; i < totalBytes; ++i)
            {
                const char ch{ data[i] };

                if (ch == '/' && (i + 1ULL) < totalBytes && data[i + 1ULL] == '/')
                {
                    i += 2ULL;
                    while (i < totalBytes && data[i] != '\n') ++i;
                    continue;
                }

                if (ch == '/' && (i + 1ULL) < totalBytes && data[i + 1ULL] == '*')
                {
                    i += 2ULL;
                    while ((i + 1ULL) < totalBytes && !(data[i] == '*' && data[i + 1ULL] == '/')) ++i;
                    if ((i + 1ULL) < totalBytes) ++i;
                    continue;
                }

                if ((ch == '"' || ch == '\'' || ch == '`') && hasClosingQuoteOnLine(i, ch))
                {
                    const char quote{ ch };
                    ++i;
                    while (i < totalBytes)
                    {
                        if (data[i] == '\\')
                        {
                            i += 2ULL;
                            continue;
                        }
                        if (data[i] == quote) break;
                        ++i;
                    }
                    continue;
                }

                if (ch == '(')
                {
                    ++depth;
                }
                else if (ch == ')')
                {
                    --depth;
                    if (depth == 0)
                    {
                        return i;
                    }
                }
            }

            return static_cast<size_t>(-1);
        }

        [[nodiscard]] std::vector<std::string> wrapParameterHintLines(
            const ParameterHintFrame& frame,
            const size_t maxContentCols)
        {
            std::string full;
            full.reserve(frame.m_functionName.size() + frame.m_parameters.size() + 2ULL);
            full.append(frame.m_functionName);
            full.push_back('(');
            full.append(frame.m_parameters);
            full.push_back(')');

            if (maxContentCols == 0ULL) return {};
            if (full.size() <= maxContentCols)
            {
                return { std::move(full) };
            }

            std::vector<std::string> lines;
            lines.reserve(kMaxParamHintRows);

            std::string_view rem{ full };
            while (!rem.empty() && lines.size() < kMaxParamHintRows)
            {
                if (rem.size() <= maxContentCols)
                {
                    lines.emplace_back(rem);
                    break;
                }

                if (lines.size() + 1ULL == kMaxParamHintRows)
                {
                    std::string last{ rem.substr(0ULL, maxContentCols) };
                    if (maxContentCols >= 3ULL)
                    {
                        last.replace(maxContentCols - 3ULL, 3ULL, "...");
                    }
                    lines.push_back(std::move(last));
                    break;
                }

                const std::string_view window{ rem.substr(0ULL, maxContentCols) };
                size_t splitLen{ std::string_view::npos };
                if (const size_t commaPos{ window.rfind(", ") }; commaPos != std::string_view::npos)
                {
                    splitLen = commaPos + 1ULL; // Keep ',' at end of current line, drop leading space on next
                }
                else if (const size_t spacePos{ window.rfind(' ') }; spacePos != std::string_view::npos && spacePos > 0ULL)
                {
                    splitLen = spacePos;
                }

                if (splitLen == std::string_view::npos || splitLen == 0ULL)
                {
                    splitLen = maxContentCols;
                }

                lines.emplace_back(rem.substr(0ULL, splitLen));
                rem.remove_prefix(splitLen);
                while (!rem.empty() && rem.front() == ' ')
                {
                    rem.remove_prefix(1ULL);
                }
            }

            return lines;
        }
    } // namespace

    void ParameterHintStack::clear() noexcept
    {
        m_frames.clear();
    }

    void ParameterHintStack::pushOrReplace(ParameterHintFrame frame)
    {
        if (!frame.m_buffer || frame.m_parenBegin == static_cast<size_t>(-1))
        {
            return;
        }

        std::erase_if(m_frames, [&](const ParameterHintFrame& existing) {
            return existing.m_buffer != frame.m_buffer ||
                   existing.m_parenBegin == frame.m_parenBegin;
        });

        m_frames.push_back(std::move(frame));

        std::sort(m_frames.begin(), m_frames.end(),
            [](const ParameterHintFrame& a, const ParameterHintFrame& b) {
                return a.m_parenBegin < b.m_parenBegin;
            });
    }

    void ParameterHintStack::syncWithBufferAndCursor(
        const Buffer& buffer,
        const size_t cursorByteOffset) noexcept
    {
        if (m_frames.empty()) return;

        const size_t totalBytes{ buffer.m_data.logicalSize() };

        std::erase_if(m_frames, [&](ParameterHintFrame& frame) {
            if (frame.m_buffer != &buffer)
            {
                return true;
            }

            // Fast path: '(' is still anchored at m_parenBegin.
            // Fallback: handle small shifts on the same line (e.g. indentation adjustments).
            if (!matchesFunctionCallAt(buffer, frame.m_parenBegin, frame.m_functionName))
            {
                constexpr size_t kSearchRadius{ 64ULL };
                const size_t lo{ (frame.m_parenBegin > kSearchRadius) ? (frame.m_parenBegin - kSearchRadius) : 0ULL };
                const size_t hi{ std::min(totalBytes, frame.m_parenBegin + kSearchRadius) };
                bool relocated{ false };

                for (size_t cand{ lo }; cand < hi; ++cand)
                {
                    if (!matchesFunctionCallAt(buffer, cand, frame.m_functionName)) continue;
                    const size_t candClose{ findMatchingCloseParen(buffer, cand) };
                    if (candClose != static_cast<size_t>(-1) &&
                        cursorByteOffset > cand &&
                        cursorByteOffset <= candClose)
                    {
                        frame.m_parenBegin = cand;
                        relocated = true;
                        break;
                    }
                }

                if (!relocated)
                {
                    return true;
                }
            }

            const size_t closeParen{ findMatchingCloseParen(buffer, frame.m_parenBegin) };
            if (closeParen == static_cast<size_t>(-1))
            {
                return true;
            }

            return cursorByteOffset <= frame.m_parenBegin || cursorByteOffset > closeParen;
        });
    }

    bool shouldAutoTriggerCompletion(
        const char32_t insertedChar,
        const std::string_view source,
        const size_t cursorByteOffset) noexcept
    {
        const size_t pos{ std::min(cursorByteOffset, source.size()) };

        // Member dot `.` (ignore `..` range operator)
        if (insertedChar == U'.')
        {
            return !(pos >= 2ULL && source[pos - 1ULL] == '.' && source[pos - 2ULL] == '.');
        }

        // Member arrow `->`
        if (insertedChar == U'>')
        {
            return pos >= 2ULL && source[pos - 1ULL] == '>' && source[pos - 2ULL] == '-';
        }

        // Scope resolution `::`
        if (insertedChar == U':')
        {
            return pos >= 2ULL && source[pos - 1ULL] == ':' && source[pos - 2ULL] == ':';
        }

        // Identifier characters
        if (insertedChar < 128U && isIdentifierChar(static_cast<char>(insertedChar)))
        {
            return true;
        }

        return false;
    }

    bool isCompletionDismissChar(const char32_t ch) noexcept
    {
        switch (ch)
        {
            case U' ':
            case U'\t':
            case U'\n':
            case U'\r':
            case U';':
            case U',':
            case U'(':
            case U')':
            case U'{':
            case U'}':
            case U'[':
            case U']':
            case U'=':
            case U'"':
            case U'\'':
                return true;
            default:
                return false;
        }
    }

    std::string formatCompletionPopupRow(
        const CompletionItem& item,
        const bool isSelected,
        const size_t maxWidth)
    {
        (void)isSelected;
        if (maxWidth == 0ULL) return {};

        std::string row;
        row.reserve(std::min<size_t>(maxWidth, 96ULL));
        row.push_back(' ');
        row.append(formatCompletionKindBadge(item.m_kind));
        row.push_back(' ');
        row.append(item.m_label);

        if (!item.m_detail.empty() && row.size() + 3ULL < maxWidth)
        {
            row.append("  ");
            row.append(item.m_detail);
        }

        if (row.size() > maxWidth)
        {
            row.resize(maxWidth);
        }
        return row;
    }

    std::string renderCompletionPopupText(
        const CompletionPopupState& state,
        const size_t maxWidth)
    {
        if (!state.m_active || state.m_result.m_items.empty() || maxWidth == 0ULL)
        {
            return {};
        }

        const size_t total{ state.m_result.m_items.size() };
        const size_t visibleRows{ (state.m_maxVisibleRows == 0ULL) ? 1ULL : state.m_maxVisibleRows };
        const size_t rowsCap{ std::min(visibleRows, total) };
        const size_t start{ std::min(state.m_scrollOffset, total - rowsCap) };
        const size_t end{ std::min(start + rowsCap, total) };

        std::string out;
        for (size_t offset{ 0ULL }; offset < (end - start); ++offset)
        {
            if (offset > 0ULL) out.push_back('\n');
            const size_t itemIdx{ state.m_growUpward ? (end - 1ULL - offset) : (start + offset) };
            out.append(formatCompletionPopupRow(
                state.m_result.m_items[itemIdx],
                itemIdx == state.m_selectedIndex,
                maxWidth
            ));
        }
        return out;
    }

    PopupRect computeParameterHintPopupRect(
        const ParameterHintFrame& frame,
        const uint32_t anchorX,
        const uint32_t anchorY,
        const uint32_t layoutX,
        const uint32_t layoutY,
        const uint32_t layoutWidth,
        const uint32_t layoutHeight)
    {
        if (layoutWidth < 4U || layoutHeight == 0U ||
            (frame.m_functionName.empty() && frame.m_parameters.empty()))
        {
            return PopupRect{};
        }

        const size_t maxBoxWidth{ std::min<size_t>(layoutWidth, kMaxParamHintWidth) };
        const size_t maxInnerCols{ (maxBoxWidth > 2ULL) ? (maxBoxWidth - 2ULL) : 1ULL };
        const std::vector<std::string> lines{ wrapParameterHintLines(frame, maxInnerCols) };
        if (lines.empty())
        {
            return PopupRect{};
        }

        size_t longestLine{ 0ULL };
        for (const std::string& l : lines)
        {
            longestLine = std::max(longestLine, l.size());
        }

        const uint32_t finalWidth{
            std::min<uint32_t>(layoutWidth, static_cast<uint32_t>(longestLine + 2ULL))
        };
        const uint32_t desiredHeight{ static_cast<uint32_t>(lines.size()) };

        const uint32_t layoutBottom{ layoutY + layoutHeight };
        const uint32_t layoutRight{ layoutX + layoutWidth };
        const uint32_t clampedAnchorY{ std::clamp(anchorY, layoutY, layoutBottom - 1U) };

        const uint32_t rowsBelow{ (clampedAnchorY + 1U < layoutBottom) ? (layoutBottom - (clampedAnchorY + 1U)) : 0U };
        const uint32_t rowsAbove{ (clampedAnchorY > layoutY) ? (clampedAnchorY - layoutY) : 0U };

        uint32_t x{ std::max(anchorX, layoutX) };
        uint32_t y{ clampedAnchorY };
        uint32_t height{ 1U };

        if (desiredHeight == 1U && (x + finalWidth) <= layoutRight)
        {
            height = 1U;
            y = clampedAnchorY;
        }
        else
        {
            const uint32_t maxStartX{ (layoutRight > finalWidth) ? (layoutRight - finalWidth) : layoutX };
            x = std::min(x, maxStartX);

            if (rowsBelow >= desiredHeight || (rowsBelow > 0U && rowsBelow >= rowsAbove))
            {
                height = std::min(desiredHeight, rowsBelow);
                y = clampedAnchorY + 1U;
            }
            else if (rowsAbove > 0U)
            {
                height = std::min(desiredHeight, rowsAbove);
                y = clampedAnchorY - height;
            }
            else
            {
                height = 1U;
                y = clampedAnchorY;
            }
        }

        return PopupRect{ x, y, finalWidth, height, false };
    }

    void renderParameterHintPopupBuffer(
        const ParameterHintFrame& frame,
        const size_t maxWidth,
        const size_t maxRows,
        Buffer& outBuffer)
    {
        outBuffer.clear();
        outBuffer.setFilePath("[Params]");
        outBuffer.m_language = Language::None;

        if (maxWidth < 2ULL || maxRows == 0ULL ||
            (frame.m_functionName.empty() && frame.m_parameters.empty()))
        {
            outBuffer.m_isDirty = false;
            outBuffer.m_modified = false;
            return;
        }

        const size_t innerCols{ maxWidth - 2ULL };
        const std::vector<std::string> lines{ wrapParameterHintLines(frame, innerCols) };
        const size_t rowCount{ std::min(lines.size(), maxRows) };
        if (rowCount == 0ULL)
        {
            outBuffer.m_isDirty = false;
            outBuffer.m_modified = false;
            return;
        }

        std::string fullText;
        fullText.reserve(rowCount * (maxWidth + 1ULL));

        for (size_t r{ 0ULL }; r < rowCount; ++r)
        {
            if (r > 0ULL) fullText.push_back('\n');

            fullText.push_back(' ');
            const std::string& content{ lines[r] };
            const size_t take{ std::min(content.size(), innerCols) };
            fullText.append(content.data(), take);

            const size_t used{ 1ULL + take };
            if (used < maxWidth)
            {
                fullText.append(maxWidth - used, ' ');
            }
        }

        outBuffer.m_data.insert(fullText);
        outBuffer.m_data.moveCursor(0ULL);

        const size_t totalBytes{ fullText.size() };
        const size_t bitWords{ (totalBytes + 63ULL) / 64ULL };
        outBuffer.m_bold.assign(bitWords, 0ULL);
        outBuffer.m_italic.assign(bitWords, 0ULL);
        outBuffer.m_underline.assign(bitWords, 0ULL);

        appendBgRun(outBuffer, 0U, static_cast<uint32_t>(totalBytes), ACCENT_GREY);
        appendFgRun(outBuffer, 0U, static_cast<uint32_t>(totalBytes), SYNTAX_TYPE_BUILTIN);

        if (!frame.m_functionName.empty())
        {
            const uint32_t fnStart{ 1U };
            const uint32_t fnEnd{ std::min<uint32_t>(
                static_cast<uint32_t>(maxWidth),
                static_cast<uint32_t>(1ULL + frame.m_functionName.size())) };
            if (fnStart < fnEnd)
            {
                appendFgRun(outBuffer, fnStart, fnEnd, SYNTAX_FUNCTION);
                appendFgRun(outBuffer, fnEnd, static_cast<uint32_t>(totalBytes), SYNTAX_TYPE_BUILTIN);
                outBuffer.toggleBoldSpan(fnStart, fnEnd);
            }
        }

        outBuffer.m_isDirty = false;
        outBuffer.m_modified = false;
    }

    void renderCompletionPopupBuffer(
        const CompletionPopupState& state,
        const size_t maxWidth,
        const size_t visibleRows,
        Buffer& outBuffer)
    {
        outBuffer.clear();
        outBuffer.setFilePath("[Completion]");
        outBuffer.m_language = Language::None;

        if (!state.m_active || state.m_result.m_items.empty() || maxWidth == 0ULL || visibleRows == 0ULL)
        {
            outBuffer.m_isDirty = false;
            outBuffer.m_modified = false;
            return;
        }

        const size_t total{ state.m_result.m_items.size() };
        const size_t rowsCap{ std::min(visibleRows, total) };
        const size_t selected{ std::min(state.m_selectedIndex, total - 1UL) };

        size_t start{ std::min(state.m_scrollOffset, total - rowsCap) };
        if (selected < start)
        {
            start = selected;
        }
        else if (selected >= start + rowsCap)
        {
            start = selected + 1ULL - rowsCap;
        }
        const size_t end{ std::min(start + rowsCap, total) };
        const size_t count{ end - start };

        struct StyledSpan
        {
            uint32_t m_begin{ 0U };
            uint32_t m_end{ 0U };
            uint32_t m_fg{ FOREGROUND };
            bool m_bold{ false };
            bool m_italic{ false };
            bool m_underline{ false };
        };

        struct RowBgSpan
        {
            uint32_t m_begin{ 0U };
            uint32_t m_end{ 0U };
            uint32_t m_bg{ ACCENT_GREY };
        };

        std::string fullText;
        fullText.reserve(count * (maxWidth + 1ULL));

        std::vector<StyledSpan> fgSpans;
        fgSpans.reserve(count * 4ULL);

        std::vector<RowBgSpan> bgSpans;
        bgSpans.reserve(count);

        for (size_t rowIdx{ 0ULL }; rowIdx < count; ++rowIdx)
        {
            if (rowIdx > 0ULL)
            {
                fullText.push_back('\n');
            }

            const size_t i{ state.m_growUpward ? (end - 1ULL - rowIdx) : (start + rowIdx) };

            const CompletionItem& item{ state.m_result.m_items[i] };
            const bool isSelected{ i == selected };
            const uint32_t rowBg{ isSelected ? PREVIEW_HIGHLIGHT_BACKGROUND : ACCENT_GREY };
            const KindStyle style{ styleForSymbolKind(item.m_kind) };

            const uint32_t rowStartByte{ static_cast<uint32_t>(fullText.size()) };
            size_t colUsed{ 0ULL };

            auto appendSegment = [&](const std::string_view seg,
                                     const uint32_t fg,
                                     const bool bold = false,
                                     const bool italic = false,
                                     const bool underline = false)
            {
                if (seg.empty() || colUsed >= maxWidth) return;
                const size_t avail{ maxWidth - colUsed };
                const size_t take{ std::min(seg.size(), avail) };
                const uint32_t bStart{ static_cast<uint32_t>(fullText.size()) };
                fullText.append(seg.data(), take);
                const uint32_t bEnd{ static_cast<uint32_t>(fullText.size()) };
                colUsed += take;
                fgSpans.push_back(StyledSpan{ bStart, bEnd, fg, bold, italic, underline });
            };

            appendSegment(" ", style.m_badgeFg, isSelected, false, false);

            const std::string_view badge{ formatCompletionKindBadge(item.m_kind) };
            appendSegment(badge, style.m_badgeFg, isSelected, false, false);
            appendSegment(" ", FOREGROUND, false, false, false);

            const size_t prefixLen{ matchedPrefixBytes(item.m_label, state.m_result.m_prefix) };
            if (prefixLen > 0ULL)
            {
                appendSegment(
                    std::string_view{ item.m_label }.substr(0ULL, prefixLen),
                    style.m_labelFg,
                    true,
                    style.m_labelItalic,
                    true);
            }
            if (prefixLen < item.m_label.size())
            {
                appendSegment(
                    std::string_view{ item.m_label }.substr(prefixLen),
                    style.m_labelFg,
                    isSelected,
                    style.m_labelItalic,
                    false);
            }

            if (!item.m_detail.empty() && (colUsed + 3ULL) < maxWidth)
            {
                appendSegment("  ", MUTED_FOREGROUND, false, false, false);
                const uint32_t detailFg{
                    (item.m_kind == SymbolKind::Function || item.m_kind == SymbolKind::MemberFunction ||
                     item.m_kind == SymbolKind::MemberVariable || item.m_kind == SymbolKind::Parameter)
                        ? SYNTAX_TYPE_BUILTIN
                        : MUTED_FOREGROUND
                };
                appendSegment(item.m_detail, detailFg, false, true, false);
            }

            if (colUsed < maxWidth)
            {
                const size_t padCount{ maxWidth - colUsed };
                const uint32_t bStart{ static_cast<uint32_t>(fullText.size()) };
                fullText.append(padCount, ' ');
                const uint32_t bEnd{ static_cast<uint32_t>(fullText.size()) };
                fgSpans.push_back(StyledSpan{ bStart, bEnd, FOREGROUND, false, false, false });
            }

            const uint32_t rowEndByte{ static_cast<uint32_t>(fullText.size()) };
            bgSpans.push_back(RowBgSpan{ rowStartByte, rowEndByte, rowBg });
        }

        outBuffer.m_data.insert(fullText);
        outBuffer.m_data.moveCursor(0ULL);

        const size_t totalBytes{ fullText.size() };
        const size_t bitWords{ (totalBytes + 63ULL) / 64ULL };
        outBuffer.m_bold.assign(bitWords, 0ULL);
        outBuffer.m_italic.assign(bitWords, 0ULL);
        outBuffer.m_underline.assign(bitWords, 0ULL);

        for (const StyledSpan& sp : fgSpans)
        {
            appendFgRun(outBuffer, sp.m_begin, sp.m_end, sp.m_fg);
            if (sp.m_bold) outBuffer.toggleBoldSpan(sp.m_begin, sp.m_end);
            if (sp.m_italic) outBuffer.toggleItalicSpan(sp.m_begin, sp.m_end);
            if (sp.m_underline) outBuffer.toggleUnderlineSpan(sp.m_begin, sp.m_end);
        }

        for (const RowBgSpan& bg : bgSpans)
        {
            appendBgRun(outBuffer, bg.m_begin, bg.m_end, bg.m_bg);
        }

        outBuffer.m_isDirty = false;
        outBuffer.m_modified = false;
    }

    PopupRect computeCompletionPopupRect(
        const uint32_t anchorX,
        const uint32_t anchorY,
        const uint32_t layoutX,
        const uint32_t layoutY,
        const uint32_t layoutWidth,
        const uint32_t layoutHeight,
        const size_t itemCount,
        const size_t contentWidth,
        const size_t maxVisibleRows) noexcept
    {
        if (itemCount == 0ULL || layoutWidth == 0U || layoutHeight == 0U)
        {
            return PopupRect{};
        }

        const size_t rowCap{ (maxVisibleRows == 0ULL) ? 1ULL : maxVisibleRows };
        const uint32_t desiredHeight{ static_cast<uint32_t>(std::min(itemCount, rowCap)) };
        const uint32_t finalWidth{
            std::min<uint32_t>(
                layoutWidth,
                static_cast<uint32_t>(std::clamp<size_t>(contentWidth, 24ULL, 64ULL))
            )
        };

        const uint32_t layoutBottom{ layoutY + layoutHeight };
        const uint32_t layoutRight{ layoutX + layoutWidth };
        const uint32_t clampedAnchorY{ std::clamp(anchorY, layoutY, layoutBottom - 1U) };

        const uint32_t rowsBelow{ (clampedAnchorY + 1U < layoutBottom) ? (layoutBottom - (clampedAnchorY + 1U)) : 0U };
        const uint32_t rowsAbove{ (clampedAnchorY > layoutY) ? (clampedAnchorY - layoutY) : 0U };

        uint32_t x{ std::max(anchorX, layoutX) };
        uint32_t y{ clampedAnchorY };
        uint32_t height{ 1U };
        bool growUpward{ false };

        if (x + finalWidth <= layoutRight)
        {
            const uint32_t capacityDown{ 1U + rowsBelow };
            const uint32_t capacityUp{ 1U + rowsAbove };

            if (rowsBelow >= rowsAbove)
            {
                height = std::min(desiredHeight, capacityDown);
                y = clampedAnchorY;
                growUpward = false;
            }
            else
            {
                height = std::min(desiredHeight, capacityUp);
                y = clampedAnchorY - (height - 1U);
                growUpward = (height > 1U);
            }
        }
        else
        {
            x = (layoutRight > finalWidth) ? (layoutRight - finalWidth) : layoutX;

            if (rowsBelow >= desiredHeight || (rowsBelow > 0U && rowsBelow >= rowsAbove))
            {
                height = std::min(desiredHeight, rowsBelow);
                y = clampedAnchorY + 1U;
                growUpward = false;
            }
            else if (rowsAbove > 0U)
            {
                height = std::min(desiredHeight, rowsAbove);
                y = clampedAnchorY - height;
                growUpward = (height > 1U);
            }
            else
            {
                height = 1U;
                y = clampedAnchorY;
                growUpward = false;
            }
        }

        return PopupRect{ x, y, finalWidth, height, growUpward };
    }

    void computeCursorLineAndColumn(
        const Buffer& buffer,
        const size_t cursorByteOffset,
        uint32_t& outLine,
        uint32_t& outColumn) noexcept
    {
        constexpr uint32_t kPopupTabStopWidth{ 4U };
        outLine = 0U;
        outColumn = 0U;

        const size_t totalBytes{ buffer.m_data.logicalSize() };
        const size_t limit{ std::min(cursorByteOffset, totalBytes) };

        size_t byteOffset{ 0ULL };
        while (byteOffset < limit)
        {
            size_t nextOffset{ byteOffset };
            const char32_t cp{ buffer.m_data.codepointAt(byteOffset, &nextOffset) };
            const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

            if (cp == U'\n')
            {
                ++outLine;
                outColumn = 0U;
            }
            else if (cp == U'\t')
            {
                outColumn += kPopupTabStopWidth - (outColumn % kPopupTabStopWidth);
            }
            else if (cp != U'\r')
            {
                if (cp < 0x80U)
                {
                    outColumn += 1U;
                }
                else
                {
                    const int32_t w{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) };
                    outColumn += (w > 0) ? static_cast<uint32_t>(w) : 1U;
                }
            }
            byteOffset = step;
        }
    }

    void openCompletionPopup(CompletionPopupState& state, CompletionResult result)
    {
        if (result.m_items.empty())
        {
            dismissCompletionPopup(state);
            return;
        }

        state.m_active = true;
        state.m_result = std::move(result);
        state.m_selectedIndex = 0ULL;
        state.m_scrollOffset = 0ULL;
    }

    void dismissCompletionPopup(CompletionPopupState& state) noexcept
    {
        state.m_active = false;
        state.m_result = CompletionResult{};
        state.m_selectedIndex = 0ULL;
        state.m_scrollOffset = 0ULL;
        state.m_growUpward = false;
    }

    bool moveCompletionSelection(CompletionPopupState& state, const int32_t delta) noexcept
    {
        if (!state.m_active || state.m_result.m_items.empty() || delta == 0)
        {
            return false;
        }

        const int32_t effectiveDelta{ state.m_growUpward ? -delta : delta };

        const size_t count{ state.m_result.m_items.size() };
        const int64_t count64{ static_cast<int64_t>(count) };
        const int64_t cur64{ static_cast<int64_t>(state.m_selectedIndex % count) };
        int64_t next64{ (cur64 + static_cast<int64_t>(effectiveDelta)) % count64 };
        if (next64 < 0LL) next64 += count64;

        state.m_selectedIndex = static_cast<size_t>(next64);

        const size_t visible{ (state.m_maxVisibleRows == 0ULL) ? 1ULL : state.m_maxVisibleRows };
        if (state.m_selectedIndex < state.m_scrollOffset)
        {
            state.m_scrollOffset = state.m_selectedIndex;
        }
        else if (state.m_selectedIndex >= state.m_scrollOffset + visible)
        {
            state.m_scrollOffset = state.m_selectedIndex + 1ULL - visible;
        }

        return true;
    }

    const CompletionItem* selectedCompletionItem(const CompletionPopupState& state) noexcept
    {
        if (!state.m_active || state.m_selectedIndex >= state.m_result.m_items.size())
        {
            return nullptr;
        }
        return &state.m_result.m_items[state.m_selectedIndex];
    }

    bool applyCompletionToBuffer(
        Buffer& buffer,
        size_t& cursorByteOffset,
        CompletionPopupState& state)
    {
        const CompletionItem* item{ selectedCompletionItem(state) };
        if (!item || item->m_insertText.empty())
        {
            return false;
        }

        std::string text{ buffer.m_data.toString() };
        const size_t start{ std::min(state.m_result.m_replaceStart, text.size()) };
        const size_t end{ std::min(std::max(state.m_result.m_replaceEnd, start), text.size()) };

        text.replace(start, end - start, item->m_insertText);
        buffer.replaceText(text);
        buffer.markModified();

        const size_t insertedLen{ item->m_insertText.size() };
        const bool hasParens{
            insertedLen >= 2ULL &&
            item->m_insertText[insertedLen - 2ULL] == '(' &&
            item->m_insertText.back() == ')'
        };

        if (hasParens)
        {
            const size_t openParenOffset{ start + insertedLen - 2ULL };
            const size_t insideCursor{ openParenOffset + 1ULL };

            cursorByteOffset = insideCursor;
            buffer.m_data.moveCursor(insideCursor);

            const std::string fnName{ item->m_insertText.substr(0ULL, insertedLen - 2ULL) };
            const std::string params{
                !item->m_ghostText.empty()
                    ? item->m_ghostText
                    : ((item->m_detail.find('(') != std::string::npos)
                           ? extractFunctionParameterGhostText(item->m_detail)
                           : std::string{})
            };

            state.m_parameterHints.pushOrReplace(ParameterHintFrame{
                fnName.empty() ? item->m_label : fnName,
                params,
                &buffer,
                openParenOffset
            });
        }
        else
        {
            const size_t endCursor{ start + insertedLen };
            cursorByteOffset = endCursor;
            buffer.m_data.moveCursor(endCursor);
        }

        state.m_parameterHints.syncWithBufferAndCursor(buffer, cursorByteOffset);
        return true;
    }
}