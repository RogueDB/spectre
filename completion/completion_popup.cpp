#include "completion/completion_popup.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "document/appearance.h"

namespace rogue
{
    CompletionKindStyle styleForCompletionKind(const SymbolKind kind) noexcept
    {
        switch(kind)
        {
        case SymbolKind::Function:
        case SymbolKind::MemberFunction:
                return CompletionKindStyle{ SYNTAX_STORAGE, SYNTAX_FUNCTION, false };
        case SymbolKind::MemberVariable:
                return CompletionKindStyle{ SYNTAX_DIRECTIVE, SYNTAX_MEMBER, false };

        case SymbolKind::Parameter:
                return CompletionKindStyle{ SYNTAX_STORAGE, SYNTAX_PARAMETER, true };
        case SymbolKind::LocalVariable:
                return CompletionKindStyle{ MUTED_FOREGROUND, FOREGROUND, false };

        case SymbolKind::ClassOrStruct:
                return CompletionKindStyle{ SYNTAX_KEYWORD, SYNTAX_TYPE, false };
        case SymbolKind::Namespace:
                return CompletionKindStyle{ SYNTAX_STORAGE, SYNTAX_NAMESPACE, false };

        case SymbolKind::EnumConstant:
                return CompletionKindStyle{ SYNTAX_DIRECTIVE, SYNTAX_CONSTANT, false };
        case SymbolKind::Unknown:
        default:
                return CompletionKindStyle{ MUTED_FOREGROUND, FOREGROUND, false };
        }
    }

    bool compareParamHintFrameLess(const ParameterHintFrame& a, const ParameterHintFrame& b) noexcept
    {
        return a.m_parenBegin < b.m_parenBegin;
    }

    size_t countMatchedPrefixBytes(const std::string_view label, const std::string_view prefix) noexcept
    {
        const size_t limit{ std::min(label.size(), prefix.size()) };
        size_t matched{ 0ULL };
        while(matched < limit && std::tolower(static_cast<unsigned char>(label[matched])) == std::tolower(static_cast<unsigned char>(prefix[matched])))
        {
            ++matched;
        }

        return matched;
    }

    bool matchesFunctionCallAtGapOffset(
        const GapBuffer& data,
        const size_t openParenOffset,
        const std::string_view fnName) noexcept
    {
        const size_t totalBytes{ data.logicalSize() };
        if(openParenOffset >= totalBytes || data[openParenOffset] != '(') return false;

        if(fnName.empty()) return true;

        if(openParenOffset < fnName.size()) return false;

        const size_t nameStart{ openParenOffset - fnName.size() };
        for(size_t i{ 0ULL }; i < fnName.size(); ++i)
        {
            if(data[nameStart + i] != fnName[i]) return false;
        }

        return true;
    }

    size_t findMatchingCloseParenInGap(const GapBuffer& data, const size_t openParenOffset) noexcept
    {
        const size_t totalBytes{ data.logicalSize() };
        if(openParenOffset >= totalBytes || data[openParenOffset] != '(') return SIZE_MAX;

        int32_t depth{ 1 };
        for(size_t i{ openParenOffset + 1ULL }; i < totalBytes; ++i)
        {
            const char ch{ data[i] };

            if(ch == '/' && (i + 1ULL) < totalBytes && data[i + 1ULL] == '/')
            {
                i += 2ULL;
                while(i < totalBytes && data[i] != '\n') ++i;
                continue;
            }

            if(ch == '/' && (i + 1ULL) < totalBytes && data[i + 1ULL] == '*')
            {
                i += 2ULL;
                while((i + 1ULL) < totalBytes && !(data[i] == '*' && data[i + 1ULL] == '/')) ++i;
                if((i + 1ULL) < totalBytes) ++i;

                continue;
            }

            if(ch == '"' || ch == '\'' || ch == '`')
            {
                size_t closeQuote{ SIZE_MAX };
                for(size_t j{ i + 1ULL }; j < totalBytes; ++j)
                {
                    const char c{ data[j] };
                    if(c == '\n' || c == '\r') break;

                    if(c == '\\')
                    { ++j; continue; }

                    if(c == ch)
                    { closeQuote = j; break; }
                }
                if(closeQuote != SIZE_MAX)
                {
                    i = closeQuote;
                    continue;
                }
            }

            if(ch == '(') ++depth;
            else if(ch == ')' && --depth == 0) return i;
        }
        return SIZE_MAX;
    }

