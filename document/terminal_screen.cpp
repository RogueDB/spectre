#include "document/terminal_screen.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <utf8proc.h>

namespace rogue
{
    std::vector<uint32_t> parseCsiNumericParams(std::string_view rawParams)
    {
        std::vector<uint32_t> out{};
        if (!rawParams.empty() && (rawParams.front() == '?' || rawParams.front() == '>' || rawParams.front() == '!'))
        {
            rawParams.remove_prefix(1ULL);
        }
        if (rawParams.empty()) return out;

        size_t start{ 0ULL };
        while (start <= rawParams.size())
        {
            const size_t semi{ rawParams.find(';', start) };
            const std::string_view part{
                (semi == std::string_view::npos)
                    ? rawParams.substr(start)
                    : rawParams.substr(start, semi - start)
            };

            uint32_t val{ 0U };
            if (!part.empty())
            {
                std::from_chars(part.data(), part.data() + part.size(), val);
            }
            out.push_back(val);

            if (semi == std::string_view::npos) break;
            start = semi + 1ULL;
        }
        return out;
    }

    std::string encodeTerminalLineUtf8(const std::u32string& line)
    {
        size_t end{ line.size() };
        while (end > 0ULL && line[end - 1ULL] == U' ')
        {
            --end;
        }

        std::string out{};
        out.reserve(end);
        utf8proc_uint8_t buf[4];

        for (size_t i{ 0ULL }; i < end; ++i)
        {
            const char32_t cp{ line[i] };
            if (cp == 0U) continue;
            const auto len{ utf8proc_encode_char(static_cast<utf8proc_int32_t>(cp), buf) };
            if (len > 0)
            {
                out.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(len));
            }
        }
        return out;
    }

    std::string formatTerminalPrompt(const std::string_view workingDir)
    {
        std::string user{};
#ifdef _WIN32
        if (const char* envUser{ std::getenv("USERNAME") }; envUser && *envUser != '\0')
        {
            user = envUser;
        }
#else
        if (const char* envUser{ std::getenv("USER") }; envUser && *envUser != '\0')
        {
            user = envUser;
        }
        else if (const char* envLogname{ std::getenv("LOGNAME") }; envLogname && *envLogname != '\0')
        {
            user = envLogname;
        }
#endif
        if (user.empty()) user = "user";

        std::error_code ec{};
        std::filesystem::path dirPath{
            (workingDir.empty() || workingDir == ".")
                ? std::filesystem::current_path(ec)
                : std::filesystem::path{ workingDir }
        };
        if (!dirPath.empty() && dirPath.is_relative())
        {
            const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
            if (!ec && !cwd.empty()) dirPath = cwd / dirPath;
        }

        const std::filesystem::path norm{ dirPath.lexically_normal() };
        std::string dirLabel{ norm.filename().string() };
        if (dirLabel.empty() && norm.has_parent_path())
        {
            dirLabel = norm.parent_path().filename().string();
        }
        if (dirLabel.empty())
        {
            dirLabel = norm.empty() ? std::string{ "." } : norm.generic_string();
        }

        return "[" + user + "@" + dirLabel + "]# ";
    }

    TerminalScreen::TerminalScreen(
        const uint32_t rows,
        const uint32_t cols,
        const size_t maxLines)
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
        m_primaryGrid.assign(m_rows, std::u32string{});
        m_altGrid.assign(m_rows, std::u32string{});
        m_cursorRow = 0U;
        m_cursorCol = 0U;
        m_savedPrimaryRow = 0U;
        m_savedPrimaryCol = 0U;
        m_savedCursorRow = 0U;
        m_savedCursorCol = 0U;
        m_inAltScreen = false;
        m_parseState = ParseState::Ground;
        m_csiParams.clear();
        m_oscBuffer.clear();
        m_utf8Pending.clear();
        m_pendingInput.clear();
        m_pendingCursorByte = 0ULL;
    }

    void TerminalScreen::setPrompt(const std::string_view prompt)
    {
        m_prompt = std::string{ prompt };
    }

    void TerminalScreen::appendPendingInput(const char32_t cp)
    {
        if (cp < 0x20U || cp == 0x7FU || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) return;
        utf8proc_uint8_t buf[4];
        const auto len{ utf8proc_encode_char(static_cast<utf8proc_int32_t>(cp), buf) };
        if (len > 0)
        {
            const size_t insertPos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
            m_pendingInput.insert(insertPos, reinterpret_cast<const char*>(buf), static_cast<size_t>(len));
            m_pendingCursorByte = insertPos + static_cast<size_t>(len);
        }
    }

    void TerminalScreen::appendPendingInputText(const std::string_view text)
    {
        for (const char ch : text)
        {
            const unsigned char u{ static_cast<unsigned char>(ch) };
            if (u >= 0x20U && u != 0x7FU)
            {
                const size_t insertPos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
                m_pendingInput.insert(insertPos, 1ULL, ch);
                m_pendingCursorByte = insertPos + 1ULL;
            }
        }
    }

    void TerminalScreen::backspacePendingInput() noexcept
    {
        size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if (pos == 0ULL) return;

        size_t start{ pos - 1ULL };
        while (start > 0ULL && (static_cast<uint8_t>(m_pendingInput[start]) & 0xC0U) == 0x80U)
        {
            --start;
        }
        m_pendingInput.erase(start, pos - start);
        m_pendingCursorByte = start;
    }

    void TerminalScreen::deletePendingInput() noexcept
    {
        const size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if (pos >= m_pendingInput.size()) return;

        size_t end{ pos + 1ULL };
        while (end < m_pendingInput.size() && (static_cast<uint8_t>(m_pendingInput[end]) & 0xC0U) == 0x80U)
        {
            ++end;
        }
        m_pendingInput.erase(pos, end - pos);
    }

    void TerminalScreen::movePendingCursorLeft() noexcept
    {
        size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if (pos == 0ULL) return;
        --pos;
        while (pos > 0ULL && (static_cast<uint8_t>(m_pendingInput[pos]) & 0xC0U) == 0x80U)
        {
            --pos;
        }
        m_pendingCursorByte = pos;
    }

    void TerminalScreen::movePendingCursorRight() noexcept
    {
        size_t pos{ std::min(m_pendingCursorByte, m_pendingInput.size()) };
        if (pos >= m_pendingInput.size()) return;
        ++pos;
        while (pos < m_pendingInput.size() && (static_cast<uint8_t>(m_pendingInput[pos]) & 0xC0U) == 0x80U)
        {
            ++pos;
        }
        m_pendingCursorByte = pos;
    }

    void TerminalScreen::movePendingCursorHome() noexcept
    {
        m_pendingCursorByte = 0ULL;
    }

    void TerminalScreen::movePendingCursorEnd() noexcept
    {
        m_pendingCursorByte = m_pendingInput.size();
    }

    void TerminalScreen::clearPendingInput() noexcept
    {
        m_pendingInput.clear();
        m_pendingCursorByte = 0ULL;
    }

    std::string TerminalScreen::commitPendingInputLine(const bool echoToScreen)
    {
        std::string payload{ std::move(m_pendingInput) };
        m_pendingInput.clear();
        m_pendingCursorByte = 0ULL;
        payload.push_back('\n');

        if (echoToScreen)
        {
            if (m_cursorCol == 0U && !m_inAltScreen)
            {
                feed(m_prompt.empty() ? std::string_view{ "$ " } : std::string_view{ m_prompt });
            }
            feed(payload);
        }
        return payload;
    }

    void TerminalScreen::resize(const uint32_t rows, const uint32_t cols)
    {
        const uint32_t newRows{ std::max(1U, rows) };
        const uint32_t newCols{ std::max(1U, cols) };

        if (newRows != m_rows)
        {
            if (newRows < m_rows)
            {
                const uint32_t excess{ m_rows - newRows };
                for (uint32_t r{ 0U }; r < excess && !m_primaryGrid.empty(); ++r)
                {
                    if (!m_primaryGrid.front().empty() || !m_scrollback.empty())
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
        while (m_scrollback.size() > maxScrollback)
        {
            m_scrollback.pop_front();
        }
    }

    size_t TerminalScreen::totalLineCount() const noexcept
    {
        if (m_inAltScreen) return m_altGrid.size();
        return m_scrollback.size() + m_primaryGrid.size();
    }

    void TerminalScreen::enterAltScreen()
    {
        if (m_inAltScreen) return;
        m_savedPrimaryRow = m_cursorRow;
        m_savedPrimaryCol = m_cursorCol;
        m_inAltScreen = true;
        m_altGrid.assign(m_rows, std::u32string{});
        m_cursorRow = 0U;
        m_cursorCol = 0U;
    }

    void TerminalScreen::leaveAltScreen()
    {
        if (!m_inAltScreen) return;
        m_inAltScreen = false;
        m_altGrid.clear();
        m_cursorRow = std::min(m_savedPrimaryRow, m_rows - 1U);
        m_cursorCol = std::min(m_savedPrimaryCol, m_cols - 1U);
    }

    void TerminalScreen::carriageReturn() noexcept
    {
        m_cursorCol = 0U;
    }

    void TerminalScreen::backspace() noexcept
    {
        if (m_cursorCol > 0U)
        {
            --m_cursorCol;
        }
    }

    void TerminalScreen::tabStop()
    {
        const uint32_t nextStop{ std::min(m_cols - 1U, ((m_cursorCol / 8U) + 1U) * 8U) };
        while (m_cursorCol < nextStop)
        {
            putCodepoint(U' ');
        }
    }

    void TerminalScreen::lineFeed(const bool resetColumn)
    {
        if (resetColumn)
        {
            m_cursorCol = 0U;
        }

        if (m_cursorRow + 1U < m_rows)
        {
            ++m_cursorRow;
            return;
        }

        auto& grid{ activeGrid() };
        if (!grid.empty())
        {
            if (!m_inAltScreen)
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
        if (m_cursorRow > 0U)
        {
            --m_cursorRow;
            return;
        }

        auto& grid{ activeGrid() };
        if (!grid.empty())
        {
            grid.pop_back();
            grid.insert(grid.begin(), std::u32string{});
        }
    }

    void TerminalScreen::putCodepoint(const char32_t cp)
    {
        if (cp < 0x20U || cp == 0x7FU) return;

        if (m_cursorCol >= m_cols)
        {
            m_cursorCol = 0U;
            lineFeed(true);
        }

        auto& grid{ activeGrid() };
        if (m_cursorRow >= grid.size())
        {
            grid.resize(m_rows);
        }

        std::u32string& line{ grid[m_cursorRow] };
        if (line.size() <= m_cursorCol)
        {
            line.resize(static_cast<size_t>(m_cursorCol) + 1ULL, U' ');
        }
        line[m_cursorCol] = cp;

        if (m_cursorCol + 1U < m_cols)
        {
            ++m_cursorCol;
        }
        else
        {
            m_cursorCol = m_cols;
        }
    }

    void TerminalScreen::dispatchCsi(const char finalByte)
    {
        const bool isPrivate{ !m_csiParams.empty() && m_csiParams.front() == '?' };
        const std::vector<uint32_t> params{ parseCsiNumericParams(m_csiParams) };
        auto paramOr = [&](const size_t idx, const uint32_t defVal) noexcept -> uint32_t
        {
            if (idx >= params.size() || params[idx] == 0U) return defVal;
            return params[idx];
        };

        auto& grid{ activeGrid() };
        if (grid.size() < m_rows) grid.resize(m_rows);

        if (isPrivate)
        {
            if (finalByte == 'h' || finalByte == 'l')
            {
                const bool enable{ finalByte == 'h' };
                for (const uint32_t mode : params)
                {
                    if (mode == 1049U || mode == 47U || mode == 1047U)
                    {
                        if (enable) enterAltScreen();
                        else leaveAltScreen();
                    }
                }
            }
            return;
        }

        switch (finalByte)
        {
            case 'H':
            case 'f':
            {
                const uint32_t row1{ paramOr(0ULL, 1U) };
                const uint32_t col1{ paramOr(1ULL, 1U) };
                m_cursorRow = std::min(row1 - 1U, m_rows - 1U);
                m_cursorCol = std::min(col1 - 1U, m_cols - 1U);
                break;
            }
            case 'd':
            {
                const uint32_t row1{ paramOr(0ULL, 1U) };
                m_cursorRow = std::min(row1 - 1U, m_rows - 1U);
                break;
            }
            case 'A':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                m_cursorRow = (m_cursorRow > n) ? (m_cursorRow - n) : 0U;
                break;
            }
            case 'B':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                m_cursorRow = std::min(m_cursorRow + n, m_rows - 1U);
                break;
            }
            case 'C':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                m_cursorCol = std::min(m_cursorCol + n, m_cols - 1U);
                break;
            }
            case 'D':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                m_cursorCol = (m_cursorCol > n) ? (m_cursorCol - n) : 0U;
                break;
            }
            case 'E':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                m_cursorRow = std::min(m_cursorRow + n, m_rows - 1U);
                m_cursorCol = 0U;
                break;
            }
            case 'F':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                m_cursorRow = (m_cursorRow > n) ? (m_cursorRow - n) : 0U;
                m_cursorCol = 0U;
                break;
            }
            case 'G':
            {
                const uint32_t col1{ paramOr(0ULL, 1U) };
                m_cursorCol = std::min(col1 - 1U, m_cols - 1U);
                break;
            }
            case 'K':
            {
                const uint32_t mode{ params.empty() ? 0U : params[0] };
                std::u32string& line{ grid[m_cursorRow] };
                if (mode == 0U)
                {
                    if (m_cursorCol < line.size()) line.resize(m_cursorCol);
                }
                else if (mode == 1U)
                {
                    const size_t limit{ std::min<size_t>(static_cast<size_t>(m_cursorCol) + 1ULL, line.size()) };
                    for (size_t i{ 0ULL }; i < limit; ++i) line[i] = U' ';
                }
                else if (mode == 2U)
                {
                    line.clear();
                }
                break;
            }
            case 'J':
            {
                const uint32_t mode{ params.empty() ? 0U : params[0] };
                if (mode == 3U)
                {
                    if (!m_inAltScreen) m_scrollback.clear();
                    for (std::u32string& row : grid) row.clear();
                }
                else if (mode == 2U)
                {
                    for (std::u32string& row : grid) row.clear();
                }
                else if (mode == 0U)
                {
                    if (m_cursorCol < grid[m_cursorRow].size())
                    {
                        grid[m_cursorRow].resize(m_cursorCol);
                    }
                    for (uint32_t r{ m_cursorRow + 1U }; r < m_rows; ++r)
                    {
                        grid[r].clear();
                    }
                }
                else if (mode == 1U)
                {
                    for (uint32_t r{ 0U }; r < m_cursorRow; ++r)
                    {
                        grid[r].clear();
                    }
                    const size_t limit{ std::min<size_t>(static_cast<size_t>(m_cursorCol) + 1ULL, grid[m_cursorRow].size()) };
                    for (size_t i{ 0ULL }; i < limit; ++i) grid[m_cursorRow][i] = U' ';
                }
                break;
            }
            case 'X':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                std::u32string& line{ grid[m_cursorRow] };
                const size_t endCol{ std::min<size_t>(static_cast<size_t>(m_cursorCol) + n, line.size()) };
                for (size_t i{ m_cursorCol }; i < endCol; ++i) line[i] = U' ';
                break;
            }
            case 'L':
            {
                const uint32_t n{ std::min(paramOr(0ULL, 1U), m_rows - m_cursorRow) };
                grid.insert(grid.begin() + m_cursorRow, n, std::u32string{});
                grid.resize(m_rows);
                break;
            }
            case 'M':
            {
                const uint32_t n{ std::min(paramOr(0ULL, 1U), m_rows - m_cursorRow) };
                grid.erase(grid.begin() + m_cursorRow, grid.begin() + m_cursorRow + n);
                grid.resize(m_rows);
                break;
            }
            case 'P':
            {
                const uint32_t n{ paramOr(0ULL, 1U) };
                std::u32string& line{ grid[m_cursorRow] };
                if (m_cursorCol < line.size())
                {
                    const size_t del{ std::min<size_t>(n, line.size() - m_cursorCol) };
                    line.erase(m_cursorCol, del);
                }
                break;
            }
            case 'S':
            {
                const uint32_t n{ std::min(paramOr(0ULL, 1U), m_rows) };
                for (uint32_t i{ 0U }; i < n; ++i)
                {
                    if (!m_inAltScreen)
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
                const uint32_t n{ std::min(paramOr(0ULL, 1U), m_rows) };
                for (uint32_t i{ 0U }; i < n; ++i)
                {
                    grid.pop_back();
                    grid.insert(grid.begin(), std::u32string{});
                }
                break;
            }
            case 's':
            {
                m_savedCursorRow = m_cursorRow;
                m_savedCursorCol = m_cursorCol;
                break;
            }
            case 'u':
            {
                m_cursorRow = std::min(m_savedCursorRow, m_rows - 1U);
                m_cursorCol = std::min(m_savedCursorCol, m_cols - 1U);
                break;
            }
            default:
                break;
        }
    }

    void TerminalScreen::feed(const std::string_view bytes)
    {
        if (bytes.empty()) return;

        m_utf8Pending.append(bytes.data(), bytes.size());
        size_t pos{ 0ULL };

        while (pos < m_utf8Pending.size())
        {
            const unsigned char byte{ static_cast<unsigned char>(m_utf8Pending[pos]) };

            if (m_parseState == ParseState::Escape)
            {
                ++pos;
                if (byte == '[')
                {
                    m_csiParams.clear();
                    m_parseState = ParseState::Csi;
                }
                else if (byte == ']')
                {
                    m_oscBuffer.clear();
                    m_parseState = ParseState::Osc;
                }
                else if (byte == 'P')
                {
                    m_parseState = ParseState::Dcs;
                }
                else if (byte == '(' || byte == ')' || byte == '*' || byte == '+' || byte == '#' || byte == ' ')
                {
                    m_parseState = ParseState::EscapeIntermediate;
                }
                else if (byte == '7')
                {
                    m_savedCursorRow = m_cursorRow;
                    m_savedCursorCol = m_cursorCol;
                    m_parseState = ParseState::Ground;
                }
                else if (byte == '8')
                {
                    m_cursorRow = std::min(m_savedCursorRow, m_rows - 1U);
                    m_cursorCol = std::min(m_savedCursorCol, m_cols - 1U);
                    m_parseState = ParseState::Ground;
                }
                else if (byte == 'M')
                {
                    reverseIndex();
                    m_parseState = ParseState::Ground;
                }
                else if (byte == 'D')
                {
                    lineFeed(false);
                    m_parseState = ParseState::Ground;
                }
                else if (byte == 'E')
                {
                    lineFeed(true);
                    m_parseState = ParseState::Ground;
                }
                else if (byte == 'c')
                {
                    clear();
                }
                else
                {
                    m_parseState = ParseState::Ground;
                }
                continue;
            }

            if (m_parseState == ParseState::EscapeIntermediate)
            {
                ++pos;
                m_parseState = ParseState::Ground;
                continue;
            }

            if (m_parseState == ParseState::Dcs)
            {
                ++pos;
                if (byte == 0x1BU) m_parseState = ParseState::DcsEsc;
                else if (byte == 0x07U) m_parseState = ParseState::Ground;
                continue;
            }

            if (m_parseState == ParseState::DcsEsc)
            {
                ++pos;
                m_parseState = ParseState::Ground;
                continue;
            }

            if (m_parseState == ParseState::Csi)
            {
                ++pos;
                if (byte >= 0x40U && byte <= 0x7EU)
                {
                    dispatchCsi(static_cast<char>(byte));
                    m_csiParams.clear();
                    m_parseState = ParseState::Ground;
                }
                else if (m_csiParams.size() < 64ULL)
                {
                    m_csiParams.push_back(static_cast<char>(byte));
                }
                continue;
            }

            if (m_parseState == ParseState::Osc)
            {
                ++pos;
                if (byte == 0x07U)
                {
                    if (m_oscBuffer.size() > 2ULL && (m_oscBuffer[0] == '0' || m_oscBuffer[0] == '2') && m_oscBuffer[1] == ';')
                    {
                        m_oscTitle = m_oscBuffer.substr(2ULL);
                    }
                    m_oscBuffer.clear();
                    m_parseState = ParseState::Ground;
                }
                else if (byte == 0x1BU)
                {
                    m_parseState = ParseState::OscEsc;
                }
                else if (m_oscBuffer.size() < 256ULL)
                {
                    m_oscBuffer.push_back(static_cast<char>(byte));
                }
                continue;
            }

            if (m_parseState == ParseState::OscEsc)
            {
                ++pos;
                if (byte == '\\')
                {
                    if (m_oscBuffer.size() > 2ULL && (m_oscBuffer[0] == '0' || m_oscBuffer[0] == '2') && m_oscBuffer[1] == ';')
                    {
                        m_oscTitle = m_oscBuffer.substr(2ULL);
                    }
                }
                m_oscBuffer.clear();
                m_parseState = ParseState::Ground;
                continue;
            }

            if (byte == 0x1BU)
            {
                ++pos;
                m_parseState = ParseState::Escape;
                continue;
            }
            if (byte == '\r')
            {
                ++pos;
                carriageReturn();
                continue;
            }
            if (byte == '\n')
            {
                ++pos;
                lineFeed(true);
                continue;
            }
            if (byte == '\b')
            {
                ++pos;
                backspace();
                continue;
            }
            if (byte == '\t')
            {
                ++pos;
                tabStop();
                continue;
            }
            if (byte < 0x20U || byte == 0x7FU)
            {
                ++pos;
                continue;
            }

            utf8proc_int32_t cp{ 0 };
            const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(m_utf8Pending.data() + pos) };
            const utf8proc_ssize_t rem{ static_cast<utf8proc_ssize_t>(m_utf8Pending.size() - pos) };
            const utf8proc_ssize_t step{ utf8proc_iterate(ptr, rem, &cp) };
            if (step <= 0)
            {
                if (rem < 4 && (byte & 0xC0U) == 0xC0U)
                {
                    break;
                }
                ++pos;
                continue;
            }

            pos += static_cast<size_t>(step);
            putCodepoint(static_cast<char32_t>(cp));
        }

        m_utf8Pending.erase(0ULL, pos);
    }

    std::string TerminalScreen::renderToText(size_t& outCursorByteOffset) const
    {
        const auto& grid{ activeGrid() };
        const size_t scrollCount{ m_inAltScreen ? 0ULL : m_scrollback.size() };

        size_t activeRowCount{ grid.size() };
        const size_t minRow{ std::min<size_t>(static_cast<size_t>(m_cursorRow) + 1ULL, activeRowCount) };
        while (activeRowCount > minRow && grid[activeRowCount - 1ULL].empty())
        {
            --activeRowCount;
        }

        std::string out{};
        out.reserve((scrollCount + activeRowCount) * 48ULL + m_prompt.size() + m_pendingInput.size());
        outCursorByteOffset = 0ULL;

        for (size_t i{ 0ULL }; i < scrollCount; ++i)
        {
            out += encodeTerminalLineUtf8(m_scrollback[i]);
            out.push_back('\n');
        }

        for (size_t r{ 0ULL }; r < activeRowCount; ++r)
        {
            std::string lineUtf8{ encodeTerminalLineUtf8(grid[r]) };
            if (r == static_cast<size_t>(m_cursorRow))
            {
                const size_t lineStartOffset{ out.size() };
                size_t col{ 0ULL };
                size_t byteIdx{ 0ULL };
                while (byteIdx < lineUtf8.size() && col < static_cast<size_t>(m_cursorCol))
                {
                    ++byteIdx;
                    while (byteIdx < lineUtf8.size() &&
                           (static_cast<unsigned char>(lineUtf8[byteIdx]) & 0xC0U) == 0x80U)
                    {
                        ++byteIdx;
                    }
                    ++col;
                }

                const bool atEmptyPromptRow{
                    !m_inAltScreen && m_cursorCol == 0U && lineUtf8.empty() && byteIdx == 0ULL
                };

                if (atEmptyPromptRow && (!m_prompt.empty() || !m_pendingInput.empty()))
                {
                    lineUtf8 = m_prompt.empty() ? std::string{ "$ " } : m_prompt;
                    byteIdx = lineUtf8.size();
                }

                if (!m_pendingInput.empty())
                {
                    lineUtf8.insert(byteIdx, m_pendingInput);
                    byteIdx += std::min(m_pendingCursorByte, m_pendingInput.size());
                }

                outCursorByteOffset = lineStartOffset + byteIdx;
            }

            out += lineUtf8;
            if (r + 1ULL < activeRowCount)
            {
                out.push_back('\n');
            }
        }

        return out;
    }
}