#ifndef DOCUMENT_GAP_BUFFER_H
#define DOCUMENT_GAP_BUFFER_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rogue
{
    [[nodiscard]] constexpr bool isUtf8Continuation(const char byte) noexcept
    {
        return (static_cast<unsigned char>(byte) & 0xC0U) == 0x80U;
    }

    class GapBuffer
    {
    public:
        explicit GapBuffer(size_t initialCapacity = 4096ULL);

        void clear() noexcept;
        void releaseAllocation() noexcept;

        void insert(char byte);
        void insert(std::string_view utf8Text);
        void insertCodepoint(char32_t codepoint);

        size_t deleteBeforeCursor() noexcept;
        size_t deleteAtCursor() noexcept;
        size_t deleteBytes(size_t startByte, size_t endByte);

        void moveCursor(size_t byteOffset);

        [[nodiscard]] size_t cursorOffset() const noexcept
        { return m_gapStart; }
        [[nodiscard]] size_t logicalSize() const noexcept;
        [[nodiscard]] size_t allocatedBytes() const noexcept
        { return m_buffer.capacity(); }

        [[nodiscard]] bool empty() const noexcept
        { return logicalSize() == 0ULL; }

        [[nodiscard]] char operator[](size_t byteIndex) const noexcept;

        [[nodiscard]] std::string_view prefix() const noexcept;
        [[nodiscard]] std::string_view suffix() const noexcept;
        [[nodiscard]] std::string toString() const;

        [[nodiscard]] size_t nextCodepointOffset(size_t byteOffset) const noexcept;
        [[nodiscard]] size_t prevCodepointOffset(size_t byteOffset) const noexcept;
        [[nodiscard]] char32_t codepointAt(size_t byteOffset, size_t* outNextOffset = nullptr) const noexcept;

    private:
        std::vector<char> m_buffer{};
        size_t m_gapStart{ 0ULL };
        size_t m_gapEnd{ 0ULL };

        void expandGap(size_t minAdditional = 1ULL);
    };
}

#endif // DOCUMENT_GAP_BUFFER_H