    std::vector<std::string> wrapParameterHintLines(const ParameterHintFrame& frame, const size_t maxContentCols)
    {
        if(maxContentCols == 0ULL) return {};

        std::string full{};
        full.reserve(frame.m_functionName.size() + frame.m_parameters.size() + 2ULL);
        full.append(frame.m_functionName);
        full.push_back('(');

        full.append(frame.m_parameters);
        full.push_back(')');

        if(full.size() <= maxContentCols)
        {
            return { std::move(full) };
        }

        std::vector<std::string> lines{};
        lines.reserve(kMaxParamHintRows);
        std::string_view rem{ full };

        while(!rem.empty() && lines.size() < kMaxParamHintRows)
        {
            if(rem.size() <= maxContentCols)
            {
                lines.emplace_back(rem);
                break;
            }

            if((lines.size() + 1ULL) == kMaxParamHintRows)
            {
                std::string last{ rem.substr(0ULL, maxContentCols) };
                if(maxContentCols >= 3ULL) last.replace(maxContentCols - 3ULL, 3ULL, "...");

                lines.push_back(std::move(last));
                break;
            }

            const std::string_view win{ rem.substr(0ULL, maxContentCols) };
            size_t splitLen{ maxContentCols };
            if(const size_t commaPos{ win.rfind(", ") }; commaPos != std::string_view::npos)
            {
                splitLen = commaPos + 1ULL;
            }
            else if(const size_t spPos{ win.rfind(' ') }; spPos != std::string_view::npos && spPos > 0ULL)
            {
                splitLen = spPos;
            }

            lines.emplace_back(rem.substr(0ULL, splitLen));
            rem.remove_prefix(splitLen);
            while(!rem.empty() && rem.front() == ' ') rem.remove_prefix(1ULL);
        }
        return lines;
    }

    void ParameterHintStack::clear() noexcept
    {
        m_frames.clear();
    }

    void ParameterHintStack::pushOrReplace(ParameterHintFrame frame)
    {
        if(frame.m_bufferId == kInvalidId || frame.m_parenBegin == SIZE_MAX) return;

        size_t writeIdx{ 0ULL };
        for(size_t readIdx{ 0ULL }; readIdx < m_frames.size(); ++readIdx)
        {
            if(m_frames[readIdx].m_bufferId == frame.m_bufferId && m_frames[readIdx].m_parenBegin != frame.m_parenBegin)
            {
                if(writeIdx != readIdx) m_frames[writeIdx] = std::move(m_frames[readIdx]);

                ++writeIdx;
            }
        }
        m_frames.resize(writeIdx);

        m_frames.push_back(std::move(frame));
        std::sort(m_frames.begin(), m_frames.end(), &compareParamHintFrameLess);
    }

    void ParameterHintStack::syncWithBufferAndCursor(
        const BufferId bufferId,
        const GapBuffer& data,
        const size_t cursorByteOffset) noexcept
    {
        if(m_frames.empty()) return;

        const size_t totalBytes{ data.logicalSize() };

        size_t writeIdx{ 0ULL };
        for(size_t readIdx{ 0ULL }; readIdx < m_frames.size(); ++readIdx)
        {
            ParameterHintFrame& frame{ m_frames[readIdx] };
            if(frame.m_bufferId != bufferId) continue;

            // Build candidate '(' offsets: exact anchor first, then +/- 64 byte window
            std::vector<size_t> candidates{};
            candidates.push_back(frame.m_parenBegin);

            constexpr size_t kSearchRadius{ 64ULL };
            const size_t lo{ (frame.m_parenBegin > kSearchRadius) ? (frame.m_parenBegin - kSearchRadius) : 0ULL };
            const size_t hi{ std::min(totalBytes, frame.m_parenBegin + kSearchRadius) };
            for(size_t cand{ lo }; cand < hi; ++cand)
            {
                if(cand != frame.m_parenBegin) candidates.push_back(cand);
            }

            bool keepFrame{ false };
            for (const size_t cand : candidates)
            {
                if(!matchesFunctionCallAtGapOffset(data, cand, frame.m_functionName)) continue;

                const size_t closeParen{ findMatchingCloseParenInGap(data, cand) };
                if(closeParen != SIZE_MAX && cursorByteOffset > cand && cursorByteOffset <= closeParen)
                {
                    frame.m_parenBegin = cand;
                    keepFrame = true;
                    break;
                }

                if(cand == frame.m_parenBegin) break;
            }

            if(keepFrame)
            {
                if(writeIdx != readIdx) m_frames[writeIdx] = std::move(frame);

                ++writeIdx;
            }
        }
        m_frames.resize(writeIdx);
    }

