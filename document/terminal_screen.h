#ifndef DOCUMENT_TERMINAL_SCREEN_H
#define DOCUMENT_TERMINAL_SCREEN_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace rogue
{
    inline constexpr size_t kDefaultMaxTerminalLines{ 5000ULL };

    // Virtual terminal screen + scrollback model for pipe-backed shells:
    // - In-place line replacement (\r, \033[K, \033[2K, \033[G) for progress bars
    // - Full-screen alternate buffer (\033[?1049h / \033[?47h) and cursor addressing
    //   (\033[H, \033[r;cH) for refresh programs like top/docker without polluting history
    // - Local client-side command line staging with cursor editing over raw pipes
    // - 5,000-line history cap across scrollback + primary viewport
    class TerminalScreen
    {
    public:
        explicit TerminalScreen(
            uint32_t rows = 24U,
            uint32_t cols = 80U,
            size_t maxLines = kDefaultMaxTerminalLines);

        // Feeds raw UTF-8 + VT/ANSI escape stream from the pipe into the screen state.
        void feed(std::string_view bytes);

        // Resizes the active viewport grid; adjusts scrollback/grid cleanly.
        void resize(uint32_t rows, uint32_t cols);

        // Clears scrollback, active screen, and pending input line (preserves prompt).
        void clear();

        // Sets the prompt displayed on active empty input lines (e.g. "[user@dir]# ").
        void setPrompt(std::string_view prompt);
        [[nodiscard]] const std::string& prompt() const noexcept { return m_prompt; }

        // Client-side pipe line editing (since raw pipes have no kernel line discipline)
        void appendPendingInput(char32_t cp);
        void appendPendingInputText(std::string_view text);
        void backspacePendingInput() noexcept;
        void deletePendingInput() noexcept;
        void movePendingCursorLeft() noexcept;
        void movePendingCursorRight() noexcept;
        void movePendingCursorHome() noexcept;
        void movePendingCursorEnd() noexcept;
        void clearPendingInput() noexcept;

        // Commits the staged pending input line, optionally echoing "<prompt><line>\n"
        // into the screen (for POSIX bash over pipes), and returns "<line>\n" to send to stdin.
        [[nodiscard]] std::string commitPendingInputLine(bool echoToScreen);

        // Serializes scrollback + active viewport (+ prompt & staged pending input) into clean UTF-8
        // for a Spectre Buffer, and outputs the byte offset of the live terminal cursor.
        [[nodiscard]] std::string renderToText(size_t& outCursorByteOffset) const;

        [[nodiscard]] uint32_t rows() const noexcept { return m_rows; }
        [[nodiscard]] uint32_t cols() const noexcept { return m_cols; }
        [[nodiscard]] uint32_t cursorRow() const noexcept { return m_cursorRow; }
        [[nodiscard]] uint32_t cursorCol() const noexcept { return m_cursorCol; }
        [[nodiscard]] bool isAlternateScreen() const noexcept { return m_inAltScreen; }
        [[nodiscard]] size_t scrollbackLineCount() const noexcept { return m_scrollback.size(); }
        [[nodiscard]] size_t totalLineCount() const noexcept;
        [[nodiscard]] const std::string& pendingInput() const noexcept { return m_pendingInput; }
        [[nodiscard]] size_t pendingCursorByte() const noexcept { return m_pendingCursorByte; }
        [[nodiscard]] const std::string& oscTitle() const noexcept { return m_oscTitle; }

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
        void lineFeed(bool resetColumn = true);
        void reverseIndex();
        void carriageReturn() noexcept;
        void backspace() noexcept;
        void tabStop();
        void dispatchCsi(char finalByte);
        void enterAltScreen();
        void leaveAltScreen();
        void enforceMaxLineCap();

        [[nodiscard]] std::vector<std::u32string>& activeGrid() noexcept
        {
            return m_inAltScreen ? m_altGrid : m_primaryGrid;
        }
        [[nodiscard]] const std::vector<std::u32string>& activeGrid() const noexcept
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

        std::deque<std::u32string> m_scrollback{};
        std::vector<std::u32string> m_primaryGrid{};
        std::vector<std::u32string> m_altGrid{};

        ParseState m_parseState{ ParseState::Ground };
        std::string m_csiParams{};
        std::string m_oscBuffer{};
        std::string m_oscTitle{};
        std::string m_utf8Pending{};
        std::string m_prompt{};
        std::string m_pendingInput{};
        size_t m_pendingCursorByte{ 0ULL };
    };

    // Helper: parses semicolon-separated CSI numeric parameters (defaulting empty entries to 0).
    [[nodiscard]] std::vector<uint32_t> parseCsiNumericParams(std::string_view rawParams);

    // Helper: encodes a UTF-32 codepoint buffer line into UTF-8 with trailing spaces trimmed.
    [[nodiscard]] std::string encodeTerminalLineUtf8(const std::u32string& line);

    // Helper: formats "[user@working_directory]# " from OS user and working directory.
    [[nodiscard]] std::string formatTerminalPrompt(std::string_view workingDir);
}

#endif // DOCUMENT_TERMINAL_SCREEN_H