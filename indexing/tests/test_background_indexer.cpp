#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "ast/ast.h"
#include "indexing/background_indexer.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        class ScopedTsParser
        {
        public:
            ScopedTsParser() noexcept
                : m_parser{ ts_parser_new() }
            {
            }

            ~ScopedTsParser() noexcept
            {
                if(m_parser != nullptr)
                {
                    ts_parser_delete(m_parser);
                }
            }

            ScopedTsParser(const ScopedTsParser&) = delete;
            ScopedTsParser& operator=(const ScopedTsParser&) = delete;

            [[nodiscard]] TSParser* get() const noexcept
            {
                return m_parser;
            }

        private:
            TSParser* m_parser{ nullptr };
        };

        class TempWorkspace
        {
        public:
            TempWorkspace()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_background_indexer_tests" };
                std::filesystem::create_directories(base);
                m_root = base / "ws";
                std::filesystem::remove_all(m_root);

                std::filesystem::create_directories(m_root);
            }

            ~TempWorkspace()
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_root, ec);
            }

            [[nodiscard]] const std::filesystem::path& root() const noexcept
            {
                return m_root;
            }

            [[nodiscard]] std::filesystem::path writeFile(const std::string_view relPath, const std::string_view content) const
            {
                const std::filesystem::path full{ m_root / relPath };
                if(full.has_parent_path())
                {
                    std::filesystem::create_directories(full.parent_path());
                }

                std::ofstream out{ full, std::ios::binary };
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
                return full;
            }

        private:
            std::filesystem::path m_root{};
        };

        std::vector<std::string> emptyEnumerator(const std::filesystem::path&)
        {
            return {};
        }

        std::vector<std::string> customFileEnumerator(const std::filesystem::path& root)
        {
            const std::filesystem::path p{ root / "custom_src.cpp" };
            if(std::filesystem::exists(p))
            {
                return { p.string() };
            }

            return {};
        }
    }

    // =========================================================================
    // 1. Free Helper Functions
    // =========================================================================

    TEST(BackgroundIndexerTest, LanguageDetectionAndSkippedDirectories)
    {
        // Empty & unrecognized extensions -> Language::None
        EXPECT_EQ(detectIndexLanguageFromPath(""), Language::None);
        EXPECT_EQ(detectIndexLanguageFromPath("README"), Language::None);
        EXPECT_EQ(detectIndexLanguageFromPath("archive.tar.gz"), Language::None);

        // Supported source extensions
        EXPECT_NE(detectIndexLanguageFromPath("src/main.cpp"), Language::None);
        EXPECT_NE(detectIndexLanguageFromPath("src/header.h"), Language::None);
        EXPECT_NE(detectIndexLanguageFromPath("src/lib.rs"), Language::None);
        EXPECT_NE(detectIndexLanguageFromPath("src/app.go"), Language::None);

        EXPECT_NE(detectIndexLanguageFromPath("src/script.py"), Language::None);

        // Skipped directories: hidden/VCS/build/cache vs empty or normal source dirs
        EXPECT_FALSE(shouldSkipIndexedDirectory(""));
        EXPECT_TRUE(shouldSkipIndexedDirectory(".git"));
        EXPECT_TRUE(shouldSkipIndexedDirectory(".spectre"));
        EXPECT_TRUE(shouldSkipIndexedDirectory("node_modules"));

        EXPECT_TRUE(shouldSkipIndexedDirectory("bazel-out"));

        EXPECT_FALSE(shouldSkipIndexedDirectory("src"));
        EXPECT_FALSE(shouldSkipIndexedDirectory("indexing"));
        EXPECT_FALSE(shouldSkipIndexedDirectory("driver"));
    }

    TEST(BackgroundIndexerTest, EnumerationWorkerCountCacheAndRelativePaths)
    {
        // Empty / missing workspace enumeration
        EXPECT_TRUE(enumerateWorkspaceSourceFiles("").empty());
        EXPECT_TRUE(enumerateWorkspaceSourceFiles("/nonexistent/workspace/dir/xyz").empty());

        TempWorkspace ws{};
        (void)ws.writeFile("src/alpha.cpp", "int a = 1;\n");
        (void)ws.writeFile(".git/ignored.cpp", "int g = 2;\n");
        (void)ws.writeFile("sub/nested/beta.py", "x = 3\n");

        const std::vector<std::string> files{ enumerateWorkspaceSourceFiles(ws.root()) };
        EXPECT_GE(files.size(), 2ULL);
        bool sawAlpha{ false };
        bool sawBeta{ false };

        bool sawGit{ false };
        for(const std::string& f : files)
        {
            if(f.find("alpha.cpp") != std::string::npos) sawAlpha = true;

            if(f.find("beta.py") != std::string::npos) sawBeta = true;

            if(f.find(".git") != std::string::npos) sawGit = true;
        }
        EXPECT_TRUE(sawAlpha);

        EXPECT_TRUE(sawBeta);
        EXPECT_FALSE(sawGit);

        // computeIndexWorkerCount: 0 tasks -> 0; valid task counts & clamp bounds
        EXPECT_EQ(computeIndexWorkerCount(0U, 0ULL, 8U), 0U);
        EXPECT_EQ(computeIndexWorkerCount(4U, 0ULL, 8U), 0U);
        EXPECT_EQ(computeIndexWorkerCount(0U, 10ULL, 1U), 1U);
        EXPECT_EQ(computeIndexWorkerCount(0U, 10ULL, 8U), 7U);

        EXPECT_EQ(computeIndexWorkerCount(2U, 10ULL, 8U), 2U);
        EXPECT_GE(computeIndexWorkerCount(128U, 10ULL, 8U), 1U);

        // resolveIndexCachePath: default vs cache-root override
        const std::filesystem::path defaultCache{ resolveIndexCachePath(ws.root()) };
        EXPECT_FALSE(defaultCache.empty());
        EXPECT_NE(defaultCache.string().find(std::string{ kDefaultIndexFileName }), std::string::npos);

        const std::filesystem::path cacheRootOverride{ ws.root() / "custom_cache" };
        const std::filesystem::path resolvedOverride{ resolveIndexCachePath(ws.root(), cacheRootOverride) };
        EXPECT_EQ(resolvedOverride, cacheRootOverride / kDefaultIndexFileName);

        // makeWorkspaceRelativePath
        const std::string rel{ makeWorkspaceRelativePath(ws.root(), ws.root() / "src/alpha.cpp") };
        EXPECT_EQ(rel, "src/alpha.cpp");
        EXPECT_EQ(makeWorkspaceRelativePath(ws.root(), ""), "");
    }

    TEST(BackgroundIndexerTest, FileMetadataAndBatchWorkerThread)
    {
        int64_t mtime{ 0LL };
        uint64_t size{ 0ULL };

        // Missing file -> false
        EXPECT_FALSE(readFileMetadata("/nonexistent/file/path.cpp", mtime, size));

        TempWorkspace ws{};
        const std::string content{ "int add(int x, int y) { return x + y; }\n" };
        const std::filesystem::path filePath{ ws.writeFile("math.cpp", content) };
        EXPECT_TRUE(readFileMetadata(filePath, mtime, size));

        EXPECT_EQ(size, content.size());

        // Null context to runIndexBatchWorkerThread is a safe no-op
        runIndexBatchWorkerThread(nullptr);

        // Batch worker processes items and updates atomic counters
        RepoSymbolIndex index{};
        const std::vector<IndexWorkItem> queue{
            IndexWorkItem{ filePath, "math.cpp", detectIndexLanguageFromPath("math.cpp") },
            IndexWorkItem{ ws.root() / "does_not_exist.cpp", "does_not_exist.cpp", Language::Cpp }
        };

        std::atomic<bool> stopFlag{ false };
        IndexBatchSharedContext ctx{};
        ctx.m_index = &index;
        ctx.m_workQueue = &queue;

        ctx.m_stopRequested = &stopFlag;

        runIndexBatchWorkerThread(&ctx);
        EXPECT_GE(ctx.m_nextIdx.load(), queue.size());
        EXPECT_GE(ctx.m_indexedCount.load() + ctx.m_failedCount.load(), 1ULL);
    }

    // =========================================================================
    // 2. BackgroundIndexer Lifecycle, AST Refresh, Compaction & Cache
    // =========================================================================

    TEST(BackgroundIndexerTest, LifecycleStartStopWaitAndCustomEnumerator)
    {
        RepoSymbolIndex index{};
        BackgroundIndexer indexer{ index };

        EXPECT_FALSE(indexer.isIndexing());
        EXPECT_FALSE(indexer.isCacheDirty());

        // Calling stop / waitForIdle when idle is safe
        indexer.stop();
        indexer.waitForIdle();
        EXPECT_FALSE(indexer.isIndexing());

        TempWorkspace ws{};
        (void)ws.writeFile("custom_src.cpp", "struct CustomType { int value; };\n");
        const std::filesystem::path cacheFile{ ws.root() / ".spectre/test.index" };

        EXPECT_TRUE(indexer.startIndexing(ws.root(), &customFileEnumerator, cacheFile, 2U));
        indexer.waitForIdle();
        EXPECT_FALSE(indexer.isIndexing());

        const IndexStats stats{ indexer.getLastStats() };
        EXPECT_GE(stats.m_totalEnumerated, 1ULL);
        EXPECT_GE(stats.m_indexedFiles, 1ULL);
        EXPECT_FALSE(stats.m_cancelled);

        // Empty enumerator run
        EXPECT_TRUE(indexer.startIndexing(ws.root(), &emptyEnumerator, cacheFile, 1U));
        indexer.waitForIdle();
        EXPECT_EQ(indexer.getLastStats().m_totalEnumerated, 0ULL);

        // Second startIndexing loads cached index from disk
        EXPECT_TRUE(indexer.startIndexing(ws.root(), &customFileEnumerator, cacheFile, 1U));
        indexer.waitForIdle();
        EXPECT_TRUE(indexer.getLastStats().m_loadedFromCache);
    }

    TEST(BackgroundIndexerTest, RefreshFromParsedTreeRemoveFileCompactionAndSaveCache)
    {
        RepoSymbolIndex index{};
        BackgroundIndexer indexer{ index };

        // Null tree / empty source / Language::None / empty path fail cleanly
        EXPECT_FALSE(indexer.refreshFromParsedTree(nullptr, "int x = 1;", Language::Cpp, "a.cpp"));
        EXPECT_FALSE(indexer.refreshFromParsedTree(nullptr, "", Language::Cpp, "a.cpp"));

        ScopedTsParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        const std::string src{
            "struct LiveWidget {\n"
            "    int count;\n"
            "    void draw() {}\n"
            "};\n"
        };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };

        ASSERT_NE(tree, nullptr);

        EXPECT_FALSE(indexer.refreshFromParsedTree(tree.get(), src, Language::Cpp, ""));
        EXPECT_TRUE(indexer.refreshFromParsedTree(tree.get(), src, Language::Cpp, "widget.cpp", 999LL));
        EXPECT_TRUE(indexer.isCacheDirty());
        EXPECT_GE(index.symbolCount(), 1ULL);

        // Compaction tick: large interval skips, zero interval compacts
        EXPECT_FALSE(indexer.tickCompaction(std::chrono::hours{ 24 }, std::chrono::steady_clock::now()));
        EXPECT_TRUE(indexer.tickCompaction(std::chrono::seconds{ 0 }, std::chrono::steady_clock::now()));

        // saveCache without configured cache path fails; with cache path succeeds
        EXPECT_FALSE(indexer.saveCache());

        TempWorkspace ws{};
        const std::filesystem::path cacheFile{ ws.root() / "cache/symbols.bin" };
        EXPECT_TRUE(indexer.startIndexing(ws.root(), &emptyEnumerator, cacheFile, 1U));
        indexer.waitForIdle();

        EXPECT_TRUE(indexer.refreshFromParsedTree(tree.get(), src, Language::Cpp, "widget.cpp", 999LL));
        EXPECT_TRUE(indexer.saveCache());
        EXPECT_TRUE(std::filesystem::exists(cacheFile));

        // removeFile: existing vs missing
        EXPECT_TRUE(indexer.removeFile("widget.cpp"));
        EXPECT_FALSE(indexer.removeFile("widget.cpp"));
    }
}