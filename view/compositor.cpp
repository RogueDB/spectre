#include "view/compositor.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <utf8proc.h>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "document/appearance.h"

namespace rogue
{
    char32_t sanitizeTerminalCodepoint(const char32_t cp) noexcept
    {
        if(cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU) || (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU)
        {
            return 0xFFFDU;
        }

        if(cp < 0x7FU) return cp;

        if((cp >= 0xFDD0U && cp <= 0xFDEFU) || (cp & 0xFFFEU) == 0xFFFEU)
        {
            return 0xFFFDU;
        }

        const auto cat{ utf8proc_category(static_cast<utf8proc_int32_t>(cp)) };
        switch(cat)
        {
        case UTF8PROC_CATEGORY_CC:
        case UTF8PROC_CATEGORY_CF:
        case UTF8PROC_CATEGORY_CS:
        case UTF8PROC_CATEGORY_CN:

        case UTF8PROC_CATEGORY_MN:
        case UTF8PROC_CATEGORY_MC:
        case UTF8PROC_CATEGORY_ME:
        case UTF8PROC_CATEGORY_ZL:

        case UTF8PROC_CATEGORY_ZP:
                return 0xFFFDU;
        default:
                break;
        }

        return (utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) > 0) ? cp : 0xFFFDU;
    }

    size_t encodeUtf8Bytes(char32_t codepoint, char out[4]) noexcept
    {
        if((codepoint >= 0xD800U && codepoint <= 0xDFFFU) || codepoint > 0x10FFFFU)
        {
            codepoint = 0xFFFDU;
        }

        if(codepoint <= 0x7FU)
        {
            out[0] = static_cast<char>(codepoint);
            return 1ULL;
        }

        if(codepoint <= 0x7FFU)
        {
            out[0] = static_cast<char>(0xC0U | ((codepoint >> 6U) & 0x1FU));
            out[1] = static_cast<char>(0x80U | (codepoint & 0x3FU));
            return 2ULL;
        }

        if(codepoint <= 0xFFFFU)
        {
            out[0] = static_cast<char>(0xE0U | ((codepoint >> 12U) & 0x0FU));
            out[1] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
            out[2] = static_cast<char>(0x80U | (codepoint & 0x3FU));
            return 3ULL;
        }

        out[0] = static_cast<char>(0xF0U | ((codepoint >> 18U) & 0x07U));
        out[1] = static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU));
        out[2] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
        out[3] = static_cast<char>(0x80U | (codepoint & 0x3FU));

        return 4ULL;
    }

    void emitRawBytes(char*& out, const char* source, const size_t length) noexcept
    {
        std::memcpy(out, source, length);
        out += length;
    }

    void emitUintDecimal(char*& out, const uint32_t value) noexcept
    {
        out = std::to_chars(out, out + 16, value).ptr;
    }

    void decodeUtf8ToCodepoints(const std::string_view text, std::vector<char32_t>& out)
    {
        out.clear();
        out.reserve(text.size());
        const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(text.data()) };
        utf8proc_ssize_t remaining{ static_cast<utf8proc_ssize_t>(text.size()) };

        while(remaining > 0)
        {
            utf8proc_int32_t cp{ 0 };
            const utf8proc_ssize_t n{ utf8proc_iterate(ptr, remaining, &cp) };
            if(n <= 0)
            {
                out.push_back(U'?');
                ++ptr;
                --remaining;
            }
            else
            {
                out.push_back(static_cast<char32_t>(cp));
                ptr += n;
                remaining -= n;
            }
        }
    }

    void writeToTerminalFd(const int32_t fd, const char* data, const size_t size) noexcept
    {
        if(size == 0ULL) return;

#ifdef _WIN32
        if(fd == STDOUT_FILENO)
        {
            HANDLE hOut{ GetStdHandle(STD_OUTPUT_HANDLE) };
            if(hOut != INVALID_HANDLE_VALUE && hOut != nullptr)
            {
                size_t totalWritten{ 0ULL };
                while(totalWritten < size)
                {
                    const size_t remaining{ size - totalWritten };
                    const DWORD chunk{ static_cast<DWORD>(remaining > 32768ULL ? 32768ULL : remaining) };
                    DWORD written{ 0 };
                    if(!WriteFile(hOut, data + totalWritten, chunk, &written, nullptr) || written == 0)
                    {
                        break;
                    }

                    totalWritten += static_cast<size_t>(written);
                }
                return;
            }
        }
        _write(fd, data, static_cast<unsigned int>(size));
#else
        size_t totalWritten{ 0ULL };
        while(totalWritten < size)
        {
            const ssize_t n{ ::write(fd, data + totalWritten, size - totalWritten) };
            if(n < 0)
            {
                if(errno == EINTR || errno == EAGAIN) continue;

                break;
            }

            if(n == 0) break;

            totalWritten += static_cast<size_t>(n);
        }
#endif
    }

    Compositor::Compositor(const int32_t outputFd)
        : m_outputFd(outputFd)
    {
    }

    void Compositor::resize(const uint32_t newRows, const uint32_t newColumns)
    {
        if(m_rows == newRows && m_columns == newColumns) return;

        m_rows = newRows;
        m_columns = newColumns;

        const size_t totalCells{ static_cast<size_t>(m_rows) * static_cast<size_t>(m_columns) };
        m_physicalFront.resize(totalCells);
        m_physicalBack.resize(totalCells);

        std::fill(m_physicalFront.m_codepoints.begin(), m_physicalFront.m_codepoints.end(), 0xFFFFFFFFU);
        std::fill(m_physicalFront.m_foreground.begin(), m_physicalFront.m_foreground.end(), 0xFFFFFFFFU);
        std::fill(m_physicalFront.m_background.begin(), m_physicalFront.m_background.end(), 0xFFFFFFFFU);

        const size_t maxFrameBytes{ 512ULL + (totalCells * 96ULL) };
        m_renderBuffer.assign(maxFrameBytes, ' ');
    }

    void Compositor::clear(const uint32_t backgroundColor) noexcept
    {
        m_physicalBack.clear(backgroundColor);
    }

    void Compositor::putBarCell(
        const uint32_t col,
        const char32_t cp,
        const uint32_t fg,
        const uint32_t bg,
        const bool bold) noexcept
    {
        if(col >= m_columns) return;

        const uint32_t idx{ getPhysicalIndex(0U, col) };
        if(idx >= m_physicalBack.m_codepoints.size()) return;

        m_physicalBack.m_codepoints[idx] = cp;
        m_physicalBack.m_foreground[idx] = fg;
        m_physicalBack.m_background[idx] = bg;

        setCellStyleBit(m_physicalBack.m_bold, idx, bold);
        setCellStyleBit(m_physicalBack.m_italic, idx, false);
        setCellStyleBit(m_physicalBack.m_underline, idx, false);
    }

    void Compositor::renderWorkspaceBar(const std::span<const WorkspaceTabView> tabs, const size_t activeIndex)
    {
        if(m_rows <= kWorkspaceBarHeight || m_columns == 0U || tabs.empty()) return;

        for(uint32_t c{ 0U }; c < m_columns; ++c)
        {
            putBarCell(c, U' ', MUTED_FOREGROUND, BAR_BACKGROUND, false);
        }

        const size_t clampedIdx{ std::min(activeIndex, tabs.size() - 1UL) };
        const WorkspaceTabView& activeTab{ tabs[clampedIdx] };

        std::string leftPrefix{ " [" + std::to_string(clampedIdx + 1ULL) + "]" };
        if(!activeTab.m_name.empty())
        {
            leftPrefix += " - ";
            leftPrefix.append(activeTab.m_name);
        }

        leftPrefix += " - ";

        std::string dirLabel{ activeTab.m_resolvedDirectory };
        dirLabel.push_back(' ');

        std::vector<char32_t> cps{};
        decodeUtf8ToCodepoints(leftPrefix, cps);

        uint32_t leftCol{ 0U };
        for (const char32_t cp : cps)
        {
            if(leftCol >= m_columns) break;

            putBarCell(leftCol++, cp, ACCENT_GREEN, BAR_BACKGROUND, true);
        }

        decodeUtf8ToCodepoints(dirLabel, cps);
        for (const char32_t cp : cps)
        {
            if(leftCol >= m_columns) break;

            putBarCell(leftCol++, cp, FOREGROUND, BAR_BACKGROUND, false);
        }

        if(tabs.size() <= 1ULL || (leftCol + 2U) >= m_columns) return;

        std::string rightText{};
        for(size_t i{ 0ULL }; i < tabs.size(); ++i)
        {
            if(i == clampedIdx) continue;

            if(!rightText.empty()) rightText += ", ";

            rightText += "[" + std::to_string(i + 1ULL) + "]";
            if(!tabs[i].m_name.empty())
            {
                rightText += " - ";
                rightText.append(tabs[i].m_name);
            }
        }
        if(rightText.empty()) return;

        rightText.push_back(' ');

        decodeUtf8ToCodepoints(rightText, cps);
        const uint32_t availCols{ m_columns - leftCol - 1U };
        if(availCols == 0U) return;

        if(cps.size() <= availCols)
        {
            uint32_t col{ m_columns - static_cast<uint32_t>(cps.size()) };
            for (const char32_t cp : cps)
            {
                putBarCell(col++, cp, MUTED_FOREGROUND, BAR_BACKGROUND, false);
            }
        }
        else if(availCols > 3U)
        {
            uint32_t col{ m_columns - availCols };
            putBarCell(col++, U'.', MUTED_FOREGROUND, BAR_BACKGROUND, false);
            putBarCell(col++, U'.', MUTED_FOREGROUND, BAR_BACKGROUND, false);
            putBarCell(col++, U'.', MUTED_FOREGROUND, BAR_BACKGROUND, false);

            const size_t tailCount{ static_cast<size_t>(availCols - 3U) };
            for(size_t k{ cps.size() - tailCount }; k < cps.size(); ++k)
            {
                putBarCell(col++, cps[k], MUTED_FOREGROUND, BAR_BACKGROUND, false);
            }
        }
    }

    void Compositor::renderSeparators(const std::span<const SplitSeparator> separators) noexcept
    {
        for (const SplitSeparator& sep : separators)
        {
            for(uint32_t i{ 0U }; i < sep.m_length; ++i)
            {
                const uint32_t r{ sep.m_vertical ? (sep.m_y + i) : sep.m_y };
                const uint32_t c{ sep.m_vertical ? sep.m_x : (sep.m_x + i) };
                if(r >= m_rows || c >= m_columns) break;

                const uint32_t idx{ getPhysicalIndex(r, c) };
                m_physicalBack.m_codepoints[idx] = sep.m_vertical ? U'│' : U'─';
                m_physicalBack.m_foreground[idx] = GUTTER_FOREGROUND;
                m_physicalBack.m_background[idx] = BACKGROUND;

                setCellStyleBit(m_physicalBack.m_bold, idx, false);
                setCellStyleBit(m_physicalBack.m_italic, idx, false);
                setCellStyleBit(m_physicalBack.m_underline, idx, false);
            }
        }
    }

    void Compositor::blitWindowSurface(const Window& window) noexcept
    {
        if(window.m_width == 0U || window.m_height == 0U) return;

        for(uint32_t row{ 0U }; row < window.m_height; ++row)
        {
            const uint32_t absRow{ window.m_y + row };
            if(absRow >= m_rows) break;

            for(uint32_t col{ 0U }; col < window.m_width; ++col)
            {
                const uint32_t absCol{ window.m_x + col };
                if(absCol >= m_columns) break;

                const uint32_t localIdx{ window.getLocalIndex(row, col) };
                if(localIdx >= window.m_back.m_codepoints.size()) continue;

                const uint32_t physIdx{ getPhysicalIndex(absRow, absCol) };
                m_physicalBack.m_codepoints[physIdx] = window.m_back.m_codepoints[localIdx];
                m_physicalBack.m_foreground[physIdx] = window.m_back.m_foreground[localIdx];
                m_physicalBack.m_background[physIdx] = window.m_back.m_background[localIdx];

                const size_t lWord{ static_cast<size_t>(localIdx) >> 6ULL };
                const uint64_t lBit{ 1ULL << (localIdx & 63U) };
                const bool bold{ lWord < window.m_back.m_bold.size() && ((window.m_back.m_bold[lWord] & lBit) != 0ULL) };
                const bool italic{ lWord < window.m_back.m_italic.size() && ((window.m_back.m_italic[lWord] & lBit) != 0ULL) };

                const bool under{ lWord < window.m_back.m_underline.size() && ((window.m_back.m_underline[lWord] & lBit) != 0ULL) };

                setCellStyleBit(m_physicalBack.m_bold, physIdx, bold);
                setCellStyleBit(m_physicalBack.m_italic, physIdx, italic);
                setCellStyleBit(m_physicalBack.m_underline, physIdx, under);
            }
        }
    }

    void Compositor::presentFrame(const FrameSceneView& scene, const uint32_t damageMask)
    {
        if(damageMask == DamageNone || m_rows == 0U || m_columns == 0U) return;

        bool separatorsPainted{ false };
        for (const Window* win : scene.m_windowsByZ)
        {
            if(!win) continue;

            if(!separatorsPainted && win->m_depth > 0U)
            {
                renderSeparators(scene.m_separators);
                separatorsPainted = true;
            }

            blitWindowSurface(*win);
        }

        if(!separatorsPainted)
        {
            renderSeparators(scene.m_separators);
        }

        renderWorkspaceBar(scene.m_workspaces, scene.m_activeWorkspaceIndex);

        const bool graphVisible{ scene.m_activeGraphMenu != nullptr && scene.m_activeGraphMenu->m_visible };
        const bool menuVisible{ scene.m_activeMenu != nullptr && scene.m_activeMenu->m_visible };

        if(!graphVisible
            && !menuVisible
            && scene.m_cursor.m_visible
            && scene.m_cursor.m_screenRow < m_rows
            && scene.m_cursor.m_screenCol < m_columns)
        {
            const uint32_t idx{ getPhysicalIndex(scene.m_cursor.m_screenRow, scene.m_cursor.m_screenCol) };
            if(idx < m_physicalBack.m_background.size())
            {
                m_physicalBack.m_background[idx] = scene.m_cursor.m_bgColor;
                m_physicalBack.m_foreground[idx] = BACKGROUND;
            }
        }

        if(graphVisible)
        {
            renderGraphMenuSurface(*scene.m_activeGraphMenu, m_physicalBack, m_columns, m_rows);
        }
        else if(menuVisible)
        {
            renderMenuSurface(*scene.m_activeMenu, m_physicalBack, m_columns, m_rows);
        }

        flushToTerminal();
    }

    bool Compositor::hasAnyPhysicalDiff() const noexcept
    {
        const uint64_t totalCells{ static_cast<uint64_t>(m_rows) * static_cast<uint64_t>(m_columns) };
        uint64_t scanIdx{ 0ULL };

#if defined(__AVX2__)
        while(scanIdx + 8ULL <= totalCells)
        {
            const __m256i bCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_codepoints[scanIdx])) };
            const __m256i fCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_codepoints[scanIdx])) };
            const __m256i diffCp{ _mm256_xor_si256(bCp, fCp) };

            const __m256i bFg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_foreground[scanIdx])) };
            const __m256i fFg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_foreground[scanIdx])) };
            const __m256i diffFg{ _mm256_xor_si256(bFg, fFg) };

            const __m256i bBg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_background[scanIdx])) };
            const __m256i fBg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_background[scanIdx])) };
            const __m256i diffBg{ _mm256_xor_si256(bBg, fBg) };

            const __m256i diffAll{ _mm256_or_si256(_mm256_or_si256(diffCp, diffFg), diffBg) };

            const uint64_t wordIdx{ scanIdx >> 6ULL };
            const uint32_t bitOff{ static_cast<uint32_t>(scanIdx & 63ULL) };
            const uint64_t styleDiff{
                (m_physicalBack.m_bold[wordIdx] ^ m_physicalFront.m_bold[wordIdx]) |
                (m_physicalBack.m_italic[wordIdx] ^ m_physicalFront.m_italic[wordIdx]) |
                (m_physicalBack.m_underline[wordIdx] ^ m_physicalFront.m_underline[wordIdx])
            };

            uint64_t mask8{ styleDiff >> bitOff };
            if(bitOff > 56U && (wordIdx + 1ULL < m_physicalBack.m_bold.size()))
            {
                const uint64_t nextDiff{
                    (m_physicalBack.m_bold[wordIdx + 1ULL] ^ m_physicalFront.m_bold[wordIdx + 1ULL]) |
                    (m_physicalBack.m_italic[wordIdx + 1ULL] ^ m_physicalFront.m_italic[wordIdx + 1ULL]) |
                    (m_physicalBack.m_underline[wordIdx + 1ULL] ^ m_physicalFront.m_underline[wordIdx + 1ULL])
                };
                mask8 |= (nextDiff << (64U - bitOff));
            }

            mask8 &= 0xFFULL;

            if(!_mm256_testz_si256(diffAll, diffAll) || mask8 != 0ULL)
            {
                return true;
            }

            scanIdx += 8ULL;
        }
