#ifndef MOVEMENT_H
#define MOVEMENT_H

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "actor/input.h"
#include "document/buffer.h"
#include "document/tree_sitter_wrapper.h"

namespace rogue
{
    enum class CharClass : uint8_t
    {
        Whitespace,
        Word,
        Punctuation
    };

    [[nodiscard]] CharClass getCharClass(char32_t codepoint) noexcept;

    [[nodiscard]] uint32_t getCursorVisualColumn(const Buffer& buffer, size_t cursorByteOffset) noexcept;
    void restorePreferredColumn(Buffer& buffer, size_t& cursorByteOffset, uint32_t preferredColumn) noexcept;

    // Pure Buffer motions
    void moveLeft(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U) noexcept;
    void moveRight(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U) noexcept;
    void moveUp(Buffer& buffer, size_t& cursorByteOffset, uint32_t preferredColumn, uint32_t count = 1U) noexcept;
    void moveDown(Buffer& buffer, size_t& cursorByteOffset, uint32_t preferredColumn, uint32_t count = 1U) noexcept;

    void moveWordStartNext(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U) noexcept;
    void moveWordEndNext(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U) noexcept;
    void moveWordStartPrevious(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U) noexcept;
    void moveWordEndPrevious(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U) noexcept;

    void moveToLineStart(Buffer& buffer, size_t& cursorByteOffset) noexcept;
    void moveToLineEnd(Buffer& buffer, size_t& cursorByteOffset) noexcept;
    void moveToTop(Buffer& buffer, size_t& cursorByteOffset) noexcept;
    void moveToBottom(Buffer& buffer, size_t& cursorByteOffset) noexcept;

    void moveToBlockEnd(Buffer& buffer, size_t& cursorByteOffset) noexcept;
    void moveToMatchingNodeBoundary(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept;
    void moveToNextSibling(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept;
    void moveToPrevSibling(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept;
    void moveToParentNode(Buffer& buffer, size_t& cursorByteOffset, const TreeSitterAdapter* adapter) noexcept;

    void findCharForward(Buffer& buffer, size_t& cursorByteOffset, char32_t target, uint32_t count = 1U) noexcept;
    void findCharBackward(Buffer& buffer, size_t& cursorByteOffset, char32_t target, uint32_t count = 1U) noexcept;

    // Pure Buffer mutations
    void insertChar(Buffer& buffer, size_t& cursorByteOffset, char32_t codepoint);
    void insertText(Buffer& buffer, size_t& cursorByteOffset, std::string_view utf8Text);
    void deleteRange(Buffer& buffer, size_t& cursorByteOffset, size_t fromByte, size_t toByte);
    void deleteAtCursor(Buffer& buffer, size_t& cursorByteOffset, Mode mode, uint32_t count = 1U);
    void deleteBehindCursor(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U);

    std::string deleteLines(Buffer& buffer, size_t& cursorByteOffset, uint32_t count = 1U);
    void insertNewLineBelow(Buffer& buffer, size_t& cursorByteOffset);
    void pasteAfter(Buffer& buffer, size_t& cursorByteOffset, std::string_view yankText, bool linewise, uint32_t count = 1U);
    void pasteBefore(Buffer& buffer, size_t& cursorByteOffset, std::string_view yankText, bool linewise, uint32_t count = 1U);
}

#endif // MOVEMENT_H
