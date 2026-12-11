#include "document/buffer.h"

#include <algorithm>
#include <cstring>
#include <string_view>

#include "document/appearance.h"

namespace rogue
{
    namespace
    {
        void collectLineStarts(const std::string_view text, std::vector<size_t>& outStarts)
        {
            outStarts.clear();
            outStarts.push_back(0ULL);
            for (size_t i{ 0ULL }; i < text.size(); ++i)
            {
                if (text[i] == '\n')
                {
                    outStarts.push_back(i + 1ULL);
                }
            }
        }

        // 1-based line number containing byte offset `offset`
        [[nodiscard]] uint32_t findLineForOffset(const std::vector<size_t>& lineStarts, const size_t offset) noexcept
        {
            const auto it{ std::upper_bound(lineStarts.begin(), lineStarts.end(), offset) };
            if (it == lineStarts.begin()) return 1U;
            return static_cast<uint32_t>(std::distance(lineStarts.begin(), it));
        }

        [[nodiscard]] size_t lineStartOffset(const std::vector<size_t>& lineStarts, const uint32_t lineNumber) noexcept
        {
            if (lineNumber == 0U || lineStarts.empty()) return 0ULL;
            const size_t idx{ static_cast<size_t>(lineNumber - 1U) };
            if (idx < lineStarts.size()) return lineStarts[idx];
            return lineStarts.back();
        }
    }
    
    void Buffer::recordEditDelta(const size_t begin, const size_t oldLen, const size_t newLen)
    {
        if (oldLen == 0ULL && newLen == 0ULL) return;
        m_pendingSiblingDeltas.push_back(BufferEditDelta{ begin, oldLen, newLen });
    }

    void Buffer::clear() noexcept
    {
        m_data.clear();
        m_taggedLines.clear();
        m_snapshotText.clear();
        clearStyles();
        m_isDirty = true;
        m_modified = false;
        ++m_version;
        m_savedCursorOffset = 0ULL;
        m_savedScrollOffset = 0U;
        m_savedPreferredColumn = 0U;
    }

    void Buffer::clearStyles() noexcept
    {
        m_foregroundOffset.clear();
        m_foreground.clear();
        m_backgroundOffset.clear();
        m_background.clear();
        m_bold.clear();
        m_italic.clear();
        m_underline.clear();
        applyTagBackgrounds();
    }

    void Buffer::markModified() noexcept
    {
        m_isDirty = true;
        if (!m_isTerminal)
        {
            m_modified = true;
        }
        ++m_version;
    }

    void Buffer::setTerminalName(const std::string_view name)
    {
        size_t start{ 0ULL };
        while (start < name.size() && (name[start] == ' ' || name[start] == '\t' || name[start] == '\r' || name[start] == '\n'))
        {
            ++start;
        }
        size_t end{ name.size() };
        while (end > start && (name[end - 1ULL] == ' ' || name[end - 1ULL] == '\t' || name[end - 1ULL] == '\r' || name[end - 1ULL] == '\n'))
        {
            --end;
        }

        const std::string_view trimmed{ name.substr(start, end - start) };
        m_isTerminal = true;
        m_terminalName = trimmed.empty() ? std::string{ "terminal" } : std::string{ trimmed };
        m_filePath = "[Term: " + m_terminalName + "]";
        m_language = Language::None;
        m_modified = false;
        m_isDirty = true;
    }

    void Buffer::replaceText(const std::string_view newText)
    {
        m_data.clear();
        if (!newText.empty())
        {
            m_data.insert(newText);
        }
        m_data.moveCursor(0ULL);
        m_savedCursorOffset = std::min(m_savedCursorOffset, m_data.logicalSize());
        clearStyles();
        syncTaggedLinesWithText();
        markModified();
    }

    void Buffer::setFilePath(const std::string_view path)
    {
        m_filePath = path;
        m_language = detectLanguage(path);
        m_isDirty = true;
    }

    Language Buffer::detectLanguage(const std::string_view path) noexcept
    {
        if (path.ends_with(".cpp") || path.ends_with(".h") || path.ends_with(".hpp") || path.ends_with(".cc"))
        {
            return Language::Cpp;
        }
        if (path.ends_with(".go")) return Language::Go;
        if (path.ends_with(".js")) return Language::JavaScript;
        if (path.ends_with(".ts")) return Language::TypeScript;
        if (path.ends_with(".rs")) return Language::Rust;
        if (path.ends_with(".java")) return Language::Java;
        if (path.ends_with(".cs")) return Language::CSharp;
        if (path.ends_with(".py") || path.ends_with(".pyi")) return Language::Python;
        if (path.ends_with(".md")) return Language::Markdown;
        if (path.ends_with(".c"))
        {
            return Language::C;
        }
        if (path.ends_with(".proto")) return Language::Proto;
        return Language::None;
    }

    bool Buffer::isLineTagged(const uint32_t lineNumber) const noexcept
    {
        return std::binary_search(m_taggedLines.begin(), m_taggedLines.end(), lineNumber);
    }

