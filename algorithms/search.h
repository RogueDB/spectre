#ifndef SEARCH_H
#define SEARCH_H

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rogue
{
    extern "C"
    {
        typedef void (*WalkCallback)(const char* path, void* user_data);
        typedef void (*MatchCallback)(const char* path, uint64_t line_number, const char* line_text, void* user_data);

        void regexWalkDirectory(
            const char* dir_path, 
            const char* custom_ignore_path, 
            WalkCallback callback, 
            void* user_data
        );

        void regexSearchContents(
            const char* dir_path, 
            const char* custom_ignore_path, 
            const char* query, 
            MatchCallback callback, 
            void* user_data
        );
    }

    struct SearchResult
    {
        std::string m_filePath{};
        size_t m_lineNumber{ 0ULL };
        std::string m_matchPreview{};
    };

    std::pair<std::string_view, std::string_view> splitPath(const std::string_view path) noexcept;

    bool caseInsensitiveLess(const std::string_view a, const std::string_view b) noexcept;

    std::vector<std::string> getSearchableFiles(const std::string& rootDirectory, const std::string& customIgnore = "");
    std::vector<SearchResult> ripgrepSearchDirectory(const std::string& rootDirectory, const std::string& query, const std::string& customIgnore = "");
    std::vector<SearchResult> fuzzySearchPaths(const std::string& query, const std::vector<std::string>& files);
}

#endif // SEARCH_H
