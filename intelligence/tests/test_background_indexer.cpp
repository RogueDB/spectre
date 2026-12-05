#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "algorithms/metrics.h"
#include "document/buffer.h"
#include "intelligence/background_indexer.h"
#include "intelligence/symbol_index.h"

namespace
{
    struct ScopedTempDir
    {
        std::filesystem::path m_dir{};

        explicit ScopedTempDir(const std::string& name)
        {
            m_dir = std::filesystem::temp_directory_path() / name;
            std::error_code ec;
            std::filesystem::remove_all(m_dir, ec);
            std::filesystem::create_directories(m_dir, ec);
        }

        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_dir, ec);
        }
    };

    void writeTextFile(const std::filesystem::path& path, const std::string_view content)
    {
        std::error_code ec;
        if (path.has_parent_path())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream ofs{ path, std::ios::binary | std::ios::trunc };
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
}

// =============================================================================
// 1. Standalone Helper Functions (Min, Max, Valid, Invalid, Branches)
// =============================================================================

TEST(BackgroundIndexerTest, ComputeWorkerCountMinMaxAndBranches)
{
    // Zero tasks always returns 0 regardless of requested/hardware threads
    EXPECT_EQ(rogue::computeWorkerCount(0U, 0ULL, 8U), 0U);
    EXPECT_EQ(rogue::computeWorkerCount(4U, 0ULL, 8U), 0U);
    EXPECT_EQ(rogue::computeWorkerCount(std::numeric_limits<unsigned int>::max(), 0ULL, 16U), 0U);

    // Auto (requested == 0): uses N - 1 cores, minimum 1 when hw <= 1
    EXPECT_EQ(rogue::computeWorkerCount(0U, 10ULL, 0U), 1U);
    EXPECT_EQ(rogue::computeWorkerCount(0U, 10ULL, 1U), 1U);
    EXPECT_EQ(rogue::computeWorkerCount(0U, 10ULL, 2U), 1U);
    EXPECT_EQ(rogue::computeWorkerCount(0U, 10ULL, 8U), 7U);

    // Clamped to taskCount when fewer tasks than workers
    EXPECT_EQ(rogue::computeWorkerCount(0U, 3ULL, 16U), 3U);
    EXPECT_EQ(rogue::computeWorkerCount(8U, 2ULL, 16U), 2U);
    EXPECT_EQ(rogue::computeWorkerCount(std::numeric_limits<unsigned int>::max(), 5ULL, 4U), 5U);

    // Explicit requestedThreads respected when <= taskCount
    EXPECT_EQ(rogue::computeWorkerCount(1U, 100ULL, 16U), 1U);
    EXPECT_EQ(rogue::computeWorkerCount(4U, 100ULL, 2U), 4U);
}

