#include "window.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <utility>
#include <utf8proc.h>

#include "document/appearance.h"

namespace rogue
{
    namespace
    {
        constexpr uint32_t kTabStopWidth{ 4U };

        [[nodiscard]] inline char32_t sanitizeDisplayCodepoint(const char32_t cp) noexcept
        {
            if (cp == U'\t' || cp == U'\n' || cp == U'\r') return cp;
            if (cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU) ||
                (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU)
            {
                return 0xFFFDU;
            }
            if (cp < 0x7FU) return cp;
            if ((cp >= 0xFDD0U && cp <= 0xFDEFU) || (cp & 0xFFFEU) == 0xFFFEU)
            {
                return 0xFFFDU;
            }

            const auto cat{ utf8proc_category(static_cast<utf8proc_int32_t>(cp)) };
            switch (cat)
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

        [[nodiscard]] inline uint32_t computeGlyphDisplayWidth(const char32_t rawCodepoint, const uint32_t currentColumn) noexcept
        {
            if (rawCodepoint == U'\t')
            {
                return kTabStopWidth - (currentColumn % kTabStopWidth);
            }
            const char32_t codepoint{ sanitizeDisplayCodepoint(rawCodepoint) };
            if (codepoint < 0x80U)
            {
                return 1U;
            }
            const int32_t width{ utf8proc_charwidth(static_cast<utf8proc_int32_t>(codepoint)) };
            return (width > 0) ? static_cast<uint32_t>(width) : 1U;
        }

        inline void setStyleBit(std::vector<uint64_t>& bitset, const uint32_t cellIndex, const bool enabled) noexcept
        {
            const size_t word{ static_cast<size_t>(cellIndex) >> 6ULL };
            if (word >= bitset.size()) return;
            const uint64_t mask{ 1ULL << (cellIndex & 63U) };
            if (enabled) bitset[word] |= mask;
            else bitset[word] &= ~mask;
        }

        [[nodiscard]] size_t clampCodepointOffset(const Buffer& doc, const size_t rawOffset) noexcept
        {
            const size_t totalBytes{ doc.m_data.logicalSize() };
            size_t clamped{ std::min(rawOffset, totalBytes) };
            if (clamped < totalBytes && (static_cast<uint8_t>(doc.m_data[clamped]) & 0xC0U) == 0x80U)
            {
                clamped = doc.m_data.prevCodepointOffset(clamped);
            }
            return clamped;
        }

        [[nodiscard]] bool offsetInRanges(const std::vector<VisualRange>& ranges, const size_t offset) noexcept
        {
            return std::any_of(
                ranges.begin(),
                ranges.end(),
                [offset](const VisualRange& r) noexcept { return r.contains(offset); });
        }
    }

    size_t Window::totalCursorCount() const noexcept
    {
        const bool primaryOverlapsSecondary{ hasSecondaryCursorAt(m_cursorIndex) };
        return m_secondaryCursors.size() + (primaryOverlapsSecondary ? 0ULL : 1ULL);
    }

    bool Window::hasSecondaryCursorAt(const size_t offset) const noexcept
    {
        return std::any_of(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            [offset](const SecondaryCursor& c) noexcept { return c.m_offset == offset; });
    }

    bool Window::addSecondaryCursor(const size_t offset, const uint32_t preferredColumn)
    {
        const size_t clamped{ m_document ? clampCodepointOffset(*m_document, offset) : offset };
        auto it{ std::lower_bound(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            clamped,
            [](const SecondaryCursor& c, const size_t off) noexcept { return c.m_offset < off; }) };

        if (it != m_secondaryCursors.end() && it->m_offset == clamped)
        {
            return false;
        }

        m_secondaryCursors.insert(it, SecondaryCursor{ clamped, preferredColumn, false, {}, false, clamped });
        invalidateCursorUndoBatches();
        return true;
    }

    bool Window::removeSecondaryCursorAt(const size_t offset) noexcept
    {
        auto it{ std::find_if(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            [offset](const SecondaryCursor& c) noexcept { return c.m_offset == offset; }) };
        if (it == m_secondaryCursors.end())
        {
            return false;
        }
        m_secondaryCursors.erase(it);
        invalidateCursorUndoBatches();
        return true;
    }

    bool Window::toggleSecondaryCursor(const size_t offset, const uint32_t preferredColumn)
    {
        if (removeSecondaryCursorAt(offset))
        {
            return false;
        }
        addSecondaryCursor(offset, preferredColumn);
        return true;
    }

    void Window::clearSecondaryCursors() noexcept
    {
        if (!m_secondaryCursors.empty())
        {
            m_secondaryCursors.clear();
            invalidateCursorUndoBatches();
        }
        clearPerCursorYanks();
    }

    void Window::clearPerCursorYanks() noexcept
    {
        m_hasPrimaryYank = false;
        m_primaryYankText.clear();
        m_primaryYankLinewise = false;
        for (SecondaryCursor& c : m_secondaryCursors)
        {
            c.m_hasYank = false;
            c.m_yankText.clear();
            c.m_yankLinewise = false;
        }
    }

