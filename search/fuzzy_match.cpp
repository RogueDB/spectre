#include "search/fuzzy_match.h"

#include <algorithm>
#include <cctype>

namespace rogue
{
    namespace
    {
        [[nodiscard]] bool isTokenCharBoundary(
            const std::string_view text,
            const size_t tokStart,
            const size_t pos) noexcept
        {
            if(pos <= tokStart) return true;

            const unsigned char prevU{ static_cast<unsigned char>(text[pos - 1ULL]) };
            const unsigned char curU{ static_cast<unsigned char>(text[pos]) };
            return prevU == '_' ||
                   std::isalnum(prevU) == 0 ||
                   (std::islower(prevU) != 0 && std::isupper(curU) != 0);
        }

        [[nodiscard]] bool isHorizontalWs(const char ch) noexcept
        {
            return ch == ' ' || ch == '\t';
        }
    }

    std::string_view trimHorizontalWhitespace(const std::string_view sv) noexcept
    {
        size_t start{ 0ULL };
        while(start < sv.size() && isHorizontalWs(sv[start]))
        {
            ++start;
        }

        size_t end{ sv.size() };
        while(end > start && isHorizontalWs(sv[end - 1ULL]))
        {
            --end;
        }

        return sv.substr(start, end - start);
    }

    bool equalsIgnoreCaseAt(
        const std::string_view text,
        const size_t pos,
        const std::string_view pattern,
        bool& outExactCase) noexcept
    {
        if(pos > text.size() || pattern.size() > (text.size() - pos))
        {
            outExactCase = false;
            return false;
        }

        bool exactCase{ true };
        for(size_t i{ 0ULL }; i < pattern.size(); ++i)
        {
            const char tc{ text[pos + i] };
            const char pc{ pattern[i] };
            if(tc != pc)
            {
                if(std::tolower(static_cast<unsigned char>(tc)) != std::tolower(static_cast<unsigned char>(pc)))
                {
                    outExactCase = false;
                    return false;
                }

                exactCase = false;
            }
        }
        outExactCase = exactCase;

        return true;
    }

    bool scoreBestSubstringMatch(
        const std::string_view pattern,
        const std::string_view text,
        int32_t& outScore,
        size_t& outBestPos) noexcept
    {
        if(pattern.empty() || pattern.size() > text.size())
        {
            outScore = 0;
            outBestPos = std::string_view::npos;
            return false;
        }

        size_t contentStart{ 0ULL };
        while(contentStart < text.size() && isHorizontalWs(text[contentStart]))
        {
            ++contentStart;
        }

        if(pattern.size() > (text.size() - contentStart))
        {
            outScore = 0;
            outBestPos = std::string_view::npos;
            return false;
        }

        const size_t trimmedLen{ text.size() - contentStart };
        const size_t lastStart{ text.size() - pattern.size() };

        bool found{ false };
        int32_t bestScore{ 0 };
        size_t bestPos{ std::string_view::npos };

        for(size_t pos{ contentStart }; pos <= lastStart; ++pos)
        {
            bool exactCase{ false };
            if(!equalsIgnoreCaseAt(text, pos, pattern, exactCase))
            {
                continue;
            }

            const size_t endPos{ pos + pattern.size() };
            const bool startBoundary{ isTokenCharBoundary(text, contentStart, pos) };

            bool endBoundary{ endPos == text.size() };
            if(!endBoundary)
            {
                const unsigned char endU{ static_cast<unsigned char>(text[endPos]) };
                endBoundary = (std::isalnum(endU) == 0 && endU != '_');
            }

            int32_t score{ 1000 };
            if(startBoundary && endBoundary) score += 500;
            else if(startBoundary) score += 300;
            else if(endBoundary) score += 100;

            if(exactCase) score += 200;

            if(pos == contentStart && pattern.size() == trimmedLen) score += 400;

            const int32_t relPos{ static_cast<int32_t>(pos - contentStart) };
            const int32_t extraLen{ static_cast<int32_t>(trimmedLen - pattern.size()) };
            score -= std::min(relPos, 80);
            score -= std::min(extraLen / 4, 80);

            if(!found || score > bestScore)
            {
                found = true;
                bestScore = score;
                bestPos = pos;
            }
        }

        outScore = found ? bestScore : 0;
        outBestPos = bestPos;
        return found;
    }

