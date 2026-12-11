#ifndef INDEXING_BACKGROUND_INDEXER_H
#define INDEXING_BACKGROUND_INDEXER_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "ast/ast.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    inline constexpr std::string_view kDefaultIndexFileName{ ".spectre/spectre.index" };

    using FileEnumeratorFn = std::vector<std::string> (*)(const std::filesystem::path& workspaceRoot);

    struct IndexWorkItem
    {
        std::filesystem::path m_fullPath{};
        std::string m_relativePath{};
        Language m_language{ Language::None };
    };

    struct IndexBatchSharedContext
    {
        RepoSymbolIndex* m_index{ nullptr };
        const std::vector<IndexWorkItem>* m_workQueue{ nullptr };
        std::atomic<bool>* m_stopRequested{ nullptr };
        std::atomic<size_t> m_nextIdx{ 0ULL };
        std::atomic<size_t> m_indexedCount{ 0ULL };
        std::atomic<size_t> m_failedCount{ 0ULL };
    };

    struct IndexStats
    {
        size_t m_totalEnumerated{ 0ULL };
        size_t m_supportedFiles{ 0ULL };
        size_t m_indexedFiles{ 0ULL };
        size_t m_skippedUnchanged{ 0ULL };
        size_t m_removedDeleted{ 0ULL };
        size_t m_failedFiles{ 0ULL };
        bool m_loadedFromCache{ false };
        bool m_savedCache{ false };
        bool m_cancelled{ false };
    };

    // Named helpers & worker thread entry point (zero lambdas, zero std::function)
    [[nodiscard]] Language detectIndexLanguageFromPath(std::string_view path) noexcept;
    [[nodiscard]] bool shouldSkipIndexedDirectory(std::string_view dirName) noexcept;
    [[nodiscard]] std::vector<std::string> enumerateWorkspaceSourceFiles(const std::filesystem::path& root);
    [[nodiscard]] unsigned int computeIndexWorkerCount(
        unsigned int requestedThreads,
        size_t taskCount,
        unsigned int hardwareConcurrency = std::thread::hardware_concurrency()) noexcept;
    [[nodiscard]] std::filesystem::path resolveIndexCachePath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& cacheRootOverride = {});
    [[nodiscard]] std::string makeWorkspaceRelativePath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& filePath);
    bool readFileMetadata(
        const std::filesystem::path& fullPath,
        int64_t& outMtimeNs,
        uint64_t& outFileSize) noexcept;
    void runIndexBatchWorkerThread(IndexBatchSharedContext* ctx) noexcept;

    class BackgroundIndexer
    {
    public:
        explicit BackgroundIndexer(RepoSymbolIndex& index) noexcept;
        ~BackgroundIndexer();

        BackgroundIndexer(const BackgroundIndexer&) = delete;
        BackgroundIndexer& operator=(const BackgroundIndexer&) = delete;

        bool startIndexing(
            const std::filesystem::path& workspaceRoot,
            FileEnumeratorFn enumerator = &enumerateWorkspaceSourceFiles,
            const std::filesystem::path& cachePath = {},
            unsigned int requestedThreads = 0U);
        void stop();
        void waitForIdle();

        // Updates symbol index from an already-parsed AST worker snapshot (zero re-parse!)
        bool refreshFromParsedTree(
            const TSTree* tree,
            std::string_view source,
            Language lang,
            std::string_view filePath,
            int64_t mtimeNs = 0LL);
        bool removeFile(std::string_view relativePath);

        bool tickCompaction(
            std::chrono::steady_clock::duration minInterval,
            std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
        bool saveCache() const;

        [[nodiscard]] bool isIndexing() const noexcept;
        [[nodiscard]] bool isCacheDirty() const noexcept;
        [[nodiscard]] IndexStats getLastStats() const;

    private:
        void runIndexingPipeline(
            std::filesystem::path workspaceRoot,
            FileEnumeratorFn enumerator,
            std::filesystem::path cachePath,
            unsigned int requestedThreads);

        RepoSymbolIndex& m_index;
        mutable std::mutex m_lifecycleMutex{};
        std::thread m_coordinatorThread{};
        std::atomic<bool> m_stopRequested{ false };
        std::atomic<bool> m_isIndexing{ false };
        mutable std::atomic<bool> m_cacheDirty{ false };

        mutable std::mutex m_stateMutex{};
        std::condition_variable m_idleCv{};
        IndexStats m_lastStats{};
        std::filesystem::path m_workspaceRoot{};
        std::filesystem::path m_cachePath{};
    };
}

#endif // INDEXING_BACKGROUND_INDEXER_H