    void Window::normalizeCursors(const bool mergeWithPrimary) noexcept
    {
        if (m_document)
        {
            m_cursorIndex = clampCodepointOffset(*m_document, m_cursorIndex);
            m_visualAnchor = clampCodepointOffset(*m_document, m_visualAnchor);
            for (SecondaryCursor& c : m_secondaryCursors)
            {
                c.m_offset = clampCodepointOffset(*m_document, c.m_offset);
                c.m_visualAnchor = clampCodepointOffset(*m_document, c.m_visualAnchor);
            }
        }

        if (m_secondaryCursors.empty()) return;

        const size_t beforeCount{ m_secondaryCursors.size() };
        std::sort(
            m_secondaryCursors.begin(),
            m_secondaryCursors.end(),
            [](const SecondaryCursor& a, const SecondaryCursor& b) noexcept { return a.m_offset < b.m_offset; });

        m_secondaryCursors.erase(
            std::unique(
                m_secondaryCursors.begin(),
                m_secondaryCursors.end(),
                [](const SecondaryCursor& a, const SecondaryCursor& b) noexcept { return a.m_offset == b.m_offset; }),
            m_secondaryCursors.end());

        if (mergeWithPrimary)
        {
            auto overlapIt{ std::find_if(
                m_secondaryCursors.begin(),
                m_secondaryCursors.end(),
                [this](const SecondaryCursor& c) noexcept { return c.m_offset == m_cursorIndex; }) };
            if (overlapIt != m_secondaryCursors.end())
            {
                if (!m_hasPrimaryYank && overlapIt->m_hasYank)
                {
                    m_hasPrimaryYank = true;
                    m_primaryYankText = std::move(overlapIt->m_yankText);
                    m_primaryYankLinewise = overlapIt->m_yankLinewise;
                }
                m_secondaryCursors.erase(overlapIt);
            }
        }

        if (m_secondaryCursors.size() != beforeCount)
        {
            invalidateCursorUndoBatches();
        }
    }

    void Window::snapToFirstCursor() noexcept
    {
        normalizeCursors(false);
        if (!m_secondaryCursors.empty())
        {
            SecondaryCursor first{ std::move(m_secondaryCursors.front()) };
            m_secondaryCursors.erase(m_secondaryCursors.begin());

            m_cursorIndex = first.m_offset;
            m_preferredColumn = first.m_preferredColumn;
            m_hasPrimaryYank = first.m_hasYank;
            m_primaryYankText = std::move(first.m_yankText);
            m_primaryYankLinewise = first.m_yankLinewise;
            m_visualAnchor = first.m_visualAnchor;
        }
        centerScrollOffset(m_cursorIndex);
    }

    void Window::enterVisualMode(const bool linewise) noexcept
    {
        normalizeCursors(true);
        m_isVisualMode = true;
        m_isVisualLineMode = linewise;
        m_visualAnchor = m_cursorIndex;
        for (SecondaryCursor& c : m_secondaryCursors)
        {
            c.m_visualAnchor = c.m_offset;
        }
    }

    void Window::exitVisualMode() noexcept
    {
        m_isVisualMode = false;
        m_isVisualLineMode = false;
    }

    void Window::swapVisualAnchors() noexcept
    {
        if (!m_isVisualMode) return;
        std::swap(m_cursorIndex, m_visualAnchor);
        for (SecondaryCursor& c : m_secondaryCursors)
        {
            std::swap(c.m_offset, c.m_visualAnchor);
        }
    }

    VisualRange Window::computeVisualRange(
        const size_t anchor,
        const size_t cursor,
        const bool linewise) const noexcept
    {
        if (!m_document) return VisualRange{ 0ULL, 0ULL };
        const auto& data = m_document->m_data;
        const size_t totalBytes{ data.logicalSize() };
        if (totalBytes == 0ULL) return VisualRange{ 0ULL, 0ULL };

        const size_t clampedAnchor{ clampCodepointOffset(*m_document, anchor) };
        const size_t clampedCursor{ clampCodepointOffset(*m_document, cursor) };
        const size_t lo{ std::min(clampedAnchor, clampedCursor) };
        const size_t hi{ std::max(clampedAnchor, clampedCursor) };

        if (linewise)
        {
            size_t begin{ lo };
            while (begin > 0ULL && data[begin - 1ULL] != '\n')
            {
                --begin;
            }

            size_t end{ hi };
            while (end < totalBytes && data[end] != '\n')
            {
                ++end;
            }
            if (end < totalBytes && data[end] == '\n')
            {
                ++end;
            }
            return VisualRange{ begin, end };
        }

        if (hi >= totalBytes)
        {
            return VisualRange{ lo, totalBytes };
        }

        const size_t nextCp{ data.nextCodepointOffset(hi) };
        const size_t end{ (nextCp > hi) ? nextCp : std::min(hi + 1UL, totalBytes) };
        return VisualRange{ lo, end };
    }

    bool Window::isOffsetVisuallySelected(const size_t byteOffset) const noexcept
    {
        if (!m_isVisualMode || !m_document) return false;

        if (computeVisualRange(m_visualAnchor, m_cursorIndex, m_isVisualLineMode).contains(byteOffset))
        {
            return true;
        }
        for (const SecondaryCursor& c : m_secondaryCursors)
        {
            if (computeVisualRange(c.m_visualAnchor, c.m_offset, m_isVisualLineMode).contains(byteOffset))
            {
                return true;
            }
        }
        return false;
    }

