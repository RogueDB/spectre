#include "editing/motion.h"

#include <algorithm>
#include <utf8proc.h>

namespace rogue
{
    TokenCharClass classifyTokenCodepoint(const char32_t cp) noexcept
    {
        if(cp == U' ' || cp == U'\t' || cp == U'\n' || cp == U'\r')
        {
            return TokenCharClass::Whitespace;
        }

        if((cp >= U'a' && cp <= U'z') || (cp >= U'A' && cp <= U'Z') || (cp >= U'0' && cp <= U'9') || cp == U'_')
        {
            return TokenCharClass::Word;
        }

        return TokenCharClass::Punctuation;
    }

    bool isHorizontalSpaceByte(const char ch) noexcept
    {
        return ch == ' ' || ch == '\t';
    }

    bool isBlankLineByte(const char ch) noexcept
    {
        return ch == ' ' || ch == '\t' || ch == '\r';
    }

    bool isWordByte(const char ch) noexcept
    {
        const unsigned char u{ static_cast<unsigned char>(ch) };
        return (u >= 'a' && u <= 'z') ||
               (u >= 'A' && u <= 'Z') ||
               (u >= '0' && u <= '9') ||
               u == '_' || u >= 0x80U;
    }

    uint32_t tabAwareGlyphWidth(const char32_t cp, const uint32_t currentColumn) noexcept
    {
        constexpr uint32_t kTabWidth{ 4U };
        if(cp == U'\t')
        {
            return kTabWidth - (currentColumn % kTabWidth);
        }

        if(cp < 0x80U)
        {
            return 1U;
        }

        const int32_t w{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) };
        return (w > 0) ? static_cast<uint32_t>(w) : 1U;
    }

    size_t findLineStartByte(const GapBuffer& data, const size_t offset) noexcept
    {
        size_t pos{ std::min(offset, data.logicalSize()) };
        while(pos > 0ULL && data[pos - 1ULL] != '\n')
        {
            --pos;
        }

        return pos;
    }

    size_t findLineEndByte(const GapBuffer& data, const size_t offset) noexcept
    {
        const size_t total{ data.logicalSize() };
        size_t pos{ std::min(offset, total) };
        while(pos < total && data[pos] != '\n')
        {
            ++pos;
        }

        return pos;
    }

    uint32_t computeVisualColumn(const GapBuffer& data, const size_t cursorByteOffset) noexcept
    {
        if(cursorByteOffset == 0ULL) return 0U;

        const size_t clamped{ std::min(cursorByteOffset, data.logicalSize()) };
        size_t idx{ clamped };
        while(idx > 0ULL && data[idx - 1ULL] != '\n')
        {
            --idx;
        }

        uint32_t col{ 0U };
        while(idx < clamped)
        {
            size_t nextIdx{ idx };
            const char32_t cp{ data.codepointAt(idx, &nextIdx) };
            col += tabAwareGlyphWidth(cp, col);
            idx = (nextIdx > idx) ? nextIdx : (idx + 1ULL);
        }
        return col;
    }

    size_t offsetForPreferredColumn(
        const GapBuffer& data,
        const size_t lineStartOffset,
        const uint32_t preferredColumn) noexcept
    {
        const size_t total{ data.logicalSize() };
        size_t idx{ std::min(lineStartOffset, total) };
        uint32_t col{ 0U };

        while(idx < total && data[idx] != '\n' && col < preferredColumn)
        {
            size_t nextIdx{ idx };
            const char32_t cp{ data.codepointAt(idx, &nextIdx) };
            col += tabAwareGlyphWidth(cp, col);
            idx = (nextIdx > idx) ? nextIdx : (idx + 1ULL);
        }
        return idx;
    }

    size_t motionLeft(const GapBuffer& data, size_t offset, const uint32_t count) noexcept
    {
        offset = std::min(offset, data.logicalSize());
        const uint32_t steps{ std::max(1U, count) };
        for(uint32_t i{ 0U }; i < steps; ++i)
        {
            if(offset == 0ULL || data[offset - 1ULL] == '\n') break;

            offset = data.prevCodepointOffset(offset);
        }
        return offset;
    }

    size_t motionRight(const GapBuffer& data, size_t offset, const uint32_t count) noexcept
    {
        const size_t total{ data.logicalSize() };
        offset = std::min(offset, total);
        const uint32_t steps{ std::max(1U, count) };
        for(uint32_t i{ 0U }; i < steps; ++i)
        {
            if(offset >= total || data[offset] == '\n') break;

            offset = data.nextCodepointOffset(offset);
        }
        return offset;
    }

    size_t motionUp(const GapBuffer& data, size_t offset, const uint32_t preferredCol, const uint32_t count) noexcept
    {
        offset = std::min(offset, data.logicalSize());
        const uint32_t steps{ std::max(1U, count) };

        for(uint32_t i{ 0U }; i < steps; ++i)
        {
            while(offset > 0ULL && data[offset - 1ULL] != '\n') --offset;
            if(offset == 0ULL) break;

            --offset;
            while(offset > 0ULL && data[offset - 1ULL] != '\n') --offset;
        }
        return offsetForPreferredColumn(data, offset, preferredCol);
    }

    size_t motionDown(const GapBuffer& data, size_t offset, const uint32_t preferredCol, const uint32_t count) noexcept
    {
        const size_t total{ data.logicalSize() };
        offset = std::min(offset, total);
        const uint32_t steps{ std::max(1U, count) };

        for(uint32_t i{ 0U }; i < steps; ++i)
        {
            while(offset < total && data[offset] != '\n') ++offset;
            if(offset < total) ++offset;
            else break;
        }
        while(offset > 0ULL && data[offset - 1ULL] != '\n')
        {
            --offset;
        }

        return offsetForPreferredColumn(data, offset, preferredCol);
    }

    size_t motionWordStartNext(const GapBuffer& data, size_t offset, const uint32_t count) noexcept
    {
        const size_t total{ data.logicalSize() };
        if(total == 0ULL) return 0ULL;

        offset = std::min(offset, total);
        const uint32_t steps{ std::max(1U, count) };

        for(uint32_t i{ 0U }; i < steps && offset < total; ++i)
        {
            size_t nextOff{ offset };
            const TokenCharClass initCls{ classifyTokenCodepoint(data.codepointAt(offset, &nextOff)) };
            if(initCls != TokenCharClass::Whitespace)
            {
                while(offset < total)
                {
                    size_t next{ offset };
                    if(classifyTokenCodepoint(data.codepointAt(offset, &next)) != initCls) break;

                    offset = (next > offset) ? next : (offset + 1ULL);
                }
            }

            while(offset < total)
            {
                size_t next{ offset };
                if(classifyTokenCodepoint(data.codepointAt(offset, &next)) != TokenCharClass::Whitespace) break;

                offset = (next > offset) ? next : (offset + 1ULL);
            }
        }
        return offset;
    }

    size_t motionWordEndNext(const GapBuffer& data, size_t offset, const uint32_t count) noexcept
    {
        const size_t total{ data.logicalSize() };
        if(total == 0ULL) return 0ULL;

        offset = std::min(offset, total);
        const uint32_t steps{ std::max(1U, count) };

        for(uint32_t i{ 0U }; i < steps; ++i)
        {
            const size_t firstStep{ data.nextCodepointOffset(offset) };
            if(firstStep >= total)
            {
                return data.prevCodepointOffset(total);
            }

            offset = firstStep;

            while(offset < total)
            {
                size_t next{ offset };
                if(classifyTokenCodepoint(data.codepointAt(offset, &next)) != TokenCharClass::Whitespace) break;

                offset = (next > offset) ? next : (offset + 1ULL);
            }
            if(offset >= total)
            {
                return data.prevCodepointOffset(total);
            }

            size_t nextAfter{ offset };
            const TokenCharClass targetCls{ classifyTokenCodepoint(data.codepointAt(offset, &nextAfter)) };
            while(nextAfter < total)
            {
                size_t afterNext{ nextAfter };
                if(classifyTokenCodepoint(data.codepointAt(nextAfter, &afterNext)) != targetCls) break;

                offset = nextAfter;
                nextAfter = (afterNext > nextAfter) ? afterNext : (nextAfter + 1ULL);
            }
        }
        return offset;
    }

    size_t motionWordStartPrev(const GapBuffer& data, size_t offset, const uint32_t count) noexcept
    {
        if(offset == 0ULL) return 0ULL;

        offset = std::min(offset, data.logicalSize());
        const uint32_t steps{ std::max(1U, count) };

        for(uint32_t i{ 0U }; i < steps && offset > 0ULL; ++i)
        {
            offset = data.prevCodepointOffset(offset);
            while(offset > 0ULL && classifyTokenCodepoint(data.codepointAt(offset)) == TokenCharClass::Whitespace)
            {
                offset = data.prevCodepointOffset(offset);
            }

            const TokenCharClass targetCls{ classifyTokenCodepoint(data.codepointAt(offset)) };
            while(offset > 0ULL)
            {
                const size_t prev{ data.prevCodepointOffset(offset) };
                if(classifyTokenCodepoint(data.codepointAt(prev)) != targetCls) break;

                offset = prev;
            }
        }
        return offset;
    }

    size_t motionWordEndPrev(const GapBuffer& data, size_t offset, const uint32_t count) noexcept
    {
        if(offset == 0ULL) return 0ULL;

        offset = std::min(offset, data.logicalSize());
        const uint32_t steps{ std::max(1U, count) };

        for(uint32_t i{ 0U }; i < steps && offset > 0ULL; ++i)
        {
            const TokenCharClass initCls{ classifyTokenCodepoint(data.codepointAt(offset)) };
            if(initCls != TokenCharClass::Whitespace)
            {
                while(offset > 0ULL && classifyTokenCodepoint(data.codepointAt(offset)) == initCls)
                {
                    offset = data.prevCodepointOffset(offset);
                }
            }

            while(offset > 0ULL && classifyTokenCodepoint(data.codepointAt(offset)) == TokenCharClass::Whitespace)
            {
                offset = data.prevCodepointOffset(offset);
            }
        }
        return offset;
    }

    size_t motionBlockMatch(const GapBuffer& data, const size_t offset) noexcept
    {
        const size_t total{ data.logicalSize() };
        if(offset >= total) return offset;

        const char current{ data[offset] };
        char openDelim{ current };
        char closeDelim{ '\0' };
        bool forward{ true };

        if(current == '{')
        { closeDelim = '}'; forward = true; }
        else if(current == '(')
        { closeDelim = ')'; forward = true; }
        else if(current == '[')
        { closeDelim = ']'; forward = true; }
        else if(current == '}')
        { openDelim = '}'; closeDelim = '{'; forward = false; }
        else if(current == ')')
        { openDelim = ')'; closeDelim = '('; forward = false; }
        else if(current == ']')
        { openDelim = ']'; closeDelim = '['; forward = false; }

        if(closeDelim != '\0')
        {
            int32_t depth{ 1 };
            if(forward)
            {
                for(size_t scan{ offset + 1ULL }; scan < total; ++scan)
                {
                    const char ch{ data[scan] };
                    if(ch == openDelim) ++depth;
                    else if(ch == closeDelim && --depth == 0) return scan;
                }
            }
            else
            {
                for(size_t scan{ offset }; scan > 0ULL; )
                {
                    --scan;
                    const char ch{ data[scan] };
                    if(ch == openDelim) ++depth;
                    else if(ch == closeDelim && --depth == 0) return scan;
                }
            }

            return offset;
        }

        for(size_t scan{ offset }; (scan + 1ULL) < total; ++scan)
        {
            if(data[scan] == '\n' && data[scan + 1ULL] == '\n')
            {
                return scan + 1ULL;
            }
        }
        return total;
    }

    size_t motionFindCharForward(
        const GapBuffer& data,
        const size_t offset,
        const char32_t target,
        const uint32_t count) noexcept
    {
        const size_t total{ data.logicalSize() };
        if(target == 0 || count == 0U || offset >= total) return offset;

        size_t scan{ data.nextCodepointOffset(offset) };
        uint32_t matched{ 0U };

        while(scan < total)
        {
            size_t next{ scan };
            const char32_t cp{ data.codepointAt(scan, &next) };
            if(cp == U'\n') break;

            if(cp == target && ++matched == count)
            {
                return scan;
            }

            scan = (next > scan) ? next : (scan + 1ULL);
        }
        return offset;
    }

    size_t motionFindCharBackward(
        const GapBuffer& data,
        const size_t offset,
        const char32_t target,
        const uint32_t count) noexcept
    {
        if(target == 0 || count == 0U || offset == 0ULL) return offset;

        size_t scan{ std::min(offset, data.logicalSize()) };
        uint32_t matched{ 0U };

        while(scan > 0ULL)
        {
            scan = data.prevCodepointOffset(scan);
            const char32_t cp{ data.codepointAt(scan) };
            if(cp == U'\n') break;

            if(cp == target && ++matched == count)
            {
                return scan;
            }
        }
        return offset;
    }

    ByteSpan computeEnclosingBraceSpan(const GapBuffer& data, const size_t lineStart) noexcept
    {
        const size_t total{ data.logicalSize() };
        size_t openBrace{ SIZE_MAX };
        size_t depth{ 0ULL };

        for(size_t i{ lineStart }; i > 0ULL; --i)
        {
            const char ch{ data[i - 1ULL] };
            if(ch == '}') ++depth;
            else if(ch == '{')
            {
                if(depth == 0ULL)
                {
                    openBrace = i - 1ULL;
                    break;
                }

                --depth;
            }
        }
        if(openBrace == SIZE_MAX) return ByteSpan{ 0ULL, total, true };

        size_t closeBrace{ SIZE_MAX };
        depth = 0ULL;
        for(size_t i{ openBrace + 1ULL }; i < total; ++i)
        {
            const char ch{ data[i] };
            if(ch == '{') ++depth;
            else if(ch == '}')
            {
                if(depth == 0ULL)
                {
                    closeBrace = i;
                    break;
                }

                --depth;
            }
        }
        if(closeBrace == SIZE_MAX) return ByteSpan{ 0ULL, total, true };

        size_t openLineStart{ openBrace };
        while(openLineStart > 0ULL && data[openLineStart - 1ULL] != '\n') --openLineStart;

        bool onlySpaceBefore{ true };
        for(size_t i{ openLineStart }; i < openBrace; ++i)
        {
            if(!isHorizontalSpaceByte(data[i]))
            {
                onlySpaceBefore = false;
                break;
            }
        }

        const size_t blockStart{ onlySpaceBefore ? openLineStart : openBrace };
        size_t blockEnd{ closeBrace + 1ULL };
        size_t closeLineEnd{ blockEnd };
        while(closeLineEnd < total && data[closeLineEnd] != '\n') ++closeLineEnd;

        bool onlySpaceAfter{ true };
        for(size_t i{ blockEnd }; i < closeLineEnd; ++i)
        {
            if(!isBlankLineByte(data[i]))
            {
                onlySpaceAfter = false;
                break;
            }
        }
        if(onlySpaceAfter && closeLineEnd < total)
        {
            blockEnd = closeLineEnd + 1ULL;
        }

        return ByteSpan{ blockStart, blockEnd, onlySpaceBefore && onlySpaceAfter };
    }

    ByteSpan computeInnerContextSpan(const GapBuffer& data, const size_t cursorOffset) noexcept
    {
        const size_t total{ data.logicalSize() };
        if(total == 0ULL) return ByteSpan{};

        const size_t pos{ std::min(cursorOffset, total) };
        const size_t lineStart{ findLineStartByte(data, pos) };
        const size_t lineEnd{ findLineEndByte(data, pos) };

        bool blankLine{ true };
        for(size_t i{ lineStart }; i < lineEnd; ++i)
        {
            if(!isBlankLineByte(data[i]))
            {
                blankLine = false;
                break;
            }
        }
        if(blankLine)
        {
            return computeEnclosingBraceSpan(data, lineStart);
        }

        // Check if inside single-line or multi-line parentheses (...) on current scope
        size_t parenDepth{ 0ULL };
        size_t openParen{ SIZE_MAX };
        for(size_t i{ pos }; i > lineStart; --i)
        {
            const char ch{ data[i - 1ULL] };
            if(ch == ')') ++parenDepth;
            else if(ch == '(')
            {
                if(parenDepth == 0ULL)
                {
                    openParen = i - 1ULL;
                    break;
                }

                --parenDepth;
            }
        }
        if(openParen != SIZE_MAX)
        {
            parenDepth = 0ULL;
            for(size_t i{ openParen + 1ULL }; i < total; ++i)
            {
                const char ch{ data[i] };
                if(ch == '(') ++parenDepth;
                else if(ch == ')')
                {
                    if(parenDepth == 0ULL && pos <= i)
                    {
                        return ByteSpan{ openParen + 1ULL, i, false };
                    }

                    if(parenDepth > 0ULL) --parenDepth;
                }
            }
        }

        if(pos >= lineEnd || isHorizontalSpaceByte(data[pos]))
        {
            return ByteSpan{ lineStart, lineEnd + static_cast<size_t>(lineEnd < total), true };
        }

        const bool wantWord{ isWordByte(data[pos]) };
        size_t tokStart{ pos };
        while(tokStart > lineStart
            && !isHorizontalSpaceByte(data[tokStart - 1ULL])
            && (isWordByte(data[tokStart - 1ULL]) == wantWord))
        {
            --tokStart;
        }

        size_t tokEnd{ pos + 1ULL };
        while(tokEnd < lineEnd && !isHorizontalSpaceByte(data[tokEnd]) && (isWordByte(data[tokEnd]) == wantWord))
        {
            ++tokEnd;
        }

        return ByteSpan{ tokStart, tokEnd, false };
    }

    size_t evaluateMotionOffset(
        const GapBuffer& data,
        const MotionKind kind,
        const size_t offset,
        const uint32_t preferredCol,
        const uint32_t count,
        const char32_t targetChar,
        bool& outUpdatePreferredCol) noexcept
    {
        outUpdatePreferredCol = true;
        switch(kind)
        {
        case MotionKind::Left:             return motionLeft(data, offset, count);
        case MotionKind::Right:            return motionRight(data, offset, count);
        case MotionKind::Up:
                outUpdatePreferredCol = false;
                return motionUp(data, offset, preferredCol, count);

        case MotionKind::Down:
                outUpdatePreferredCol = false;
                return motionDown(data, offset, preferredCol, count);
        case MotionKind::WordStartNext:    return motionWordStartNext(data, offset, count);

        case MotionKind::WordStartPrev:    return motionWordStartPrev(data, offset, count);
        case MotionKind::WordEndNext:      return motionWordEndNext(data, offset, count);
        case MotionKind::WordEndPrev:      return motionWordEndPrev(data, offset, count);
        case MotionKind::LineStart:        return findLineStartByte(data, offset);

        case MotionKind::LineEnd:          return findLineEndByte(data, offset);
        case MotionKind::TopFile:          return 0ULL;
        case MotionKind::BottomFile:       return data.logicalSize();
        case MotionKind::BlockMatch:       return motionBlockMatch(data, offset);

        case MotionKind::FindCharForward:  return motionFindCharForward(data, offset, targetChar, count);
        case MotionKind::FindCharBackward: return motionFindCharBackward(data, offset, targetChar, count);
        case MotionKind::InnerContext:     return offset;
        }

        return offset;
    }

    ByteSpan computeOperatorSpan(
        const GapBuffer& data,
        const MotionKind kind,
        const size_t cursorOffset,
        const uint32_t preferredCol,
        const uint32_t count,
        const char32_t targetChar,
        const bool isChangeOperator) noexcept
    {
        const size_t total{ data.logicalSize() };
        if(kind == MotionKind::InnerContext)
        {
            ByteSpan r{ computeInnerContextSpan(data, cursorOffset) };
            if(isChangeOperator && r.m_linewise && r.m_end > r.m_begin && data[r.m_end - 1ULL] == '\n')
            {
                --r.m_end;
            }

            return r;
        }

        bool ignoredPref{ true };
        const size_t endPos{
            evaluateMotionOffset(data, kind, cursorOffset, preferredCol, count, targetChar, ignoredPref)
        };

        const size_t from{ std::min(cursorOffset, endPos) };
        size_t to{ std::min(std::max(cursorOffset, endPos), total) };

        // Inclusive motions: '%' (BlockMatch), 'e' (WordEndNext), 'f' (FindCharForward) for d/c/y,
        // plus 'F' and 'W' when changing.
        const bool inclusive{
            (kind == MotionKind::BlockMatch && endPos != cursorOffset) ||
            (kind == MotionKind::WordEndNext && endPos >= cursorOffset) ||
            (kind == MotionKind::FindCharForward && endPos > cursorOffset) ||
            (isChangeOperator && endPos != cursorOffset &&
             (kind == MotionKind::FindCharBackward || kind == MotionKind::WordStartPrev))
        };

        if(inclusive && to < total)
        {
            to = data.nextCodepointOffset(to);
        }

        return ByteSpan{ from, to, false };
    }
}