#endif

        while(scanIdx < totalCells)
        {
            const uint64_t word{ scanIdx >> 6ULL };
            const uint64_t bit{ 1ULL << (scanIdx & 63ULL) };
            if((m_physicalBack.m_codepoints[scanIdx] != m_physicalFront.m_codepoints[scanIdx])
                || (m_physicalBack.m_foreground[scanIdx] != m_physicalFront.m_foreground[scanIdx])
                || (m_physicalBack.m_background[scanIdx] != m_physicalFront.m_background[scanIdx])
                || ((m_physicalBack.m_bold[word] & bit) != (m_physicalFront.m_bold[word] & bit))
                || ((m_physicalBack.m_italic[word] & bit) != (m_physicalFront.m_italic[word] & bit))
                || ((m_physicalBack.m_underline[word] & bit) != (m_physicalFront.m_underline[word] & bit)))
            {
                return true;
            }

            ++scanIdx;
        }
        return false;
    }

    bool Compositor::isWideLeadInBack(const uint64_t cellIdx, const uint64_t totalCells) const noexcept
    {
        const uint32_t col{ static_cast<uint32_t>(cellIdx % m_columns) };
        if((col + 1U) >= m_columns || (cellIdx + 1ULL) >= totalCells) return false;

        const char32_t leadCp{ sanitizeTerminalCodepoint(m_physicalBack.m_codepoints[cellIdx]) };
        if(leadCp < 0x80U) return false;

        return utf8proc_charwidth(static_cast<utf8proc_int32_t>(leadCp)) == 2 &&
               m_physicalBack.m_codepoints[cellIdx + 1ULL] == U' ';
    }

    void Compositor::emitChangedCell(
        EscapeEmitState& st,
        const uint32_t index,
        const uint32_t row,
        const uint32_t column,
        const uint64_t totalCells) noexcept
    {
        if(column > 0U && isWideLeadInBack(static_cast<uint64_t>(index) - 1ULL, totalCells))
        {
            m_physicalFront.m_codepoints[index] = kWideTrailSentinel;
            m_physicalFront.m_foreground[index] = m_physicalBack.m_foreground[index];
            m_physicalFront.m_background[index] = m_physicalBack.m_background[index];
            return;
        }

        if(st.m_cursorRow != static_cast<int32_t>(row) || st.m_cursorCol != static_cast<int32_t>(column))
        {
            *st.m_out++ = '\033';
            *st.m_out++ = '[';
            emitUintDecimal(st.m_out, row + 1U);
            *st.m_out++ = ';';

            emitUintDecimal(st.m_out, column + 1U);
            *st.m_out++ = 'H';
            st.m_cursorRow = static_cast<int32_t>(row);
            st.m_cursorCol = static_cast<int32_t>(column);
        }

        const uint64_t wordIdx{ index >> 6ULL };
        const uint64_t bitMask{ 1ULL << (index & 63U) };

        const bool bBold{ (m_physicalBack.m_bold[wordIdx] & bitMask) != 0ULL };
        if(bBold != st.m_activeBold)
        {
            if(bBold) emitRawBytes(st.m_out, "\033[1m", 4ULL);
            else emitRawBytes(st.m_out, "\033[22m", 5ULL);

            st.m_activeBold = bBold;
        }

        const bool bItalic{ (m_physicalBack.m_italic[wordIdx] & bitMask) != 0ULL };
        if(bItalic != st.m_activeItalic)
        {
            if(bItalic) emitRawBytes(st.m_out, "\033[3m", 4ULL);
            else emitRawBytes(st.m_out, "\033[23m", 5ULL);

            st.m_activeItalic = bItalic;
        }

        const bool bUnderline{ (m_physicalBack.m_underline[wordIdx] & bitMask) != 0ULL };
        if(bUnderline != st.m_activeUnderline)
        {
            if(bUnderline) emitRawBytes(st.m_out, "\033[4m", 4ULL);
            else emitRawBytes(st.m_out, "\033[24m", 5ULL);

            st.m_activeUnderline = bUnderline;
        }

        const uint32_t fg{ m_physicalBack.m_foreground[index] };
        if(fg != st.m_activeFg)
        {
            emitRawBytes(st.m_out, "\033[38;2;", 7ULL);
            emitUintDecimal(st.m_out, (fg >> 16U) & 0xFFU); *st.m_out++ = ';';
            emitUintDecimal(st.m_out, (fg >> 8U) & 0xFFU);  *st.m_out++ = ';';
            emitUintDecimal(st.m_out, fg & 0xFFU);          *st.m_out++ = 'm';

            st.m_activeFg = fg;
        }

        const uint32_t bg{ m_physicalBack.m_background[index] };
        if(bg != st.m_activeBg)
        {
            emitRawBytes(st.m_out, "\033[48;2;", 7ULL);
            emitUintDecimal(st.m_out, (bg >> 16U) & 0xFFU); *st.m_out++ = ';';
            emitUintDecimal(st.m_out, (bg >> 8U) & 0xFFU);  *st.m_out++ = ';';
            emitUintDecimal(st.m_out, bg & 0xFFU);          *st.m_out++ = 'm';

            st.m_activeBg = bg;
        }

        const char32_t rawCp{ m_physicalBack.m_codepoints[index] };
        const char32_t safeCp{ sanitizeTerminalCodepoint(rawCp) };
        char utf8Buf[4]{};
        const size_t utf8Len{ encodeUtf8Bytes(safeCp, utf8Buf) };

        emitRawBytes(st.m_out, utf8Buf, utf8Len);

        if(safeCp >= 0x80U)
        {
            st.m_cursorRow = -1;
            st.m_cursorCol = -1;
            if(isWideLeadInBack(index, totalCells))
            {
                m_physicalFront.m_codepoints[index + 1U] = kWideTrailSentinel;
            }
        }
        else
        {
            st.m_cursorCol += 1;
            if(st.m_cursorCol >= static_cast<int32_t>(m_columns))
            {
                st.m_cursorRow = -1;
                st.m_cursorCol = -1;
            }
        }

        m_physicalFront.m_codepoints[index] = rawCp;
        m_physicalFront.m_foreground[index] = fg;
        m_physicalFront.m_background[index] = bg;
    }

    void Compositor::flushToTerminal() noexcept
    {
        if(m_rows == 0U || m_columns == 0U || m_renderBuffer.empty()) return;

        if(!hasAnyPhysicalDiff()) return;

        const uint64_t totalCells{ static_cast<uint64_t>(m_rows) * static_cast<uint64_t>(m_columns) };
        EscapeEmitState st{};
        st.m_out = m_renderBuffer.data();

        constexpr char kSyncStart[]{ "\033[?2026h\033[?7l\033[0m" };
        emitRawBytes(st.m_out, kSyncStart, sizeof(kSyncStart) - 1ULL);

        uint64_t index{ 0ULL };
#if defined(__AVX2__)
        while(index + 8ULL <= totalCells)
        {
            const __m256i bCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_codepoints[index])) };
            const __m256i fCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_codepoints[index])) };
            const __m256i diffCp{ _mm256_xor_si256(bCp, fCp) };

            const __m256i bFg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_foreground[index])) };
            const __m256i fFg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_foreground[index])) };
            const __m256i diffFg{ _mm256_xor_si256(bFg, fFg) };

            const __m256i bBg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_background[index])) };
            const __m256i fBg{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_background[index])) };
            const __m256i diffBg{ _mm256_xor_si256(bBg, fBg) };

            const __m256i diffAll{ _mm256_or_si256(_mm256_or_si256(diffCp, diffFg), diffBg) };

            const uint64_t wordIdx{ index >> 6ULL };
            const uint32_t bitOff{ static_cast<uint32_t>(index & 63ULL) };
            const uint64_t styleDiff{
                (m_physicalBack.m_bold[wordIdx] ^ m_physicalFront.m_bold[wordIdx]) |
                (m_physicalBack.m_italic[wordIdx] ^ m_physicalFront.m_italic[wordIdx]) |
                (m_physicalBack.m_underline[wordIdx] ^ m_physicalFront.m_underline[wordIdx])
            };

            uint64_t mask8{ styleDiff >> bitOff };
            if(bitOff > 56U && (wordIdx + 1ULL < m_physicalBack.m_bold.size()))
            {
                const uint64_t nextDiff{
                    (m_physicalBack.m_bold[wordIdx + 1ULL] ^ m_physicalFront.m_bold[wordIdx + 1ULL]) |
                    (m_physicalBack.m_italic[wordIdx + 1ULL] ^ m_physicalFront.m_italic[wordIdx + 1ULL]) |
                    (m_physicalBack.m_underline[wordIdx + 1ULL] ^ m_physicalFront.m_underline[wordIdx + 1ULL])
                };
                mask8 |= (nextDiff << (64U - bitOff));
            }

            mask8 &= 0xFFULL;

            if(_mm256_testz_si256(diffAll, diffAll) && mask8 == 0ULL)
            {
                index += 8ULL;
                continue;
            }

            for(uint64_t off{ 0ULL }; off < 8ULL; ++off)
            {
                const uint64_t curIdx{ index + off };
                const uint64_t curWord{ curIdx >> 6ULL };
                const uint64_t curBit{ 1ULL << (curIdx & 63ULL) };

                const bool changed{
                    (m_physicalBack.m_codepoints[curIdx] != m_physicalFront.m_codepoints[curIdx]) ||
                    (m_physicalBack.m_foreground[curIdx] != m_physicalFront.m_foreground[curIdx]) ||
                    (m_physicalBack.m_background[curIdx] != m_physicalFront.m_background[curIdx]) ||
                    ((m_physicalBack.m_bold[curWord] & curBit) != (m_physicalFront.m_bold[curWord] & curBit)) ||
                    ((m_physicalBack.m_italic[curWord] & curBit) != (m_physicalFront.m_italic[curWord] & curBit)) ||
                    ((m_physicalBack.m_underline[curWord] & curBit) != (m_physicalFront.m_underline[curWord] & curBit))
                };
                if(changed)
                {
                    emitChangedCell(
                        st,
                        static_cast<uint32_t>(curIdx),
                        static_cast<uint32_t>(curIdx / m_columns),
                        static_cast<uint32_t>(curIdx % m_columns),
                        totalCells);
                }
            }
            index += 8ULL;
        }
