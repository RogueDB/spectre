#include "search/search.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "fuzzy_match.h"

namespace rogue
{
    extern "C" void onRustWalkPath(const char* path, void* userData)
    {
        if(!path || !userData) return;

        std::string normalized{ path };
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        while(normalized.starts_with("./"))
        {
            normalized.erase(0ULL, 2ULL);
        }

        if(!normalized.empty())
        {
            auto* vec{ static_cast<std::vector<std::string>*>(userData) };
            vec->push_back(std::move(normalized));
        }
    }

    extern "C" void onRustContentMatch(
        const char* path,
        const uint64_t lineNumber,
        const char* lineText,
        void* userData)
    {
        if(!path || !lineText || !userData) return;

        auto* vec{ static_cast<std::vector<SearchResult>*>(userData) };
        vec->push_back(SearchResult{ .m_filePath = std::string{ path }, .m_lineNumber = static_cast<size_t>(lineNumber), .m_matchPreview = std::string{ lineText } });
    }

    std::pair<std::string_view, std::string_view> splitSearchPath(const std::string_view path) noexcept
    {
        const size_t slashPos{ path.find_last_of("/\\") };
        if(slashPos == std::string_view::npos)
        {
            return { path, std::string_view{} };
        }

        return { path.substr(slashPos + 1ULL), path.substr(0ULL, slashPos + 1ULL) };
    }

    bool caseInsensitivePathLess(const std::string_view a, const std::string_view b) noexcept
    {
        const size_t minLen{ std::min(a.size(), b.size()) };
        for(size_t i{ 0ULL }; i < minLen; ++i)
        {
            const int ca{ std::tolower(static_cast<unsigned char>(a[i])) };
            const int cb{ std::tolower(static_cast<unsigned char>(b[i])) };
            if(ca != cb) return ca < cb;
        }
        return a.size() < b.size();
    }

    bool fuzzySubsequenceScore(const std::string_view pattern, const std::string_view text, int32_t& outScore) noexcept
    {
        if(pattern.empty())
        {
            outScore = 0;
            return true;
        }

        size_t pIdx{ 0ULL };
        int32_t score{ 0 };
        int32_t consecutive{ 0 };

        for(size_t tIdx{ 0ULL }; tIdx < text.size() && pIdx < pattern.size(); ++tIdx)
        {
            const int pc{ std::tolower(static_cast<unsigned char>(pattern[pIdx])) };
            const int tc{ std::tolower(static_cast<unsigned char>(text[tIdx])) };

            if(pc == tc)
            {
                ++consecutive;
                score += 10 + (consecutive * 5);

                if(tIdx == 0ULL
                    || text[tIdx - 1ULL] == '/'
                    || text[tIdx - 1ULL] == '\\'
                    || text[tIdx - 1ULL] == '_'
                    || text[tIdx - 1ULL] == '.'
                    || text[tIdx - 1ULL] == '-'
                    || text[tIdx - 1ULL] == ' ')
                {
                    score += 15;
                }

                if(pattern[pIdx] == text[tIdx])
                {
                    score += 2;
                }

                ++pIdx;
            }
            else
            {
                consecutive = 0;
            }
        }

        if(pIdx == pattern.size())
        {
            outScore = score - static_cast<int32_t>(text.size() - pattern.size());
            return true;
        }

        outScore = 0;
        return false;
    }

