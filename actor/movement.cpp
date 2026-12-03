#include "actor/movement.h"

#include <algorithm>
#include <utf8proc.h>

namespace rogue
{
    CharClass getCharClass(const char32_t codepoint) noexcept
    {
        if (codepoint == U' ' || codepoint == U'\t' || codepoint == U'\n' || codepoint == U'\r')
        {
            return CharClass::Whitespace;
        }
        if ((codepoint >= U'a' && codepoint <= U'z') ||
            (codepoint >= U'A' && codepoint <= U'Z') ||
            (codepoint >= U'0' && codepoint <= U'9') ||
            codepoint == U'_')
        {
            return CharClass::Word;
        }
        return CharClass::Punctuation;
    }

    uint32_t getCursorVisualColumn(const Buffer& buffer, const size_t cursorByteOffset) noexcept
    {
        if (cursorByteOffset == 0ULL) return 0U;

        const auto& data = buffer.m_data;
        const size_t clampedCursor{ std::min(cursorByteOffset, data.logicalSize()) };
        size_t lineStart{ clampedCursor };
        while (lineStart > 0ULL && data[lineStart - 1ULL] != '\n')
        {
            --lineStart;
        }

        uint32_t visualColumn{ 0U };
        constexpr uint32_t tabStopWidth{ 4U };

        size_t index{ lineStart };
        while (index < clampedCursor)
        {
            size_t nextIndex{ index };
            const char32_t codepoint{ data.codepointAt(index, &nextIndex) };

            if (codepoint == U'\t')
            {
                visualColumn += (tabStopWidth - (visualColumn % tabStopWidth));
            }
            else if (codepoint < 0x80U)
            {
                visualColumn += 1U;
            }
            else
            {
                const int32_t width{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(codepoint)) };
                visualColumn += (width > 0) ? static_cast<uint32_t>(width) : 1U;
            }

            index = (nextIndex > index) ? nextIndex : (index + 1ULL);
        }

