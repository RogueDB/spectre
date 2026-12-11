#include "terminal/terminal_screen.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <utility>
#include <utf8proc.h>

namespace rogue
{
    std::vector<uint32_t> parseCsiNumericParams(std::string_view rawParams)
    {
        std::vector<uint32_t> out{};
        if(!rawParams.empty() && (rawParams.front() == '?' || rawParams.front() == '>' || rawParams.front() == '!'))
        {
            rawParams.remove_prefix(1ULL);
        }

        if(rawParams.empty()) return out;

        size_t start{ 0ULL };
        while(start <= rawParams.size())
        {
            const size_t sep{ rawParams.find_first_of(";:", start) };
            const std::string_view part{
                (sep == std::string_view::npos)
                    ? rawParams.substr(start)
                    : rawParams.substr(start, sep - start)
            };

            uint32_t val{ 0U };
            if(!part.empty())
            {
                (void)std::from_chars(part.data(), part.data() + part.size(), val);
            }

            out.push_back(val);

            if(sep == std::string_view::npos) break;

            start = sep + 1ULL;
        }
        return out;
    }

    uint32_t resolveAnsi16Color(const uint32_t index0To15) noexcept
    {
        // One Dark-aligned 16-color ANSI palette matching Spectre's theme
        static constexpr std::array<uint32_t, 16> kAnsi16{{
            0x282C34U, // 0: Black
            0xE06C75U, // 1: Red
            0x98C379U, // 2: Green
            0xE5C07BU, // 3: Yellow
            0x61AFEFU, // 4: Blue
            0xC678DDU, // 5: Magenta
            0x56B6C2U, // 6: Cyan
            0xABB2BFU, // 7: White
            0x5C6370U, // 8: Bright Black (Gray)
            0xBE5046U, // 9: Bright Red
            0xB5CEA8U, // 10: Bright Green
            0xD19A66U, // 11: Bright Yellow
            0x73C0FFU, // 12: Bright Blue
            0xD898EEU, // 13: Bright Magenta
            0x70D2DEU, // 14: Bright Cyan
            0xFFFFFFU  // 15: Bright White
        }};
        return kAnsi16[index0To15 & 15U];
    }

    uint32_t resolveXterm256Color(const uint32_t index0To255) noexcept
    {
        const uint32_t idx{ index0To255 & 0xFFU };
        if(idx < 16U)
        {
            return resolveAnsi16Color(idx);
        }

        if(idx < 232U)
        {
            static constexpr std::array<uint32_t, 6> kCubeLevels{{ 0U, 95U, 135U, 175U, 215U, 255U }};
            const uint32_t cube{ idx - 16U };
            const uint32_t r{ kCubeLevels[(cube / 36U) % 6U] };
            const uint32_t g{ kCubeLevels[(cube / 6U) % 6U] };

            const uint32_t b{ kCubeLevels[cube % 6U] };
            return (r << 16U) | (g << 8U) | b;
        }

        const uint32_t gray{ 8U + ((idx - 232U) * 10U) };
        return (gray << 16U) | (gray << 8U) | gray;
    }

    void applySgrParams(TerminalCellStyle& style, const std::span<const uint32_t> params) noexcept
    {
        if(params.empty())
        {
            style = TerminalCellStyle{};
            return;
        }

        for(size_t i{ 0ULL }; i < params.size(); ++i)
        {
            const uint32_t code{ params[i] };
            if(code == 0U)
            {
                style = TerminalCellStyle{};
            }
            else if(code == 1U)  style.m_attrs |= TermAttrBold;
            else if(code == 3U)  style.m_attrs |= TermAttrItalic;
            else if(code == 4U)  style.m_attrs |= TermAttrUnderline;
            else if(code == 7U)  style.m_attrs |= TermAttrInverse;
            else if(code == 22U) style.m_attrs &= static_cast<uint8_t>(~TermAttrBold);
            else if(code == 23U) style.m_attrs &= static_cast<uint8_t>(~TermAttrItalic);
            else if(code == 24U) style.m_attrs &= static_cast<uint8_t>(~TermAttrUnderline);
            else if(code == 27U) style.m_attrs &= static_cast<uint8_t>(~TermAttrInverse);
            else if(code == 39U) style.m_fg = FOREGROUND;
            else if(code == 49U) style.m_bg = BACKGROUND;
            else if((code >= 30U && code <= 37U)
                || (code >= 90U && code <= 97U)
                || (code >= 40U && code <= 47U)
                || (code >= 100U && code <= 107U))
            {
                const bool isFg{ (code >= 30U && code <= 37U) || (code >= 90U && code <= 97U) };
                const bool isBright{ code >= 90U };
                const uint32_t baseIdx{ isFg ? (code - (isBright ? 90U : 30U)) : (code - (isBright ? 100U : 40U)) };
                const uint32_t rgb{ resolveAnsi16Color(baseIdx + (isBright ? 8U : 0U)) };

                if(isFg) style.m_fg = rgb;
                else style.m_bg = rgb;
            }
            else if((code == 38U || code == 48U) && (i + 1ULL) < params.size())
            {
                const bool isFg{ code == 38U };
                const uint32_t mode{ params[i + 1ULL] };
                if(mode == 5U && (i + 2ULL) < params.size())
                {
                    const uint32_t rgb{ resolveXterm256Color(params[i + 2ULL]) };
                    if(isFg) style.m_fg = rgb;
                    else style.m_bg = rgb;

                    i += 2ULL;
                }
                else if(mode == 2U && (i + 4ULL) < params.size())
                {
                    const uint32_t r{ std::min(params[i + 2ULL], 255U) };
                    const uint32_t g{ std::min(params[i + 3ULL], 255U) };
                    const uint32_t b{ std::min(params[i + 4ULL], 255U) };
                    const uint32_t rgb{ (r << 16U) | (g << 8U) | b };

                    if(isFg) style.m_fg = rgb;
                    else style.m_bg = rgb;

                    i += 4ULL;
                }
            }
        }
    }

