#include "intelligence/background_indexer.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "algorithms/metrics.h"

namespace rogue
{
    unsigned int computeWorkerCount(
        const unsigned int requestedThreads,
        const size_t taskCount,
        const unsigned int hardwareConcurrency) noexcept
    {
        if (taskCount == 0ULL) return 0U;

        unsigned int workers{ requestedThreads };
        if (workers == 0U)
        {
            workers = (hardwareConcurrency > 1U) ? (hardwareConcurrency - 1U) : 1U;
        }

        const size_t clamped{ std::min<size_t>(static_cast<size_t>(workers), taskCount) };
        return static_cast<unsigned int>(clamped);
    }

    uint64_t hashWorkspacePath64(const std::string_view normalizedRoot) noexcept
    {
        uint64_t hash{ 14695981039346656037ULL };
        for (const char ch : normalizedRoot)
        {
            hash ^= static_cast<uint64_t>(static_cast<unsigned char>(ch));
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    std::filesystem::path resolveIndexCachePath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& cacheRootOverride)
    {
        if (workspaceRoot.empty()) return {};

        if (!cacheRootOverride.empty())
        {
            return cacheRootOverride / kDefaultIndexFileName;
        }

        return workspaceRoot / kDefaultIndexFileName;
    }

    std::string makeWorkspaceRelativePath(
        const std::filesystem::path& workspaceRoot,
        const std::filesystem::path& filePath)
    {
        if (filePath.empty()) return {};
        if (!filePath.is_absolute() || workspaceRoot.empty())
        {
            return normalizeRelativePath(filePath.generic_string());
        }

        std::error_code ec;
        const std::filesystem::path rel{ std::filesystem::relative(filePath, workspaceRoot, ec) };
        if (!ec && !rel.empty())
        {
            const std::string relStr{ rel.generic_string() };
            if (!relStr.starts_with(".."))
            {
                return normalizeRelativePath(relStr);
            }
        }
        return normalizeRelativePath(filePath.generic_string());
    }

    bool readFileMetadata(
        const std::filesystem::path& fullPath,
        int64_t& outMtimeNs,
        uint64_t& outFileSize) noexcept
    {
        outMtimeNs = 0LL;
        outFileSize = 0ULL;
        if (fullPath.empty()) return false;

        std::error_code ec;
        if (!std::filesystem::is_regular_file(fullPath, ec) || ec)
        {
            return false;
        }

        const uintmax_t size{ std::filesystem::file_size(fullPath, ec) };
        if (ec) return false;

        const auto ftime{ std::filesystem::last_write_time(fullPath, ec) };
        if (ec) return false;

        outMtimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
            ftime.time_since_epoch()
        ).count();
        outFileSize = static_cast<uint64_t>(size);
        return true;
    }

    // =========================================================================
    // BackgroundIndexer
    // =========================================================================

    BackgroundIndexer::BackgroundIndexer(RepoSymbolIndex& index)
        : m_index(index)
    {
    }

    BackgroundIndexer::~BackgroundIndexer()
    {
        stop();
    }

    bool BackgroundIndexer::startIndexing(
        const std::filesystem::path& workspaceRoot,
        FileEnumerator enumerator,
        const std::filesystem::path& cachePath,
        const unsigned int requestedThreads)
    {
        if (workspaceRoot.empty() || !enumerator)
        {
            return false;
        }

        stop();

        std::lock_guard lifecycleLock{ m_lifecycleMutex };
        {
            std::lock_guard stateLock{ m_stateMutex };
            m_workspaceRoot = workspaceRoot;
            m_cachePath = cachePath;
            m_lastStats = IndexStats{};
        }

        m_stopRequested.store(false, std::memory_order_release);
        m_isIndexing.store(true, std::memory_order_release);

        m_coordinatorThread = std::thread(
            &BackgroundIndexer::runIndexingPipeline,
            this,
            workspaceRoot,
            std::move(enumerator),
            cachePath,
            requestedThreads
        );
        return true;
    }

    void BackgroundIndexer::stop()
    {
        m_stopRequested.store(true, std::memory_order_release);

        std::lock_guard lifecycleLock{ m_lifecycleMutex };
        if (m_coordinatorThread.joinable())
        {
            m_coordinatorThread.join();
        }
    }

    void BackgroundIndexer::waitForIdle()
    {
        std::unique_lock stateLock{ m_stateMutex };
        m_idleCv.wait(stateLock, [this]() {
            return !m_isIndexing.load(std::memory_order_acquire);
        });
    }