    bool rankFileCandidate(
        const std::string_view query,
        const std::string_view path,
        ScoredFileCandidate& outCandidate) noexcept
    {
        const auto [fn, dir]{ splitSearchPath(path) };
        outCandidate.m_fullPath = path;
        outCandidate.m_filename = fn;
        outCandidate.m_directory = dir;

        outCandidate.m_score = 0;

        size_t start{ 0ULL };
        while(start < query.size() && (query[start] == ' ' || query[start] == '\t')) ++start;
        size_t end{ query.size() };
        while(end > start && (query[end - 1ULL] == ' ' || query[end - 1ULL] == '\t')) --end;

        const std::string_view q{ query.substr(start, end - start) };
        if(q.empty()) return true;

        int32_t s0{ 0 };
        int32_t s1{ 0 };

        // 1. Space-separated "filePart dirPart"
        if(const size_t spacePos{ q.find_first_of(" \t") }; spacePos != std::string_view::npos)
        {
            size_t dirStart{ spacePos + 1ULL };
            while(dirStart < q.size() && (q[dirStart] == ' ' || q[dirStart] == '\t')) ++dirStart;
            if(fuzzySubsequenceScore(
                q.substr(0ULL, spacePos),
                fn,
                s0) && fuzzySubsequenceScore(
                q.substr(dirStart),
                dir,
                s1))
            {
                outCandidate.m_score = (s0 * 10) + s1 + 2000;
                return true;
            }
        }

        // 2. Slash-separated probes
        if(const size_t slashPos{ q.find('/') }; slashPos != std::string_view::npos)
        {
            const std::string_view p1{ q.substr(0ULL, slashPos) };
            const std::string_view p2{ q.substr(slashPos + 1ULL) };
            if(fuzzySubsequenceScore(p1, fn, s0) && fuzzySubsequenceScore(p2, dir, s1))
            {
                outCandidate.m_score = (s0 * 10) + s1 + 1800;
                return true;
            }

            if(fuzzySubsequenceScore(p1, dir, s0) && fuzzySubsequenceScore(p2, fn, s1))
            {
                outCandidate.m_score = s0 + (s1 * 8) + 1500;
                return true;
            }
        }

        // 3. Direct filename match
        if(fuzzySubsequenceScore(q, fn, s0))
        {
            outCandidate.m_score = (s0 * 10) + 1000;
            return true;
        }

        // 4. Best filename + directory split across query positions (zero heap allocation)
        bool anySplitHit{ false };
        int32_t bestSplitScore{ -1 };
        for(size_t i{ 1ULL }; i < q.size(); ++i)
        {
            if(fuzzySubsequenceScore(q.substr(0ULL, i), fn, s0) && fuzzySubsequenceScore(q.substr(i), dir, s1))
            {
                const int32_t total{ (s0 * 10) + s1 + 800 };
                if(!anySplitHit || total > bestSplitScore)
                {
                    anySplitHit = true;
                    bestSplitScore = total;
                }
            }
        }
        if(anySplitHit)
        {
            outCandidate.m_score = bestSplitScore;
            return true;
        }

        // 5. Directory-only or full-path subsequence fallback
        if(fuzzySubsequenceScore(q, dir, s0))
        {
            outCandidate.m_score = s0 + 100;
            return true;
        }

        if(fuzzySubsequenceScore(q, path, s0))
        {
            outCandidate.m_score = s0;
            return true;
        }

        return false;
    }

    bool compareScoredFileCandidateBetter(const ScoredFileCandidate& a, const ScoredFileCandidate& b) noexcept
    {
        if(a.m_score != b.m_score) return a.m_score > b.m_score;

        const std::array<std::string_view, 2> aParts{ a.m_filename, a.m_directory };
        const std::array<std::string_view, 2> bParts{ b.m_filename, b.m_directory };

        for(size_t p{ 0ULL }; p < 2ULL; ++p)
        {
            if(aParts[p] == bParts[p]) continue;

            const size_t minLen{ std::min(aParts[p].size(), bParts[p].size()) };
            for(size_t i{ 0ULL }; i < minLen; ++i)
            {
                const int ca{ std::tolower(static_cast<unsigned char>(aParts[p][i])) };
                const int cb{ std::tolower(static_cast<unsigned char>(bParts[p][i])) };
                if(ca != cb) return ca < cb;
            }
            if(aParts[p].size() != bParts[p].size())
            {
                return aParts[p].size() < bParts[p].size();
            }
        }
        return a.m_fullPath < b.m_fullPath;
    }

    bool compareReplaceMatchPtrDescending(const ReplaceMatchItem* a, const ReplaceMatchItem* b) noexcept
    {
        return a->m_byteOffset > b->m_byteOffset;
    }

    bool compareFilePatchOffsetDesc(const FileReplacementPatch& a, const FileReplacementPatch& b) noexcept
    {
        return a.m_byteOffset > b.m_byteOffset;
    }

    std::vector<std::string> getSearchableFiles(const std::string& rootDirectory, const std::string& customIgnore)
    {
        std::vector<std::string> validFiles{};
        const std::string effectiveDir{ rootDirectory.empty() ? "." : rootDirectory };
        const char* ignorePtr{ customIgnore.empty() ? nullptr : customIgnore.c_str() };
        regexWalkDirectory(effectiveDir.c_str(), ignorePtr, &onRustWalkPath, &validFiles);

        return validFiles;
    }

    std::vector<SearchResult> ripgrepSearchDirectory(
        const std::string& rootDirectory,
        const std::string& query,
        const std::string& customIgnore)
    {
        std::vector<SearchResult> results{};
        if(query.empty()) return results;

        const std::string effectiveDir{ rootDirectory.empty() ? "." : rootDirectory };
        const char* ignorePtr{ customIgnore.empty() ? nullptr : customIgnore.c_str() };
        regexSearchContents(effectiveDir.c_str(), ignorePtr, query.c_str(), &onRustContentMatch, &results);
        return results;
    }

    std::vector<SearchResult> fuzzySearchPaths(const std::string_view query, const std::span<const std::string> files)
    {
        std::vector<ScoredFileCandidate> matches{};
        matches.reserve(files.size());

        for(const std::string& path : files)
        {
            ScoredFileCandidate cand{};
            if(rankFileCandidate(query, path, cand))
            {
                matches.push_back(cand);
            }
        }

        std::sort(matches.begin(), matches.end(), &compareScoredFileCandidateBetter);

        std::vector<SearchResult> results{};
        results.reserve(matches.size());
        for(const ScoredFileCandidate& m : matches)
        {
            results.push_back(SearchResult{ std::string{ m.m_fullPath }, 0ULL, {} });
        }

        return results;
    }