    std::string formatTerminalPrompt(const std::string_view workingDir)
    {
        std::string user{};
#ifdef _WIN32
        if(const char* envUser{ std::getenv("USERNAME") }; envUser && *envUser != '\0') user = envUser;
#else
        if(const char* envUser{ std::getenv("USER") }; envUser && *envUser != '\0') user = envUser;
        else if(const char* envLog{ std::getenv("LOGNAME") }; envLog && *envLog != '\0') user = envLog;
#endif
        if(user.empty()) user = "user";

        std::error_code ec{};
        std::filesystem::path dirPath{
            (workingDir.empty() || workingDir == ".")
                ? std::filesystem::current_path(ec)
                : std::filesystem::path{ workingDir }
        };
        if(!dirPath.empty() && dirPath.is_relative())
        {
            const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
            if(!ec && !cwd.empty()) dirPath = cwd / dirPath;
        }

        const std::filesystem::path norm{ dirPath.lexically_normal() };
        std::string dirLabel{ norm.filename().string() };
        if(dirLabel.empty() && norm.has_parent_path())
        {
            dirLabel = norm.parent_path().filename().string();
        }

        if(dirLabel.empty())
        {
            dirLabel = norm.empty() ? std::string{ "." } : norm.generic_string();
        }

        return "[" + user + "@" + dirLabel + "]# ";
    }

    void appendStyledUtf8Segment(
        TerminalRenderedFrame& frame,
        const std::string_view utf8Text,
        const uint32_t fg,
        const uint32_t bg,
        const uint8_t attrs)
    {
        if(utf8Text.empty()) return;

        const size_t startByte{ frame.m_text.size() };
        frame.m_text.append(utf8Text.data(), utf8Text.size());
        const size_t endByte{ frame.m_text.size() };

        const uint32_t effFg{ ((attrs & TermAttrInverse) != 0U) ? bg : fg };
        const uint32_t effBg{ ((attrs & TermAttrInverse) != 0U) ? fg : bg };

        if(frame.m_foreground.empty() || frame.m_foreground.back() != effFg)
        {
            frame.m_foregroundOffset.push_back(static_cast<uint32_t>(startByte));
            frame.m_foreground.push_back(effFg);
        }

        if(frame.m_background.empty() || frame.m_background.back() != effBg)
        {
            frame.m_backgroundOffset.push_back(static_cast<uint32_t>(startByte));
            frame.m_background.push_back(effBg);
        }

        const size_t neededWords{ (endByte + 63ULL) / 64ULL };
        if(frame.m_bold.size() < neededWords)
        {
            frame.m_bold.resize(neededWords, 0ULL);
            frame.m_italic.resize(neededWords, 0ULL);
            frame.m_underline.resize(neededWords, 0ULL);
        }

        const bool bold{ (attrs & TermAttrBold) != 0U };
        const bool italic{ (attrs & TermAttrItalic) != 0U };
        const bool under{ (attrs & TermAttrUnderline) != 0U };
        if(bold || italic || under)
        {
            for(size_t b{ startByte }; b < endByte; ++b)
            {
                const size_t word{ b >> 6ULL };
                const uint64_t mask{ 1ULL << (b & 63ULL) };
                if(bold) frame.m_bold[word] |= mask;

                if(italic) frame.m_italic[word] |= mask;

                if(under) frame.m_underline[word] |= mask;
            }
        }
    }