    bool BackgroundIndexer::refreshBuffer(
        const Buffer& buffer,
        const std::string_view relativePath,
        const int64_t mtimeNs)
    {
        if (!SymbolExtractor::supportsLanguage(buffer.m_language))
        {
            return false;
        }

        std::filesystem::path rootCopy;
        {
            std::lock_guard stateLock{ m_stateMutex };
            rootCopy = m_workspaceRoot;
        }

        const std::string resolvedRel{
            !relativePath.empty()
                ? normalizeRelativePath(relativePath)
                : makeWorkspaceRelativePath(rootCopy, std::filesystem::path(buffer.m_filePath))
        };
        if (resolvedRel.empty()) return false;

        FileSymbols extracted;
        {
            std::lock_guard fgLock{ m_foregroundMutex };
            extracted = m_foregroundExtractor.extractFromBuffer(buffer, resolvedRel, mtimeNs);
        }

        m_index.replaceFileSymbols(std::move(extracted));
        m_cacheDirty.store(true, std::memory_order_release);
        return true;
    }

    bool BackgroundIndexer::refreshFile(
        const std::filesystem::path& fullPath,
        const std::string_view relativePath)
    {
        if (fullPath.empty()) return false;

        std::filesystem::path rootCopy;
        {
            std::lock_guard stateLock{ m_stateMutex };
            rootCopy = m_workspaceRoot;
        }

        const std::string resolvedRel{
            !relativePath.empty()
                ? normalizeRelativePath(relativePath)
                : makeWorkspaceRelativePath(rootCopy, fullPath)
        };
        if (resolvedRel.empty()) return false;

        std::error_code ec;
        if (!std::filesystem::exists(fullPath, ec) || ec)
        {
            const bool removed{ m_index.removeFile(resolvedRel) };
            if (removed)
            {
                m_cacheDirty.store(true, std::memory_order_release);
            }
            return removed;
        }

        FileSymbols extracted;
        bool ok{ false };
        {
            std::lock_guard fgLock{ m_foregroundMutex };
            ok = m_foregroundExtractor.extractFromFile(fullPath, resolvedRel, extracted);
        }
        if (!ok) return false;

        m_index.replaceFileSymbols(std::move(extracted));
        m_cacheDirty.store(true, std::memory_order_release);
        return true;
    }

    bool BackgroundIndexer::removeFile(const std::string_view relativePath)
    {
        if (relativePath.empty()) return false;
        const bool removed{ m_index.removeFile(relativePath) };
        if (removed)
        {
            m_cacheDirty.store(true, std::memory_order_release);
        }
        return removed;
    }

    bool BackgroundIndexer::tickCompaction(
        const std::chrono::steady_clock::duration minInterval,
        const std::chrono::steady_clock::time_point now)
    {
        // Avoid fighting with an active initial/full indexing wave
        if (m_isIndexing.load(std::memory_order_acquire))
        {
            return false;
        }
        const bool compacted{ m_index.compactIfDue(minInterval, now) };
        if (compacted && m_cacheDirty.load(std::memory_order_acquire))
        {
            saveCache();
        }
        return compacted;
    }

    bool BackgroundIndexer::saveCache() const
    {
        std::filesystem::path targetPath;
        {
            std::lock_guard stateLock{ m_stateMutex };
            targetPath = m_cachePath;
        }
        if (targetPath.empty()) return false;

        const bool saved{ m_index.saveToFile(targetPath, SymbolExtractor::kExtractorVersion) };
        if (saved)
        {
            m_cacheDirty.store(false, std::memory_order_release);
        }
        return saved;
    }

    bool BackgroundIndexer::isIndexing() const noexcept
    {
        return m_isIndexing.load(std::memory_order_acquire);
    }

    bool BackgroundIndexer::isCacheDirty() const noexcept
    {
        return m_cacheDirty.load(std::memory_order_acquire);
    }

    IndexStats BackgroundIndexer::getLastStats() const
    {
        std::lock_guard stateLock{ m_stateMutex };
        return m_lastStats;
    }

    std::filesystem::path BackgroundIndexer::workspaceRoot() const
    {
        std::lock_guard stateLock{ m_stateMutex };
        return m_workspaceRoot;
    }

    std::filesystem::path BackgroundIndexer::cachePath() const
    {
        std::lock_guard stateLock{ m_stateMutex };
        return m_cachePath;
    }

