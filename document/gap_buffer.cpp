#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

#include "gap_buffer.h"

namespace rogue
{
    [[nodiscard]] constexpr bool isUtf8Continuation(const char byte) noexcept
    {
        return (static_cast<uint8_t>(byte) & 0xC0U) == 0x80U;
    }

    GapBuffer::GapBuffer(size_t initialCapacity)
    {
        m_buffer.resize(initialCapacity);
        m_gapStart = 0ULL;
        m_gapEnd = initialCapacity;
    }

    void GapBuffer::insert(const char byte)
    {
        if (m_gapStart == m_gapEnd)
        {
            expandGap(1ULL);
        }
        m_buffer[m_gapStart++] = byte;
    }

    void GapBuffer::insert(const std::string_view utf8Text)
    {
        if (utf8Text.empty())
        {
            return;
        }

        const size_t len = utf8Text.size();
        if ((m_gapEnd - m_gapStart) < len)
        {
            expandGap(len);
        }

        std::memcpy(m_buffer.data() + m_gapStart, utf8Text.data(), len);
        m_gapStart += len;
    }

    void GapBuffer::insertCodepoint(char32_t codepoint)
    {
        // Replace surrogate code points or out-of-range values with U+FFFD
        if ((codepoint >= 0xD800U && codepoint <= 0xDFFFU) || codepoint > 0x10FFFFU)
        {
            codepoint = 0xFFFDU;
        }

        char encoded[4];
        size_t len = 0ULL;

        if (codepoint <= 0x7FU)
        {
            encoded[0] = static_cast<char>(codepoint);
            len = 1ULL;
        }
        else if (codepoint <= 0x7FFU)
        {
            encoded[0] = static_cast<char>(0xC0U | ((codepoint >> 6U) & 0x1FU));
            encoded[1] = static_cast<char>(0x80U | (codepoint & 0x3FU));
            len = 2ULL;
        }
        else if (codepoint <= 0xFFFFU)
        {
            encoded[0] = static_cast<char>(0xE0U | ((codepoint >> 12U) & 0x0FU));
            encoded[1] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
            encoded[2] = static_cast<char>(0x80U | (codepoint & 0x3FU));
            len = 3ULL;
        }
        else
        {
            encoded[0] = static_cast<char>(0xF0U | ((codepoint >> 18U) & 0x07U));
            encoded[1] = static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU));
            encoded[2] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
            encoded[3] = static_cast<char>(0x80U | (codepoint & 0x3FU));
            len = 4ULL;
        }

        insert(std::string_view{ encoded, len });
    }

    void GapBuffer::deleteBeforeCursor() noexcept
    {
        if (m_gapStart > 0ULL)
        {
            m_gapStart = prevCodepointOffset(m_gapStart);
        }
    }

    void GapBuffer::deleteAtCursor() noexcept
    {
        if (m_gapEnd < m_buffer.size())
        {
            const size_t nextOffset = nextCodepointOffset(m_gapStart);
            const size_t byteLen = nextOffset - m_gapStart;
            m_gapEnd = std::min(m_buffer.size(), m_gapEnd + byteLen);
        }
    }

    void GapBuffer::deleteBytes(size_t startByte, size_t endByte)
    {
        const size_t total = logicalSize();
        startByte = std::min(startByte, total);
        endByte = std::min(endByte, total);
        if (startByte >= endByte)
        {
            return;
        }

        moveCursor(startByte);
        const size_t count = endByte - startByte;
        m_gapEnd = std::min(m_buffer.size(), m_gapEnd + count);
    }

    void GapBuffer::moveCursor(size_t byteOffset)
    {
        byteOffset = std::min(byteOffset, logicalSize());
        if (byteOffset == m_gapStart)
        {
            return;
        }

        if (byteOffset < m_gapStart)
        {
            const size_t shiftSize = m_gapStart - byteOffset;
            std::memmove(
                m_buffer.data() + m_gapEnd - shiftSize,
                m_buffer.data() + byteOffset,
                shiftSize
            );
            m_gapStart -= shiftSize;
            m_gapEnd -= shiftSize;
        }
        else
        {
            const size_t logicalDiff = byteOffset - m_gapStart;
            std::memmove(
                m_buffer.data() + m_gapStart,
                m_buffer.data() + m_gapEnd,
                logicalDiff
            );
            m_gapStart += logicalDiff;
            m_gapEnd += logicalDiff;
        }
    }

    size_t GapBuffer::logicalSize() const noexcept
    {
        return m_buffer.size() - (m_gapEnd - m_gapStart);
    }

    char GapBuffer::operator[](size_t byteIndex) const
    {
        if (byteIndex < m_gapStart)
        {
            return m_buffer[byteIndex];
        }
        return m_buffer[byteIndex + (m_gapEnd - m_gapStart)];
    }

    std::string_view GapBuffer::prefix() const noexcept
    {
        return std::string_view{ m_buffer.data(), m_gapStart };
    }

    std::string_view GapBuffer::suffix() const noexcept
    {
        return std::string_view{ m_buffer.data() + m_gapEnd, m_buffer.size() - m_gapEnd };
    }

    std::string GapBuffer::toString() const
    {
        std::string result;
        result.reserve(logicalSize());
        result.append(prefix());
        result.append(suffix());
        return result;
    }

    size_t GapBuffer::nextCodepointOffset(size_t byteOffset) const noexcept
    {
        const size_t total = logicalSize();
        if (byteOffset >= total)
        {
            return total;
        }

        ++byteOffset;
        size_t contCount = 0ULL;
        while (byteOffset < total && contCount < 3ULL && isUtf8Continuation((*this)[byteOffset]))
        {
            ++byteOffset;
            ++contCount;
        }
        return byteOffset;
    }

    size_t GapBuffer::prevCodepointOffset(size_t byteOffset) const noexcept
    {
        const size_t total = logicalSize();
        if (byteOffset == 0ULL)
        {
            return 0ULL;
        }
        if (byteOffset > total)
        {
            byteOffset = total;
        }

        --byteOffset;
        size_t contCount = 0ULL;
        while (byteOffset > 0ULL && contCount < 3ULL && isUtf8Continuation((*this)[byteOffset]))
        {
            --byteOffset;
            ++contCount;
        }
        return byteOffset;
    }

    char32_t GapBuffer::codepointAt(size_t byteOffset, size_t* outNextOffset) const noexcept
    {
        const size_t total = logicalSize();
        if (byteOffset >= total)
        {
            if (outNextOffset) *outNextOffset = total;
            return U'\0';
        }

        const uint8_t b0 = static_cast<uint8_t>((*this)[byteOffset]);
        if (b0 < 0x80U)
        {
            if (outNextOffset) *outNextOffset = byteOffset + 1ULL;
            return static_cast<char32_t>(b0);
        }

        size_t expectedLen = 0ULL;
        char32_t cp = 0U;

        if ((b0 & 0xE0U) == 0xC0U && b0 >= 0xC2U)
        {
            expectedLen = 2ULL;
            cp = b0 & 0x1FU;
        }
        else if ((b0 & 0xF0U) == 0xE0U)
        {
            expectedLen = 3ULL;
            cp = b0 & 0x0FU;
        }
        else if ((b0 & 0xF8U) == 0xF0U && b0 <= 0xF4U)
        {
            expectedLen = 4ULL;
            cp = b0 & 0x07U;
        }
        else
        {
            if (outNextOffset) *outNextOffset = byteOffset + 1ULL;
            return 0xFFFDU;
        }

        if (byteOffset + expectedLen > total)
        {
            if (outNextOffset) *outNextOffset = total;
            return 0xFFFDU;
        }

        for (size_t i = 1ULL; i < expectedLen; ++i)
        {
            const uint8_t bx = static_cast<uint8_t>((*this)[byteOffset + i]);
            if ((bx & 0xC0U) != 0x80U)
            {
                if (outNextOffset) *outNextOffset = byteOffset + i;
                return 0xFFFDU;
            }
            cp = (cp << 6U) | (bx & 0x3FU);
        }

        // Reject overlong encodings, UTF-16 surrogates, and > U+10FFFF
        if ((expectedLen == 3ULL && (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU))) ||
            (expectedLen == 4ULL && (cp < 0x10000U || cp > 0x10FFFFU)))
        {
            if (outNextOffset) *outNextOffset = byteOffset + expectedLen;
            return 0xFFFDU;
        }

        if (outNextOffset) *outNextOffset = byteOffset + expectedLen;
        return cp;
    }

    void GapBuffer::expandGap(const size_t minAdditional)
    {
        const size_t currentSize = m_buffer.size();
        const size_t baseSize = (currentSize == 0ULL) ? 1024ULL : currentSize;
        size_t newSize = baseSize * 2ULL;
        while ((newSize - currentSize) < minAdditional)
        {
            newSize *= 2ULL;
        }

        const size_t additionalSpace = newSize - currentSize;
        m_buffer.resize(newSize);

        const size_t rightSideLength = currentSize - m_gapEnd;
        if (rightSideLength > 0ULL)
        {
            std::memmove(
                m_buffer.data() + m_gapEnd + additionalSpace,
                m_buffer.data() + m_gapEnd,
                rightSideLength
            );
        }

        m_gapEnd += additionalSpace;
    }

    void GapBuffer::clear() noexcept
    {
        m_gapStart = 0ULL;
        m_gapEnd = m_buffer.size();
    }
}