    void appendStyledTerminalLine(TerminalRenderedFrame& frame, const TerminalLine& line)
    {
        size_t end{ line.size() };
        while(end > 0ULL
            && line[end - 1ULL].m_cp == U' '
            && line[end - 1ULL].m_bg == BACKGROUND
            && (line[end - 1ULL].m_attrs & (TermAttrInverse | TermAttrUnderline)) == 0U)
        {
            --end;
        }

        utf8proc_uint8_t utf8Buf[4]{};
        for(size_t i{ 0ULL }; i < end; ++i)
        {
            const TerminalCell& cell{ line[i] };
            if(cell.m_cp == 0U) continue;

            const utf8proc_ssize_t len{
                utf8proc_encode_char(static_cast<utf8proc_int32_t>(cell.m_cp), utf8Buf)
            };
            if(len > 0)
            {
                appendStyledUtf8Segment(
                    frame,
                    std::string_view{ reinterpret_cast<const char*>(utf8Buf), static_cast<size_t>(len) },
                    cell.m_fg,
                    cell.m_bg,
                    cell.m_attrs);
            }
        }
    }

    void applyTerminalFrameToBuffer(TerminalRenderedFrame&& frame, Buffer& outBuffer)
    {
        outBuffer.replaceText(frame.m_text, false);
        outBuffer.m_modified = false;
        outBuffer.m_savedCursorOffset = std::min(frame.m_cursorByteOffset, outBuffer.m_data.logicalSize());
        outBuffer.m_foregroundOffset = std::move(frame.m_foregroundOffset);

        outBuffer.m_foreground = std::move(frame.m_foreground);
        outBuffer.m_backgroundOffset = std::move(frame.m_backgroundOffset);
        outBuffer.m_background = std::move(frame.m_background);
        outBuffer.m_bold = std::move(frame.m_bold);

        outBuffer.m_italic = std::move(frame.m_italic);
        outBuffer.m_underline = std::move(frame.m_underline);
    }

    TerminalScreen::TerminalScreen(const uint32_t rows, const uint32_t cols, const size_t maxLines)
        : m_rows(std::max(1U, rows))
        , m_cols(std::max(1U, cols))
        , m_maxLines(std::max<size_t>(1ULL, maxLines))
        , m_primaryGrid(m_rows)
        , m_altGrid(m_rows)
    {
    }

    void TerminalScreen::clear()
    {
        m_scrollback.clear();
        m_primaryGrid.assign(m_rows, TerminalLine{});
        m_altGrid.assign(m_rows, TerminalLine{});
        m_cursorRow = 0U;

        m_cursorCol = 0U;
        m_savedPrimaryRow = 0U;
        m_savedPrimaryCol = 0U;
        m_savedCursorRow = 0U;

        m_savedCursorCol = 0U;
        m_inAltScreen = false;
        m_currentStyle = TerminalCellStyle{};
        m_savedStyle = TerminalCellStyle{};

        m_parseState = ParseState::Ground;
        m_csiParams.clear();
        m_oscBuffer.clear();
        m_utf8Pending.clear();

        m_pendingInput.clear();
        m_pendingCursorByte = 0ULL;
        m_historyBrowseIndex = m_commandHistory.size();
        m_draftInput.clear();
    }

    void TerminalScreen::appendPendingInput(const char32_t cp)
    {
        if(cp < 0x20U || cp == 0x7FU || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) return;

        utf8proc_uint8_t buf[4]{};
        const utf8proc_ssize_t len{ utf8proc_encode_char(static_cast<utf8proc_int32_t>(cp), buf) };
        if(len > 0)
        {
            const size_t insertPos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
            m_pendingInput.insert(insertPos, reinterpret_cast<const char*>(buf), static_cast<size_t>(len));
            m_pendingCursorByte = insertPos + static_cast<size_t>(len);
            m_historyBrowseIndex = m_commandHistory.size();
        }
    }

    void TerminalScreen::appendPendingInputText(const std::string_view text)
    {
        for (const char ch : text)
        {
            const unsigned char u{ static_cast<unsigned char>(ch) };
            if(u >= 0x20U && u != 0x7FU)
            {
                const size_t insertPos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
                m_pendingInput.insert(insertPos, 1ULL, ch);
                m_pendingCursorByte = insertPos + 1ULL;
            }
        }
        m_historyBrowseIndex = m_commandHistory.size();
    }