    ReplacePreviewOutput buildLiveReplacePreview(
        const std::string_view baseFileText,
        const std::span<const ReplaceMatchItem> allMatches,
        const size_t selectedMatchIndex,
        const std::string_view replacementText)
    {
        ReplacePreviewOutput out{};
        out.m_previewText.assign(baseFileText.data(), baseFileText.size());
        if(selectedMatchIndex >= allMatches.size()) return out;

        const ReplaceMatchItem& selected{ allMatches[selectedMatchIndex] };
        std::vector<const ReplaceMatchItem*> activeForFile{};
        activeForFile.reserve(allMatches.size());

        for(size_t idx{ 0ULL }; idx < allMatches.size(); ++idx)
        {
            const ReplaceMatchItem& item{ allMatches[idx] };
            if(item.m_targetPath != selected.m_targetPath) continue;

            if(!item.m_enabled && idx != selectedMatchIndex) continue;

            activeForFile.push_back(&item);
        }

        std::sort(activeForFile.begin(), activeForFile.end(), &compareReplaceMatchPtrDescending);

        const size_t baseSize{ baseFileText.size() };
        size_t lowestReplacedStart{ std::string::npos };
        int64_t deltaBeforeSelected{ 0LL };

        for(const ReplaceMatchItem* item : activeForFile)
        {
            if(item->m_byteOffset > baseSize) continue;

            const size_t len{ std::min(item->m_matchLength, baseSize - item->m_byteOffset) };

            if(lowestReplacedStart != std::string::npos && (item->m_byteOffset + len) > lowestReplacedStart)
            {
                continue;
            }

            out.m_previewText.replace(item->m_byteOffset, len, replacementText);
            lowestReplacedStart = item->m_byteOffset;

            if(item->m_byteOffset < selected.m_byteOffset)
            {
                deltaBeforeSelected += static_cast<int64_t>(replacementText.size()) -
                                       static_cast<int64_t>(len);
            }
        }

        const int64_t shiftedRaw{ static_cast<int64_t>(selected.m_byteOffset) + deltaBeforeSelected };
        const size_t shiftedOffset{
            std::min(shiftedRaw > 0L ? static_cast<size_t>(shiftedRaw) : 0UL, out.m_previewText.size())
        };

        size_t line{ 1ULL };
        for(size_t i{ 0ULL }; i < shiftedOffset; ++i)
        {
            if(out.m_previewText[i] == '\n') ++line;
        }

        out.m_shiftedTargetLine = line;
        return out;
    }

    std::string applyFileReplacementPatches(
        const std::string_view baseFileText,
        const std::span<const FileReplacementPatch> patchesForFile,
        const std::string_view replacementText)
    {
        std::string text{ baseFileText };
        if(patchesForFile.empty()) return text;

        std::vector<FileReplacementPatch> sorted{ patchesForFile.begin(), patchesForFile.end() };
        std::sort(sorted.begin(), sorted.end(), &compareFilePatchOffsetDesc);

        const size_t baseSize{ baseFileText.size() };
        size_t lowestReplacedStart{ std::string::npos };
        for(const FileReplacementPatch& p : sorted)
        {
            if(p.m_byteOffset > baseSize) continue;

            const size_t len{ std::min(p.m_matchLength, baseSize - p.m_byteOffset) };
            if(lowestReplacedStart != std::string::npos && (p.m_byteOffset + len) > lowestReplacedStart)
            {
                continue;
            }

            text.replace(p.m_byteOffset, len, replacementText);
            lowestReplacedStart = p.m_byteOffset;
        }
        return text;
    }
    
    std::string buildFuzzyGrepRegex(const std::string_view query)
    {
        const std::string_view trimmed{ trimHorizontalWhitespace(query) };
        if(trimmed.empty()) return {};

        // Pick the longest whitespace-delimited token as the Rust pre-filter
        // so multi-word queries match regardless of word order.
        std::string_view bestToken{};
        size_t pos{ 0ULL };
        while(pos < trimmed.size())
        {
            while(pos < trimmed.size() && (trimmed[pos] == ' ' || trimmed[pos] == '\t')) ++pos;
            if(pos >= trimmed.size()) break;

            size_t endTok{ pos };
            while(endTok < trimmed.size() && trimmed[endTok] != ' ' && trimmed[endTok] != '\t') ++endTok;

            const std::string_view tok{ trimmed.substr(pos, endTok - pos) };
            if(tok.size() > bestToken.size())
            {
                bestToken = tok;
            }

            pos = endTok;
        }

        if(bestToken.empty()) return {};

        std::string pattern{};
        pattern.reserve(bestToken.size() * 4ULL);

        for(size_t i{ 0ULL }; i < bestToken.size(); ++i)
        {
            if(i > 0ULL)
            {
                pattern += ".*";
            }

            const char ch{ bestToken[i] };
            switch(ch)
            {
            case '?':
            case ']':
            case '$':
                    pattern.push_back('\\');
                    break;

            default:
                    break;
            }

            pattern.push_back(ch);
        }

        return pattern;
    }
}