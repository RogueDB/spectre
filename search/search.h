#ifndef SEARCH_SEARCH_H
#define SEARCH_SEARCH_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "protocol/types.h"
#include "view/menu_model.h"

namespace rogue
{
    extern "C"
    {
        using WalkCallback  = void (*)(const char* path, void* user_data);
        using MatchCallback = void (*)(const char* path, uint64_t line_number, const char* line_text, void* user_data);

        void regexWalkDirectory(
            const char* dir_path,
            const char* custom_ignore_path,
            WalkCallback callback,
            void* user_data);

        void regexSearchContents(
            const char* dir_path,
            const char* custom_ignore_path,
            const char* query,
            MatchCallback callback,
            void* user_data);

        void onRustWalkPath(const char* path, void* userData);
        void onRustContentMatch(const char* path, uint64_t lineNumber, const char* lineText, void* userData);
    }

    struct SearchResult
    {
        std::string m_filePath{};
        size_t m_lineNumber{ 0ULL };
        std::string m_matchPreview{};
    };

    struct ScoredFileCandidate
    {
        int32_t m_score{ 0 };
        std::string_view m_fullPath{};
        std::string_view m_filename{};
        std::string_view m_directory{};
    };

    struct ReplacePreviewOutput
    {
        std::string m_previewText{};
        size_t m_shiftedTargetLine{ 1ULL };
    };

    [[nodiscard]] std::pair<std::string_view, std::string_view> splitSearchPath(std::string_view path) noexcept;
    [[nodiscard]] bool caseInsensitivePathLess(std::string_view a, std::string_view b) noexcept;
    [[nodiscard]] bool fuzzySubsequenceScore(
        std::string_view pattern,
        std::string_view text,
        int32_t& outScore) noexcept;
    [[nodiscard]] bool rankFileCandidate(
        std::string_view query,
        std::string_view path,
        ScoredFileCandidate& outCandidate) noexcept;
        
    [[nodiscard]] bool compareScoredFileCandidateBetter(
        const ScoredFileCandidate& a,
        const ScoredFileCandidate& b) noexcept;
    [[nodiscard]] bool compareReplaceMatchPtrDescending(
        const ReplaceMatchItem* a,
        const ReplaceMatchItem* b) noexcept;
    [[nodiscard]] bool compareFilePatchOffsetDesc(
        const FileReplacementPatch& a,
        const FileReplacementPatch& b) noexcept;

    [[nodiscard]] std::vector<std::string> getSearchableFiles(
        const std::string& rootDirectory,
        const std::string& customIgnore = {});
    [[nodiscard]] std::vector<SearchResult> ripgrepSearchDirectory(
        const std::string& rootDirectory,
        const std::string& query,
        const std::string& customIgnore = {});
    [[nodiscard]] std::vector<SearchResult> fuzzySearchPaths(
        std::string_view query,
        std::span<const std::string> files);

    [[nodiscard]] ReplacePreviewOutput buildLiveReplacePreview(
        std::string_view baseFileText,
        std::span<const ReplaceMatchItem> allMatches,
        size_t selectedMatchIndex,
        std::string_view replacementText);
    [[nodiscard]] std::string applyFileReplacementPatches(
        std::string_view baseFileText,
        std::span<const FileReplacementPatch> patchesForFile,
        const std::string_view replacementText);
 
    [[nodiscard]] std::string buildFuzzyGrepRegex(std::string_view query);
}

#endif // SEARCH_SEARCH_H