#include "menus/menu_common.h"

#include <algorithm>
#include <utility>

namespace rogue
{
    std::string extractFirstLinePreview(const Buffer& buf, const size_t maxBytes)
    {
        std::string preview;
        const auto& data = buf.m_data;
        const size_t totalBytes{ data.logicalSize() };
        if (totalBytes == 0ULL) return preview;

        size_t byteIdx{ 0ULL };
        while (byteIdx < totalBytes && preview.size() < maxBytes)
        {
            size_t nextIdx{ byteIdx };
            const char32_t cp{ data.codepointAt(byteIdx, &nextIdx) };
            if (cp == U'\n') break;

            const size_t cpBytes{ (nextIdx > byteIdx) ? (nextIdx - byteIdx) : 1ULL };
            if (preview.size() + cpBytes > maxBytes) break;

            if (cp >= 0x20U && cp != 0x7FU)
            {
                for (size_t b{ byteIdx }; b < byteIdx + cpBytes; ++b)
                {
                    preview.push_back(data[b]);
                }
            }
            else if (cp == U'\t')
            {
                preview.push_back(' ');
            }

            byteIdx += cpBytes;
        }
        return preview;
    }

    void collectBufferMatches(
        const Buffer& buf,
        const std::string_view trimmedQuery,
        const std::string_view filePath,
        std::vector<ScoredContentMatch>& outMatches)
    {
        const size_t totalBytes{ buf.m_data.logicalSize() };
        if (totalBytes == 0ULL) return;

        const std::string resolvedPath{
            filePath.empty()
                ? (buf.m_filePath.empty() ? "[No Name]" : buf.m_filePath)
                : std::string(filePath)
        };

        size_t lineNum{ 1ULL };
        std::string lineText;
        lineText.reserve(128ULL);

        auto evaluateLine = [&](const size_t currentLine, const std::string& text) {
            int32_t lineScore{ 0 };
            if (matchQueryAgainstLine(trimmedQuery, text, lineScore))
            {
                const size_t firstNonBlank{ text.find_first_not_of(" \t\r\n") };
                std::string previewText{ (firstNonBlank != std::string::npos) ? text.substr(firstNonBlank) : text };
                outMatches.push_back(ScoredContentMatch{
                    lineScore,
                    SearchResult{ resolvedPath, currentLine, std::move(previewText) }
                });
            }
        };

        auto scanSpan = [&](const std::string_view span) {
            size_t lineStart{ 0ULL };
            for (size_t i{ 0ULL }; i < span.size(); ++i)
            {
                if (span[i] == '\n')
                {
                    size_t lineEnd{ i };
                    if (lineEnd > lineStart && span[lineEnd - 1ULL] == '\r')
                    {
                        --lineEnd;
                    }
                    lineText.append(span.data() + lineStart, lineEnd - lineStart);
                    evaluateLine(lineNum, lineText);
                    ++lineNum;
                    lineText.clear();
                    lineStart = i + 1ULL;
                }
            }
            if (span.size() > lineStart)
            {
                size_t tailEnd{ span.size() };
                if (span[tailEnd - 1ULL] == '\r')
                {
                    --tailEnd;
                }
                lineText.append(span.data() + lineStart, tailEnd - lineStart);
            }
        };

        scanSpan(buf.m_data.prefix());
        scanSpan(buf.m_data.suffix());

        if (!lineText.empty())
        {
            evaluateLine(lineNum, lineText);
        }
    }

    std::vector<SearchResult> searchBufferContent(
        const Buffer& buffer,
        const std::string_view query,
        const std::string_view filePath)
    {
        if (!filePath.empty())
        {
            const std::string_view trimmedQuery{ trimWhitespace(query) };
            if (trimmedQuery.empty())
            {
                if (!query.empty())
                {
                    return {};
                }
                return { SearchResult{ std::string(filePath), 1ULL, extractFirstLinePreview(buffer) } };
            }

            std::vector<ScoredContentMatch> scoredMatches;
            collectBufferMatches(buffer, trimmedQuery, filePath, scoredMatches);
            std::sort(scoredMatches.begin(), scoredMatches.end(), [](const ScoredContentMatch& a, const ScoredContentMatch& b) {
                if (a.score != b.score) return a.score > b.score;
                return a.match.m_lineNumber < b.match.m_lineNumber;
            });

            std::vector<SearchResult> results;
            results.reserve(scoredMatches.size());
            for (auto& sm : scoredMatches)
            {
                results.push_back(std::move(sm.match));
            }
            return results;
        }

        const std::vector<Buffer*> singleBufferList{ const_cast<Buffer*>(&buffer) };
        return searchBuffersContent(singleBufferList, query);
    }

    std::vector<SearchResult> searchBuffersContent(
        const std::vector<Buffer*>& buffers,
        const std::string_view query)
    {
        const std::string_view trimmedQuery{ trimWhitespace(query) };

        if (trimmedQuery.empty())
        {
            if (!query.empty())
            {
                return {};
            }

            std::vector<SearchResult> initialList;
            initialList.reserve(buffers.size());

            for (const Buffer* buf : buffers)
            {
                if (!buf) continue;
                const std::string filePath{ buf->m_filePath.empty() ? "[No Name]" : buf->m_filePath };
                initialList.push_back(SearchResult{ filePath, 1ULL, extractFirstLinePreview(*buf) });
            }
            return initialList;
        }

        std::vector<ScoredContentMatch> scoredMatches;
        for (const Buffer* buf : buffers)
        {
            if (buf)
            {
                collectBufferMatches(*buf, trimmedQuery, buf->m_filePath, scoredMatches);
            }
        }

        std::sort(scoredMatches.begin(), scoredMatches.end(), [](const ScoredContentMatch& a, const ScoredContentMatch& b) {
            if (a.score != b.score) return a.score > b.score;
            if (a.match.m_filePath != b.match.m_filePath) return a.match.m_filePath < b.match.m_filePath;
            return a.match.m_lineNumber < b.match.m_lineNumber;
        });

        std::vector<SearchResult> results;
        results.reserve(scoredMatches.size());
        for (auto& sm : scoredMatches)
        {
            results.push_back(std::move(sm.match));
        }

        return results;
    }
}
