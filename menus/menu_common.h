#ifndef MENU_COMMON_H
#define MENU_COMMON_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "algorithms/fuzzy_match.h"
#include "algorithms/search.h"
#include "document/buffer.h"

namespace rogue
{
    struct ScoredContentMatch
    {
        int32_t score{ 0 };
        SearchResult match{};
    };

    [[nodiscard]] std::string extractFirstLinePreview(
        const Buffer& buf,
        size_t maxBytes = 120ULL);

    void collectBufferMatches(
        const Buffer& buf,
        std::string_view trimmedQuery,
        std::string_view filePath,
        std::vector<ScoredContentMatch>& outMatches);

    [[nodiscard]] std::vector<SearchResult> searchBufferContent(
        const Buffer& buffer,
        std::string_view query,
        std::string_view filePath = "");

    [[nodiscard]] std::vector<SearchResult> searchBuffersContent(
        const std::vector<Buffer*>& buffers,
        std::string_view query);
}

#endif // MENU_COMMON_H