    void BackgroundIndexer::runIndexingPipeline(
        std::filesystem::path workspaceRoot,
        FileEnumerator enumerator,
        std::filesystem::path cachePath,
        const unsigned int requestedThreads)
    {
        IndexStats stats;

        // 1. Load existing disk cache if present and version-compatible
        if (!cachePath.empty() && !m_stopRequested.load(std::memory_order_acquire))
        {
            stats.m_loadedFromCache = m_index.loadFromFile(cachePath, SymbolExtractor::kExtractorVersion);
        }

        // 2. Enumerate workspace files (reusing getSearchableFiles() in production)
        std::vector<std::string> rawFiles;
        if (!m_stopRequested.load(std::memory_order_acquire))
        {
            rawFiles = enumerator(workspaceRoot);
        }
        stats.m_totalEnumerated = rawFiles.size();

        struct WorkItem
        {
            std::filesystem::path m_fullPath{};
            std::string m_relativePath{};
        };

        std::vector<WorkItem> workQueue;
        std::unordered_set<std::string> liveRelPaths;
        liveRelPaths.reserve(rawFiles.size());

        for (const std::string& raw : rawFiles)
        {
            if (m_stopRequested.load(std::memory_order_acquire)) break;
            if (raw.empty()) continue;

            const std::filesystem::path rawPath{ raw };
            const std::filesystem::path fullPath{
                rawPath.is_absolute() ? rawPath : (workspaceRoot / rawPath)
            };
            const std::string relPath{ makeWorkspaceRelativePath(workspaceRoot, fullPath) };
            if (relPath.empty()) continue;

            const Language lang{ Buffer::detectLanguage(relPath) };
            if (!SymbolExtractor::supportsLanguage(lang)) continue;

            if (!liveRelPaths.insert(relPath).second) continue;
            ++stats.m_supportedFiles;

            int64_t mtimeNs{ 0LL };
            uint64_t fileSize{ 0ULL };
            if (!readFileMetadata(fullPath, mtimeNs, fileSize))
            {
                ++stats.m_failedFiles;
                continue;
            }

            if (!m_index.needsReindex(relPath, mtimeNs, fileSize))
            {
                ++stats.m_skippedUnchanged;
                continue;
            }

            workQueue.push_back(WorkItem{ fullPath, relPath });
        }

        // 3. Prune files that existed in cache but are no longer in the workspace
        if (!m_stopRequested.load(std::memory_order_acquire))
        {
            for (const std::string& cachedPath : m_index.getIndexedFilePaths())
            {
                if (!liveRelPaths.contains(cachedPath))
                {
                    if (m_index.removeFile(cachedPath))
                    {
                        ++stats.m_removedDeleted;
                    }
                }
            }
        }

        // 4. Parse changed/new files across N - 1 worker threads (one TSParser per thread)
        const unsigned int workerCount{ computeWorkerCount(requestedThreads, workQueue.size()) };
        std::atomic<size_t> nextIdx{ 0ULL };
        std::atomic<size_t> indexedCount{ 0ULL };
        std::atomic<size_t> failedCount{ 0ULL };

        if (workerCount > 0U && !m_stopRequested.load(std::memory_order_acquire))
        {
            std::vector<std::thread> workers;
            workers.reserve(workerCount);

            for (unsigned int w{ 0U }; w < workerCount; ++w)
            {
                workers.emplace_back([&]() {
                    // Thread-local SymbolExtractor owns its own TSParser
                    SymbolExtractor threadExtractor;
                    while (!m_stopRequested.load(std::memory_order_acquire))
                    {
                        const size_t idx{ nextIdx.fetch_add(1ULL, std::memory_order_relaxed) };
                        if (idx >= workQueue.size()) break;

                        FileSymbols extracted;
                        if (threadExtractor.extractFromFile(
                                workQueue[idx].m_fullPath,
                                workQueue[idx].m_relativePath,
                                extracted))
                        {
                            m_index.replaceFileSymbols(std::move(extracted));
                            indexedCount.fetch_add(1ULL, std::memory_order_relaxed);
                        }
                        else
                        {
                            failedCount.fetch_add(1ULL, std::memory_order_relaxed);
                        }
                    }
                });
            }

            for (std::thread& t : workers)
            {
                if (t.joinable()) t.join();
            }
        }

        stats.m_indexedFiles = indexedCount.load(std::memory_order_relaxed);
        stats.m_failedFiles += failedCount.load(std::memory_order_relaxed);
        stats.m_cancelled = m_stopRequested.load(std::memory_order_acquire);

        // 5. Compact deduplicated string pool & persist cache if anything changed
        const bool changed{ stats.m_indexedFiles > 0ULL || stats.m_removedDeleted > 0ULL };
        if (!stats.m_cancelled)
        {
            if (changed || m_index.hasPendingCompaction())
            {
                m_index.compact();
            }
            if (!cachePath.empty() && (changed || !stats.m_loadedFromCache || m_cacheDirty.load(std::memory_order_acquire)))
            {
                stats.m_savedCache = m_index.saveToFile(cachePath, SymbolExtractor::kExtractorVersion);
                if (stats.m_savedCache)
                {
                    m_cacheDirty.store(false, std::memory_order_release);
                }
                else if (changed)
                {
                    m_cacheDirty.store(true, std::memory_order_release);
                }
            }
        }
        else if (changed)
        {
            m_cacheDirty.store(true, std::memory_order_release);
        }

        {
            std::lock_guard stateLock{ m_stateMutex };
            m_lastStats = stats;
        }

        m_isIndexing.store(false, std::memory_order_release);
        m_idleCv.notify_all();
    }
}
