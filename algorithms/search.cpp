#include "search.h"
#include <algorithm>
#include <cctype>

namespace rogue
{
    std::pair<std::string_view, std::string_view> splitPath(const std::string_view path) noexcept
    {
        const size_t slashPos = path.find_last_of("/\\");
        if (slashPos == std::string_view::npos)
        {
            return { path, std::string_view{} };
        }
        return { path.substr(slashPos + 1ULL), path.substr(0ULL, slashPos + 1ULL) };
    }

    bool caseInsensitiveLess(const std::string_view a, const std::string_view b) noexcept
    {
        return std::lexicographical_compare(
            a.begin(), a.end(), b.begin(), b.end(),
            [](const char c1, const char c2) noexcept {
                return std::tolower(static_cast<unsigned char>(c1)) < 
                       std::tolower(static_cast<unsigned char>(c2));
            }
        );
    }

    static bool fuzzySubsequenceScore(
        const std::string_view pattern,
        const std::string_view text,
        int32_t& outScore) noexcept
    {
        if (pattern.empty())
        {
            outScore = 0;
            return true;
        }

        size_t pIdx = 0ULL;
        size_t tIdx = 0ULL;
        int32_t score = 0;
        int32_t consecutive = 0;

        while (pIdx < pattern.size() && tIdx < text.size())
        {
            const char pc = static_cast<char>(std::tolower(static_cast<unsigned char>(pattern[pIdx])));
            const char tc = static_cast<char>(std::tolower(static_cast<unsigned char>(text[tIdx])));

            if (pc == tc)
            {
                ++consecutive;
                score += 10 + (consecutive * 5);

                if (tIdx == 0ULL || text[tIdx - 1ULL] == '/' || text[tIdx - 1ULL] == '_' ||
                    text[tIdx - 1ULL] == '.' || text[tIdx - 1ULL] == '-' || text[tIdx - 1ULL] == ' ')
                {
                    score += 15;
                }

                if (pattern[pIdx] == text[tIdx])
                {
                    score += 2;
                }

                ++pIdx;
            }
            else
            {
                consecutive = 0;
            }
            ++tIdx;
        }

        if (pIdx == pattern.size())
        {
            score -= static_cast<int32_t>(text.size() - pattern.size());
            outScore = score;
            return true;
        }

        outScore = 0;
        return false;
    }

    static bool rankFileMatch(
        const std::string_view query,
        const std::string_view path,
        int32_t& outScore) noexcept
    {
        size_t start = 0ULL;
        while (start < query.size() && (query[start] == ' ' || query[start] == '\t')) ++start;
        size_t end = query.size();
        while (end > start && (query[end - 1ULL] == ' ' || query[end - 1ULL] == '\t')) --end;

        const std::string_view q = query.substr(start, end - start);
        if (q.empty())
        {
            outScore = 0;
            return true;
        }

        const auto [fn, dir] = splitPath(path);

        const size_t spacePos = q.find(' ');
        if (spacePos != std::string_view::npos)
        {
            const std::string_view fnPart = q.substr(0ULL, spacePos);
            size_t dirStart = spacePos + 1ULL;
            while (dirStart < q.size() && q[dirStart] == ' ') ++dirStart;
            const std::string_view dirPart = q.substr(dirStart);

            int32_t fnScore = 0;
            int32_t dirScore = 0;
            if (fuzzySubsequenceScore(fnPart, fn, fnScore) && fuzzySubsequenceScore(dirPart, dir, dirScore))
            {
                outScore = (fnScore * 10) + dirScore + 2000;
                return true;
            }
        }

        const size_t slashPos = q.find('/');
        if (slashPos != std::string_view::npos)
        {
            const std::string_view p1 = q.substr(0ULL, slashPos);
            const std::string_view p2 = q.substr(slashPos + 1ULL);

            int32_t s1 = 0;
            int32_t s2 = 0;
            if (fuzzySubsequenceScore(p1, fn, s1) && fuzzySubsequenceScore(p2, dir, s2))
            {
                outScore = (s1 * 10) + s2 + 1800;
                return true;
            }
            if (fuzzySubsequenceScore(p1, dir, s1) && fuzzySubsequenceScore(p2, fn, s2))
            {
                outScore = (s2 * 8) + s1 + 1500;
                return true;
            }
        }

        int32_t fnDirectScore = 0;
        if (fuzzySubsequenceScore(q, fn, fnDirectScore))
        {
            outScore = (fnDirectScore * 10) + 1000;
            return true;
        }

        int32_t bestSplitScore = -1;
        for (size_t i = 1ULL; i < q.size(); ++i)
        {
            const std::string_view p1 = q.substr(0ULL, i);
            const std::string_view p2 = q.substr(i);
            int32_t s1 = 0;
            int32_t s2 = 0;
            if (fuzzySubsequenceScore(p1, fn, s1) && fuzzySubsequenceScore(p2, dir, s2))
            {
                const int32_t total = (s1 * 10) + s2 + 800;
                if (total > bestSplitScore)
                {
                    bestSplitScore = total;
                }
            }
        }
        if (bestSplitScore > 0)
        {
            outScore = bestSplitScore;
            return true;
        }

        int32_t dirDirectScore = 0;
        if (fuzzySubsequenceScore(q, dir, dirDirectScore))
        {
            outScore = dirDirectScore + 100;
            return true;
        }

        int32_t fullPathScore = 0;
        if (fuzzySubsequenceScore(q, path, fullPathScore))
        {
            outScore = fullPathScore;
            return true;
        }

        outScore = 0;
        return false;
    }