    void Window::invalidateCursorUndoBatches() noexcept
    {
        m_undoBatchSizes.clear();
        m_redoBatchSizes.clear();
    }

    void Window::recordUndoBatch(const uint32_t editCount)
    {
        if (editCount == 0U) return;
        m_undoBatchSizes.push_back(editCount);
        m_redoBatchSizes.clear();
    }

    uint32_t Window::consumeUndoBatchSize() noexcept
    {
        if (m_undoBatchSizes.empty()) return 1U;
        const uint32_t count{ m_undoBatchSizes.back() };
        m_undoBatchSizes.pop_back();
        return (count == 0U) ? 1U : count;
    }

    void Window::pushRedoBatch(const uint32_t editCount)
    {
        if (editCount > 0U) m_redoBatchSizes.push_back(editCount);
    }

    uint32_t Window::consumeRedoBatchSize() noexcept
    {
        if (m_redoBatchSizes.empty()) return 1U;
        const uint32_t count{ m_redoBatchSizes.back() };
        m_redoBatchSizes.pop_back();
        return (count == 0U) ? 1U : count;
    }

    void Window::pushUndoBatchFromRedo(const uint32_t editCount)
    {
        if (editCount > 0U) m_undoBatchSizes.push_back(editCount);
    }

    void Window::setDocument(Buffer& newDocument) noexcept
    {
        if (m_document == &newDocument)
        {
            normalizeCursors(!m_isMultiCursorMode);
            newDocument.m_data.moveCursor(m_cursorIndex);
            return;
        }

        if (m_document)
        {
            const size_t oldTotal{ m_document->m_data.logicalSize() };
            m_document->m_savedCursorOffset = std::min(m_cursorIndex, oldTotal);
            m_document->m_savedScrollOffset = m_scrollOffset;
            m_document->m_savedPreferredColumn = m_preferredColumn;
        }

        clearSecondaryCursors();
        invalidateCursorUndoBatches();
        m_isMultiCursorMode = false;
        exitVisualMode();
        m_document = &newDocument;

        m_cursorIndex = clampCodepointOffset(newDocument, newDocument.m_savedCursorOffset);
        m_visualAnchor = m_cursorIndex;
        m_scrollOffset = newDocument.m_savedScrollOffset;
        m_preferredColumn = newDocument.m_savedPreferredColumn;
        newDocument.m_data.moveCursor(m_cursorIndex);
    }

    void Window::setBounds(const uint32_t x, const uint32_t y, const uint32_t width, const uint32_t height, const uint32_t zIndex)
    {
        m_x = x;
        m_y = y;
        m_width = width;
        m_height = height;
        m_depth = zIndex;
        m_back.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
    }

    void Window::clearHeaderRow(const uint32_t headerForeground, const uint32_t headerBackground)
    {
        if (m_width == 0U) return;

        std::fill(m_back.m_codepoints.begin(), m_back.m_codepoints.begin() + m_width, U' ');
        std::fill(m_back.m_foreground.begin(), m_back.m_foreground.begin() + m_width, headerForeground);
        std::fill(m_back.m_background.begin(), m_back.m_background.begin() + m_width, headerBackground);

        const size_t endWordIndex{ (static_cast<size_t>(m_width) + 63ULL) / 64ULL };

        for (size_t wordIndex{ 0ULL }; wordIndex < endWordIndex; ++wordIndex)
        {
            uint64_t preservationMask{ 0ULL };
            if (wordIndex == endWordIndex - 1ULL)
            {
                const uint64_t endBit{ m_width % 64U };
                if (endBit != 0ULL)
                {
                    preservationMask |= ~((1ULL << endBit) - 1ULL);
                }
            }
            m_back.m_bold[wordIndex] &= preservationMask;
            m_back.m_italic[wordIndex] &= preservationMask;
            m_back.m_underline[wordIndex] &= preservationMask;
        }
    }

    std::string Window::resolveDisplayPath() const
    {
        if (m_document->m_filePath.empty()) return "[No Name]";

        const std::filesystem::path fullPath{ m_document->m_filePath };
        std::string relativePath{ fullPath.lexically_normal().generic_string() };
        while (relativePath.starts_with("./"))
        {
            relativePath.erase(0ULL, 2ULL);
        }

        if (!fullPath.is_relative() || m_document->m_filePath.starts_with(".."))
        {
            std::error_code errorCode{};
            const std::filesystem::path currentDirectory{ std::filesystem::current_path(errorCode) };
            bool isResolved{ false };

            if (!errorCode)
            {
                const auto relativeToCurrent{ std::filesystem::relative(fullPath, currentDirectory, errorCode) };
                if (!errorCode && !relativeToCurrent.empty() && !relativeToCurrent.string().starts_with(".."))
                {
                    relativePath = relativeToCurrent.string();
                    isResolved = true;
                }
            }

            if (!isResolved)
            {
                const char* homeEnvironmentVariable{ std::getenv("HOME") };
                if (!homeEnvironmentVariable) homeEnvironmentVariable = std::getenv("USERPROFILE");

                if (homeEnvironmentVariable && *homeEnvironmentVariable)
                {
                    std::error_code homeErrorCode{};
                    const std::filesystem::path homeDirectory{ homeEnvironmentVariable };
                    const auto relativeToHome{ std::filesystem::relative(fullPath, homeDirectory, homeErrorCode) };
                    if (!homeErrorCode && !relativeToHome.empty() && !relativeToHome.string().starts_with(".."))
                    {
                        relativePath = (relativeToHome == ".") ? "~" : ("~/" + relativeToHome.string());
                        isResolved = true;
                    }
                }
            }
        }

        if (m_document->m_modified)
        {
            relativePath += "*";
        }

        return relativePath;
    }