    bool scoreBestFuzzyTokenMatch(
        const std::string_view pattern,
        const std::string_view text,
        int32_t& outScore,
        size_t& outBestPos) noexcept
    {
        outScore = 0;
        outBestPos = std::string_view::npos;

        if(pattern.size() < 2ULL || pattern.size() > text.size())
        {
            return false;
        }

        size_t contentStart{ 0ULL };
        while(contentStart < text.size() && isHorizontalWs(text[contentStart]))
        {
            ++contentStart;
        }

        if(pattern.size() > (text.size() - contentStart))
        {
            return false;
        }

        bool wordOnlyPattern{ true };
        for(const char ch : pattern)
        {
            const unsigned char uc{ static_cast<unsigned char>(ch) };
            if(std::isalnum(uc) == 0 && ch != '_')
            {
                wordOnlyPattern = false;
                break;
            }
        }

        const char firstPatLower{ static_cast<char>(std::tolower(static_cast<unsigned char>(pattern[0]))) };
        bool found{ false };
        int32_t bestScore{ 0 };
        size_t bestPos{ std::string_view::npos };

        size_t cursor{ contentStart };
        while(cursor < text.size())
        {
            while(cursor < text.size())
            {
                const unsigned char uc{ static_cast<unsigned char>(text[cursor]) };
                const bool inTok{ wordOnlyPattern ? (std::isalnum(uc) != 0 || uc == '_') : !isHorizontalWs(text[cursor]) };
                if(inTok) break;

                ++cursor;
            }
            if(cursor >= text.size()) break;

            const size_t tokStart{ cursor };
            while(cursor < text.size())
            {
                const unsigned char uc{ static_cast<unsigned char>(text[cursor]) };
                const bool inTok{ wordOnlyPattern ? (std::isalnum(uc) != 0 || uc == '_') : !isHorizontalWs(text[cursor]) };
                if(!inTok) break;

                ++cursor;
            }
            const size_t tokEnd{ cursor };

            const size_t tokLen{ tokEnd - tokStart };
            if(tokLen < pattern.size()) continue;

            for(size_t s{ tokStart }; (s + pattern.size()) <= tokEnd; ++s)
            {
                if(static_cast<char>(std::tolower(static_cast<unsigned char>(text[s]))) != firstPatLower)
                {
                    continue;
                }

                size_t pIdx{ 1ULL };
                size_t tIdx{ s + 1ULL };
                while(pIdx < pattern.size() && tIdx < tokEnd)
                {
                    const char pc{ static_cast<char>(std::tolower(static_cast<unsigned char>(pattern[pIdx]))) };
                    const char tc{ static_cast<char>(std::tolower(static_cast<unsigned char>(text[tIdx]))) };
                    if(pc == tc)
                    {
                        ++pIdx;
                    }

                    ++tIdx;
                }
                if(pIdx < pattern.size()) break;

                const size_t endPos{ tIdx - 1ULL };
                size_t nextMatchedPos{ endPos };
                size_t consecutivePairs{ 0ULL };
                size_t boundaryHits{ 0ULL };

                size_t gapStarts{ 0ULL };
                size_t boundaryGapStarts{ 0ULL };
                size_t exactCaseHits{ (text[endPos] == pattern.back()) ? 1ULL : 0ULL };

                for(size_t p{ pattern.size() - 1ULL }; p > 0ULL; --p)
                {
                    const char pc{ static_cast<char>(std::tolower(static_cast<unsigned char>(pattern[p - 1ULL]))) };
                    const size_t minAllowed{ s + (p - 1ULL) };

                    bool foundNearest{ false };
                    size_t nearestPos{ minAllowed };
                    bool foundBoundary{ false };
                    size_t boundaryPos{ minAllowed };

                    size_t probe{ nextMatchedPos };
                    while(probe > minAllowed)
                    {
                        --probe;
                        if(static_cast<char>(std::tolower(static_cast<unsigned char>(text[probe]))) == pc)
                        {
                            if(!foundNearest)
                            {
                                foundNearest = true;
                                nearestPos = probe;
                            }

                            const bool atBoundary{ isTokenCharBoundary(text, tokStart, probe) };
                            if((probe + 1ULL == nextMatchedPos && (p > 1ULL || atBoundary)) || atBoundary)
                            {
                                foundBoundary = true;
                                boundaryPos = probe;
                                break;
                            }
                        }
                    }

                    const size_t chosenPos{ foundBoundary ? boundaryPos : (foundNearest ? nearestPos : minAllowed) };

                    if(text[chosenPos] == pattern[p - 1ULL]) ++exactCaseHits;

                    if(nextMatchedPos == (chosenPos + 1ULL))
                    {
                        ++consecutivePairs;
                    }
                    else
                    {
                        ++gapStarts;
                        if(isTokenCharBoundary(text, tokStart, nextMatchedPos))
                        {
                            ++boundaryHits;
                            ++boundaryGapStarts;
                        }
                    }

                    nextMatchedPos = chosenPos;
                }

                const size_t tightStart{ nextMatchedPos };
                const size_t span{ (endPos - tightStart) + 1ULL };
                const size_t skipped{ (span >= pattern.size()) ? (span - pattern.size()) : 0ULL };
                const bool startIsBoundary{ isTokenCharBoundary(text, tokStart, tightStart) };

                const bool allGapsOnBoundary{ boundaryGapStarts == gapStarts };

                const bool passesFilter{
                    (pattern.size() == 2ULL)
                        ? (startIsBoundary && allGapsOnBoundary)
                        : (skipped <= std::max<size_t>(pattern.size(), 4ULL) || allGapsOnBoundary)
                };

                if(!passesFilter)
                {
                    continue;
                }

                int32_t score{ 1000 };
                if(tightStart == tokStart) score += 250;
                else if(startIsBoundary) score += 150;

                if((endPos + 1ULL) == tokEnd) score += 100;

                score += static_cast<int32_t>(std::min<size_t>(consecutivePairs * 60ULL, 600ULL));
                score += static_cast<int32_t>(std::min<size_t>(boundaryHits * 80ULL, 400ULL));
                score += static_cast<int32_t>(std::min<size_t>(exactCaseHits * 25ULL, 200ULL));
                score -= static_cast<int32_t>(std::min<size_t>(skipped * 40ULL, 400ULL));

                score -= static_cast<int32_t>(std::min<size_t>((tokLen - pattern.size()) * 5ULL, 150ULL));
                score -= std::min(static_cast<int32_t>(tightStart - contentStart), 80);

                if(!found || score > bestScore)
                {
                    found = true;
                    bestScore = score;
                    bestPos = tightStart;
                }
            }
        }

        outScore = found ? bestScore : 0;
        outBestPos = found ? bestPos : std::string_view::npos;
        return found;
    }