        return visualColumn;
    }

    void restorePreferredColumn(Buffer& buffer, size_t& cursorByteOffset, const uint32_t preferredColumn) noexcept
    {
        auto& data = buffer.m_data;
        const size_t totalBytes{ data.logicalSize() };
        size_t idx{ std::min(cursorByteOffset, totalBytes) };
        while (idx > 0ULL && data[idx - 1ULL] != '\n')
        {
            --idx;
        }

        uint32_t col{ 0U };
        constexpr uint32_t tabStopWidth{ 4U };

        while (idx < totalBytes && data[idx] != '\n' && col < preferredColumn)
        {
            size_t nextIdx{ idx };
            const char32_t cp{ data.codepointAt(idx, &nextIdx) };

            uint32_t width{ 1U };
            if (cp == U'\t')
            {
                width = tabStopWidth - (col % tabStopWidth);
            }
            else if (cp >= 0x80U)
            {
                const int32_t w{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) };
                width = (w > 0) ? static_cast<uint32_t>(w) : 1U;
            }

            col += width;
            idx = (nextIdx > idx) ? nextIdx : (idx + 1ULL);
        }

        cursorByteOffset = idx;
        data.moveCursor(idx);
    }

    void moveLeft(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count) noexcept
    {
        auto& data = buffer.m_data;
        cursorByteOffset = std::min(cursorByteOffset, data.logicalSize());

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            if (cursorByteOffset == 0ULL || data[cursorByteOffset - 1ULL] == '\n') break;
            cursorByteOffset = data.prevCodepointOffset(cursorByteOffset);
        }
        data.moveCursor(cursorByteOffset);
    }

    void moveRight(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count) noexcept
    {
        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, maxLength);

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            if (cursorByteOffset >= maxLength || data[cursorByteOffset] == '\n') break;
            cursorByteOffset = data.nextCodepointOffset(cursorByteOffset);
        }
        data.moveCursor(cursorByteOffset);
    }

    void moveUp(Buffer& buffer, size_t& cursorByteOffset, const uint32_t preferredColumn, const uint32_t count) noexcept
    {
        auto& data = buffer.m_data;
        cursorByteOffset = std::min(cursorByteOffset, data.logicalSize());

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            while (cursorByteOffset > 0ULL && data[cursorByteOffset - 1ULL] != '\n') --cursorByteOffset;
            if (cursorByteOffset == 0ULL) break;
            --cursorByteOffset;
            while (cursorByteOffset > 0ULL && data[cursorByteOffset - 1ULL] != '\n') --cursorByteOffset;
        }

        restorePreferredColumn(buffer, cursorByteOffset, preferredColumn);
    }

    void moveDown(Buffer& buffer, size_t& cursorByteOffset, const uint32_t preferredColumn, const uint32_t count) noexcept
    {
        auto& data = buffer.m_data;
        const size_t totalBytes{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, totalBytes);

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            while (cursorByteOffset < totalBytes && data[cursorByteOffset] != '\n') ++cursorByteOffset;
            if (cursorByteOffset < totalBytes) ++cursorByteOffset;
            else break;
        }

        restorePreferredColumn(buffer, cursorByteOffset, preferredColumn);
    }

    void moveWordStartNext(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count) noexcept
    {
        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        if (maxLength == 0ULL) return;

        cursorByteOffset = std::min(cursorByteOffset, maxLength);

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            if (cursorByteOffset >= maxLength) break;

            size_t nextOffset{ cursorByteOffset };
            const CharClass initialClass{ getCharClass(data.codepointAt(cursorByteOffset, &nextOffset)) };

            if (initialClass != CharClass::Whitespace)
            {
                while (cursorByteOffset < maxLength)
                {
                    size_t next{ cursorByteOffset };
                    const char32_t cp{ data.codepointAt(cursorByteOffset, &next) };
                    if (getCharClass(cp) != initialClass) break;
                    cursorByteOffset = (next > cursorByteOffset) ? next : (cursorByteOffset + 1ULL);
                }
            }

            while (cursorByteOffset < maxLength)
            {
                size_t next{ cursorByteOffset };
                const char32_t cp{ data.codepointAt(cursorByteOffset, &next) };
                if (getCharClass(cp) != CharClass::Whitespace) break;
                cursorByteOffset = (next > cursorByteOffset) ? next : (cursorByteOffset + 1ULL);
            }
        }
        data.moveCursor(cursorByteOffset);
    }

    void moveWordEndNext(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count) noexcept
    {
        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        if (maxLength == 0ULL) return;

        cursorByteOffset = std::min(cursorByteOffset, maxLength);

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            const size_t firstStep{ data.nextCodepointOffset(cursorByteOffset) };
            if (firstStep >= maxLength)
            {
                cursorByteOffset = data.prevCodepointOffset(maxLength);
                break;
            }

            cursorByteOffset = firstStep;

            while (cursorByteOffset < maxLength)
            {
                size_t next{ cursorByteOffset };
                const char32_t cp{ data.codepointAt(cursorByteOffset, &next) };
                if (getCharClass(cp) != CharClass::Whitespace) break;
                cursorByteOffset = (next > cursorByteOffset) ? next : (cursorByteOffset + 1ULL);
            }

            if (cursorByteOffset >= maxLength)
            {
                cursorByteOffset = data.prevCodepointOffset(maxLength);
                break;
            }

            size_t nextAfterTarget{ cursorByteOffset };
            const CharClass targetClass{ getCharClass(data.codepointAt(cursorByteOffset, &nextAfterTarget)) };

            while (nextAfterTarget < maxLength)
            {
                size_t afterNext{ nextAfterTarget };
                const char32_t nextCp{ data.codepointAt(nextAfterTarget, &afterNext) };
                if (getCharClass(nextCp) != targetClass) break;
                cursorByteOffset = nextAfterTarget;
                nextAfterTarget = (afterNext > nextAfterTarget) ? afterNext : (nextAfterTarget + 1ULL);
            }
        }
        data.moveCursor(cursorByteOffset);
    }

    void moveWordStartPrevious(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count) noexcept
    {
        if (cursorByteOffset == 0ULL) return;
        auto& data = buffer.m_data;
        cursorByteOffset = std::min(cursorByteOffset, data.logicalSize());

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            if (cursorByteOffset == 0ULL) break;
            cursorByteOffset = data.prevCodepointOffset(cursorByteOffset);

            while (cursorByteOffset > 0ULL && getCharClass(data.codepointAt(cursorByteOffset)) == CharClass::Whitespace)
            {
                cursorByteOffset = data.prevCodepointOffset(cursorByteOffset);
            }

            const CharClass targetClass{ getCharClass(data.codepointAt(cursorByteOffset)) };
            while (cursorByteOffset > 0ULL)
            {
                const size_t prevOffset{ data.prevCodepointOffset(cursorByteOffset) };
                if (getCharClass(data.codepointAt(prevOffset)) != targetClass) break;
                cursorByteOffset = prevOffset;
            }
        }
        data.moveCursor(cursorByteOffset);
    }

    void moveWordEndPrevious(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count) noexcept
    {
        if (cursorByteOffset == 0ULL) return;
        auto& data = buffer.m_data;
        cursorByteOffset = std::min(cursorByteOffset, data.logicalSize());

        for (uint32_t i{ 0U }; i < count; ++i)
        {
            if (cursorByteOffset == 0ULL) break;

            const CharClass initialClass{ getCharClass(data.codepointAt(cursorByteOffset)) };
            if (initialClass != CharClass::Whitespace)
            {
                while (cursorByteOffset > 0ULL && getCharClass(data.codepointAt(cursorByteOffset)) == initialClass)
                {
                    cursorByteOffset = data.prevCodepointOffset(cursorByteOffset);
                }
            }

            while (cursorByteOffset > 0ULL && getCharClass(data.codepointAt(cursorByteOffset)) == CharClass::Whitespace)
            {
                cursorByteOffset = data.prevCodepointOffset(cursorByteOffset);
            }
        }
        data.moveCursor(cursorByteOffset);
    }

    void moveToLineStart(Buffer& buffer, size_t& cursorByteOffset) noexcept
    {
        auto& data = buffer.m_data;
        cursorByteOffset = std::min(cursorByteOffset, data.logicalSize());
        while (cursorByteOffset > 0ULL && data[cursorByteOffset - 1ULL] != '\n') --cursorByteOffset;
        data.moveCursor(cursorByteOffset);
    }

    void moveToLineEnd(Buffer& buffer, size_t& cursorByteOffset) noexcept
    {
        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, maxLength);
        while (cursorByteOffset < maxLength && data[cursorByteOffset] != '\n') ++cursorByteOffset;
        data.moveCursor(cursorByteOffset);
    }

    void moveToTop(Buffer& buffer, size_t& cursorByteOffset) noexcept
    {
        cursorByteOffset = 0ULL;
        buffer.m_data.moveCursor(0ULL);
    }

    void moveToBottom(Buffer& buffer, size_t& cursorByteOffset) noexcept
    {
        cursorByteOffset = buffer.m_data.logicalSize();
        buffer.m_data.moveCursor(cursorByteOffset);
    }

    void moveToBlockEnd(Buffer& buffer, size_t& cursorByteOffset) noexcept
    {
        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        if (cursorByteOffset >= maxLength) return;

        const char current{ data[cursorByteOffset] };
        char openDelim{ current };
        char closeDelim{ '\0' };

        if (current == '{') closeDelim = '}';
        else if (current == '(') closeDelim = ')';
        else if (current == '[') closeDelim = ']';
        else if (current == '}') { openDelim = '}'; closeDelim = '{'; }
        else if (current == ')') { openDelim = ')'; closeDelim = '('; }
        else if (current == ']') { openDelim = ']'; closeDelim = '['; }

        if (closeDelim != '\0')
        {
            int32_t depth{ 1 };
            if (current == '{' || current == '(' || current == '[')
            {
                size_t scanIndex{ cursorByteOffset + 1ULL };
                while (scanIndex < maxLength && depth > 0)
                {
                    const char ch{ data[scanIndex] };
                    if (ch == openDelim) ++depth;
                    else if (ch == closeDelim) --depth;

                    if (depth == 0)
                    {
                        cursorByteOffset = scanIndex;
                        data.moveCursor(cursorByteOffset);
                        return;
                    }
                    ++scanIndex;
                }
            }
            else
            {
                size_t scanIndex{ cursorByteOffset };
                while (scanIndex > 0ULL && depth > 0)
                {
                    --scanIndex;
                    const char ch{ data[scanIndex] };
                    if (ch == openDelim) ++depth;
                    else if (ch == closeDelim) --depth;

                    if (depth == 0)
                    {
                        cursorByteOffset = scanIndex;
                        data.moveCursor(cursorByteOffset);
                        return;
                    }
                }
            }
        }
        else
        {
            size_t scanIndex{ cursorByteOffset };
            while (scanIndex + 1ULL < maxLength)
            {
                if (data[scanIndex] == '\n' && data[scanIndex + 1ULL] == '\n')
                {
                    cursorByteOffset = scanIndex + 1ULL;
                    data.moveCursor(cursorByteOffset);
                    return;
                }
                ++scanIndex;
            }
            cursorByteOffset = maxLength;
            data.moveCursor(cursorByteOffset);
        }
    }

    void moveToMatchingNodeBoundary(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept
    {
        if (adapter)
        {
            const size_t targetIndex{ adapter->findMatchingNodeBoundary(cursorByteOffset) };
            if (targetIndex != cursorByteOffset)
            {
                cursorByteOffset = targetIndex;
                buffer.m_data.moveCursor(cursorByteOffset);
                return;
            }
        }
        moveToBlockEnd(buffer, cursorByteOffset);
    }

    void moveToNextSibling(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept
    {
        if (adapter) cursorByteOffset = adapter->findNextSiblingBoundary(cursorByteOffset);
        buffer.m_data.moveCursor(cursorByteOffset);
    }

    void moveToPrevSibling(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept
    {
        if (adapter) cursorByteOffset = adapter->findPrevSiblingBoundary(cursorByteOffset);
        buffer.m_data.moveCursor(cursorByteOffset);
    }

    void moveToParentNode(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept
    {
        if (adapter) cursorByteOffset = adapter->findParentNodeStart(cursorByteOffset);
        buffer.m_data.moveCursor(cursorByteOffset);
    }

    void findCharForward(Buffer& buffer, size_t& cursorByteOffset, const char32_t target, const uint32_t count) noexcept
    {
        if (target == 0 || count == 0U) return;

        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        if (cursorByteOffset >= maxLength) return;

        size_t scanIndex{ data.nextCodepointOffset(cursorByteOffset) };
        uint32_t matched{ 0U };

        while (scanIndex < maxLength)
        {
            size_t nextOffset{ scanIndex };
            const char32_t cp{ data.codepointAt(scanIndex, &nextOffset) };
            if (cp == U'\n') break;

            if (cp == target)
            {
                ++matched;
                if (matched == count)
                {
                    cursorByteOffset = scanIndex;
                    data.moveCursor(cursorByteOffset);
                    return;
                }
            }
            scanIndex = (nextOffset > scanIndex) ? nextOffset : (scanIndex + 1ULL);
        }
    }

    void findCharBackward(Buffer& buffer, size_t& cursorByteOffset, const char32_t target, const uint32_t count) noexcept
    {
        if (target == 0 || count == 0U || cursorByteOffset == 0ULL) return;

        auto& data = buffer.m_data;
        size_t scanIndex{ std::min(cursorByteOffset, data.logicalSize()) };
        uint32_t matched{ 0U };

        while (scanIndex > 0ULL)
        {
            scanIndex = data.prevCodepointOffset(scanIndex);
            const char32_t cp{ data.codepointAt(scanIndex) };
            if (cp == U'\n') break;

            if (cp == target)
            {
                ++matched;
                if (matched == count)
                {
                    cursorByteOffset = scanIndex;
                    data.moveCursor(cursorByteOffset);
                    return;
                }
            }
        }
    }

    void insertChar(Buffer& buffer, size_t& cursorByteOffset, const char32_t codepoint, const bool syncTags)
    {
        if (codepoint == 0) return;

        auto& data = buffer.m_data;
        const size_t beforeSize{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, beforeSize);
        const size_t insertPos{ cursorByteOffset };

        data.moveCursor(insertPos);
        data.insertCodepoint(codepoint);

        const size_t insertedBytes{ data.logicalSize() - beforeSize };
        cursorByteOffset += insertedBytes;
        buffer.recordEditDelta(insertPos, 0ULL, insertedBytes);
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
    }

    void insertText(Buffer& buffer, size_t& cursorByteOffset, const std::string_view utf8Text, const bool syncTags)
    {
        if (utf8Text.empty()) return;

        auto& data = buffer.m_data;
        cursorByteOffset = std::min(cursorByteOffset, data.logicalSize());
        const size_t insertPos{ cursorByteOffset };

        data.moveCursor(insertPos);
        data.insert(utf8Text);

        cursorByteOffset += utf8Text.size();
        buffer.recordEditDelta(insertPos, 0ULL, utf8Text.size());
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
    }

    void deleteRange(Buffer& buffer, size_t& cursorByteOffset, const size_t fromByte, size_t toByte, const bool syncTags)
    {
        if (fromByte >= toByte) return;

        auto& data = buffer.m_data;
        const size_t maxLength{ data.logicalSize() };
        if (fromByte >= maxLength) return;
        if (toByte > maxLength) toByte = maxLength;

        data.deleteBytes(fromByte, toByte);
        cursorByteOffset = fromByte;
        data.moveCursor(cursorByteOffset);

        buffer.recordEditDelta(fromByte, toByte - fromByte, 0ULL);
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
    }

    void deleteAtCursor(Buffer& buffer, size_t& cursorByteOffset, const Mode mode, const uint32_t count, const bool syncTags)
    {
        if (count == 0U) return;

        auto& data = buffer.m_data;
        size_t endByte{ cursorByteOffset };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            const size_t nextByte{ data.nextCodepointOffset(endByte) };
            if (nextByte == endByte) break;
            endByte = nextByte;
        }

        deleteRange(buffer, cursorByteOffset, cursorByteOffset, endByte, syncTags);

        if (mode == Mode::Normal)
        {
            const size_t length{ data.logicalSize() };
            if (cursorByteOffset >= length && length > 0ULL)
            {
                cursorByteOffset = data.prevCodepointOffset(length);
                data.moveCursor(cursorByteOffset);
            }
        }
    }

    void deleteBehindCursor(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count, const bool syncTags)
    {
        if (cursorByteOffset == 0ULL || count == 0U) return;

        auto& data = buffer.m_data;
        size_t fromByte{ cursorByteOffset };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            const size_t prevByte{ data.prevCodepointOffset(fromByte) };
            if (prevByte == fromByte) break;
            fromByte = prevByte;
        }

        deleteRange(buffer, cursorByteOffset, fromByte, cursorByteOffset, syncTags);
    }

    std::string deleteLines(Buffer& buffer, size_t& cursorByteOffset, const uint32_t count, const bool syncTags)
    {
        if (count == 0U) return {};
        auto& data = buffer.m_data;
        const size_t totalBytes{ data.logicalSize() };
        if (totalBytes == 0ULL) return {};

        cursorByteOffset = std::min(cursorByteOffset, totalBytes);
        size_t lineStart{ cursorByteOffset };
        while (lineStart > 0ULL && data[lineStart - 1ULL] != '\n')
        {
            --lineStart;
        }

        size_t lineEnd{ lineStart };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            while (lineEnd < totalBytes && data[lineEnd] != '\n')
            {
                ++lineEnd;
            }
            if (lineEnd < totalBytes)
            {
                ++lineEnd;
            }
            else
            {
                break;
            }
        }

        const size_t delStart{ lineStart };
        const size_t delEnd{ lineEnd };

        std::string removed;
        removed.reserve(delEnd - delStart);
        for (size_t b{ delStart }; b < delEnd; ++b)
        {
            removed.push_back(data[b]);
        }

        data.deleteBytes(delStart, delEnd);
        const size_t newTotal{ data.logicalSize() };
        cursorByteOffset = std::min(delStart, newTotal);
        if (cursorByteOffset > 0ULL && cursorByteOffset == newTotal && data[newTotal - 1ULL] == '\n')
        {
            cursorByteOffset = data.prevCodepointOffset(newTotal);
        }
        data.moveCursor(cursorByteOffset);
        buffer.recordEditDelta(delStart, delEnd - delStart, 0ULL);
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
        return removed;
    }

    void insertNewLineBelow(Buffer& buffer, size_t& cursorByteOffset, const bool syncTags)
    {
        auto& data = buffer.m_data;
        const size_t totalBytes{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, totalBytes);

        size_t lineEnd{ cursorByteOffset };
        while (lineEnd < totalBytes && data[lineEnd] != '\n')
        {
            ++lineEnd;
        }

        data.moveCursor(lineEnd);
        data.insertCodepoint(U'\n');
        cursorByteOffset = lineEnd + 1ULL;
        data.moveCursor(cursorByteOffset);
        buffer.recordEditDelta(lineEnd, 0ULL, 1ULL);
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
    }

    void pasteAfter(Buffer& buffer, size_t& cursorByteOffset, const std::string_view yankText, const bool linewise, const uint32_t count, const bool syncTags)
    {
        if (yankText.empty() || count == 0U) return;
        auto& data = buffer.m_data;
        const size_t totalBytes{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, totalBytes);

        if (linewise)
        {
            size_t lineEnd{ cursorByteOffset };
            while (lineEnd < totalBytes && data[lineEnd] != '\n')
            {
                ++lineEnd;
            }
            std::string block;
            block.reserve(yankText.size() * count + 1ULL);
            if (lineEnd == totalBytes && (totalBytes == 0ULL || data[totalBytes - 1ULL] != '\n'))
            {
                block.push_back('\n');
                for (uint32_t i{ 0U }; i < count; ++i)
                {
                    block.append(yankText.data(), yankText.size());
                }
                if (!block.empty() && block.back() == '\n') block.pop_back();
                data.moveCursor(lineEnd);
                data.insert(block);
                buffer.recordEditDelta(lineEnd, 0ULL, block.size());
                cursorByteOffset = lineEnd + 1ULL;
            }
            else
            {
                const size_t insertPos{ (lineEnd < totalBytes) ? (lineEnd + 1ULL) : totalBytes };
                for (uint32_t i{ 0U }; i < count; ++i)
                {
                    block.append(yankText.data(), yankText.size());
                }
                data.moveCursor(insertPos);
                data.insert(block);
                buffer.recordEditDelta(insertPos, 0ULL, block.size());
                cursorByteOffset = insertPos;
            }
        }
        else
        {
            size_t insertPos{ cursorByteOffset };
            if (cursorByteOffset < totalBytes && data[cursorByteOffset] != '\n')
            {
                insertPos = data.nextCodepointOffset(cursorByteOffset);
            }
            std::string payload;
            payload.reserve(yankText.size() * count);
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                payload.append(yankText.data(), yankText.size());
            }
            data.moveCursor(insertPos);
            data.insert(payload);
            buffer.recordEditDelta(insertPos, 0ULL, payload.size());
            cursorByteOffset = insertPos + (payload.empty() ? 0ULL : (payload.size() - 1ULL));
        }

        data.moveCursor(cursorByteOffset);
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
    }

    void pasteBefore(Buffer& buffer, size_t& cursorByteOffset, const std::string_view yankText, const bool linewise, const uint32_t count, const bool syncTags)
    {
        if (yankText.empty() || count == 0U) return;
        auto& data = buffer.m_data;
        const size_t totalBytes{ data.logicalSize() };
        cursorByteOffset = std::min(cursorByteOffset, totalBytes);

        if (linewise)
        {
            size_t lineStart{ cursorByteOffset };
            while (lineStart > 0ULL && data[lineStart - 1ULL] != '\n')
            {
                --lineStart;
            }
            std::string block;
            block.reserve(yankText.size() * count);
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                block.append(yankText.data(), yankText.size());
            }
            if (!block.empty() && block.back() != '\n') block.push_back('\n');

            data.moveCursor(lineStart);
            data.insert(block);
            buffer.recordEditDelta(lineStart, 0ULL, block.size());
            cursorByteOffset = lineStart;
        }
        else
        {
            const size_t insertPos{ cursorByteOffset };
            std::string payload;
            payload.reserve(yankText.size() * count);
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                payload.append(yankText.data(), yankText.size());
            }
            data.moveCursor(insertPos);
            data.insert(payload);
            buffer.recordEditDelta(insertPos, 0ULL, payload.size());
            cursorByteOffset += (payload.empty() ? 0ULL : (payload.size() - 1ULL));
        }

        data.moveCursor(cursorByteOffset);
        if (syncTags) buffer.syncTaggedLinesWithText();
        buffer.markModified();
    }
}