    std::vector<std::string> getSearchableFiles(const std::string& rootDirectory, const std::string& customIgnore)
    {
        std::vector<std::string> validFiles{};

        auto callback = [](const char* path, void* userData)
        {
            if (!path) return;
            std::string normalized{ path };
            std::replace(normalized.begin(), normalized.end(), '\\', '/');
            while (normalized.starts_with("./"))
            {
                normalized.erase(0ULL, 2ULL);
            }
            if (!normalized.empty())
            {
                auto* vec = static_cast<std::vector<std::string>*>(userData);
                vec->push_back(std::move(normalized));
            }
        };

        const std::string effectiveDir = rootDirectory.empty() ? "." : rootDirectory;
        const char* customIgnorePtr{ customIgnore.empty() ? nullptr : customIgnore.c_str() };
        regexWalkDirectory(effectiveDir.c_str(), customIgnorePtr, callback, &validFiles);
        return validFiles;
    }

    std::vector<SearchResult> ripgrepSearchDirectory(const std::string& rootDirectory, const std::string& query, const std::string& customIgnore)
    {
        std::vector<SearchResult> results{};

        auto callback = [](const char* path, const uint64_t lineNumber, const char* lineText, void* userData) 
        {
            auto* vec = static_cast<std::vector<SearchResult>*>(userData);
            vec->push_back(SearchResult{
                std::string{ path },
                static_cast<size_t>(lineNumber),
                std::string{ lineText }
            });
        };

        const char* customIgnorePtr{ customIgnore.empty() ? nullptr : customIgnore.c_str() };
        regexSearchContents(rootDirectory.c_str(), customIgnorePtr, query.c_str(), callback, &results);
        return results;
    }

    std::vector<SearchResult> fuzzySearchPaths(const std::string& query, const std::vector<std::string>& files)
    {
        std::vector<SearchResult> results;

        if (query.empty())
        {
            std::vector<std::string> sortedFiles = files;
            std::sort(sortedFiles.begin(), sortedFiles.end(), [](const std::string& a, const std::string& b) {
                const auto [fnA, dirA] = splitPath(a);
                const auto [fnB, dirB] = splitPath(b);
                if (fnA != fnB)
                {
                    return caseInsensitiveLess(fnA, fnB);
                }
                return caseInsensitiveLess(dirA, dirB);
            });

            results.reserve(sortedFiles.size());
            for (const auto& f : sortedFiles)
            {
                results.push_back(SearchResult{ f, 0ULL, "" });
            }
            return results;
        }

        struct ScoredMatch
        {
            int32_t score{ 0 };
            std::string path{};
        };

        std::vector<ScoredMatch> matches;
        matches.reserve(files.size());

        for (const auto& path : files)
        {
            int32_t score = 0;
            if (rankFileMatch(query, path, score))
            {
                matches.push_back(ScoredMatch{ score, path });
            }
        }

        std::sort(matches.begin(), matches.end(), [](const ScoredMatch& a, const ScoredMatch& b) {
            if (a.score != b.score)
            {
                return a.score > b.score;
            }
            const auto [fnA, dirA] = splitPath(a.path);
            const auto [fnB, dirB] = splitPath(b.path);
            if (fnA != fnB)
            {
                return caseInsensitiveLess(fnA, fnB);
            }
            return caseInsensitiveLess(dirA, dirB);
        });

        results.reserve(matches.size());
        for (const auto& m : matches)
        {
            results.push_back(SearchResult{ m.path, 0ULL, "" });
        }

        return results;
    }
}
