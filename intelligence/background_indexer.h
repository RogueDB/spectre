#ifndef BACKGROUND_INDEXER_H
#define BACKGROUND_INDEXER_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "document/buffer.h"
#include "intelligence/symbol_extractor.h"
#include "intelligence/symbol_index.h"

namespace rogue
{
    inline constexpr std::string_view kDefaultIndexFileName{ ".spectre/spectre.index" };

    using FileEnumerator = std::function<std::vector<std::string>(const std::filesystem::path&)>;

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

    // Portable helpers (declared in rogue for direct unit testing)
    [[nodiscard]] unsigned int computeWorkerCount(
        unsigned int requestedThreads,
        size_t taskCount,
        unsigned int hardwareConcurrency = std::thread::hardware_concurrency()) noexcept;
    [[nodiscard]] uint64_t hashWorkspacePath64(std::string_view normalizedRoot) noexcept;
    [[nodiscard]] std::filesystem::path resolveIndexCachePath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& cacheRootOverride = {});
    [[nodiscard]] std::string makeWorkspaceRelativePath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& filePath);
    [[nodiscard]] bool readFileMetadata(
        const std::filesystem::path& fullPath,
        int64_t& outMtimeNs,
        uint64_t& outFileSize) noexcept;

    class BackgroundIndexer
    {
    public:
        explicit BackgroundIndexer(RepoSymbolIndex& index);
        ~BackgroundIndexer();

        BackgroundIndexer(const BackgroundIndexer&) = delete;
        BackgroundIndexer& operator=(const BackgroundIndexer&) = delete;

        // Starts non-blocking background indexing across N - 1 worker threads (1 TSParser/thread).
        // If requestedThreads == 0, defaults to max(1, hardware_concurrency - 1).
        bool startIndexing(
            const std::filesystem::path& workspaceRoot,
            FileEnumerator enumerator,
            const std::filesystem::path& cachePath = {},
            unsigned int requestedThreads = 0U);

        // Cancels any active background run and joins threads.
        void stop();

        // Blocks until the active background run completes without cancelling.
        void waitForIdle();

        // Single-file save / live-edit refresh hooks (runs in ~1-3 ms on the calling thread).
        bool refreshBuffer(
            const Buffer& buffer,
            std::string_view relativePath = "",
            int64_t mtimeNs = 0LL);
        bool refreshFile(
            const std::filesystem::path& fullPath,
            std::string_view relativePath = "");
        bool removeFile(std::string_view relativePath);

        // Timer-driven compaction + debounced cache flush.
        bool tickCompaction(
            std::chrono::steady_clock::duration minInterval,
            std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
        bool saveCache() const;

        [[nodiscard]] bool isIndexing() const noexcept;
        [[nodiscard]] bool isCacheDirty() const noexcept;
        [[nodiscard]] IndexStats getLastStats() const;
        [[nodiscard]] std::filesystem::path workspaceRoot() const;
        [[nodiscard]] std::filesystem::path cachePath() const;

    private:
        void runIndexingPipeline(
            std::filesystem::path workspaceRoot,
            FileEnumerator enumerator,
            std::filesystem::path cachePath,
            unsigned int requestedThreads);

        RepoSymbolIndex& m_index;
        SymbolExtractor m_foregroundExtractor{};
        mutable std::mutex m_foregroundMutex{};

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

#endif // BACKGROUND_INDEXER_H