TEST(BackgroundIndexerTest, PathHashingCacheResolutionRelativePathAndMetadata)
{
    // hashWorkspacePath64: empty vs distinct paths, deterministic
    EXPECT_EQ(rogue::hashWorkspacePath64(""), 14695981039346656037ULL);
    EXPECT_EQ(rogue::hashWorkspacePath64("/repo/a"), rogue::hashWorkspacePath64("/repo/a"));
    EXPECT_NE(rogue::hashWorkspacePath64("/repo/a"), rogue::hashWorkspacePath64("/repo/b"));

    // resolveIndexCachePath: empty root returns empty; override dir used cleanly
    EXPECT_TRUE(rogue::resolveIndexCachePath("").empty());

    ScopedTempDir tmp{ "rogue_bg_indexer_helpers" };
    const std::filesystem::path cachePath{ rogue::resolveIndexCachePath(tmp.m_dir, tmp.m_dir / "cache_root") };
    EXPECT_EQ(cachePath, tmp.m_dir / "cache_root" / rogue::kDefaultIndexFileName);
    EXPECT_EQ(cachePath.parent_path(), tmp.m_dir / "cache_root" / ".spectre");
    EXPECT_EQ(cachePath.filename(), "spectre.index");

    // Default path (no override) places spectre.index in the workspace root
    const std::filesystem::path defaultCache{ rogue::resolveIndexCachePath(tmp.m_dir) };
    EXPECT_EQ(defaultCache, tmp.m_dir / rogue::kDefaultIndexFileName);

    // makeWorkspaceRelativePath: empty, already relative, inside root, outside root
    EXPECT_EQ(rogue::makeWorkspaceRelativePath(tmp.m_dir, ""), "");
    EXPECT_EQ(rogue::makeWorkspaceRelativePath(tmp.m_dir, "sub\\file.cpp"), "sub/file.cpp");
    EXPECT_EQ(rogue::makeWorkspaceRelativePath("", tmp.m_dir / "a.cpp"),
              rogue::normalizeRelativePath((tmp.m_dir / "a.cpp").generic_string()));
    EXPECT_EQ(rogue::makeWorkspaceRelativePath(tmp.m_dir, tmp.m_dir / "src" / "main.cpp"), "src/main.cpp");

    // readFileMetadata: empty, missing, directory (not regular file), valid empty & populated file
    int64_t mtimeNs{ 99LL };
    uint64_t fileSize{ 99ULL };
    EXPECT_FALSE(rogue::readFileMetadata("", mtimeNs, fileSize));
    EXPECT_EQ(mtimeNs, 0LL);
    EXPECT_EQ(fileSize, 0ULL);

    EXPECT_FALSE(rogue::readFileMetadata(tmp.m_dir / "missing.cpp", mtimeNs, fileSize));
    EXPECT_FALSE(rogue::readFileMetadata(tmp.m_dir, mtimeNs, fileSize)); // directory

    const std::filesystem::path emptyFile{ tmp.m_dir / "empty.cpp" };
    writeTextFile(emptyFile, "");
    ASSERT_TRUE(rogue::readFileMetadata(emptyFile, mtimeNs, fileSize));
    EXPECT_EQ(fileSize, 0ULL);

    const std::filesystem::path nonEmptyFile{ tmp.m_dir / "code.cpp" };
    writeTextFile(nonEmptyFile, "int x = 1;\n");
    ASSERT_TRUE(rogue::readFileMetadata(nonEmptyFile, mtimeNs, fileSize));
    EXPECT_EQ(fileSize, 11ULL);
}

// =============================================================================
// 2. BackgroundIndexer: Invalid Starts, Parallel Indexing, Cache & Pruning
// =============================================================================

TEST(BackgroundIndexerTest, InvalidStartArgsAndIdleSaveCacheBranches)
{
    rogue::RepoSymbolIndex index;
    rogue::BackgroundIndexer indexer{ index };

    EXPECT_FALSE(indexer.isIndexing());
    EXPECT_FALSE(indexer.saveCache()); // No cache path configured yet
    EXPECT_TRUE(indexer.workspaceRoot().empty());
    EXPECT_TRUE(indexer.cachePath().empty());

    // Invalid start arguments
    EXPECT_FALSE(indexer.startIndexing("", [](const std::filesystem::path&) { return std::vector<std::string>{}; }));
    EXPECT_FALSE(indexer.startIndexing("/tmp/root", nullptr));
    EXPECT_FALSE(indexer.isIndexing());

    // Safe no-ops when idle
    indexer.waitForIdle();
    indexer.stop();
}