    bool fuzzyMatchLine(const std::string_view pattern, const std::string_view text, int32_t& outScore) noexcept
    {
        size_t bestPos{ std::string_view::npos };
        int32_t subScore{ 0 };
        if(scoreBestSubstringMatch(pattern, text, subScore, bestPos))
        {
            outScore = 10000 + subScore;
            return true;
        }

        int32_t fuzzyScore{ 0 };
        if(scoreBestFuzzyTokenMatch(pattern, text, fuzzyScore, bestPos))
        {
            outScore = 4000 + fuzzyScore;
            return true;
        }

        outScore = 0;
        return false;
    }

    // Unified single-site scorer for both single-word and multi-word queries (zero heap allocation)
    bool matchQueryAgainstLine(const std::string_view query, const std::string_view text, int32_t& outScore) noexcept
    {
        const std::string_view trimmed{ trimHorizontalWhitespace(query) };
        if(trimmed.empty())
        {
            outScore = 0;
            return false;
        }

        int32_t fullSubScore{ 0 };
        size_t fullMatchPos{ std::string_view::npos };
        if(scoreBestSubstringMatch(trimmed, text, fullSubScore, fullMatchPos))
        {
            outScore = 10000 + fullSubScore;
            return true;
        }

        bool hasWs{ false };
        for(const char ch : trimmed)
        {
            if(isHorizontalWs(ch))
            {
                hasWs = true;
                break;
            }
        }

        if(!hasWs)
        {
            int32_t fuzzyScore{ 0 };
            size_t fuzzyPos{ std::string_view::npos };
            if(scoreBestFuzzyTokenMatch(trimmed, text, fuzzyScore, fuzzyPos))
            {
                outScore = 4000 + fuzzyScore;
                return true;
            }

            outScore = 0;
            return false;
        }

        size_t tokenCount{ 0ULL };
        size_t prevMatchPos{ 0ULL };
        bool inOrder{ true };
        bool allExact{ true };

        int32_t totalScore{ 0 };

        size_t pos{ 0ULL };
        while(pos < trimmed.size())
        {
            while(pos < trimmed.size() && isHorizontalWs(trimmed[pos])) ++pos;
            if(pos >= trimmed.size()) break;

            size_t endTok{ pos };
            while(endTok < trimmed.size() && !isHorizontalWs(trimmed[endTok])) ++endTok;

            const std::string_view tok{ trimmed.substr(pos, endTok - pos) };
            pos = endTok;

            int32_t tokScore{ 0 };
            size_t matchPos{ std::string_view::npos };
            if(!scoreBestSubstringMatch(tok, text, tokScore, matchPos))
            {
                if(!scoreBestFuzzyTokenMatch(tok, text, tokScore, matchPos))
                {
                    outScore = 0;
                    return false;
                }

                allExact = false;
            }

            if(tokenCount > 0ULL && matchPos < prevMatchPos)
            {
                inOrder = false;
            }

            prevMatchPos = matchPos;
            totalScore += tokScore;
            ++tokenCount;
        }

        if(tokenCount == 0ULL)
        {
            outScore = 0;
            return false;
        }

        const int32_t tierBase{ allExact ? 6000 : 2000 };
        outScore = tierBase + (totalScore / static_cast<int32_t>(tokenCount)) + (inOrder ? 250 : 0);
        return true;
    }
}