#include "indexing/background_indexer.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "indexing/symbol_extractor.h"

namespace rogue
{
    Language detectIndexLanguageFromPath(const std::string_view path) noexcept
    {
        if(path.ends_with(".cpp") || path.ends_with(".h") || path.ends_with(".hpp") || path.ends_with(".cc"))
        {
            return Language::Cpp;
        }

        if(path.ends_with(".c")) return Language::C;

        if(path.ends_with(".go")) return Language::Go;

        if(path.ends_with(".js")) return Language::JavaScript;

        if(path.ends_with(".ts") || path.ends_with(".tsx")) return Language::TypeScript;

        if(path.ends_with(".rs")) return Language::Rust;

        if(path.ends_with(".java")) return Language::Java;

        if(path.ends_with(".cs")) return Language::CSharp;

        if(path.ends_with(".py") || path.ends_with(".pyi")) return Language::Python;

        if(path.ends_with(".proto")) return Language::Proto;

        if(path.ends_with(".md")) return Language::Markdown;

        return Language::None;
    }

    bool shouldSkipIndexedDirectory(const std::string_view dirName) noexcept
    {
        return dirName == ".git" || dirName == ".jj" || dirName == ".svn" ||
               dirName == ".spectre" || dirName == "node_modules" ||
               dirName == "target" || dirName == "build" || dirName.starts_with("bazel-");
    }

    std::vector<std::string> enumerateWorkspaceSourceFiles(const std::filesystem::path& root)
    {
        std::vector<std::string> files{};
        std::error_code ec{};
        if(root.empty() || !std::filesystem::exists(root, ec) || ec) return files;

        files.reserve(256ULL);
        std::filesystem::recursive_directory_iterator it{
            root, std::filesystem::directory_options::skip_permission_denied, ec
        };

        const std::filesystem::recursive_directory_iterator endIt{};

        for(; !ec && it != endIt; it.increment(ec))
        {
            std::error_code entryEc{};
            const std::filesystem::path entryPath{ it->path() };
            if(it->is_directory(entryEc) && !entryEc)
            {
                if(shouldSkipIndexedDirectory(entryPath.filename().generic_string()))
                {
                    it.disable_recursion_pending();
                }
            }
            else if(it->is_regular_file(entryEc) && !entryEc)
            {
                files.push_back(entryPath.lexically_normal().generic_string());
            }
        }
        return files;
    }

    unsigned int computeIndexWorkerCount(
        const unsigned int requestedThreads,
        const size_t taskCount,
        const unsigned int hardwareConcurrency) noexcept
    {
        if(taskCount == 0ULL) return 0U;

        unsigned int workers{ requestedThreads };
        if(workers == 0U)
        {
            workers = (hardwareConcurrency > 1U) ? (hardwareConcurrency - 1U) : 1U;
        }

        return static_cast<unsigned int>(std::min<size_t>(static_cast<size_t>(workers), taskCount));
    }

    std::filesystem::path resolveIndexCachePath(const std::filesystem::path& workspaceRoot, const std::filesystem::path& cacheRootOverride)
    {
        if(workspaceRoot.empty()) return {};

        return (!cacheRootOverride.empty() ? cacheRootOverride : workspaceRoot) / kDefaultIndexFileName;
    }

    std::string makeWorkspaceRelativePath(const std::filesystem::path& workspaceRoot, const std::filesystem::path& filePath)
    {
        if(filePath.empty()) return {};

        if(!filePath.is_absolute() || workspaceRoot.empty())
        {
            return normalizeRepoRelativePath(filePath.generic_string());
        }

        std::error_code ec{};
        const std::filesystem::path rel{ std::filesystem::relative(filePath, workspaceRoot, ec) };
        if(!ec && !rel.empty() && !rel.generic_string().starts_with(".."))
        {
            return normalizeRepoRelativePath(rel.generic_string());
        }

        return normalizeRepoRelativePath(filePath.generic_string());
    }

