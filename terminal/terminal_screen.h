#ifndef TERMINAL_TERMINAL_SCREEN_H
#define TERMINAL_TERMINAL_SCREEN_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "document/appearance.h"
#include "document/buffer.h"

namespace rogue
{
    inline constexpr size_t kDefaultMaxTerminalLines{ 5000ULL };
    inline constexpr size_t kDefaultMaxCommandHistory{ 500ULL };

    enum TerminalAttrBits : uint8_t
    {
        TermAttrNone      = 0U,
        TermAttrBold      = 1U << 0U,
        TermAttrItalic    = 1U << 1U,
        TermAttrUnderline = 1U << 2U,

        TermAttrInverse   = 1U << 3U
    };

    struct TerminalCellStyle
    {
        uint32_t m_fg{ FOREGROUND };
        uint32_t m_bg{ BACKGROUND };
        uint8_t m_attrs{ TermAttrNone };
    };

    struct TerminalCell
    {
        char32_t m_cp{ U' ' };
        uint32_t m_fg{ FOREGROUND };
        uint32_t m_bg{ BACKGROUND };
        uint8_t m_attrs{ TermAttrNone };
    };

    using TerminalLine = std::vector<TerminalCell>;

    struct TerminalRenderedFrame
    {
        std::string m_text{};
        size_t m_cursorByteOffset{ 0ULL };
        std::vector<uint32_t> m_foregroundOffset{};
        std::vector<uint32_t> m_foreground{};

        std::vector<uint32_t> m_backgroundOffset{};
        std::vector<uint32_t> m_background{};
        std::vector<uint64_t> m_bold{};
        std::vector<uint64_t> m_italic{};

        std::vector<uint64_t> m_underline{};
    };

    // Pure SGR color, CSI parsing, & buffer application leaves (zero anonymous functions)
    [[nodiscard]] std::vector<uint32_t> parseCsiNumericParams(std::string_view rawParams);
    [[nodiscard]] uint32_t resolveAnsi16Color(uint32_t index0To15) noexcept;
    [[nodiscard]] uint32_t resolveXterm256Color(uint32_t index0To255) noexcept;
    void applySgrParams(TerminalCellStyle& style, std::span<const uint32_t> params) noexcept;

    [[nodiscard]] std::string formatTerminalPrompt(std::string_view workingDir);
    void appendStyledUtf8Segment(
        TerminalRenderedFrame& frame,
        std::string_view utf8Text,
        uint32_t fg,
        uint32_t bg,
        uint8_t attrs);
    void appendStyledTerminalLine(TerminalRenderedFrame& frame, const TerminalLine& line);

    void applyTerminalFrameToBuffer(TerminalRenderedFrame&& frame, Buffer& outBuffer);

    class TerminalScreen
    {
    public:
        explicit TerminalScreen(uint32_t rows = 24U, uint32_t cols = 80U, size_t maxLines = kDefaultMaxTerminalLines);

        void feed(std::string_view bytes);
        void resize(uint32_t rows, uint32_t cols);
        void clear();

        void setPrompt(std::string_view prompt)
        { m_prompt.assign(prompt.data(), prompt.size()); }
        [[nodiscard]] const std::string& prompt() const noexcept
        { return m_prompt; }

        // Client-side command line staging & editing
        void appendPendingInput(char32_t cp);
        void appendPendingInputText(std::string_view text);
        void backspacePendingInput() noexcept;
        void deletePendingInput() noexcept;

        void movePendingCursorLeft() noexcept;
        void movePendingCursorRight() noexcept;
        void movePendingCursorHome() noexcept
        { m_pendingCursorByte = 0ULL; }

        void movePendingCursorEnd() noexcept
        { m_pendingCursorByte = m_pendingInput.size(); }

        void clearPendingInput() noexcept;

        // Up/Down command history navigation
        bool historyPrevious();
        bool historyNext();
        [[nodiscard]] const std::deque<std::string>& commandHistory() const noexcept
        { return m_commandHistory; }

        // Commits pending input, records non-empty commands in history, and returns "<line>\n"
        [[nodiscard]] std::string commitPendingInputLine(bool echoToScreen);

        // Renders scrollback + viewport + styled prompt + pending input with full RLE colors
        [[nodiscard]] TerminalRenderedFrame renderToFrame() const;
        [[nodiscard]] std::string renderToText(size_t& outCursorByteOffset) const;

        [[nodiscard]] uint32_t rows() const noexcept
        { return m_rows; }
        [[nodiscard]] uint32_t cols() const noexcept
        { return m_cols; }

        [[nodiscard]] uint32_t cursorRow() const noexcept
        { return m_cursorRow; }
        [[nodiscard]] uint32_t cursorCol() const noexcept
        { return m_cursorCol; }

        [[nodiscard]] bool isAlternateScreen() const noexcept
        { return m_inAltScreen; }
        [[nodiscard]] size_t scrollbackLineCount() const noexcept
        { return m_scrollback.size(); }

        [[nodiscard]] size_t totalLineCount() const noexcept
        {
            return m_inAltScreen ? m_altGrid.size() : (m_scrollback.size() + m_primaryGrid.size());
        }

        [[nodiscard]] const std::string& pendingInput() const noexcept
        { return m_pendingInput; }
        [[nodiscard]] size_t pendingCursorByte() const noexcept
        { return m_pendingCursorByte; }

        [[nodiscard]] const std::string& oscTitle() const noexcept
        { return m_oscTitle; }

    private:
        enum class ParseState : uint8_t
        {
            Ground = 0,
            Escape,
            EscapeIntermediate,
            Csi,

            Osc,
            OscEsc,
            Dcs,
            DcsEsc
        };

        void putCodepoint(char32_t cp);
        void lineFeed(bool resetColumn);
        void reverseIndex();
        void dispatchCsi(char finalByte);

        void enterAltScreen();
        void leaveAltScreen();
        void enforceMaxLineCap();

        [[nodiscard]] std::vector<TerminalLine>& activeGrid() noexcept
        {
            return m_inAltScreen ? m_altGrid : m_primaryGrid;
        }

        [[nodiscard]] const std::vector<TerminalLine>& activeGrid() const noexcept
        {
            return m_inAltScreen ? m_altGrid : m_primaryGrid;
        }

        uint32_t m_rows{ 24U };
        uint32_t m_cols{ 80U };
        size_t m_maxLines{ kDefaultMaxTerminalLines };

        uint32_t m_cursorRow{ 0U };
        uint32_t m_cursorCol{ 0U };
        uint32_t m_savedPrimaryRow{ 0U };
        uint32_t m_savedPrimaryCol{ 0U };

        uint32_t m_savedCursorRow{ 0U };
        uint32_t m_savedCursorCol{ 0U };
        bool m_inAltScreen{ false };

        TerminalCellStyle m_currentStyle{};
        TerminalCellStyle m_savedStyle{};

        std::deque<TerminalLine> m_scrollback{};
        std::vector<TerminalLine> m_primaryGrid{};
        std::vector<TerminalLine> m_altGrid{};

        ParseState m_parseState{ ParseState::Ground };
        std::string m_csiParams{};
        std::string m_oscBuffer{};
        std::string m_oscTitle{};

        std::string m_utf8Pending{};
        std::string m_prompt{};
        std::string m_pendingInput{};
        size_t m_pendingCursorByte{ 0ULL };

        std::deque<std::string> m_commandHistory{};
        size_t m_historyBrowseIndex{ 0ULL };
        std::string m_draftInput{};
    };
}

#endif // TERMINAL_TERMINAL_SCREEN_H