#include "document/buffer.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>

#include "document/appearance.h"

namespace rogue
{
    Language detectLanguageFromPath(const std::string_view path) noexcept
    {
        const size_t slashPos{ path.find_last_of("/\\") };
        const std::string_view base{ (slashPos == std::string_view::npos) ? path : path.substr(slashPos + 1ULL) };
        const size_t dotPos{ base.rfind('.') };
        if(dotPos == std::string_view::npos || dotPos == 0ULL)
        {
            return Language::None;
        }

        const std::string_view rawExt{ base.substr(dotPos) };
        if(rawExt.size() > 16ULL)
        {
            return Language::None;
        }

        std::array<char, 16> lowerBuf{};
        for(size_t i{ 0ULL }; i < rawExt.size(); ++i)
        {
            const char ch{ rawExt[i] };
            lowerBuf[i] = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
        }

        const std::string_view ext{ lowerBuf.data(), rawExt.size() };

        if(ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".cc") return Language::Cpp;

        if(ext == ".c") return Language::C;

        if(ext == ".go") return Language::Go;

        if(ext == ".js") return Language::JavaScript;

        if(ext == ".ts") return Language::TypeScript;

        if(ext == ".rs") return Language::Rust;

        if(ext == ".java") return Language::Java;

        if(ext == ".cs") return Language::CSharp;

        if(ext == ".py" || ext == ".pyi") return Language::Python;

        if(ext == ".proto") return Language::Proto;

        if(ext == ".md") return Language::Markdown;

        return Language::None;
    }

    std::string computeBufferDisplayName(const std::string_view rawPath)
    {
        if(rawPath.empty()) return "[No Name]";

        std::string slashNormalized{ rawPath };
        std::replace(slashNormalized.begin(), slashNormalized.end(), '\\', '/');

        const std::filesystem::path fullPath{ slashNormalized };
        std::string normalized{ fullPath.lexically_normal().generic_string() };
        while(normalized.starts_with("./"))
        {
            normalized.erase(0ULL, 2ULL);
        }

        if(!fullPath.is_relative())
        {
            std::error_code ec{};
            const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
            if(!ec)
            {
                const std::filesystem::path rel{ std::filesystem::relative(fullPath, cwd, ec) };
                if(!ec && !rel.empty() && !rel.generic_string().starts_with(".."))
                {
                    normalized = rel.generic_string();
                }
            }
        }

        while(normalized.size() > 1ULL && normalized.back() == '/')
        {
            normalized.pop_back();
        }

        if(normalized.empty()) return "[No Name]";

        if(normalized == "/") return "/";

        const size_t slashPos{ normalized.rfind('/') };
        if(slashPos == std::string::npos)
        {
            return normalized;
        }

        const std::string_view fileName{ std::string_view{ normalized }.substr(slashPos + 1ULL) };
        const std::string_view dirPath{
            (slashPos == 0ULL) ? std::string_view{ "/" } : std::string_view{ normalized }.substr(0ULL, slashPos)
        };

        std::string display{};
        display.reserve(fileName.size() + dirPath.size() + 3ULL);
        display.append(fileName);
        display.append(" (");

        display.append(dirPath);
        display.push_back(')');
        return display;
    }

    uint32_t countNewlinesInSpan(const std::string_view text) noexcept
    {
        uint32_t count{ 0U };
        for(const char ch : text)
        {
            if(ch == '\n') ++count;
        }

        return count;
    }

    void toggleStyleBitRange(std::vector<uint64_t>& words, const uint32_t startByte, const uint32_t endByte)
    {
        if(startByte >= endByte) return;

        const size_t requiredWords{ (static_cast<size_t>(endByte) + 63ULL) / 64ULL };
        if(words.size() < requiredWords)
        {
            words.resize(requiredWords, 0ULL);
        }

        for(uint32_t i{ startByte }; i < endByte; ++i)
        {
            words[static_cast<size_t>(i) >> 6ULL] ^= (1ULL << (i & 63U));
        }
    }

