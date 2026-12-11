#ifndef BUFFER_H
#define BUFFER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document/gap_buffer.h"

namespace rogue
{
    enum class Language : uint8_t
    {
        None = 0,
        C,
        Cpp,
        Go,
        JavaScript,
        Rust,
        Java,
        CSharp,
        Python,
        Proto,
        TypeScript,
        Markdown
    };
    
    struct BufferEditDelta
    {
        size_t m_begin{ 0ULL };
        size_t m_oldLen{ 0ULL };
        size_t m_newLen{ 0ULL };
    };

    class Buffer
    {
    public:
        GapBuffer m_data{};

        Language m_language{ Language::None };
        bool m_isDirty{ true };     // AST/syntax dirty flag
        bool m_modified{ false };   // Unsaved file edits flag
        bool m_isTerminal{ false }; // Live terminal buffer flag
        uint64_t m_version{ 0ULL }; // Monotonic revision counter for User/Agent sync & render caching

        // Persisted viewport & cursor state (byte offset)
        size_t m_savedCursorOffset{ 0ULL };
        uint32_t m_savedScrollOffset{ 0U };
        uint32_t m_savedPreferredColumn{ 0U };

        // Style layers (RLE indexed by UTF-8 byte offset)
        std::vector<uint32_t> m_foregroundOffset{};
        std::vector<uint32_t> m_foreground{};
        std::vector<uint32_t> m_backgroundOffset{};
        std::vector<uint32_t> m_background{};

        std::vector<uint64_t> m_bold{};
        std::vector<uint64_t> m_italic{};
        std::vector<uint64_t> m_underline{};

        std::vector<uint32_t> m_taggedLines{};
        std::string m_snapshotText{};

        std::string m_filePath{};
        std::string m_terminalName{};
        std::vector<BufferEditDelta> m_pendingSiblingDeltas{};

        void recordEditDelta(const size_t begin, const size_t oldLen, const size_t newLen);
 
        void clear() noexcept;
        void clearStyles() noexcept;
        void markModified() noexcept;
        void replaceText(std::string_view newText);

        void setFilePath(std::string_view path);
        void setTerminalName(std::string_view name);
        [[nodiscard]] bool isTerminalBuffer() const noexcept { return m_isTerminal; }
        [[nodiscard]] const std::string& terminalName() const noexcept { return m_terminalName; }
        [[nodiscard]] static Language detectLanguage(std::string_view path) noexcept;

        // Color lookups & bitmask toggles (indexed by UTF-8 byte offset)
        [[nodiscard]] uint32_t getForeground(uint32_t byteOffset) const;
        [[nodiscard]] uint32_t getBackground(uint32_t byteOffset) const;

        [[nodiscard]] bool isBold(uint32_t byteOffset) const;
        [[nodiscard]] bool isItalic(uint32_t byteOffset) const;
        [[nodiscard]] bool isUnderline(uint32_t byteOffset) const;

        [[nodiscard]] bool isLineTagged(uint32_t lineNumber) const noexcept;
        void setLineTagged(uint32_t lineNumber, bool tagged);
        void syncTaggedLinesWithText();
        void applyTagBackgrounds();

        void toggleBoldSpan(uint32_t startByte, uint32_t endByte);
        void toggleItalicSpan(uint32_t startByte, uint32_t endByte);
        void toggleUnderlineSpan(uint32_t startByte, uint32_t endByte);
    };
}

#endif // BUFFER_H