    void Buffer::setLineTagged(const uint32_t lineNumber, const bool tagged)
    {
        if (lineNumber == 0U) return;

        syncTaggedLinesWithText();

        const auto it{ std::lower_bound(m_taggedLines.begin(), m_taggedLines.end(), lineNumber) };
        if (tagged)
        {
            if (it == m_taggedLines.end() || *it != lineNumber)
            {
                m_taggedLines.insert(it, lineNumber);
            }
        }
        else
        {
            if (it != m_taggedLines.end() && *it == lineNumber)
            {
                m_taggedLines.erase(it);
            }
        }

        m_snapshotText = m_data.toString();
        applyTagBackgrounds();
    }

    void Buffer::syncTaggedLinesWithText()
    {
        const std::string currentText{ m_data.toString() };

        if (m_taggedLines.empty())
        {
            m_snapshotText = currentText;
            return;
        }

        if (m_snapshotText.empty())
        {
            m_snapshotText = currentText;
            applyTagBackgrounds();
            return;
        }

        if (currentText == m_snapshotText)
        {
            return;
        }

        std::vector<size_t> oldStarts;
        std::vector<size_t> newStarts;
        collectLineStarts(m_snapshotText, oldStarts);
        collectLineStarts(currentText, newStarts);

        const size_t oldLen{ m_snapshotText.size() };
        const size_t newLen{ currentText.size() };

        size_t prefixLen{ 0ULL };
        while (prefixLen < oldLen && prefixLen < newLen &&
               m_snapshotText[prefixLen] == currentText[prefixLen])
        {
            ++prefixLen;
        }

        size_t oldSuffixStart{ oldLen };
        size_t newSuffixStart{ newLen };
        while (oldSuffixStart > prefixLen && newSuffixStart > prefixLen &&
               m_snapshotText[oldSuffixStart - 1ULL] == currentText[newSuffixStart - 1ULL])
        {
            --oldSuffixStart;
            --newSuffixStart;
        }

        const bool hasDeletion{ oldSuffixStart > prefixLen };
        const bool hasInsertion{ newSuffixStart > prefixLen };

        const uint32_t firstChangedOldLine{ findLineForOffset(oldStarts, prefixLen) };
        const uint32_t lastChangedOldLine{
            findLineForOffset(oldStarts, hasDeletion ? (oldSuffixStart - 1ULL) : prefixLen)
        };

        size_t deletedNewlines{ 0ULL };
        for (size_t i{ prefixLen }; i < oldSuffixStart; ++i)
        {
            if (m_snapshotText[i] == '\n') ++deletedNewlines;
        }

        size_t insertedNewlines{ 0ULL };
        for (size_t i{ prefixLen }; i < newSuffixStart; ++i)
        {
            if (currentText[i] == '\n') ++insertedNewlines;
        }

        const int64_t lineDelta{
            static_cast<int64_t>(insertedNewlines) - static_cast<int64_t>(deletedNewlines)
        };

        // Determine any full lines that were removed by the deletion
        uint32_t deletedFirstLine{ UINT32_MAX };
        uint32_t deletedLastLine{ 0U };
        if (hasDeletion && deletedNewlines > 0ULL)
        {
            const uint32_t firstStartLine{ findLineForOffset(oldStarts, prefixLen) };
            const size_t firstLineStart{ lineStartOffset(oldStarts, firstStartLine) };
            deletedFirstLine = (prefixLen == firstLineStart) ? firstStartLine : (firstStartLine + 1U);

            const uint32_t lastEndLine{ findLineForOffset(oldStarts, oldSuffixStart - 1ULL) };
            const bool endsAtLineBoundary{
                oldSuffixStart == oldLen ||
                oldSuffixStart == 0ULL ||
                m_snapshotText[oldSuffixStart - 1ULL] == '\n'
            };
            deletedLastLine = endsAtLineBoundary ? lastEndLine : (lastEndLine > 1U ? lastEndLine - 1U : 0U);
        }

        std::vector<uint32_t> updatedLines;
        updatedLines.reserve(m_taggedLines.size());

        for (const uint32_t oldLine : m_taggedLines)
        {
            if (deletedFirstLine <= deletedLastLine &&
                oldLine >= deletedFirstLine &&
                oldLine <= deletedLastLine)
            {
                continue;
            }

            uint32_t mappedLine{ oldLine };
            if (oldLine > lastChangedOldLine)
            {
                const int64_t shifted{ static_cast<int64_t>(oldLine) + lineDelta };
                mappedLine = (shifted > 0) ? static_cast<uint32_t>(shifted) : 1U;
            }
            else if (oldLine == firstChangedOldLine &&
                     hasInsertion &&
                     insertedNewlines > deletedNewlines &&
                     prefixLen == lineStartOffset(oldStarts, oldLine))
            {
                mappedLine = oldLine + static_cast<uint32_t>(insertedNewlines - deletedNewlines);
            }

            updatedLines.push_back(mappedLine);
        }

        std::sort(updatedLines.begin(), updatedLines.end());
        updatedLines.erase(std::unique(updatedLines.begin(), updatedLines.end()), updatedLines.end());

        m_taggedLines = std::move(updatedLines);
        m_snapshotText = currentText;
        applyTagBackgrounds();
    }