    void TerminalScreen::backspacePendingInput() noexcept
    {
        const size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if(pos == 0ULL) return;

        size_t start{ pos - 1ULL };
        while(start > 0ULL && (static_cast<uint8_t>(m_pendingInput[start]) & 0xC0U) == 0x80U)
        {
            --start;
        }

        m_pendingInput.erase(start, pos - start);
        m_pendingCursorByte = start;
        m_historyBrowseIndex = m_commandHistory.size();
    }

    void TerminalScreen::deletePendingInput() noexcept
    {
        const size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if(pos >= m_pendingInput.size()) return;

        size_t end{ pos + 1ULL };
        while(end < m_pendingInput.size() && (static_cast<uint8_t>(m_pendingInput[end]) & 0xC0U) == 0x80U)
        {
            ++end;
        }

        m_pendingInput.erase(pos, end - pos);
        m_historyBrowseIndex = m_commandHistory.size();
    }

    void TerminalScreen::movePendingCursorLeft() noexcept
    {
        size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if(pos == 0ULL) return;

        --pos;
        while(pos > 0ULL && (static_cast<uint8_t>(m_pendingInput[pos]) & 0xC0U) == 0x80U)
        {
            --pos;
        }

        m_pendingCursorByte = pos;
    }

    void TerminalScreen::movePendingCursorRight() noexcept
    {
        size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if(pos >= m_pendingInput.size()) return;

        ++pos;
        while(pos < m_pendingInput.size() && (static_cast<uint8_t>(m_pendingInput[pos]) & 0xC0U) == 0x80U)
        {
            ++pos;
        }

        m_pendingCursorByte = pos;
    }

    void TerminalScreen::clearPendingInput() noexcept
    {
        m_pendingInput.clear();
        m_pendingCursorByte = 0ULL;
        m_historyBrowseIndex = m_commandHistory.size();
        m_draftInput.clear();
    }

    bool TerminalScreen::historyPrevious()
    {
        if(m_commandHistory.empty()) return false;

        if(m_historyBrowseIndex >= m_commandHistory.size())
        {
            m_draftInput = m_pendingInput;
            m_historyBrowseIndex = m_commandHistory.size() - 1ULL;
        }
        else if(m_historyBrowseIndex > 0ULL)
        {
            --m_historyBrowseIndex;
        }
        else
        {
            return false;
        }

        m_pendingInput = m_commandHistory[m_historyBrowseIndex];
        m_pendingCursorByte = m_pendingInput.size();
        return true;
    }

    bool TerminalScreen::historyNext()
    {
        if(m_historyBrowseIndex >= m_commandHistory.size()) return false;

        ++m_historyBrowseIndex;
        if(m_historyBrowseIndex >= m_commandHistory.size())
        {
            m_pendingInput = m_draftInput;
        }
        else
        {
            m_pendingInput = m_commandHistory[m_historyBrowseIndex];
        }

        m_pendingCursorByte = m_pendingInput.size();
        return true;
    }