    bool shouldAutoTriggerCompletion(const char32_t insertedChar, const std::string_view tailBeforeCursor) noexcept
    {
        const size_t len{ tailBeforeCursor.size() };
        if(insertedChar == U'.')
        {
            return !(len >= 2ULL && tailBeforeCursor[len - 1ULL] == '.' && tailBeforeCursor[len - 2ULL] == '.');
        }

        if(insertedChar == U'>')
        {
            return len >= 2ULL && tailBeforeCursor[len - 1ULL] == '>' && tailBeforeCursor[len - 2ULL] == '-';
        }

        if(insertedChar == U':')
        {
            return len >= 2ULL && tailBeforeCursor[len - 1ULL] == ':' && tailBeforeCursor[len - 2ULL] == ':';
        }

        if(insertedChar < 128U)
        {
            const unsigned char u{ static_cast<unsigned char>(insertedChar) };
            return std::isalnum(u) != 0 || insertedChar == U'_';
        }

        return false;
    }

    bool isCompletionDismissChar(const char32_t ch) noexcept
    {
        switch(ch)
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
        if(itemCount == 0ULL || layoutWidth == 0U || layoutHeight == 0U) return PopupRect{};

        const size_t rowCap{ (maxVisibleRows == 0ULL) ? 1ULL : maxVisibleRows };
        const uint32_t desiredHeight{ static_cast<uint32_t>(std::min(itemCount, rowCap)) };
        const uint32_t finalWidth{
            std::min<uint32_t>(layoutWidth, static_cast<uint32_t>(std::clamp<size_t>(contentWidth, 24ULL, 64ULL)))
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

        if((x + finalWidth) <= layoutRight)
        {
            if(rowsBelow >= rowsAbove)
            {
                height = std::min(desiredHeight, 1U + rowsBelow);
                y = clampedAnchorY;
            }
            else
            {
                height = std::min(desiredHeight, 1U + rowsAbove);
                y = clampedAnchorY - (height - 1U);
                growUpward = (height > 1U);
            }
        }
        else
        {
            x = (layoutRight > finalWidth) ? (layoutRight - finalWidth) : layoutX;
            if(rowsBelow >= desiredHeight || (rowsBelow > 0U && rowsBelow >= rowsAbove))
            {
                height = std::min(desiredHeight, rowsBelow);
                y = clampedAnchorY + 1U;
            }
            else if(rowsAbove > 0U)
            {
                height = std::min(desiredHeight, rowsAbove);
                y = clampedAnchorY - height;
                growUpward = (height > 1U);
            }
        }

        return PopupRect{ x, y, finalWidth, height, growUpward };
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
        outBuffer.m_modified = false;

        if(!state.m_active || state.m_result.m_items.empty() || maxWidth == 0ULL || visibleRows == 0ULL)
        {
            return;
        }

        const size_t total{ state.m_result.m_items.size() };
        const size_t rowsCap{ std::min(visibleRows, total) };
        const size_t selected{ std::min(state.m_selectedIndex, total - 1UL) };

        size_t start{ std::min(state.m_scrollOffset, total - rowsCap) };
        if(selected < start) start = selected;
        else if(selected >= (start + rowsCap)) start = (selected + 1ULL) - rowsCap;

        const size_t end{ std::min(start + rowsCap, total) };
        const size_t count{ end - start };

        struct SegmentSpec
        {
            std::string_view m_text{};
            uint32_t m_fg{ FOREGROUND };
            bool m_bold{ false };
            bool m_italic{ false };

            bool m_underline{ false };
        };

        struct StyledByteRun
        {
            uint32_t m_begin{ 0U };
            uint32_t m_end{ 0U };
            uint32_t m_fg{ FOREGROUND };
            bool m_bold{ false };

            bool m_italic{ false };
            bool m_underline{ false };
        };

        std::string fullText{};
        fullText.reserve(count * (maxWidth + 1ULL));
        std::vector<StyledByteRun> fgRuns{};
        std::vector<std::pair<uint32_t, uint32_t>> bgRuns{};

        for(size_t rowIdx{ 0ULL }; rowIdx < count; ++rowIdx)
        {
            if(rowIdx > 0ULL) fullText.push_back('\n');

            const size_t i{ state.m_growUpward ? (end - 1ULL - rowIdx) : (start + rowIdx) };
            const CompletionItem& item{ state.m_result.m_items[i] };
            const bool isSelected{ i == selected };
            const uint32_t rowBg{ isSelected ? PREVIEW_HIGHLIGHT_BACKGROUND : ACCENT_GREY };

            const CompletionKindStyle style{ styleForCompletionKind(item.m_kind) };

            const uint32_t rowStartByte{ static_cast<uint32_t>(fullText.size()) };
            const size_t prefixLen{ countMatchedPrefixBytes(item.m_label, state.m_result.m_prefix) };
            const uint32_t detailFg{
                (item.m_kind == SymbolKind::Function || item.m_kind == SymbolKind::MemberFunction ||
                 item.m_kind == SymbolKind::MemberVariable || item.m_kind == SymbolKind::Parameter)
                    ? SYNTAX_TYPE_BUILTIN
                    : MUTED_FOREGROUND
            };

            const std::array<SegmentSpec, 7> segments{{
                { " ", style.m_badgeFg, isSelected, false, false },
                { formatCompletionKindBadge(item.m_kind), style.m_badgeFg, isSelected, false, false },
                { " ", FOREGROUND, false, false, false },
                { std::string_view{ item.m_label }.substr(0ULL, prefixLen), style.m_labelFg, true, style.m_labelItalic, true },
                { std::string_view{ item.m_label }.substr(prefixLen), style.m_labelFg, isSelected, style.m_labelItalic, false },
                { item.m_detail.empty() ? std::string_view{} : std::string_view{ "  " }, MUTED_FOREGROUND, false, false, false },
                { item.m_detail, detailFg, false, true, false }
            }};

            size_t colUsed{ 0ULL };
            for (const SegmentSpec& seg : segments)
            {
                if(seg.m_text.empty() || colUsed >= maxWidth) continue;

                const size_t take{ std::min(seg.m_text.size(), maxWidth - colUsed) };
                const uint32_t bStart{ static_cast<uint32_t>(fullText.size()) };
                fullText.append(seg.m_text.data(), take);
                const uint32_t bEnd{ static_cast<uint32_t>(fullText.size()) };

                colUsed += take;
                fgRuns.push_back(StyledByteRun{ bStart, bEnd, seg.m_fg, seg.m_bold, seg.m_italic, seg.m_underline });
            }

            if(colUsed < maxWidth)
            {
                const uint32_t bStart{ static_cast<uint32_t>(fullText.size()) };
                fullText.append(maxWidth - colUsed, ' ');
                const uint32_t bEnd{ static_cast<uint32_t>(fullText.size()) };
                fgRuns.push_back(StyledByteRun{ bStart, bEnd, FOREGROUND, false, false, false });
            }

            bgRuns.emplace_back(rowStartByte, rowBg);
        }

        outBuffer.m_data.insert(fullText);
        outBuffer.m_data.moveCursor(0ULL);

        const size_t bitWords{ (fullText.size() + 63ULL) / 64ULL };
        outBuffer.m_bold.assign(bitWords, 0ULL);
        outBuffer.m_italic.assign(bitWords, 0ULL);
        outBuffer.m_underline.assign(bitWords, 0ULL);

        for (const StyledByteRun& run : fgRuns)
        {
            if(outBuffer.m_foreground.empty() || outBuffer.m_foreground.back() != run.m_fg)
            {
                outBuffer.m_foregroundOffset.push_back(run.m_begin);
                outBuffer.m_foreground.push_back(run.m_fg);
            }

            for(uint32_t b{ run.m_begin }; b < run.m_end; ++b)
            {
                const size_t word{ static_cast<size_t>(b) >> 6ULL };
                const uint64_t mask{ 1ULL << (b & 63U) };
                if(run.m_bold) outBuffer.m_bold[word] |= mask;

                if(run.m_italic) outBuffer.m_italic[word] |= mask;

                if(run.m_underline) outBuffer.m_underline[word] |= mask;
            }
        }

        for (const auto& [startByte, bgColor] : bgRuns)
        {
            if(outBuffer.m_background.empty() || outBuffer.m_background.back() != bgColor)
            {
                outBuffer.m_backgroundOffset.push_back(startByte);
                outBuffer.m_background.push_back(bgColor);
            }
        }
        outBuffer.m_modified = false;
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
        if(layoutWidth < 4U || layoutHeight == 0U || (frame.m_functionName.empty() && frame.m_parameters.empty()))
        {
            return PopupRect{};
        }

        const size_t maxBoxWidth{ std::min<size_t>(layoutWidth, kMaxParamHintWidth) };
        const size_t maxInnerCols{ (maxBoxWidth > 2ULL) ? (maxBoxWidth - 2ULL) : 1ULL };
        const std::vector<std::string> lines{ wrapParameterHintLines(frame, maxInnerCols) };
        if(lines.empty()) return PopupRect{};

        size_t longestLine{ 0ULL };
        for (const std::string& l : lines) longestLine = std::max(longestLine, l.size());

        const uint32_t finalWidth{ std::min<uint32_t>(layoutWidth, static_cast<uint32_t>(longestLine + 2ULL)) };
        const uint32_t desiredHeight{ static_cast<uint32_t>(lines.size()) };
        const uint32_t layoutBottom{ layoutY + layoutHeight };
        const uint32_t layoutRight{ layoutX + layoutWidth };

        const uint32_t clampedAnchorY{ std::clamp(anchorY, layoutY, layoutBottom - 1U) };
        const uint32_t rowsBelow{ (clampedAnchorY + 1U < layoutBottom) ? (layoutBottom - (clampedAnchorY + 1U)) : 0U };
        const uint32_t rowsAbove{ (clampedAnchorY > layoutY) ? (clampedAnchorY - layoutY) : 0U };

        uint32_t x{ std::max(anchorX, layoutX) };
        uint32_t y{ clampedAnchorY };
        uint32_t height{ 1U };

        if(desiredHeight > 1U || (x + finalWidth) > layoutRight)
        {
            const uint32_t maxStartX{ (layoutRight > finalWidth) ? (layoutRight - finalWidth) : layoutX };
            x = std::min(x, maxStartX);
            if(rowsBelow >= desiredHeight || (rowsBelow > 0U && rowsBelow >= rowsAbove))
            {
                height = std::min(desiredHeight, rowsBelow);
                y = clampedAnchorY + 1U;
            }
            else if(rowsAbove > 0U)
            {
                height = std::min(desiredHeight, rowsAbove);
                y = clampedAnchorY - height;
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
        outBuffer.m_modified = false;

        if(maxWidth < 2ULL || maxRows == 0ULL || (frame.m_functionName.empty() && frame.m_parameters.empty()))
        {
            return;
        }

        const size_t innerCols{ maxWidth - 2ULL };
        const std::vector<std::string> lines{ wrapParameterHintLines(frame, innerCols) };
        const size_t rowCount{ std::min(lines.size(), maxRows) };
        if(rowCount == 0ULL) return;

        std::string fullText{};
        fullText.reserve(rowCount * (maxWidth + 1ULL));
        for(size_t r{ 0ULL }; r < rowCount; ++r)
        {
            if(r > 0ULL) fullText.push_back('\n');

            fullText.push_back(' ');
            const size_t take{ std::min(lines[r].size(), innerCols) };
            fullText.append(lines[r].data(), take);
            if((1ULL + take) < maxWidth) fullText.append(maxWidth - (1ULL + take), ' ');
        }

        outBuffer.m_data.insert(fullText);
        outBuffer.m_data.moveCursor(0ULL);

        const size_t totalBytes{ fullText.size() };
        const size_t bitWords{ (totalBytes + 63ULL) / 64ULL };
        outBuffer.m_bold.assign(bitWords, 0ULL);
        outBuffer.m_italic.assign(bitWords, 0ULL);

        outBuffer.m_underline.assign(bitWords, 0ULL);

        outBuffer.m_backgroundOffset.push_back(0U);
        outBuffer.m_background.push_back(ACCENT_GREY);

        outBuffer.m_foregroundOffset.push_back(0U);
        outBuffer.m_foreground.push_back(SYNTAX_TYPE_BUILTIN);

        if(!frame.m_functionName.empty())
        {
            const uint32_t fnEnd{ std::min<uint32_t>(static_cast<uint32_t>(maxWidth), static_cast<uint32_t>(1ULL + frame.m_functionName.size())) };
            if(fnEnd > 1U)
            {
                outBuffer.m_foregroundOffset.push_back(1U);
                outBuffer.m_foreground.push_back(SYNTAX_FUNCTION);
                if(fnEnd < totalBytes)
                {
                    outBuffer.m_foregroundOffset.push_back(fnEnd);
                    outBuffer.m_foreground.push_back(SYNTAX_TYPE_BUILTIN);
                }

                outBuffer.toggleBoldSpan(1U, fnEnd);
            }
        }

        outBuffer.m_modified = false;
    }

    void openCompletionPopup(CompletionPopupState& state, CompletionResult result)
    {
        if(result.m_items.empty())
        {
            state.m_active = false;
            state.m_result = CompletionResult{};
            state.m_selectedIndex = 0ULL;
            state.m_scrollOffset = 0ULL;

            state.m_growUpward = false;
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
        if(!state.m_active || state.m_result.m_items.empty() || delta == 0) return false;

        const int32_t effectiveDelta{ state.m_growUpward ? -delta : delta };
        const int64_t count64{ static_cast<int64_t>(state.m_result.m_items.size()) };
        const int64_t cur64{ static_cast<int64_t>(state.m_selectedIndex) % count64 };
        int64_t next64{ (cur64 + static_cast<int64_t>(effectiveDelta)) % count64 };

        if(next64 < 0LL) next64 += count64;

        state.m_selectedIndex = static_cast<size_t>(next64);
        const size_t visible{ (state.m_maxVisibleRows == 0ULL) ? 1ULL : state.m_maxVisibleRows };
        if(state.m_selectedIndex < state.m_scrollOffset)
        {
            state.m_scrollOffset = state.m_selectedIndex;
        }
        else if(state.m_selectedIndex >= (state.m_scrollOffset + visible))
        {
            state.m_scrollOffset = (state.m_selectedIndex + 1ULL) - visible;
        }

        return true;
    }

    const CompletionItem* selectedCompletionItem(const CompletionPopupState& state) noexcept
    {
        if(!state.m_active || state.m_selectedIndex >= state.m_result.m_items.size())
        {
            return nullptr;
        }

        return &state.m_result.m_items[state.m_selectedIndex];
    }

    bool applyCompletionToBuffer(
        Buffer& buffer,
        size_t& cursorByteOffset,
        CompletionPopupState& state,
        UndoSpanDelta* outUndoDelta)
    {
        if(!state.m_active || state.m_selectedIndex >= state.m_result.m_items.size())
        {
            return false;
        }

        const CompletionItem& item{ state.m_result.m_items[state.m_selectedIndex] };
        if(item.m_insertText.empty()) return false;

        const size_t totalBytes{ buffer.m_data.logicalSize() };
        const size_t start{ std::min(state.m_result.m_replaceStart, totalBytes) };
        const size_t end{ std::min(std::max(state.m_result.m_replaceEnd, start), totalBytes) };
        const size_t oldLen{ end - start };

        if(outUndoDelta)
        {
            outUndoDelta->m_offset = start;
            outUndoDelta->m_erasedText.clear();
            outUndoDelta->m_erasedText.reserve(oldLen);
            for(size_t i{ start }; i < end; ++i)
            {
                outUndoDelta->m_erasedText.push_back(buffer.m_data[i]);
            }

            outUndoDelta->m_insertedText = item.m_insertText;
        }

        const uint32_t editLine{ buffer.lineNumberAtOffset(start) };
        const bool atLineStart{ start == 0ULL || buffer.m_data[start - 1ULL] == '\n' };

        if(oldLen > 0ULL) (void)buffer.m_data.deleteBytes(start, end);

        buffer.m_data.moveCursor(start);
        buffer.m_data.insert(item.m_insertText);
        buffer.recordEdit(start, oldLen, item.m_insertText.size(), editLine, atLineStart, 0U, 0U);

        const size_t insertedLen{ item.m_insertText.size() };
        const bool hasParens{
            insertedLen >= 2ULL &&
            item.m_insertText[insertedLen - 2ULL] == '(' &&
            item.m_insertText.back() == ')'
        };

        if(hasParens)
        {
            const size_t openParenOffset{ start + insertedLen - 2ULL };
            cursorByteOffset = openParenOffset + 1ULL;
            buffer.m_data.moveCursor(cursorByteOffset);

            const std::string fnName{ item.m_insertText.substr(0ULL, insertedLen - 2ULL) };
            std::string params{ item.m_ghostText };
            if(params.empty() && item.m_detail.find('(') != std::string::npos)
            {
                params = extractFunctionParameterGhostText(item.m_detail);
            }

            state.m_parameterHints.pushOrReplace(ParameterHintFrame{ fnName.empty() ? item.m_label : fnName, std::move(params), buffer.m_id, openParenOffset });
        }
        else
        {
            cursorByteOffset = start + insertedLen;
            buffer.m_data.moveCursor(cursorByteOffset);
        }

        state.m_parameterHints.syncWithBufferAndCursor(buffer.m_id, buffer.m_data, cursorByteOffset);
        return true;
    }
}