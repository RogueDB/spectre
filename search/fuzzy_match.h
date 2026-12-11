#ifndef SEARCH_FUZZY_MATCH_H
#define SEARCH_FUZZY_MATCH_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rogue
{
    [[nodiscard]] std::string_view trimHorizontalWhitespace(std::string_view sv) noexcept;

    [[nodiscard]] bool equalsIgnoreCaseAt(
        std::string_view text,
        size_t pos,
        std::string_view pattern,
        bool& outExactCase) noexcept;

    [[nodiscard]] bool scoreBestSubstringMatch(
        std::string_view pattern,
        std::string_view text,
        int32_t& outScore,
        size_t& outBestPos) noexcept;

    [[nodiscard]] bool scoreBestFuzzyTokenMatch(
        std::string_view pattern,
        std::string_view text,
        int32_t& outScore,
        size_t& outBestPos) noexcept;

    [[nodiscard]] bool fuzzyMatchLine(std::string_view pattern, std::string_view text, int32_t& outScore) noexcept;

    [[nodiscard]] bool matchQueryAgainstLine(
        std::string_view query,
        std::string_view text,
        int32_t& outScore) noexcept;
}

#endif // SEARCH_FUZZY_MATCH_H