    void Buffer::clear() noexcept
    {
        m_data.clear();
        m_taggedLines.clear();
        m_pendingDeltas.clear();
        clearStyles();

        m_modified = false;
        m_isColdEvicted = false;
        ++m_revision;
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

    void Buffer::bumpRevision(const bool setModified) noexcept
    {
        if(setModified && !m_isTerminal)
        {
            m_modified = true;
        }

        ++m_revision;
    }

    void Buffer::replaceText(const std::string_view newText, const bool setModified)
    {
        m_isColdEvicted = false;
        m_data.clear();
        if(!newText.empty())
        {
            m_data.insert(newText);
        }

        m_data.moveCursor(0ULL);
        m_savedCursorOffset = std::min(m_savedCursorOffset, m_data.logicalSize());
        m_pendingDeltas.clear();
        clearStyles();

        m_modified = setModified && !m_isTerminal;
        ++m_revision;
    }

    void Buffer::evictColdPayload() noexcept
    {
        m_data.releaseAllocation();
        m_pendingDeltas.clear();
        m_foregroundOffset.shrink_to_fit();
        m_foreground.shrink_to_fit();

        m_backgroundOffset.shrink_to_fit();

        m_background.shrink_to_fit();
        m_bold.clear();
        m_italic.clear();
        m_underline.clear();

        m_isColdEvicted = true;
    }

    void Buffer::hydrateColdPayload(const std::string_view diskOrJournalText)
    {
        m_isColdEvicted = false;
        m_data.clear();
        if(!diskOrJournalText.empty())
        {
            m_data.insert(diskOrJournalText);
        }

        m_savedCursorOffset = std::min(m_savedCursorOffset, m_data.logicalSize());
        m_data.moveCursor(m_savedCursorOffset);
        applyTagBackgrounds();
    }

    void Buffer::setFilePath(const std::string_view path)
    {
        m_filePath.assign(path.data(), path.size());
        m_displayName = computeBufferDisplayName(path);
        m_language = detectLanguageFromPath(path);
    }

    void Buffer::setTerminalName(const std::string_view name)
    {
        size_t start{ 0ULL };
        while(start < name.size() && (name[start] == ' ' || name[start] == '\t' || name[start] == '\r' || name[start] == '\n'))
        {
            ++start;
        }

        size_t end{ name.size() };

        while(end > start && (name[end - 1ULL] == ' ' || name[end - 1ULL] == '\t' || name[end - 1ULL] == '\r' || name[end - 1ULL] == '\n'))
        {
            --end;
        }

        const std::string_view trimmed{ name.substr(start, end - start) };
        m_isTerminal = true;
        m_terminalName = trimmed.empty() ? std::string{ "terminal" } : std::string{ trimmed };
        m_filePath = "[Term: " + m_terminalName + "]";

        m_displayName = m_filePath;
        m_language = Language::None;
        m_modified = false;
    }

    void Buffer::recordEdit(
        const size_t beginByte,
        const size_t oldByteLen,
        const size_t newByteLen,
        const uint32_t editLineOneBased,
        const bool editAtLineStart,
        const uint32_t deletedNewlines,
        const uint32_t insertedNewlines)
    {
        if(oldByteLen == 0ULL && newByteLen == 0ULL) return;

        bumpRevision(true);
        m_pendingDeltas.push_back(BufferEditDelta{ .m_bufferId = m_id, .m_revision = m_revision, .m_begin = beginByte, .m_oldLen = oldByteLen, .m_newLen = newByteLen });

        if(!m_taggedLines.empty() && (deletedNewlines > 0U || insertedNewlines > 0U))
        {
            shiftTaggedLines(editLineOneBased, editAtLineStart, deletedNewlines, insertedNewlines);
        }
    }

    void Buffer::shiftTaggedLines(
        const uint32_t editLineOneBased,
        const bool editAtLineStart,
        const uint32_t deletedNewlines,
        const uint32_t insertedNewlines)
    {
        if(m_taggedLines.empty()) return;

        const int64_t netDelta{
            static_cast<int64_t>(insertedNewlines) - static_cast<int64_t>(deletedNewlines)
        };
        const uint32_t lastTouchedOldLine{ editLineOneBased + deletedNewlines };

        const uint32_t removedFirst{ editAtLineStart ? editLineOneBased : (editLineOneBased + 1U) };
        const uint32_t removedLast{ (deletedNewlines > 0U) ? lastTouchedOldLine : 0U };

        size_t writeIdx{ 0ULL };
        for(size_t readIdx{ 0ULL }; readIdx < m_taggedLines.size(); ++readIdx)
        {
            const uint32_t line{ m_taggedLines[readIdx] };
            if(deletedNewlines > 0U && removedFirst <= removedLast && line >= removedFirst && line <= removedLast)
            {
                continue;
            }

            uint32_t mapped{ line };
            if(line > lastTouchedOldLine)
            {
                const int64_t shifted{ static_cast<int64_t>(line) + netDelta };
                mapped = (shifted > 1LL) ? static_cast<uint32_t>(shifted) : 1U;
            }
            else if(line == editLineOneBased && editAtLineStart && insertedNewlines > deletedNewlines)
            {
                mapped = line + (insertedNewlines - deletedNewlines);
            }

            if(writeIdx == 0ULL || m_taggedLines[writeIdx - 1ULL] != mapped)
            {
                m_taggedLines[writeIdx++] = mapped;
            }
        }
        m_taggedLines.resize(writeIdx);

        applyTagBackgrounds();
    }

    uint32_t Buffer::lineNumberAtOffset(const size_t byteOffset) const noexcept
    {
        const size_t clamped{ std::min(byteOffset, m_data.logicalSize()) };
        uint32_t line{ 1U };
        for(size_t i{ 0ULL }; i < clamped; ++i)
        {
            if(m_data[i] == '\n') ++line;
        }

        return line;
    }

    bool Buffer::isLineTagged(const uint32_t lineNumber) const noexcept
    {
        return std::binary_search(m_taggedLines.begin(), m_taggedLines.end(), lineNumber);
    }

    void Buffer::setLineTagged(const uint32_t lineNumber, const bool tagged)
    {
        if(lineNumber == 0U) return;

        const auto it{ std::lower_bound(m_taggedLines.begin(), m_taggedLines.end(), lineNumber) };
        if(tagged)
        {
            if(it == m_taggedLines.end() || *it != lineNumber)
            {
                m_taggedLines.insert(it, lineNumber);
            }
        }
        else if(it != m_taggedLines.end() && *it == lineNumber)
        {
            m_taggedLines.erase(it);
        }

        applyTagBackgrounds();
    }

    void Buffer::applyTagBackgrounds()
    {
        m_backgroundOffset.clear();
        m_background.clear();

        const size_t totalBytes{ m_data.logicalSize() };
        if(m_taggedLines.empty() || totalBytes == 0ULL) return;

        uint32_t currentLine{ 1U };
        size_t lineStart{ 0ULL };

        for(size_t i{ 0ULL }; i <= totalBytes; ++i)
        {
            if(i == totalBytes || m_data[i] == '\n')
            {
                if(isLineTagged(currentLine))
                {
                    const uint32_t startU32{ static_cast<uint32_t>(lineStart) };
                    const uint32_t endU32{ static_cast<uint32_t>(std::min<size_t>(i + 1ULL, totalBytes)) };
                    if(m_backgroundOffset.empty() || m_backgroundOffset.back() != startU32)
                    {
                        m_backgroundOffset.push_back(startU32);
                        m_background.push_back(TAG_BACKGROUND);
                    }
                    else
                    {
                        m_background.back() = TAG_BACKGROUND;
                    }

                    if(endU32 < totalBytes)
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

    uint32_t Buffer::getForeground(const uint32_t byteOffset) const noexcept
    {
        if(m_foregroundOffset.empty()) return FOREGROUND;

        const auto it{ std::upper_bound(m_foregroundOffset.begin(), m_foregroundOffset.end(), byteOffset) };
        if(it == m_foregroundOffset.begin()) return FOREGROUND;

        return m_foreground[static_cast<size_t>(std::distance(m_foregroundOffset.begin(), it) - 1)];
    }

    uint32_t Buffer::getBackground(const uint32_t byteOffset) const noexcept
    {
        if(m_backgroundOffset.empty()) return BACKGROUND;

        const auto it{ std::upper_bound(m_backgroundOffset.begin(), m_backgroundOffset.end(), byteOffset) };
        if(it == m_backgroundOffset.begin()) return BACKGROUND;

        return m_background[static_cast<size_t>(std::distance(m_backgroundOffset.begin(), it) - 1)];
    }

    bool Buffer::isBold(const uint32_t byteOffset) const noexcept
    {
        const size_t wordIdx{ static_cast<size_t>(byteOffset) >> 6ULL };
        return (wordIdx < m_bold.size()) && ((m_bold[wordIdx] & (1ULL << (byteOffset & 63U))) != 0ULL);
    }

    bool Buffer::isItalic(const uint32_t byteOffset) const noexcept
    {
        const size_t wordIdx{ static_cast<size_t>(byteOffset) >> 6ULL };
        return (wordIdx < m_italic.size()) && ((m_italic[wordIdx] & (1ULL << (byteOffset & 63U))) != 0ULL);
    }

    bool Buffer::isUnderline(const uint32_t byteOffset) const noexcept
    {
        const size_t wordIdx{ static_cast<size_t>(byteOffset) >> 6ULL };
        return (wordIdx < m_underline.size()) && ((m_underline[wordIdx] & (1ULL << (byteOffset & 63U))) != 0ULL);
    }

    void Buffer::toggleBoldSpan(const uint32_t startByte, const uint32_t endByte)
    {
        toggleStyleBitRange(m_bold, startByte, endByte);
    }

    void Buffer::toggleItalicSpan(const uint32_t startByte, const uint32_t endByte)
    {
        toggleStyleBitRange(m_italic, startByte, endByte);
    }

    void Buffer::toggleUnderlineSpan(const uint32_t startByte, const uint32_t endByte)
    {
        toggleStyleBitRange(m_underline, startByte, endByte);
    }
}