    std::string TerminalScreen::commitPendingInputLine(const bool echoToScreen)
    {
        std::string cmdLine{ std::move(m_pendingInput) };
        m_pendingInput.clear();
        m_pendingCursorByte = 0ULL;
        m_draftInput.clear();

        bool hasNonSpace{ false };
        for (const char ch : cmdLine)
        {
            if(ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
            {
                hasNonSpace = true;
                break;
            }
        }
        if(hasNonSpace && (m_commandHistory.empty() || m_commandHistory.back() != cmdLine))
        {
            if(m_commandHistory.size() >= kDefaultMaxCommandHistory)
            {
                m_commandHistory.pop_front();
            }

            m_commandHistory.push_back(cmdLine);
        }

        m_historyBrowseIndex = m_commandHistory.size();

        std::string payload{ std::move(cmdLine) };
        payload.push_back('\n');

        if(echoToScreen)
        {
            std::string echoed{};
            if(m_cursorCol == 0U && !m_inAltScreen)
            {
                echoed += "\033[1;32m";
                echoed += m_prompt.empty() ? std::string_view{ "$ " } : std::string_view{ m_prompt };
                echoed += "\033[0m";
            }

            echoed += payload;
            feed(echoed);
        }

        return payload;
    }

    void TerminalScreen::resize(const uint32_t rows, const uint32_t cols)
    {
        const uint32_t newRows{ std::max(1U, rows) };
        const uint32_t newCols{ std::max(1U, cols) };

        if(newRows != m_rows)
        {
            if(newRows < m_rows)
            {
                const uint32_t excess{ m_rows - newRows };
                for(uint32_t r{ 0U }; r < excess && !m_primaryGrid.empty(); ++r)
                {
                    if(!m_primaryGrid.front().empty() || !m_scrollback.empty())
                    {
                        m_scrollback.push_back(std::move(m_primaryGrid.front()));
                    }

                    m_primaryGrid.erase(m_primaryGrid.begin());
                }
            }

            m_primaryGrid.resize(newRows);
            m_altGrid.resize(newRows);
            m_rows = newRows;
            enforceMaxLineCap();
        }

        m_cols = newCols;
        m_cursorRow = std::min(m_cursorRow, m_rows - 1U);
        m_cursorCol = std::min(m_cursorCol, m_cols - 1U);
    }

    void TerminalScreen::enforceMaxLineCap()
    {
        const size_t maxScrollback{ (m_maxLines > m_rows) ? (m_maxLines - m_rows) : 0ULL };
        while(m_scrollback.size() > maxScrollback)
        {
            m_scrollback.pop_front();
        }
    }

    void TerminalScreen::enterAltScreen()
    {
        if(m_inAltScreen) return;

        m_savedPrimaryRow = m_cursorRow;
        m_savedPrimaryCol = m_cursorCol;
        m_savedStyle = m_currentStyle;
        m_inAltScreen = true;

        m_altGrid.assign(m_rows, TerminalLine{});
        m_cursorRow = 0U;
        m_cursorCol = 0U;
    }

    void TerminalScreen::leaveAltScreen()
    {
        if(!m_inAltScreen) return;

        m_inAltScreen = false;
        m_altGrid.clear();
        m_currentStyle = m_savedStyle;
        m_cursorRow = std::min(m_savedPrimaryRow, m_rows - 1U);

        m_cursorCol = std::min(m_savedPrimaryCol, m_cols - 1U);
    }

    void TerminalScreen::lineFeed(const bool resetColumn)
    {
        if(resetColumn) m_cursorCol = 0U;

        if((m_cursorRow + 1U) < m_rows)
        {
            ++m_cursorRow;
            return;
        }

        std::vector<TerminalLine>& grid{ activeGrid() };
        if(!grid.empty())
        {
            if(!m_inAltScreen)
            {
                m_scrollback.push_back(std::move(grid.front()));
                enforceMaxLineCap();
            }

            grid.erase(grid.begin());
            grid.emplace_back();
        }
    }

    void TerminalScreen::reverseIndex()
    {
        if(m_cursorRow > 0U)
        {
            --m_cursorRow;
            return;
        }

        std::vector<TerminalLine>& grid{ activeGrid() };
        if(!grid.empty())
        {
            grid.pop_back();
            grid.insert(grid.begin(), TerminalLine{});
        }
    }

    void TerminalScreen::putCodepoint(const char32_t cp)
    {
        if(cp < 0x20U || cp == 0x7FU) return;

        if(m_cursorCol >= m_cols)
        {
            m_cursorCol = 0U;
            lineFeed(true);
        }

        std::vector<TerminalLine>& grid{ activeGrid() };
        if(m_cursorRow >= grid.size())
        {
            grid.resize(m_rows);
        }

        TerminalLine& line{ grid[m_cursorRow] };
        if(line.size() <= m_cursorCol)
        {
            line.resize(static_cast<size_t>(m_cursorCol) + 1ULL, TerminalCell{});
        }

        line[m_cursorCol] = TerminalCell{
            .m_cp = cp,
            .m_fg = m_currentStyle.m_fg,
            .m_bg = m_currentStyle.m_bg,
            .m_attrs = m_currentStyle.m_attrs
        };

        m_cursorCol = ((m_cursorCol + 1U) < m_cols) ? (m_cursorCol + 1U) : m_cols;
    }

    void TerminalScreen::dispatchCsi(const char finalByte)
    {
        const bool isPrivate{ !m_csiParams.empty() && m_csiParams.front() == '?' };
        const std::vector<uint32_t> params{ parseCsiNumericParams(m_csiParams) };

        std::vector<TerminalLine>& grid{ activeGrid() };
        if(grid.size() < m_rows) grid.resize(m_rows);

        if(isPrivate)
        {
            if(finalByte == 'h' || finalByte == 'l')
            {
                const bool enable{ finalByte == 'h' };
                for (const uint32_t mode : params)
                {
                    if(mode == 1049U || mode == 47U || mode == 1047U)
                    {
                        if(enable) enterAltScreen();
                        else leaveAltScreen();
                    }
                }
            }

            return;
        }

        if(finalByte == 'm')
        {
            applySgrParams(m_currentStyle, params);
            return;
        }

        const uint32_t p0Def1{ (params.empty() || params[0] == 0U) ? 1U : params[0] };
        const uint32_t p1Def1{ (params.size() < 2ULL || params[1] == 0U) ? 1U : params[1] };
        const uint32_t p0Def0{ params.empty() ? 0U : params[0] };

        const TerminalCell blankCell{
            U' ', m_currentStyle.m_fg, m_currentStyle.m_bg, m_currentStyle.m_attrs
        };

        switch(finalByte)
        {
        case 'H':
        case 'f':
                m_cursorRow = std::min(p0Def1 - 1U, m_rows - 1U);
                m_cursorCol = std::min(p1Def1 - 1U, m_cols - 1U);
                break;

        case 'd':
                m_cursorRow = std::min(p0Def1 - 1U, m_rows - 1U);
                break;
        case 'A':
                m_cursorRow = (m_cursorRow > p0Def1) ? (m_cursorRow - p0Def1) : 0U;
                break;

        case 'B':
                m_cursorRow = std::min(m_cursorRow + p0Def1, m_rows - 1U);
                break;
        case 'C':
                m_cursorCol = std::min(m_cursorCol + p0Def1, m_cols - 1U);
                break;

        case 'D':
                m_cursorCol = (m_cursorCol > p0Def1) ? (m_cursorCol - p0Def1) : 0U;
                break;
        case 'E':
                m_cursorRow = std::min(m_cursorRow + p0Def1, m_rows - 1U);
                m_cursorCol = 0U;
                break;

        case 'F':
                m_cursorRow = (m_cursorRow > p0Def1) ? (m_cursorRow - p0Def1) : 0U;
                m_cursorCol = 0U;
                break;

        case 'G':
                m_cursorCol = std::min(p0Def1 - 1U, m_cols - 1U);
                break;
        case 'K':
            {
                TerminalLine& line{ grid[m_cursorRow] };
                if(p0Def0 == 0U)
                {
                    if(m_cursorCol < line.size()) line.resize(m_cursorCol);
                }
                else if(p0Def0 == 1U)
                {
                    const size_t limit{ std::min<size_t>(static_cast<size_t>(m_cursorCol) + 1ULL, line.size()) };
                    for(size_t i{ 0ULL }; i < limit; ++i) line[i] = blankCell;
                }
                else if(p0Def0 == 2U)
                {
                    line.clear();
                }

                break;
            }
        case 'J':
            {
                if(p0Def0 == 3U)
                {
                    if(!m_inAltScreen) m_scrollback.clear();

                    for (TerminalLine& row : grid) row.clear();
                }
                else if(p0Def0 == 2U)
                {
                    for (TerminalLine& row : grid) row.clear();
                }
                else if(p0Def0 == 0U)
                {
                    if(m_cursorCol < grid[m_cursorRow].size()) grid[m_cursorRow].resize(m_cursorCol);

                    for(uint32_t r{ m_cursorRow + 1U }; r < m_rows; ++r) grid[r].clear();
                }
                else if(p0Def0 == 1U)
                {
                    for(uint32_t r{ 0U }; r < m_cursorRow; ++r) grid[r].clear();
                    const size_t limit{ std::min<size_t>(static_cast<size_t>(m_cursorCol) + 1ULL, grid[m_cursorRow].size()) };
                    for(size_t i{ 0ULL }; i < limit; ++i) grid[m_cursorRow][i] = blankCell;
                }

                break;
            }
        case 'X':
            {
                TerminalLine& line{ grid[m_cursorRow] };
                const size_t endCol{ std::min<size_t>(static_cast<size_t>(m_cursorCol) + p0Def1, line.size()) };
                for(size_t i{ m_cursorCol }; i < endCol; ++i) line[i] = blankCell;
                break;
            }
        case 'L':
            {
                const uint32_t n{ std::min(p0Def1, m_rows - m_cursorRow) };
                grid.insert(grid.begin() + m_cursorRow, n, TerminalLine{});
                grid.resize(m_rows);
                break;
            }
        case 'M':
            {
                const uint32_t n{ std::min(p0Def1, m_rows - m_cursorRow) };
                grid.erase(grid.begin() + m_cursorRow, grid.begin() + m_cursorRow + n);
                grid.resize(m_rows);
                break;
            }
        case 'P':
            {
                TerminalLine& line{ grid[m_cursorRow] };
                if(m_cursorCol < line.size())
                {
                    const size_t del{ std::min<size_t>(p0Def1, line.size() - m_cursorCol) };
                    line.erase(line.begin() + m_cursorCol, line.begin() + m_cursorCol + static_cast<ptrdiff_t>(del));
                }

                break;
            }
        case 'S':
            {
                const uint32_t n{ std::min(p0Def1, m_rows) };
                for(uint32_t i{ 0U }; i < n; ++i)
                {
                    if(!m_inAltScreen)
                    {
                        m_scrollback.push_back(std::move(grid.front()));
                        enforceMaxLineCap();
                    }

                    grid.erase(grid.begin());
                    grid.emplace_back();
                }
                break;
            }
        case 'T':
            {
                const uint32_t n{ std::min(p0Def1, m_rows) };
                for(uint32_t i{ 0U }; i < n; ++i)
                {
                    grid.pop_back();
                    grid.insert(grid.begin(), TerminalLine{});
                }
                break;
            }
        case 's':
                m_savedCursorRow = m_cursorRow;
                m_savedCursorCol = m_cursorCol;
                break;

        case 'u':
                m_cursorRow = std::min(m_savedCursorRow, m_rows - 1U);
                m_cursorCol = std::min(m_savedCursorCol, m_cols - 1U);
                break;

        default:
                break;
        }
    }

    void TerminalScreen::feed(const std::string_view bytes)
    {
        if(bytes.empty()) return;

        m_utf8Pending.append(bytes.data(), bytes.size());
        size_t pos{ 0ULL };

        while(pos < m_utf8Pending.size())
        {
            const unsigned char byte{ static_cast<unsigned char>(m_utf8Pending[pos]) };

            if(m_parseState == ParseState::Escape)
            {
                ++pos;
                if(byte == '[')
                { m_csiParams.clear(); m_parseState = ParseState::Csi; }
                else if(byte == ']')
                { m_oscBuffer.clear(); m_parseState = ParseState::Osc; }
                else if(byte == 'P') m_parseState = ParseState::Dcs;
                else if(byte == '(' || byte == ')' || byte == '*' || byte == '+' || byte == '#' || byte == ' ')
                {
                    m_parseState = ParseState::EscapeIntermediate;
                }
                else if(byte == '7')
                {
                    m_savedCursorRow = m_cursorRow;
                    m_savedCursorCol = m_cursorCol;
                    m_parseState = ParseState::Ground;
                }
                else if(byte == '8')
                {
                    m_cursorRow = std::min(m_savedCursorRow, m_rows - 1U);
                    m_cursorCol = std::min(m_savedCursorCol, m_cols - 1U);
                    m_parseState = ParseState::Ground;
                }
                else if(byte == 'M')
                {
                    reverseIndex();
                    m_parseState = ParseState::Ground;
                }
                else if(byte == 'D' || byte == 'E')
                {
                    lineFeed(byte == 'E');
                    m_parseState = ParseState::Ground;
                }
                else if(byte == 'c')
                {
                    clear();
                }
                else
                {
                    m_parseState = ParseState::Ground;
                }

                continue;
            }

            if(m_parseState == ParseState::EscapeIntermediate)
            {
                ++pos;
                m_parseState = ParseState::Ground;
                continue;
            }

            if(m_parseState == ParseState::Dcs)
            {
                ++pos;
                if(byte == 0x1BU) m_parseState = ParseState::DcsEsc;
                else if(byte == 0x07U) m_parseState = ParseState::Ground;

                continue;
            }

            if(m_parseState == ParseState::DcsEsc)
            {
                ++pos;
                m_parseState = ParseState::Ground;
                continue;
            }

            if(m_parseState == ParseState::Csi)
            {
                ++pos;
                if(byte >= 0x40U && byte <= 0x7EU)
                {
                    dispatchCsi(static_cast<char>(byte));
                    m_csiParams.clear();
                    m_parseState = ParseState::Ground;
                }
                else if(m_csiParams.size() < 64ULL)
                {
                    m_csiParams.push_back(static_cast<char>(byte));
                }

                continue;
            }

            if(m_parseState == ParseState::Osc)
            {
                ++pos;
                if(byte == 0x07U)
                {
                    if(m_oscBuffer.size() > 2ULL
                        && (m_oscBuffer[0] == '0' || m_oscBuffer[0] == '2')
                        && m_oscBuffer[1] == ';')
                    {
                        m_oscTitle = m_oscBuffer.substr(2ULL);
                    }

                    m_oscBuffer.clear();
                    m_parseState = ParseState::Ground;
                }
                else if(byte == 0x1BU) m_parseState = ParseState::OscEsc;
                else if(m_oscBuffer.size() < 256ULL) m_oscBuffer.push_back(static_cast<char>(byte));

                continue;
            }

            if(m_parseState == ParseState::OscEsc)
            {
                ++pos;
                if(byte == '\\'
                    && m_oscBuffer.size() > 2ULL
                    && (m_oscBuffer[0] == '0' || m_oscBuffer[0] == '2')
                    && m_oscBuffer[1] == ';')
                {
                    m_oscTitle = m_oscBuffer.substr(2ULL);
                }

                m_oscBuffer.clear();
                m_parseState = ParseState::Ground;
                continue;
            }

            if(byte == 0x1BU)
            { ++pos; m_parseState = ParseState::Escape; continue; }

            if(byte == '\r')
            { ++pos; m_cursorCol = 0U; continue; }

            if(byte == '\n')
            { ++pos; lineFeed(true); continue; }

            if(byte == '\b')
            { ++pos; if(m_cursorCol > 0U) --m_cursorCol; continue; }

            if(byte == '\t')
            {
                ++pos;
                const uint32_t nextStop{ std::min(m_cols - 1U, ((m_cursorCol / 8U) + 1U) * 8U) };
                while(m_cursorCol < nextStop) putCodepoint(U' ');
                continue;
            }

            if(byte < 0x20U || byte == 0x7FU)
            {
                ++pos;
                continue;
            }

            utf8proc_int32_t cp{ 0 };
            const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(m_utf8Pending.data() + pos) };
            const utf8proc_ssize_t rem{ static_cast<utf8proc_ssize_t>(m_utf8Pending.size() - pos) };
            const utf8proc_ssize_t step{ utf8proc_iterate(ptr, rem, &cp) };

            if(step <= 0)
            {
                if(rem < 4 && (byte & 0xC0U) == 0xC0U) break;

                ++pos;
                continue;
            }

            pos += static_cast<size_t>(step);
            putCodepoint(static_cast<char32_t>(cp));
        }

        m_utf8Pending.erase(0ULL, pos);
    }