#endif

        while(index < totalCells)
        {
            const uint64_t curWord{ index >> 6ULL };
            const uint64_t curBit{ 1ULL << (index & 63ULL) };

            const bool changed{
                (m_physicalBack.m_codepoints[index] != m_physicalFront.m_codepoints[index]) ||
                (m_physicalBack.m_foreground[index] != m_physicalFront.m_foreground[index]) ||
                (m_physicalBack.m_background[index] != m_physicalFront.m_background[index]) ||
                ((m_physicalBack.m_bold[curWord] & curBit) != (m_physicalFront.m_bold[curWord] & curBit)) ||
                ((m_physicalBack.m_italic[curWord] & curBit) != (m_physicalFront.m_italic[curWord] & curBit)) ||
                ((m_physicalBack.m_underline[curWord] & curBit) != (m_physicalFront.m_underline[curWord] & curBit))
            };
            if(changed)
            {
                emitChangedCell(
                    st,
                    static_cast<uint32_t>(index),
                    static_cast<uint32_t>(index / m_columns),
                    static_cast<uint32_t>(index % m_columns),
                    totalCells);
            }

            ++index;
        }

        std::copy(m_physicalBack.m_bold.begin(), m_physicalBack.m_bold.end(), m_physicalFront.m_bold.begin());
        std::copy(m_physicalBack.m_italic.begin(), m_physicalBack.m_italic.end(), m_physicalFront.m_italic.begin());
        std::copy(
            m_physicalBack.m_underline.begin(),
            m_physicalBack.m_underline.end(),
            m_physicalFront.m_underline[0] ? m_physicalFront.m_underline.begin() : m_physicalFront.m_underline.begin());

        constexpr char kSyncEnd[]{ "\033[1;1H\033[?7h\033[?2026l" };
        emitRawBytes(st.m_out, kSyncEnd, sizeof(kSyncEnd) - 1ULL);

        writeToTerminalFd(m_outputFd, m_renderBuffer.data(), static_cast<size_t>(st.m_out - m_renderBuffer.data()));
    }
}