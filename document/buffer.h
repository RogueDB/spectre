#ifndef DOCUMENT_BUFFER_H
#define DOCUMENT_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document/gap_buffer.h"
#include "protocol/types.h"

namespace rogue
{
    [[nodiscard]] Language detectLanguageFromPath(std::string_view path) noexcept;
    [[nodiscard]] std::string computeBufferDisplayName(std::string_view rawPath);
    [[nodiscard]] uint32_t countNewlinesInSpan(std::string_view text) noexcept;
    void toggleStyleBitRange(std::vector<uint64_t>& words, uint32_t startByte, uint32_t endByte);

    class Buffer
    {
    public:
        BufferId m_id{ kInvalidId };
        GapBuffer m_data{};

        Language m_language{ Language::None };
        bool m_modified{ false };
        bool m_isTerminal{ false };
        bool m_isColdEvicted{ false };

        uint64_t m_revision{ 1ULL };

        // Persisted viewport state when no Window currently focuses this buffer
        size_t m_savedCursorOffset{ 0ULL };
        uint32_t m_savedScrollOffset{ 0U };
        uint32_t m_savedPreferredColumn{ 0U };

        // RLE color & bitmask style layers (indexed by UTF-8 byte offset)
        std::vector<uint32_t> m_foregroundOffset{};
        std::vector<uint32_t> m_foreground{};
        std::vector<uint32_t> m_backgroundOffset{};
        std::vector<uint32_t> m_background{};

        std::vector<uint64_t> m_bold{};
        std::vector<uint64_t> m_italic{};
        std::vector<uint64_t> m_underline{};

        std::vector<uint32_t> m_taggedLines{};
        std::vector<BufferEditDelta> m_pendingDeltas{};

        std::string m_filePath{};
        std::string m_displayName{ "[No Name]" };
        std::string m_terminalName{};

        void clear() noexcept;
        void clearStyles() noexcept;
        void bumpRevision(bool setModified = true) noexcept;
        void replaceText(std::string_view newText, bool setModified = true);

        // Cold-buffer RAM eviction & hydration hooks for the async Storage worker
        void evictColdPayload() noexcept;
        void hydrateColdPayload(std::string_view diskOrJournalText);

        void setFilePath(std::string_view path);
        void setTerminalName(std::string_view name);

        void recordEdit(
            size_t beginByte,
            size_t oldByteLen,
            size_t newByteLen,
            uint32_t editLineOneBased,
            bool editAtLineStart,
            uint32_t deletedNewlines,
            uint32_t insertedNewlines);

        void shiftTaggedLines(
            uint32_t editLineOneBased,
            bool editAtLineStart,
            uint32_t deletedNewlines,
            uint32_t insertedNewlines);

        [[nodiscard]] uint32_t lineNumberAtOffset(size_t byteOffset) const noexcept;
        [[nodiscard]] bool isLineTagged(uint32_t lineNumber) const noexcept;
        void setLineTagged(uint32_t lineNumber, bool tagged);
        void applyTagBackgrounds();

        [[nodiscard]] uint32_t getForeground(uint32_t byteOffset) const noexcept;
        [[nodiscard]] uint32_t getBackground(uint32_t byteOffset) const noexcept;
        [[nodiscard]] bool isBold(uint32_t byteOffset) const noexcept;
        [[nodiscard]] bool isItalic(uint32_t byteOffset) const noexcept;

        [[nodiscard]] bool isUnderline(uint32_t byteOffset) const noexcept;

        void toggleBoldSpan(uint32_t startByte, uint32_t endByte);
        void toggleItalicSpan(uint32_t startByte, uint32_t endByte);
        void toggleUnderlineSpan(uint32_t startByte, uint32_t endByte);
    };
}

#endif // DOCUMENT_BUFFER_H