TEST(BackgroundIndexerTest, MultiThreadIndexingCacheHitIncrementalUpdateAndDeletedPruning)
{
    ScopedTempDir tmp{ "rogue_bg_indexer_pipeline" };
    const std::filesystem::path repoDir{ tmp.m_dir / "repo" };
    const std::filesystem::path cachePath{ tmp.m_dir / "cache" / "symbols.index" };

    writeTextFile(repoDir / "a.cpp", "class Alpha { public: int m_a; void run(); };\n");
    writeTextFile(repoDir / "b.go", "package demo\nfunc GoFn() {}\n");
    writeTextFile(repoDir / "c.py", "def py_fn():\n    pass\n");
    writeTextFile(repoDir / "d.proto", "syntax = \"proto3\";\nmessage Msg { string id = 1; }\n");
    writeTextFile(repoDir / "README.md", "# ignored non-code file\n");
    writeTextFile(repoDir / "NOTES.txt", "ignored non-code file\n");

    auto enumerateAll = [&](const std::filesystem::path&) -> std::vector<std::string> {
        return {
            "",               // empty ignored
            "a.cpp",
            "a.cpp",          // duplicate path deduplicated
            "b.go",
            "c.py",
            "d.proto",
            "NOTES.txt",      // unsupported language skipped
            "ghost.cpp"       // missing on disk -> counted in failedFiles
        };
    };

    // Pass 1: Cold index across 3 worker threads, compacts and saves cache
    {
        rogue::RepoSymbolIndex index;
        rogue::BackgroundIndexer indexer{ index };

        ASSERT_TRUE(indexer.startIndexing(repoDir, enumerateAll, cachePath, 3U));
        indexer.waitForIdle();

        const rogue::IndexStats st{ indexer.getLastStats() };
        EXPECT_FALSE(st.m_cancelled);
        EXPECT_FALSE(st.m_loadedFromCache);
        EXPECT_TRUE(st.m_savedCache);
        EXPECT_EQ(st.m_supportedFiles, 5ULL); // a.cpp, b.go, c.py, d.proto, ghost.cpp
        EXPECT_EQ(st.m_indexedFiles, 4ULL);
        EXPECT_EQ(st.m_failedFiles, 1ULL);    // ghost.cpp
        EXPECT_EQ(st.m_skippedUnchanged, 0ULL);
        EXPECT_EQ(st.m_removedDeleted, 0ULL);

        EXPECT_FALSE(index.hasPendingCompaction());
        EXPECT_EQ(index.fileCount(), 4ULL);
        EXPECT_EQ(index.getDefinitionsByName("Alpha").size(), 1ULL);
        EXPECT_EQ(index.getDefinitionsByName("GoFn").size(), 1ULL);
        EXPECT_EQ(index.getDefinitionsByName("py_fn").size(), 1ULL);
        EXPECT_EQ(index.getDefinitionsByName("Msg").size(), 1ULL);
        EXPECT_TRUE(indexer.saveCache());
    }

    // Pass 2: Warm cache load — unchanged files skipped, deleted file pruned, modified file reindexed
    std::error_code ec;
    std::filesystem::remove(repoDir / "c.py", ec);
    writeTextFile(repoDir / "b.go", "package demo\nfunc GoFnUpdated() {}\nfunc SecondGo() {}\n");

    auto enumerateAfterChange = [&](const std::filesystem::path&) -> std::vector<std::string> {
        return { "a.cpp", "b.go", "d.proto" };
    };

    {
        rogue::RepoSymbolIndex index;
        rogue::BackgroundIndexer indexer{ index };

        ASSERT_TRUE(indexer.startIndexing(repoDir, enumerateAfterChange, cachePath, 0U));
        indexer.waitForIdle();

        const rogue::IndexStats st{ indexer.getLastStats() };
        EXPECT_TRUE(st.m_loadedFromCache);
        EXPECT_TRUE(st.m_savedCache);
        EXPECT_EQ(st.m_skippedUnchanged, 2ULL); // a.cpp, d.proto
        EXPECT_EQ(st.m_indexedFiles, 1ULL);     // b.go
        EXPECT_EQ(st.m_removedDeleted, 1ULL);   // c.py

        EXPECT_EQ(index.fileCount(), 3ULL);
        EXPECT_TRUE(index.getDefinitionsByName("py_fn").empty());
        EXPECT_TRUE(index.getDefinitionsByName("GoFn").empty());
        EXPECT_EQ(index.getDefinitionsByName("GoFnUpdated").size(), 1ULL);
    }
}

// =============================================================================
// 3. Single-File Refresh, Removal, Timer Compaction & Cancellation
// =============================================================================