    void Window::computeCursorMetrics(size_t& outCurrentLine, size_t& outTotalLines, size_t& outCurrentColumn, size_t& outTotalColumns) const
    {
        outCurrentLine = 1ULL;
        outTotalLines = 1ULL;
        outCurrentColumn = 1ULL;
        outTotalColumns = 1ULL;

        const auto& data = m_document->m_data;
        const size_t totalBytes{ data.logicalSize() };
        const size_t clampedCursorOffset{ std::min(m_cursorIndex, totalBytes) };

        size_t lineStartOffset{ 0ULL };

        for (size_t index{ 0ULL }; index < totalBytes; ++index)
        {
            if (data[index] == '\n')
            {
                if (index < clampedCursorOffset)
                {
                    ++outCurrentLine;
                    lineStartOffset = index + 1ULL;
                }
                ++outTotalLines;
            }
        }

        size_t scanOffset{ lineStartOffset };
        size_t codepointCol{ 1ULL };
        while (scanOffset < totalBytes && data[scanOffset] != '\n')
        {
            if (scanOffset == clampedCursorOffset)
            {
                outCurrentColumn = codepointCol;
            }
            const size_t nextOffset{ data.nextCodepointOffset(scanOffset) };
            scanOffset = (nextOffset > scanOffset) ? nextOffset : (scanOffset + 1ULL);
            ++codepointCol;
        }

        if (clampedCursorOffset >= scanOffset)
        {
            outCurrentColumn = codepointCol;
        }
        outTotalColumns = codepointCol;
    }

    uint32_t Window::getCursorLineNumber() const noexcept
    {
        if (!m_document) return 1U;
        const auto& data = m_document->m_data;
        const size_t clamped{ std::min(m_cursorIndex, data.logicalSize()) };
        uint32_t line{ 1U };
        for (size_t i{ 0ULL }; i < clamped; ++i)
        {
            if (data[i] == '\n') ++line;
        }
        return line;
    }

    uint32_t Window::blitHeaderText(const std::string_view text, const uint32_t startColumn, const uint32_t foregroundColor, const uint32_t backgroundColor)
    {
        uint32_t currentColumn{ startColumn };
        size_t byteIdx{ 0ULL };

        while (byteIdx < text.size() && currentColumn < m_width)
        {
            char32_t cp{ U' ' };
            size_t cpBytes{ 1ULL };
            uint32_t cellWidth{ 1U };

            const uint8_t b0{ static_cast<uint8_t>(text[byteIdx]) };
            if (b0 < 0x80U)
            {
                cp = static_cast<char32_t>(b0);
            }
            else
            {
                utf8proc_int32_t decoded{ 0 };
                const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(text.data() + byteIdx) };
                const utf8proc_ssize_t res{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(text.size() - byteIdx), &decoded) };
                if (res > 0)
                {
                    cp = static_cast<char32_t>(decoded);
                    cpBytes = static_cast<size_t>(res);
                    const int32_t w{ utf8proc_charwidth(decoded) };
                    cellWidth = (w > 0) ? static_cast<uint32_t>(w) : 1U;
                }
                else
                {
                    cp = 0xFFFDU;
                }
            }

            if (cellWidth > 1U && (currentColumn + cellWidth) > m_width)
            {
                break;
            }

            const uint32_t index{ getLocalIndex(0U, currentColumn) };
            m_back.m_codepoints[index] = cp;
            m_back.m_foreground[index] = foregroundColor;
            m_back.m_background[index] = backgroundColor;

            for (uint32_t w{ 1U }; w < cellWidth && (currentColumn + w) < m_width; ++w)
            {
                const uint32_t padIndex{ getLocalIndex(0U, currentColumn + w) };
                m_back.m_codepoints[padIndex] = U' ';
                m_back.m_foreground[padIndex] = foregroundColor;
                m_back.m_background[padIndex] = backgroundColor;
            }

            currentColumn += cellWidth;
            byteIdx += cpBytes;
        }