    TerminalRenderedFrame TerminalScreen::renderToFrame() const
    {
        TerminalRenderedFrame frame{};
        const std::vector<TerminalLine>& grid{ activeGrid() };
        const size_t scrollCount{ m_inAltScreen ? 0ULL : m_scrollback.size() };

        size_t activeRowCount{ grid.size() };
        const size_t minRow{ std::min<size_t>(static_cast<size_t>(m_cursorRow) + 1ULL, activeRowCount) };
        while(activeRowCount > minRow && grid[activeRowCount - 1ULL].empty())
        {
            --activeRowCount;
        }

        frame.m_text.reserve((scrollCount + activeRowCount) * 48ULL + m_prompt.size() + m_pendingInput.size());

        for(size_t i{ 0ULL }; i < scrollCount; ++i)
        {
            appendStyledTerminalLine(frame, m_scrollback[i]);
            frame.m_text.push_back('\n');
        }

        for(size_t r{ 0ULL }; r < activeRowCount; ++r)
        {
            const size_t lineStartOffset{ frame.m_text.size() };
            appendStyledTerminalLine(frame, grid[r]);

            if(r == static_cast<size_t>(m_cursorRow))
            {
                const size_t lineBytes{ frame.m_text.size() - lineStartOffset };
                size_t col{ 0ULL };
                size_t relByte{ 0ULL };
                while(relByte < lineBytes && col < static_cast<size_t>(m_cursorCol))
                {
                    ++relByte;
                    while(relByte < lineBytes && (static_cast<unsigned char>(frame.m_text[lineStartOffset + relByte]) & 0xC0U) == 0x80U)
                    {
                        ++relByte;
                    }

                    ++col;
                }

                const bool atEmptyPromptRow{
                    !m_inAltScreen && m_cursorCol == 0U && lineBytes == 0ULL
                };

                if(atEmptyPromptRow && (!m_prompt.empty() || !m_pendingInput.empty()))
                {
                    const std::string_view promptStr{
                        m_prompt.empty() ? std::string_view{ "$ " } : std::string_view{ m_prompt }
                    };
                    appendStyledUtf8Segment(frame, promptStr, ACCENT_GREEN, BACKGROUND, TermAttrBold);

                    relByte = promptStr.size();
                }

                if(!m_pendingInput.empty())
                {
                    // When at end of line (standard pipe prompt), append styled pending input cleanly
                    if((lineStartOffset + relByte) == frame.m_text.size())
                    {
                        appendStyledUtf8Segment(frame, m_pendingInput, FOREGROUND, BACKGROUND, TermAttrNone);
                    }
                    else
                    {
                        frame.m_text.insert(lineStartOffset + relByte, m_pendingInput);
                    }

                    relByte += std::min(m_pendingCursorByte, m_pendingInput.size());
                }

                frame.m_cursorByteOffset = lineStartOffset + relByte;
            }

            if((r + 1ULL) < activeRowCount)
            {
                frame.m_text.push_back('\n');
            }
        }

        return frame;
    }

    std::string TerminalScreen::renderToText(size_t& outCursorByteOffset) const
    {
        TerminalRenderedFrame frame{ renderToFrame() };
        outCursorByteOffset = frame.m_cursorByteOffset;
        return std::move(frame.m_text);
    }
}