TEST(BackgroundIndexerTest, RefreshBufferRefreshFileRemoveAndTickCompaction)
{
    ScopedTempDir tmp{ "rogue_bg_indexer_refresh" };
    const std::filesystem::path repoDir{ tmp.m_dir / "repo" };
    writeTextFile(repoDir / "live.cpp", "void onDisk() {}\n");

    rogue::RepoSymbolIndex index;
    rogue::BackgroundIndexer indexer{ index };

    // Initialize workspaceRoot via empty start
    ASSERT_TRUE(indexer.startIndexing(repoDir, [](const std::filesystem::path&) { return std::vector<std::string>{}; }));
    indexer.waitForIdle();

    // refreshBuffer: unsupported language and empty path rejected
    rogue::Buffer txtBuf;
    txtBuf.m_filePath = "notes.txt";
    txtBuf.m_language = rogue::Language::None;
    EXPECT_FALSE(indexer.refreshBuffer(txtBuf));

    rogue::Buffer namelessCpp;
    namelessCpp.m_language = rogue::Language::Cpp;
    EXPECT_FALSE(indexer.refreshBuffer(namelessCpp));

    // refreshBuffer: valid live edit updates index immediately
    rogue::Buffer cppBuf;
    cppBuf.m_filePath = (repoDir / "live.cpp").string();
    cppBuf.m_language = rogue::Language::Cpp;
    cppBuf.m_data.insert("void fromBuffer() {}\n");
    ASSERT_TRUE(indexer.refreshBuffer(cppBuf, "", 123LL));
    EXPECT_EQ(index.getDefinitionsByName("fromBuffer").size(), 1ULL);
    EXPECT_TRUE(index.hasPendingCompaction());

    // tickCompaction: before interval returns false; after interval compacts
    const auto now{ std::chrono::steady_clock::now() };
    EXPECT_FALSE(indexer.tickCompaction(std::chrono::seconds(60), now));
    EXPECT_TRUE(indexer.tickCompaction(std::chrono::seconds(1), now + std::chrono::seconds(5)));
    EXPECT_FALSE(index.hasPendingCompaction());

    // refreshFile: empty rejected; valid disk file replaces buffer version
    EXPECT_FALSE(indexer.refreshFile(""));
    ASSERT_TRUE(indexer.refreshFile(repoDir / "live.cpp"));
    EXPECT_TRUE(index.getDefinitionsByName("fromBuffer").empty());
    EXPECT_EQ(index.getDefinitionsByName("onDisk").size(), 1ULL);

    // refreshFile on deleted file removes it from index
    std::error_code ec;
    std::filesystem::remove(repoDir / "live.cpp", ec);
    EXPECT_TRUE(indexer.refreshFile(repoDir / "live.cpp"));
    EXPECT_FALSE(indexer.refreshFile(repoDir / "live.cpp")); // Already removed
    EXPECT_TRUE(index.getDefinitionsByName("onDisk").empty());

    // removeFile: empty and missing return false
    EXPECT_FALSE(indexer.removeFile(""));
    EXPECT_FALSE(indexer.removeFile("nonexistent.cpp"));
}

TEST(BackgroundIndexerTest, StopCancelsActiveRunCleanlyAndBlocksCompactionWhileIndexing)
{
    ScopedTempDir tmp{ "rogue_bg_indexer_cancel" };
    const std::filesystem::path repoDir{ tmp.m_dir / "repo" };
    writeTextFile(repoDir / "a.cpp", "void a() {}\n");

    rogue::RepoSymbolIndex index;
    rogue::BackgroundIndexer indexer{ index };

    std::atomic<bool> inEnumerator{ false };
    std::atomic<bool> releaseEnumerator{ false };

    auto slowEnumerator = [&](const std::filesystem::path&) -> std::vector<std::string> {
        inEnumerator.store(true, std::memory_order_release);
        while (!releaseEnumerator.load(std::memory_order_acquire))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return { "a.cpp" };
    };

    ASSERT_TRUE(indexer.startIndexing(repoDir, slowEnumerator));
    while (!inEnumerator.load(std::memory_order_acquire))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    EXPECT_TRUE(indexer.isIndexing());
    // tickCompaction returns false while indexing is active
    EXPECT_FALSE(indexer.tickCompaction(std::chrono::seconds(0)));

    // Release enumerator and cancel
    releaseEnumerator.store(true, std::memory_order_release);
    indexer.stop();

    EXPECT_FALSE(indexer.isIndexing());
}