        return currentColumn;
    }

    void Window::renderHeader(const bool isActive)
    {
        if (m_width == 0U || m_height == 0U) return;

        const uint32_t headerBackground{ isActive ? BAR_BACKGROUND : BACKGROUND };
        const uint32_t headerForeground{ isActive ? FOREGROUND : GUTTER_FOREGROUND };

        clearHeaderRow(headerForeground, headerBackground);

        const std::string relativePath{ resolveDisplayPath() };

        size_t currentLine{ 1ULL };
        size_t totalLines{ 1ULL };
        size_t currentColumn{ 1ULL };
        size_t totalColumns{ 1ULL };
        computeCursorMetrics(currentLine, totalLines, currentColumn, totalColumns);

        std::string statusBadges{};
        if (m_isVisualMode)
        {
            statusBadges += m_isVisualLineMode ? " [V-LINE]" : " [VIS]";
        }
        if (m_isMultiCursorMode)
        {
            statusBadges += " [MC]";
        }
        if (!m_secondaryCursors.empty())
        {
            const size_t activeCount{ m_isMultiCursorMode ? m_secondaryCursors.size() : totalCursorCount() };
            statusBadges += " [" + std::to_string(activeCount) + "x]";
        }
        if (m_isRecordingMacro)
        {
            statusBadges += " [REC @" + std::to_string(m_recordingSlot) + "]";
        }

        const std::string leftString{ relativePath + statusBadges + " | Line "
            + std::to_string(currentLine) + ":" + std::to_string(totalLines)
            + " | Col " + std::to_string(currentColumn) + ":" + std::to_string(totalColumns) };

        char rightBuffer[128]{};
        if (m_inFunction)
        {
            if (m_functionCallDepthInfinite)
            {
                std::snprintf(
                    rightBuffer, sizeof(rightBuffer),
                    "Dup %.1f%% | Cyc %u | Depth inf",
                    m_duplicatePercent, m_functionComplexity);
            }
            else
            {
                std::snprintf(
                    rightBuffer, sizeof(rightBuffer),
                    "Dup %.1f%% | Cyc %u | Depth %u",
                    m_duplicatePercent, m_functionComplexity, m_functionCallDepth);
            }
        }
        else
        {
            std::snprintf(
                rightBuffer, sizeof(rightBuffer),
                "Dup %.1f%% | Cyc %u",
                m_duplicatePercent, m_cyclomaticComplexity);
        }
        const std::string rightString{ rightBuffer };

        const std::string middleString{ m_searchMatchInfo };
        const uint32_t endLeftColumn{ blitHeaderText(leftString, 0U, isActive ? ACCENT_GREEN : headerForeground, headerBackground) };

        uint32_t startRightColumn{ m_width };
        if (m_width > rightString.size())
        {
            startRightColumn = static_cast<uint32_t>(m_width - rightString.size());
            blitHeaderText(rightString, startRightColumn, isActive ? ACCENT_YELLOW : headerForeground, headerBackground);
        }

        if (!middleString.empty() && m_width > middleString.size())
        {
            uint32_t startMiddleColumn{ static_cast<uint32_t>((m_width - middleString.size()) / 2U) };

            if (startMiddleColumn < endLeftColumn + 1U)
            {
                startMiddleColumn = endLeftColumn + 1U;
            }

            if (startMiddleColumn + middleString.size() <= startRightColumn)
            {
                blitHeaderText(middleString, startMiddleColumn, ACCENT_BLUE, headerBackground);
            }
        }
    }

    void Window::clearDocumentBody()
    {
        const uint32_t firstRow{ m_showHeader ? 1U : 0U };
        if (m_height <= firstRow || m_width == 0U) return;

        const size_t startIndex{ static_cast<size_t>(firstRow) * static_cast<size_t>(m_width) };
        const size_t endIndex{ static_cast<size_t>(m_width) * static_cast<size_t>(m_height) };

        std::fill(m_back.m_codepoints.begin() + startIndex, m_back.m_codepoints.begin() + endIndex, U' ');
        std::fill(m_back.m_foreground.begin() + startIndex, m_back.m_foreground.begin() + endIndex, FOREGROUND);
        std::fill(m_back.m_background.begin() + startIndex, m_back.m_background.begin() + endIndex, BACKGROUND);

        const size_t startWordIndex{ startIndex / 64ULL };
        const size_t endWordIndex{ (endIndex + 63ULL) / 64ULL };

        for (size_t wordIndex{ startWordIndex }; wordIndex < endWordIndex; ++wordIndex)
        {
            uint64_t preservationMask{ 0ULL };

            if (wordIndex == startWordIndex)
            {
                const uint64_t startBit{ startIndex % 64ULL };
                if (startBit != 0ULL)
                {
                    preservationMask |= ((1ULL << startBit) - 1ULL);
                }
            }

            if (wordIndex == endWordIndex - 1ULL)
            {
                const uint64_t endBit{ endIndex % 64ULL };
                if (endBit != 0ULL)
                {
                    preservationMask |= ~((1ULL << endBit) - 1ULL);
                }
            }

            m_back.m_bold[wordIndex] &= preservationMask;
            m_back.m_italic[wordIndex] &= preservationMask;
            m_back.m_underline[wordIndex] &= preservationMask;
        }
    }

    void Window::renderEmptyDocument()
    {
        const uint32_t firstRow{ m_showHeader ? 1U : 0U };
        if (m_height <= firstRow) return;

        if (m_gutterWidth > 1U)
        {
            const std::string lineString{ "1" };
            const uint32_t paddingCount{ (m_gutterWidth > lineString.size() + 1U) ? static_cast<uint32_t>(m_gutterWidth - lineString.size() - 1U) : 0U };

            for (size_t index{ 0ULL }; index < lineString.size() && (paddingCount + index) < m_gutterWidth; ++index)
            {
                const uint32_t gutterIndex{ getLocalIndex(firstRow, paddingCount + static_cast<uint32_t>(index)) };
                m_back.m_codepoints[gutterIndex] = static_cast<char32_t>(lineString[index]);
                m_back.m_foreground[gutterIndex] = GUTTER_FOREGROUND;
            }
        }

        renderPhantomCursor(firstRow, 0U, false);
    }

    void Window::renderLineNumber(const uint32_t screenRow, const size_t currentLineNumber, const bool isContinuation)
    {
        if (m_gutterWidth <= 1U || isContinuation) return;

        const std::string lineString{ std::to_string(currentLineNumber) };
        const uint32_t paddingCount{ (m_gutterWidth > lineString.size() + 1U) ? static_cast<uint32_t>(m_gutterWidth - lineString.size() - 1U) : 0U };

        for (size_t index{ 0ULL }; index < lineString.size() && (paddingCount + index) < m_gutterWidth; ++index)
        {
            const uint32_t gutterIndex{ getLocalIndex(screenRow, paddingCount + static_cast<uint32_t>(index)) };
            m_back.m_codepoints[gutterIndex] = static_cast<char32_t>(lineString[index]);
            m_back.m_foreground[gutterIndex] = GUTTER_FOREGROUND;
        }
    }

    void Window::renderPhantomCursor(const uint32_t screenRow, const uint32_t visualColumn, const bool isSecondary)
    {
        if (m_gutterWidth + visualColumn < m_width)
        {
            const uint32_t cursorIndex{ getLocalIndex(screenRow, m_gutterWidth + visualColumn) };
            m_back.m_codepoints[cursorIndex] = U' ';
            m_back.m_foreground[cursorIndex] = BACKGROUND;
            m_back.m_background[cursorIndex] = isSecondary ? ACCENT_BLUE : FOREGROUND;
        }
    }

    size_t Window::advanceToScrollOffset(const size_t scrollOffset, size_t& outCurrentLineNumber, bool& outIsContinuation) const
    {
        const auto& data = m_document->m_data;
        const size_t totalBytes{ data.logicalSize() };
        const uint32_t usableWidth{ getTextWidth() };

        size_t byteOffset{ 0ULL };
        size_t skippedRows{ 0ULL };

        outCurrentLineNumber = 1ULL;
        outIsContinuation = false;

        if (usableWidth == 0U) return 0ULL;

        while (byteOffset < totalBytes && skippedRows < scrollOffset)
        {
            uint32_t rowWidth{ 0U };
            while (byteOffset < totalBytes)
            {
                size_t nextOffset{ byteOffset };
                const char32_t codepoint{ data.codepointAt(byteOffset, &nextOffset) };
                const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

                if (codepoint == U'\n')
                {
                    byteOffset = step;
                    ++outCurrentLineNumber;
                    outIsContinuation = false;
                    break;
                }

                if (codepoint == U'\r')
                {
                    byteOffset = step;
                    continue;
                }

                const uint32_t displayWidth{ computeGlyphDisplayWidth(codepoint, rowWidth) };

                if (rowWidth + displayWidth > usableWidth)
                {
                    outIsContinuation = true;
                    break;
                }

                rowWidth += displayWidth;
                byteOffset = step;
            }
            ++skippedRows;
        }

        return byteOffset;
    }

    void Window::getCursorVisualPosition(
        const size_t cursorByteOffset,
        uint32_t& outVisualRow,
        uint32_t& outVisualColumn) const
    {
        outVisualRow = 0U;
        outVisualColumn = 0U;
        if (!m_document) return;

        const auto& data = m_document->m_data;
        const size_t totalBytes{ data.logicalSize() };
        const size_t clampedCursorOffset{ std::min(cursorByteOffset, totalBytes) };
        const uint32_t usableWidth{ getTextWidth() };

        uint32_t visualRow{ 0U };
        uint32_t rowWidth{ 0U };
        size_t byteOffset{ 0ULL };

        while (byteOffset < clampedCursorOffset)
        {
            size_t nextOffset{ byteOffset };
            const char32_t codepoint{ data.codepointAt(byteOffset, &nextOffset) };
            const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

            if (codepoint == U'\n')
            {
                ++visualRow;
                rowWidth = 0U;
                byteOffset = step;
                continue;
            }

            if (codepoint == U'\r')
            {
                byteOffset = step;
                continue;
            }

            const uint32_t displayWidth{ computeGlyphDisplayWidth(codepoint, rowWidth) };

            if (usableWidth > 0U && (rowWidth + displayWidth) > usableWidth)
            {
                ++visualRow;
                rowWidth = 0U;
            }
            rowWidth += displayWidth;
            byteOffset = step;
        }

        if (usableWidth > 0U)
        {
            if (byteOffset < totalBytes)
            {
                const char32_t cursorCp{ data.codepointAt(byteOffset, nullptr) };
                if (cursorCp != U'\n' && cursorCp != U'\r')
                {
                    const uint32_t cursorWidth{ computeGlyphDisplayWidth(cursorCp, rowWidth) };
                    if (rowWidth + cursorWidth > usableWidth)
                    {
                        ++visualRow;
                        rowWidth = 0U;
                    }
                }
                else if (rowWidth >= usableWidth)
                {
                    ++visualRow;
                    rowWidth = 0U;
                }
            }
            else if (rowWidth >= usableWidth)
            {
                ++visualRow;
                rowWidth = 0U;
            }
        }

        outVisualRow = visualRow;
        outVisualColumn = rowWidth;
    }

    uint32_t Window::getCursorVisualRow(const size_t cursorByteOffset) const
    {
        if (getTextWidth() == 0U) return 0U;
        uint32_t visualRow{ 0U };
        uint32_t visualColumn{ 0U };
        getCursorVisualPosition(cursorByteOffset, visualRow, visualColumn);
        return visualRow;
    }

    void Window::snapScrollOffset(const size_t cursorByteOffset) noexcept
    {
        const uint32_t textH{ getTextHeight() };
        if (textH == 0U) return;

        const uint32_t row{ getCursorVisualRow(cursorByteOffset) };
        if (row < m_scrollOffset)
        {
            m_scrollOffset = row;
        }
        else if (row >= m_scrollOffset + textH)
        {
            m_scrollOffset = (row - textH) + 1U;
        }
    }

    void Window::centerScrollOffset(const size_t cursorByteOffset) noexcept
    {
        const uint32_t textH{ getTextHeight() };
        if (textH == 0U) return;

        const uint32_t row{ getCursorVisualRow(cursorByteOffset) };
        const uint32_t halfH{ textH / 2U };
        m_scrollOffset = (row > halfH) ? (row - halfH) : 0U;
    }

    void Window::render(const size_t scrollOffset, const size_t cursorByteOffset, const bool isActive)
    {
        if (m_width == 0U || m_height == 0U) return;

        const bool drawCursor{ cursorByteOffset != static_cast<size_t>(-1) };
        m_scrollOffset = static_cast<uint32_t>(scrollOffset);
        if (drawCursor)
        {
            m_cursorIndex = cursorByteOffset;
        }

        const uint32_t firstBodyRow{ m_showHeader ? 1U : 0U };
        if (m_showHeader)
        {
            renderHeader(isActive);
        }

        if (m_height <= firstBodyRow) return;
        clearDocumentBody();

        const auto& data = m_document->m_data;
        const size_t totalBytes{ data.logicalSize() };
        const uint32_t textHeight{ getTextHeight() };
        const uint32_t usableWidth{ getTextWidth() };

        if (totalBytes == 0ULL)
        {
            if (m_document->isLineTagged(1U))
            {
                for (uint32_t c{ m_gutterWidth }; c < m_width; ++c)
                {
                    m_back.m_background[getLocalIndex(firstBodyRow, c)] = TAG_BACKGROUND;
                }
            }
            if (drawCursor)
            {
                renderEmptyDocument();
            }
            return;
        }

        if (usableWidth == 0U) return;

        std::vector<VisualRange> visualRanges{};
        if (m_isVisualMode && drawCursor)
        {
            visualRanges.reserve(1ULL + m_secondaryCursors.size());
            visualRanges.push_back(computeVisualRange(m_visualAnchor, cursorByteOffset, m_isVisualLineMode));
            for (const SecondaryCursor& sc : m_secondaryCursors)
            {
                visualRanges.push_back(computeVisualRange(sc.m_visualAnchor, sc.m_offset, m_isVisualLineMode));
            }
        }

        size_t currentLineNumber{ 1ULL };
        bool isContinuation{ false };
        size_t byteOffset{ advanceToScrollOffset(scrollOffset, currentLineNumber, isContinuation) };

        const bool hasTrailingNewline{ totalBytes > 0ULL && data[totalBytes - 1ULL] == '\n' };
        bool trailingLineRendered{ false };

        for (uint32_t displayRow{ 0U }; displayRow < textHeight; ++displayRow)
        {
            const uint32_t screenRow{ firstBodyRow + displayRow };
            renderLineNumber(screenRow, currentLineNumber, isContinuation);

            const bool isTaggedRow{ m_document->isLineTagged(static_cast<uint32_t>(currentLineNumber)) };
            if (isTaggedRow)
            {
                for (uint32_t c{ m_gutterWidth }; c < m_width; ++c)
                {
                    m_back.m_background[getLocalIndex(screenRow, c)] = TAG_BACKGROUND;
                }
            }

            const bool isVisualLineRow{
                m_isVisualMode && m_isVisualLineMode &&
                byteOffset < totalBytes && offsetInRanges(visualRanges, byteOffset)
            };
            if (isVisualLineRow)
            {
                for (uint32_t c{ m_gutterWidth }; c < m_width; ++c)
                {
                    m_back.m_background[getLocalIndex(screenRow, c)] = BAR_BACKGROUND;
                }
            }

            uint32_t visualColumn{ 0U };
            bool rowFilled{ false };

            while (byteOffset < totalBytes)
            {
                const size_t charByteOffset{ byteOffset };
                size_t nextOffset{ byteOffset };
                const char32_t codepoint{ data.codepointAt(byteOffset, &nextOffset) };
                const size_t step{ (nextOffset > byteOffset) ? nextOffset : (byteOffset + 1ULL) };

                if (codepoint == U'\n')
                {
                    const bool hasCursorOnNewline{
                        drawCursor &&
                        (charByteOffset == cursorByteOffset || hasSecondaryCursorAt(charByteOffset))
                    };
                    if (hasCursorOnNewline && visualColumn >= usableWidth)
                    {
                        isContinuation = true;
                        rowFilled = true;
                        break;
                    }

                    if (drawCursor && charByteOffset == cursorByteOffset)
                    {
                        renderPhantomCursor(screenRow, visualColumn, false);
                    }
                    else if (drawCursor && hasSecondaryCursorAt(charByteOffset))
                    {
                        renderPhantomCursor(screenRow, visualColumn, true);
                    }
                    else if (m_isVisualMode && offsetInRanges(visualRanges, charByteOffset) && (m_gutterWidth + visualColumn) < m_width)
                    {
                        m_back.m_background[getLocalIndex(screenRow, m_gutterWidth + visualColumn)] = BAR_BACKGROUND;
                    }

                    byteOffset = step;
                    ++currentLineNumber;
                    isContinuation = false;
                    rowFilled = true;
                    break;
                }

                if (codepoint == U'\r')
                {
                    byteOffset = step;
                    continue;
                }

                const uint32_t displayWidth{ computeGlyphDisplayWidth(codepoint, visualColumn) };

                if (visualColumn + displayWidth > usableWidth)
                {
                    isContinuation = true;
                    rowFilled = true;
                    break;
                }

                const bool isPrimaryHere{ drawCursor && charByteOffset == cursorByteOffset };
                const bool isSecondaryHere{ drawCursor && !isPrimaryHere && hasSecondaryCursorAt(charByteOffset) };
                const bool isVisuallySelected{ m_isVisualMode && offsetInRanges(visualRanges, charByteOffset) };
                const uint32_t baseFg{ m_document->getForeground(static_cast<uint32_t>(charByteOffset)) };
                const uint32_t baseBg{ m_document->getBackground(static_cast<uint32_t>(charByteOffset)) };
                const bool isBold{ m_document->isBold(static_cast<uint32_t>(charByteOffset)) };
                const bool isItalic{ m_document->isItalic(static_cast<uint32_t>(charByteOffset)) };
                const bool isUnderline{ m_document->isUnderline(static_cast<uint32_t>(charByteOffset)) };

                uint32_t resolvedBg{ (baseBg != BACKGROUND) ? baseBg : (isTaggedRow ? TAG_BACKGROUND : BACKGROUND) };
                if (isVisuallySelected)
                {
                    resolvedBg = BAR_BACKGROUND;
                }

                const char32_t renderCp{ (codepoint == U'\t') ? U' ' : sanitizeDisplayCodepoint(codepoint) };
                for (uint32_t w{ 0U }; w < displayWidth; ++w)
                {
                    const uint32_t textColumn{ m_gutterWidth + visualColumn + w };
                    if (textColumn < m_width)
                    {
                        const uint32_t cellIndex{ getLocalIndex(screenRow, textColumn) };
                        m_back.m_codepoints[cellIndex] = (w > 0U) ? U' ' : renderCp;

                        const bool drawCursorCell{ (codepoint != U'\t' || w == 0U) };
                        if (isPrimaryHere && drawCursorCell)
                        {
                            m_back.m_foreground[cellIndex] = BACKGROUND;
                            m_back.m_background[cellIndex] = FOREGROUND;
                        }
                        else if (isSecondaryHere && drawCursorCell)
                        {
                            m_back.m_foreground[cellIndex] = BACKGROUND;
                            m_back.m_background[cellIndex] = ACCENT_BLUE;
                        }
                        else
                        {
                            m_back.m_foreground[cellIndex] = baseFg;
                            m_back.m_background[cellIndex] = resolvedBg;
                        }

                        setStyleBit(m_back.m_bold, cellIndex, isBold);
                        setStyleBit(m_back.m_italic, cellIndex, isItalic);
                        setStyleBit(m_back.m_underline, cellIndex, isUnderline);
                    }
                }

                visualColumn += displayWidth;
                byteOffset = step;
            }

            if (byteOffset == totalBytes && !rowFilled && drawCursor)
            {
                const bool hasCursorAtEof{
                    byteOffset == cursorByteOffset || hasSecondaryCursorAt(byteOffset)
                };
                if (hasCursorAtEof && visualColumn >= usableWidth && (displayRow + 1U < textHeight))
                {
                    isContinuation = true;
                    continue;
                }
                if (byteOffset == cursorByteOffset)
                {
                    renderPhantomCursor(screenRow, visualColumn, false);
                }
                else if (hasSecondaryCursorAt(byteOffset))
                {
                    renderPhantomCursor(screenRow, visualColumn, true);
                }
            }

            if (byteOffset >= totalBytes && !isContinuation)
            {
                if (rowFilled && hasTrailingNewline && !trailingLineRendered && (displayRow + 1U < textHeight))
                {
                    trailingLineRendered = true;
                    continue;
                }
                break;
            }
        }
    }
}