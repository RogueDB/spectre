#ifndef EDITING_MOTION_H
#define EDITING_MOTION_H

#include <cstddef>
#include <cstdint>

#include "document/gap_buffer.h"
#include "protocol/types.h"

namespace rogue
{
    enum class TokenCharClass : uint8_t
    {
        Whitespace = 0,
        Word,
        Punctuation
    };

    struct ByteSpan
    {
        size_t m_begin{ 0ULL };
        size_t m_end{ 0ULL };
        bool m_linewise{ false };
    };

    // Pure character & line-boundary leaves (zero anonymous functions)
    [[nodiscard]] TokenCharClass classifyTokenCodepoint(char32_t cp) noexcept;
    [[nodiscard]] bool isHorizontalSpaceByte(char ch) noexcept;
    [[nodiscard]] bool isBlankLineByte(char ch) noexcept;
    [[nodiscard]] bool isWordByte(char ch) noexcept;

    [[nodiscard]] uint32_t tabAwareGlyphWidth(char32_t cp, uint32_t currentColumn) noexcept;

    [[nodiscard]] size_t findLineStartByte(const GapBuffer& data, size_t offset) noexcept;
    [[nodiscard]] size_t findLineEndByte(const GapBuffer& data, size_t offset) noexcept;
    [[nodiscard]] uint32_t computeVisualColumn(const GapBuffer& data, size_t cursorByteOffset) noexcept;
    [[nodiscard]] size_t offsetForPreferredColumn(
        const GapBuffer& data,
        size_t lineStartOffset,
        uint32_t preferredColumn) noexcept;

    // Pure non-mutating cursor motions (zero GapBuffer::moveCursor memmoves)
    [[nodiscard]] size_t motionLeft(const GapBuffer& data, size_t offset, uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionRight(const GapBuffer& data, size_t offset, uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionUp(
        const GapBuffer& data,
        size_t offset,
        uint32_t preferredCol,
        uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionDown(
        const GapBuffer& data,
        size_t offset,
        uint32_t preferredCol,
        uint32_t count = 1U) noexcept;

    [[nodiscard]] size_t motionWordStartNext(const GapBuffer& data, size_t offset, uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionWordEndNext(const GapBuffer& data, size_t offset, uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionWordStartPrev(const GapBuffer& data, size_t offset, uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionWordEndPrev(const GapBuffer& data, size_t offset, uint32_t count = 1U) noexcept;

    [[nodiscard]] size_t motionBlockMatch(const GapBuffer& data, size_t offset) noexcept;
    [[nodiscard]] size_t motionFindCharForward(
        const GapBuffer& data,
        size_t offset,
        char32_t target,
        uint32_t count = 1U) noexcept;
    [[nodiscard]] size_t motionFindCharBackward(
        const GapBuffer& data,
        size_t offset,
        char32_t target,
        uint32_t count = 1U) noexcept;

    // Context & operator target span calculators
    [[nodiscard]] ByteSpan computeEnclosingBraceSpan(const GapBuffer& data, size_t lineStart) noexcept;
    [[nodiscard]] ByteSpan computeInnerContextSpan(const GapBuffer& data, size_t cursorOffset) noexcept;
    [[nodiscard]] size_t evaluateMotionOffset(
        const GapBuffer& data,
        MotionKind kind,
        size_t offset,
        uint32_t preferredCol,
        uint32_t count,
        char32_t targetChar,
        bool& outUpdatePreferredCol) noexcept;
    [[nodiscard]] ByteSpan computeOperatorSpan(
        const GapBuffer& data,
        MotionKind kind,
        size_t cursorOffset,
        uint32_t preferredCol,
        uint32_t count,
        char32_t targetChar,
        bool isChangeOperator) noexcept;
}

#endif // EDITING_MOTION_H