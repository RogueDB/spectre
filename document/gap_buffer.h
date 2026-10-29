#ifndef GAP_BUFFER_H
#define GAP_BUFFER_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rogue
{
    class GapBuffer
    {
    public:
        explicit GapBuffer(size_t initialCapacity = 1024ULL * 1024ULL); // 1MB default

        void clear() noexcept;

        // Byte & UTF-8 insertion
        void insert(char byte);
        void insert(std::string_view utf8Text);
        void insertCodepoint(char32_t codepoint);

        // Codepoint-aware & range deletion
        void deleteBeforeCursor() noexcept; // Backspace (1 UTF-8 codepoint)
        void deleteAtCursor() noexcept;     // Delete (1 UTF-8 codepoint)
        void deleteBytes(size_t startByte, size_t endByte);

        // Cursor movement (in UTF-8 byte offsets)
        void moveCursor(size_t byteOffset);

        [[nodiscard]] size_t logicalSize() const noexcept;
        [[nodiscard]] bool empty() const noexcept { return logicalSize() == 0ULL; }
        [[nodiscard]] char operator[](size_t byteIndex) const;

        // Contiguous segments before and after the gap (zero-copy I/O & parsing)
        [[nodiscard]] std::string_view prefix() const noexcept;
        [[nodiscard]] std::string_view suffix() const noexcept;
        [[nodiscard]] std::string toString() const;

        // UTF-8 boundary & decoding helpers
        [[nodiscard]] size_t nextCodepointOffset(size_t byteOffset) const noexcept;
        [[nodiscard]] size_t prevCodepointOffset(size_t byteOffset) const noexcept;
        [[nodiscard]] char32_t codepointAt(size_t byteOffset, size_t* outNextOffset = nullptr) const noexcept;

    private:
        std::vector<char> m_buffer;
        size_t m_gapStart{ 0ULL };
        size_t m_gapEnd{ 0ULL };

        void expandGap(size_t minAdditional = 1ULL);
    };
}

#endif // GAP_BUFFER_H