    void Buffer::applyTagBackgrounds()
    {
        m_backgroundOffset.clear();
        m_background.clear();

        const size_t totalBytes{ m_data.logicalSize() };
        if (m_taggedLines.empty() || totalBytes == 0ULL) return;

        uint32_t currentLine{ 1U };
        size_t lineStart{ 0ULL };

        for (size_t i{ 0ULL }; i <= totalBytes; ++i)
        {
            if (i == totalBytes || m_data[i] == '\n')
            {
                if (isLineTagged(currentLine))
                {
                    const uint32_t startU32{ static_cast<uint32_t>(lineStart) };
                    const uint32_t endU32{ static_cast<uint32_t>(std::min<size_t>(i + 1U, totalBytes)) };
                    if (m_backgroundOffset.empty() || m_backgroundOffset.back() != startU32)
                    {
                        m_backgroundOffset.push_back(startU32);
                        m_background.push_back(TAG_BACKGROUND);
                    }
                    else
                    {
                        m_background.back() = TAG_BACKGROUND;
                    }

                    if (endU32 < totalBytes)
                    {
                        m_backgroundOffset.push_back(endU32);
                        m_background.push_back(BACKGROUND);
                    }
                }
                ++currentLine;
                lineStart = i + 1ULL;
            }
        }
    }

    uint32_t Buffer::getForeground(uint32_t byteOffset) const
    {
        if (m_foregroundOffset.empty())
        {
            return rogue::FOREGROUND;
        }

        auto it = std::upper_bound(m_foregroundOffset.begin(), m_foregroundOffset.end(), byteOffset);
        if (it == m_foregroundOffset.begin())
        {
            return rogue::FOREGROUND;
        }

        const size_t index{ static_cast<size_t>(std::distance(m_foregroundOffset.begin(), it) - 1) };
        return m_foreground[index];
    }

    uint32_t Buffer::getBackground(uint32_t byteOffset) const
    {
        if (m_backgroundOffset.empty())
        {
            return rogue::BACKGROUND;
        }

        auto it = std::upper_bound(m_backgroundOffset.begin(), m_backgroundOffset.end(), byteOffset);
        if (it == m_backgroundOffset.begin())
        {
            return rogue::BACKGROUND;
        }

        const size_t index{ static_cast<size_t>(std::distance(m_backgroundOffset.begin(), it) - 1) };
        return m_background[index];
    }

    bool Buffer::isBold(uint32_t byteOffset) const
    {
        const uint64_t wordIdx{ byteOffset >> 6ULL };
        if (wordIdx >= m_bold.size()) return false;
        return (m_bold[wordIdx] & (1ULL << (byteOffset & 63U))) != 0ULL;
    }

    bool Buffer::isItalic(uint32_t byteOffset) const
    {
        const uint64_t wordIdx{ byteOffset >> 6ULL };
        if (wordIdx >= m_italic.size()) return false;
        return (m_italic[wordIdx] & (1ULL << (byteOffset & 63U))) != 0ULL;
    }

    bool Buffer::isUnderline(uint32_t byteOffset) const
    {
        const uint64_t wordIdx{ byteOffset >> 6ULL };
        if (wordIdx >= m_underline.size()) return false;
        return (m_underline[wordIdx] & (1ULL << (byteOffset & 63U))) != 0ULL;
    }

    void Buffer::toggleBoldSpan(uint32_t startByte, uint32_t endByte)
    {
        if (startByte >= endByte) return;
        const uint64_t requiredWords{ (endByte + 63ULL) / 64ULL };
        if (m_bold.size() < requiredWords)
        {
            m_bold.resize(requiredWords, 0ULL);
        }

        for (uint32_t i{ startByte }; i < endByte; ++i)
        {
            m_bold[i >> 6ULL] ^= (1ULL << (i & 63U));
        }
    }

    void Buffer::toggleItalicSpan(uint32_t startByte, uint32_t endByte)
    {
        if (startByte >= endByte) return;
        const uint64_t requiredWords{ (endByte + 63ULL) / 64ULL };
        if (m_italic.size() < requiredWords)
        {
            m_italic.resize(requiredWords, 0ULL);
        }

        for (uint32_t i{ startByte }; i < endByte; ++i)
        {
            m_italic[i >> 6ULL] ^= (1ULL << (i & 63U));
        }
    }

    void Buffer::toggleUnderlineSpan(uint32_t startByte, uint32_t endByte)
    {
        if (startByte >= endByte) return;
        const uint64_t requiredWords{ (endByte + 63ULL) / 64ULL };
        if (m_underline.size() < requiredWords)
        {
            m_underline.resize(requiredWords, 0ULL);
        }

        for (uint32_t i{ startByte }; i < endByte; ++i)
        {
            m_underline[i >> 6ULL] ^= (1ULL << (i & 63U));
        }
    }
}