    bool readFileMetadata(const std::filesystem::path& fullPath, int64_t& outMtimeNs, uint64_t& outFileSize) noexcept
    {
        outMtimeNs = 0LL;
        outFileSize = 0ULL;
        if(fullPath.empty()) return false;

        std::error_code ec{};
        if(!std::filesystem::is_regular_file(fullPath, ec) || ec) return false;

        const uintmax_t size{ std::filesystem::file_size(fullPath, ec) };
        if(ec) return false;

        const auto ftime{ std::filesystem::last_write_time(fullPath, ec) };
        if(ec) return false;

        outMtimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch()).count();
        outFileSize = static_cast<uint64_t>(size);
        return true;
    }

    void runIndexBatchWorkerThread(IndexBatchSharedContext* ctx) noexcept
    {
        if(!ctx || !ctx->m_index || !ctx->m_workQueue || !ctx->m_stopRequested) return;

        TSParserPtr threadParser{ ts_parser_new() };
        if(!threadParser) return;

        while(!ctx->m_stopRequested->load(std::memory_order_acquire))
        {
            const size_t idx{ ctx->m_nextIdx.fetch_add(1ULL, std::memory_order_relaxed) };
            if(idx >= ctx->m_workQueue->size()) break;

            const IndexWorkItem& item{ (*ctx->m_workQueue)[idx] };
            FileSymbols extracted{};
            if(extractSymbolsFromDiskFile( threadParser.get(), item.m_fullPath, item.m_relativePath, item.m_language, extracted))
            {
                ctx->m_index->replaceFileSymbols(std::move(extracted));
                ctx->m_indexedCount.fetch_add(1ULL, std::memory_order_relaxed);
            }
            else
            {
                ctx->m_failedCount.fetch_add(1ULL, std::memory_order_relaxed);
            }
        }
    }

    BackgroundIndexer::BackgroundIndexer(RepoSymbolIndex& index) noexcept
        : m_index(index)
    {
    }

    BackgroundIndexer::~BackgroundIndexer()
    {
        stop();
    }

    bool BackgroundIndexer::startIndexing(
        const std::filesystem::path& workspaceRoot,
        const FileEnumeratorFn enumerator,
        const std::filesystem::path& cachePath,
        const unsigned int requestedThreads)
    {
        if(workspaceRoot.empty() || enumerator == nullptr) return false;

        stop();

        std::lock_guard<std::mutex> lifecycleLock{ m_lifecycleMutex };
        const std::filesystem::path resolvedCache{
            cachePath.empty() ? resolveIndexCachePath(workspaceRoot) : cachePath
        };

        {
            std::lock_guard<std::mutex> stateLock{ m_stateMutex };
            m_workspaceRoot = workspaceRoot;
            m_cachePath = resolvedCache;
            m_lastStats = IndexStats{};
        }

        m_stopRequested.store(false, std::memory_order_release);
        m_isIndexing.store(true, std::memory_order_release);

        m_coordinatorThread = std::thread(
            &BackgroundIndexer::runIndexingPipeline,
            this,
            workspaceRoot,
            enumerator,
            resolvedCache,
            requestedThreads);
        return true;
    }

    void BackgroundIndexer::stop()
    {
        m_stopRequested.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lifecycleLock{ m_lifecycleMutex };
        if(m_coordinatorThread.joinable())
        {
            m_coordinatorThread.join();
        }
    }

    void BackgroundIndexer::waitForIdle()
    {
        std::unique_lock<std::mutex> stateLock{ m_stateMutex };
        while(m_isIndexing.load(std::memory_order_acquire))
        {
            m_idleCv.wait(stateLock);
        }
    }

    bool BackgroundIndexer::refreshFromParsedTree(
        const TSTree* tree,
        const std::string_view source,
        const Language lang,
        const std::string_view filePath,
        const int64_t mtimeNs)
    {
        if(!tree || !isTsLanguageSupported(lang)) return false;

        std::filesystem::path rootCopy{};
        {
            std::lock_guard<std::mutex> stateLock{ m_stateMutex };
            rootCopy = m_workspaceRoot;
        }

        const std::string relPath{ makeWorkspaceRelativePath(rootCopy, std::filesystem::path{ filePath }) };
        if(relPath.empty()) return false;

        FileSymbols extracted{ extractSymbolsFromTree(tree, source, lang, relPath, mtimeNs) };
        m_index.replaceFileSymbols(std::move(extracted));
        m_cacheDirty.store(true, std::memory_order_release);
        return true;
    }

    bool BackgroundIndexer::removeFile(const std::string_view relativePath)
    {
        if(relativePath.empty()) return false;

        const bool removed{ m_index.removeFile(relativePath) };
        if(removed) m_cacheDirty.store(true, std::memory_order_release);

        return removed;
    }

    bool BackgroundIndexer::tickCompaction(const std::chrono::steady_clock::duration minInterval, const std::chrono::steady_clock::time_point now)
    {
        if(m_isIndexing.load(std::memory_order_acquire)) return false;

        const bool compacted{ m_index.compactIfDue(minInterval, now) };
        if(compacted && m_cacheDirty.load(std::memory_order_acquire))
        {
            (void)saveCache();
        }

        return compacted;
    }

    bool BackgroundIndexer::saveCache() const
    {
        std::filesystem::path targetPath{};
        {
            std::lock_guard<std::mutex> stateLock{ m_stateMutex };
            targetPath = m_cachePath;
        }

        if(targetPath.empty()) return false;

        const bool saved{ m_index.saveToFile(targetPath, kSymbolExtractorVersion) };
        if(saved) m_cacheDirty.store(false, std::memory_order_release);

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
        std::lock_guard<std::mutex> stateLock{ m_stateMutex };
        return m_lastStats;
    }

    void BackgroundIndexer::runIndexingPipeline(
        std::filesystem::path workspaceRoot,
        const FileEnumeratorFn enumerator,
        std::filesystem::path cachePath,
        const unsigned int requestedThreads)
    {
        IndexStats stats{};
        if(!cachePath.empty() && !m_stopRequested.load(std::memory_order_acquire))
        {
            stats.m_loadedFromCache = m_index.loadFromFile(cachePath, kSymbolExtractorVersion);
        }

        std::vector<std::string> rawFiles{};
        if(!m_stopRequested.load(std::memory_order_acquire))
        {
            rawFiles = enumerator(workspaceRoot);
        }

        stats.m_totalEnumerated = rawFiles.size();

        std::vector<IndexWorkItem> workQueue{};
        std::unordered_set<std::string> liveRelPaths{};
        liveRelPaths.reserve(rawFiles.size());

        for (const std::string& raw : rawFiles)
        {
            if(m_stopRequested.load(std::memory_order_acquire)) break;

            if(raw.empty()) continue;

            const std::filesystem::path rawPath{ raw };
            const std::filesystem::path fullPath{ rawPath.is_absolute() ? rawPath : (workspaceRoot / rawPath) };
            const std::string relPath{ makeWorkspaceRelativePath(workspaceRoot, fullPath) };
            if(relPath.empty()) continue;

            const Language lang{ detectIndexLanguageFromPath(relPath) };
            if(!isTsLanguageSupported(lang)) continue;

            if(!liveRelPaths.insert(relPath).second) continue;

            ++stats.m_supportedFiles;

            int64_t mtimeNs{ 0LL };
            uint64_t fileSize{ 0ULL };
            if(!readFileMetadata(fullPath, mtimeNs, fileSize))
            {
                ++stats.m_failedFiles;
                continue;
            }

            if(!m_index.needsReindex(relPath, mtimeNs, fileSize))
            {
                ++stats.m_skippedUnchanged;
                continue;
            }

            workQueue.push_back(IndexWorkItem{ fullPath, relPath, lang });
        }

        if(!m_stopRequested.load(std::memory_order_acquire))
        {
            for (const std::string& cachedPath : m_index.getIndexedFilePaths())
            {
                if(!liveRelPaths.contains(cachedPath) && m_index.removeFile(cachedPath))
                {
                    ++stats.m_removedDeleted;
                }
            }
        }

        const unsigned int workerCount{ computeIndexWorkerCount(requestedThreads, workQueue.size()) };
        IndexBatchSharedContext batchCtx{};
        batchCtx.m_index = &m_index;
        batchCtx.m_workQueue = &workQueue;

        batchCtx.m_stopRequested = &m_stopRequested;

        if(workerCount > 0U && !m_stopRequested.load(std::memory_order_acquire))
        {
            std::vector<std::thread> workers{};
            workers.reserve(workerCount);
            for(unsigned int w{ 0U }; w < workerCount; ++w)
            {
                workers.emplace_back(&runIndexBatchWorkerThread, &batchCtx);
            }

            for (std::thread& t : workers)
            {
                if(t.joinable()) t.join();
            }
        }

        stats.m_indexedFiles = batchCtx.m_indexedCount.load(std::memory_order_relaxed);
        stats.m_failedFiles += batchCtx.m_failedCount.load(std::memory_order_relaxed);
        stats.m_cancelled = m_stopRequested.load(std::memory_order_acquire);

        const bool changed{ stats.m_indexedFiles > 0ULL || stats.m_removedDeleted > 0ULL };
        if(!stats.m_cancelled)
        {
            if(changed || m_index.hasPendingCompaction()) m_index.compact();

            if(!cachePath.empty() && (changed || !stats.m_loadedFromCache || m_cacheDirty.load(std::memory_order_acquire)))
            {
                stats.m_savedCache = m_index.saveToFile(cachePath, kSymbolExtractorVersion);
                m_cacheDirty.store(!stats.m_savedCache && changed, std::memory_order_release);
            }
        }
        else if(changed)
        {
            m_cacheDirty.store(true, std::memory_order_release);
        }

        {
            std::lock_guard<std::mutex> stateLock{ m_stateMutex };
            m_lastStats = stats;
        }

        m_isIndexing.store(false, std::memory_order_release);
        m_idleCv.notify_all();
    }
}