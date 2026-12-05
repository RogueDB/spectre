#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "algorithms/metrics.h"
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

    rogue::IndexedSymbol makeSymbol(
        std::string name,
        const rogue::SymbolKind kind,
        std::string ownerType,
        std::string returnType,
        const uint32_t lineNumber,
        const uint32_t column,
        std::string signature,
        const bool isImpl = false)
    {
        rogue::IndexedSymbol sym;
        sym.m_name = std::move(name);
        sym.m_kind = kind;
        sym.m_ownerType = std::move(ownerType);
        sym.m_returnType = std::move(returnType);
        sym.m_lineNumber = lineNumber;
        sym.m_column = column;
        sym.m_signature = std::move(signature);
        sym.m_isImplementation = isImpl;
        return sym;
    }

    uint64_t computeFnv1a64(const uint8_t* data, const size_t size) noexcept
    {
        uint64_t hash{ 14695981039346656037ULL };
        for (size_t i{ 0ULL }; i < size; ++i)
        {
            hash ^= static_cast<uint64_t>(data[i]);
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    void appendU8(std::vector<uint8_t>& buf, const uint8_t v)
    {
        buf.push_back(v);
    }

    void appendU32(std::vector<uint8_t>& buf, const uint32_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    }

    void appendU64(std::vector<uint8_t>& buf, const uint64_t v)
    {
        for (uint32_t shift{ 0U }; shift < 64U; shift += 8U)
        {
            buf.push_back(static_cast<uint8_t>((v >> shift) & 0xFFULL));
        }
    }

    void appendString(std::vector<uint8_t>& buf, const std::string_view s)
    {
        appendU32(buf, static_cast<uint32_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    }

    void patchU32(std::vector<uint8_t>& buf, const size_t offset, const uint32_t v)
    {
        buf[offset] = static_cast<uint8_t>(v & 0xFFU);
        buf[offset + 1ULL] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
        buf[offset + 2ULL] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
        buf[offset + 3ULL] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
    }

    // Recomputes trailing FNV-1a64 so structural validation branches are reached past the checksum guard
    std::vector<uint8_t> finalizeWithChecksum(std::vector<uint8_t> payload)
    {
        const uint64_t checksum{ computeFnv1a64(payload.data(), payload.size()) };
        appendU64(payload, checksum);
        return payload;
    }

    std::vector<uint8_t> makeHeader(
        const uint32_t formatVersion,
        const uint32_t extractorVersion,
        const uint32_t stringPoolCount,
        const uint32_t fileCount,
        const uint32_t nextFileId,
        const std::string_view magic = "RGI2")
    {
        std::vector<uint8_t> buf;
        buf.insert(buf.end(), magic.begin(), magic.end());
        appendU32(buf, formatVersion);
        appendU32(buf, extractorVersion);
        appendU32(buf, stringPoolCount);
        appendU32(buf, fileCount);
        appendU32(buf, nextFileId);
        return buf;
    }
}

// =============================================================================
// 1. normalizeRelativePath
// =============================================================================

TEST(SymbolIndexTest, NormalizeRelativePathBoundariesAndBranches)
{
    EXPECT_EQ(rogue::normalizeRelativePath(""), "");
    EXPECT_EQ(rogue::normalizeRelativePath("a"), "a");
    EXPECT_EQ(rogue::normalizeRelativePath("/"), "/");
    EXPECT_EQ(rogue::normalizeRelativePath("\\"), "/");
    EXPECT_EQ(rogue::normalizeRelativePath("."), "");
    EXPECT_EQ(rogue::normalizeRelativePath("./"), "");
    EXPECT_EQ(rogue::normalizeRelativePath(".\\"), "");
    EXPECT_EQ(rogue::normalizeRelativePath("././.\\.\\"), "");
    EXPECT_EQ(rogue::normalizeRelativePath("///a\\\\\\b/\\/c.cpp"), "/a/b/c.cpp");
    EXPECT_EQ(rogue::normalizeRelativePath("./menus//menu_common.h"), "menus/menu_common.h");
    EXPECT_EQ(rogue::normalizeRelativePath(".\\.\\document\\buffer.cpp"), "document/buffer.cpp");
    EXPECT_EQ(rogue::normalizeRelativePath("a/./b.h"), "a/b.h");
}

// =============================================================================
// 2. FilePathTable
// =============================================================================

TEST(SymbolIndexTest, FilePathTableMinMaxInvalidValidAndBranches)
{
    rogue::FilePathTable table;
    EXPECT_EQ(table.size(), 0ULL);
    EXPECT_EQ(table.nextId(), 1U);

    // Invalid lookups & assignments
    EXPECT_EQ(table.getOrAssign(""), rogue::FilePathTable::kInvalidId);
    EXPECT_EQ(table.findId(""), rogue::FilePathTable::kInvalidId);
    EXPECT_EQ(table.findId("missing.cpp"), rogue::FilePathTable::kInvalidId);
    EXPECT_EQ(table.findPath(rogue::FilePathTable::kInvalidId), "");
    EXPECT_EQ(table.findPath(1U), "");
    EXPECT_EQ(table.findPath(std::numeric_limits<uint32_t>::max()), "");
    EXPECT_FALSE(table.remove(rogue::FilePathTable::kInvalidId));
    EXPECT_FALSE(table.remove(1U));
    EXPECT_FALSE(table.remove(std::numeric_limits<uint32_t>::max()));

    // Auto-incrementing getOrAssign + idempotent lookup
    const uint32_t idA{ table.getOrAssign("a.cpp") };
    const uint32_t idB{ table.getOrAssign("b.cpp") };
    EXPECT_EQ(idA, 1U);
    EXPECT_EQ(idB, 2U);
    EXPECT_EQ(table.size(), 2ULL);
    EXPECT_EQ(table.nextId(), 3U);
    EXPECT_EQ(table.getOrAssign("a.cpp"), idA);
    EXPECT_EQ(table.nextId(), 3U);
    EXPECT_EQ(table.findId("a.cpp"), idA);
    EXPECT_EQ(table.findId("b.cpp"), idB);
    EXPECT_EQ(table.findPath(idA), "a.cpp");
    EXPECT_EQ(table.findPath(idB), "b.cpp");

    // Removal and re-insertion increments ID rather than reusing removed slot
    EXPECT_TRUE(table.remove(idA));
    EXPECT_FALSE(table.remove(idA));
    EXPECT_EQ(table.size(), 1ULL);
    EXPECT_EQ(table.findId("a.cpp"), rogue::FilePathTable::kInvalidId);
    EXPECT_EQ(table.findPath(idA), "");
    EXPECT_EQ(table.getOrAssign("a.cpp"), 3U);
    EXPECT_EQ(table.nextId(), 4U);

    // insertExact: invalid cases (zero ID, empty path, duplicate ID, duplicate path)
    EXPECT_FALSE(table.insertExact(rogue::FilePathTable::kInvalidId, "c.cpp"));
    EXPECT_FALSE(table.insertExact(10U, ""));
    EXPECT_FALSE(table.insertExact(idB, "c.cpp"));
    EXPECT_FALSE(table.insertExact(10U, "b.cpp"));

    // insertExact: valid ID < nextId (does not advance nextId) and ID >= nextId (advances nextId)
    EXPECT_TRUE(table.insertExact(1U, "reclaimed.cpp"));
    EXPECT_EQ(table.nextId(), 4U);
    EXPECT_EQ(table.findId("reclaimed.cpp"), 1U);

    constexpr uint32_t kNearMaxId{ std::numeric_limits<uint32_t>::max() - 1U };
    EXPECT_TRUE(table.insertExact(kNearMaxId, "high.cpp"));
    EXPECT_EQ(table.nextId(), std::numeric_limits<uint32_t>::max());
    EXPECT_EQ(table.findPath(kNearMaxId), "high.cpp");

    // setNextId: smaller or equal is ignored; larger updates
    table.clear();
    EXPECT_EQ(table.size(), 0ULL);
    EXPECT_EQ(table.nextId(), 1U);
    table.setNextId(0U);
    EXPECT_EQ(table.nextId(), 1U);
    table.setNextId(1U);
    EXPECT_EQ(table.nextId(), 1U);
    table.setNextId(42U);
    EXPECT_EQ(table.nextId(), 42U);
    table.setNextId(10U);
    EXPECT_EQ(table.nextId(), 42U);
    table.setNextId(std::numeric_limits<uint32_t>::max());
    EXPECT_EQ(table.nextId(), std::numeric_limits<uint32_t>::max());
}

// =============================================================================
// 3. CompactStringTable
// =============================================================================

TEST(SymbolIndexTest, CompactStringTableMinMaxInvalidValidAndBranches)
{
    rogue::CompactStringTable table;
    EXPECT_EQ(table.sortedCount(), 1ULL);
    EXPECT_EQ(table.stagedCount(), 0ULL);
    EXPECT_EQ(table.totalCount(), 1ULL);
    EXPECT_FALSE(table.hasStaged());
    EXPECT_EQ(table.resolve(rogue::CompactStringTable::kEmptyId), "");
    EXPECT_EQ(table.resolve(1U), "");
    EXPECT_EQ(table.resolve(rogue::CompactStringTable::kInvalidId), "");

    // Empty string always returns ID 0 without staging
    EXPECT_EQ(table.intern(""), rogue::CompactStringTable::kEmptyId);
    EXPECT_FALSE(table.hasStaged());

    // Stage multiple strings including duplicates
    const uint32_t zId{ table.intern("zebra") };
    const uint32_t aId1{ table.intern("alpha") };
    const uint32_t aId2{ table.intern("alpha") };
    const uint32_t deadId{ table.intern("obsolete") };

    EXPECT_EQ(zId, 1U);
    EXPECT_EQ(aId1, 2U);
    EXPECT_EQ(aId2, 3U);
    EXPECT_EQ(deadId, 4U);
    EXPECT_TRUE(table.hasStaged());
    EXPECT_EQ(table.stagedCount(), 4ULL);
    EXPECT_EQ(table.totalCount(), 5ULL);
    EXPECT_EQ(table.resolve(zId), "zebra");
    EXPECT_EQ(table.resolve(aId2), "alpha");
    EXPECT_EQ(table.resolve(5U), "");

    // findAllIds clears pre-existing outIds, handles empty, staged duplicates, and misses
    std::vector<uint32_t> foundIds{ 99U, 100U };
    table.findAllIds("", foundIds);
    ASSERT_EQ(foundIds.size(), 1ULL);
    EXPECT_EQ(foundIds[0], rogue::CompactStringTable::kEmptyId);

    table.findAllIds("alpha", foundIds);
    ASSERT_EQ(foundIds.size(), 2ULL);
    EXPECT_EQ(foundIds[0], aId1);
    EXPECT_EQ(foundIds[1], aId2);

    table.findAllIds("not_present", foundIds);
    EXPECT_TRUE(foundIds.empty());

    // Compact with deadId unmarked -> prunes dead, sorts, collapses duplicates
    std::vector<bool> liveMask(table.totalCount(), true);
    liveMask[deadId] = false;
    const std::vector<uint32_t> remap{ table.compact(liveMask) };

    EXPECT_FALSE(table.hasStaged());
    EXPECT_EQ(table.sortedCount(), 3ULL); // "", "alpha", "zebra"
    EXPECT_EQ(remap[0], 0U);
    EXPECT_EQ(remap[aId1], 1U);
    EXPECT_EQ(remap[aId2], 1U);
    EXPECT_EQ(remap[zId], 2U);
    EXPECT_EQ(remap[deadId], rogue::CompactStringTable::kInvalidId);

    // Post-compaction binary search hits sorted pool directly without staging
    EXPECT_EQ(table.intern("alpha"), 1U);
    EXPECT_EQ(table.intern("zebra"), 2U);
    EXPECT_FALSE(table.hasStaged());

    table.findAllIds("zebra", foundIds);
    ASSERT_EQ(foundIds.size(), 1ULL);
    EXPECT_EQ(foundIds[0], 2U);

    // Compact with empty liveMask prunes everything except "" at ID 0
    const std::vector<uint32_t> pruneAllRemap{ table.compact({}) };
    EXPECT_EQ(table.sortedCount(), 1ULL);
    EXPECT_EQ(pruneAllRemap[0], 0U);
    EXPECT_EQ(pruneAllRemap[1], rogue::CompactStringTable::kInvalidId);
    EXPECT_EQ(pruneAllRemap[2], rogue::CompactStringTable::kInvalidId);

    // loadSortedPool: invalid pools rejected without corrupting existing state
    EXPECT_FALSE(table.loadSortedPool({}));
    EXPECT_FALSE(table.loadSortedPool({ "nonempty_zero" }));
    EXPECT_FALSE(table.loadSortedPool({ "", "b", "a" }));
    EXPECT_FALSE(table.loadSortedPool({ "", "a", "a" }));

    // loadSortedPool: valid min pool {""} and multi-element pool clear staged entries
    table.intern("temp_staged");
    EXPECT_TRUE(table.hasStaged());
    EXPECT_TRUE(table.loadSortedPool({ "" }));
    EXPECT_FALSE(table.hasStaged());
    EXPECT_EQ(table.sortedCount(), 1ULL);

    EXPECT_TRUE(table.loadSortedPool({ "", "a", "m", "z" }));
    EXPECT_EQ(table.sortedStrings().size(), 4ULL);
    EXPECT_EQ(table.resolve(2U), "m");

    table.clear();
    EXPECT_EQ(table.totalCount(), 1ULL);
    EXPECT_EQ(table.resolve(0U), "");
}

// =============================================================================
// 4. RepoSymbolIndex: Mutation, Queries, Compaction & Timer
// =============================================================================

TEST(SymbolIndexTest, RepoSymbolIndexEmptyInvalidAndBoundaryQueries)
{
    rogue::RepoSymbolIndex index;
    EXPECT_EQ(index.fileCount(), 0ULL);
    EXPECT_EQ(index.symbolCount(), 0ULL);
    EXPECT_FALSE(index.hasPendingCompaction());
    EXPECT_EQ(index.stringPoolSize(), 1ULL);
    EXPECT_EQ(index.stagedStringCount(), 0ULL);
    EXPECT_FALSE(index.compact());
    EXPECT_FALSE(index.compactIfDue(std::chrono::seconds(0)));

    EXPECT_EQ(index.getFileId(""), rogue::FilePathTable::kInvalidId);
    EXPECT_EQ(index.getFileId("missing.cpp"), rogue::FilePathTable::kInvalidId);
    EXPECT_EQ(index.getFilePath(0U), "");
    EXPECT_EQ(index.getFilePath(std::numeric_limits<uint32_t>::max()), "");
    EXPECT_TRUE(index.needsReindex("", 0LL, 0ULL));
    EXPECT_TRUE(index.needsReindex("missing.cpp", 0LL, 0ULL));
    EXPECT_TRUE(index.getFileImports("").empty());
    EXPECT_TRUE(index.getFileImports("missing.cpp").empty());
    EXPECT_TRUE(index.getFileSymbols("").empty());
    EXPECT_TRUE(index.getFileSymbols("missing.cpp").empty());
    EXPECT_TRUE(index.getMembersOfType("", true).empty());
    EXPECT_TRUE(index.getMembersOfType("Unknown", true).empty());
    EXPECT_TRUE(index.getDefinitionsByName("").empty());
    EXPECT_TRUE(index.getDefinitionsByName("Unknown").empty());
    EXPECT_TRUE(index.getAllSymbols().empty());
    EXPECT_FALSE(index.removeFile(""));
    EXPECT_FALSE(index.removeFile("missing.cpp"));

    // Invalid paths that normalize to empty are ignored
    rogue::FileSymbols emptyPathFile;
    emptyPathFile.m_relativePath = "./";
    emptyPathFile.m_symbols.push_back(
        makeSymbol("ignored", rogue::SymbolKind::Function, "", "void", 1U, 0U, "void ignored()")
    );
    index.replaceFileSymbols(std::move(emptyPathFile));
    EXPECT_EQ(index.fileCount(), 0ULL);
    EXPECT_EQ(index.symbolCount(), 0ULL);
}

TEST(SymbolIndexTest, ReplaceRemoveSharedSymbolsEmptyFieldsAndClear)
{
    rogue::RepoSymbolIndex index;

    // File 1: includes edge cases with empty symbol name, empty ownerType, empty inheritance endpoints
    rogue::FileSymbols f1;
    f1.m_relativePath = "src\\a.h";
    f1.m_mtimeNs = 0LL;
    f1.m_fileSize = 0ULL;
    f1.m_language = 0U;
    f1.m_imports = {};
    f1.m_inheritance = {
        { "Derived", "Base" },
        { "", "IgnoredBase" },
        { "IgnoredDerived", "" }
    };
    f1.m_symbols = {
        makeSymbol("sharedFn", rogue::SymbolKind::MemberFunction, "Derived", "void", 0U, 0U, "void sharedFn()", false),
        makeSymbol("onlyInA", rogue::SymbolKind::MemberVariable, "Derived", "int", 5U, 4U, "int onlyInA", false),
        makeSymbol("", rogue::SymbolKind::Unknown, "", "", 1U, 0U, "", false)
    };
    index.replaceFileSymbols(std::move(f1));

    // File 2 shares "sharedFn", ownerType "Derived", and derivedType "Derived" so unindex tests non-empty bucket erase
    rogue::FileSymbols f2;
    f2.m_relativePath = "src/b.cpp";
    f2.m_mtimeNs = 500LL;
    f2.m_fileSize = 1024ULL;
    f2.m_language = 2U;
    f2.m_imports = { "src/a.h" };
    f2.m_inheritance = { { "Derived", "OtherBase" } };
    f2.m_symbols = {
        makeSymbol("sharedFn", rogue::SymbolKind::MemberFunction, "Derived", "void", 20U, 0U, "void Derived::sharedFn()", true)
    };
    index.replaceFileSymbols(std::move(f2));

    EXPECT_EQ(index.fileCount(), 2ULL);
    EXPECT_EQ(index.symbolCount(), 4ULL);
    EXPECT_FALSE(index.needsReindex("src/a.h", 0LL, 0ULL));
    EXPECT_TRUE(index.needsReindex("src/a.h", 1LL, 0ULL));
    EXPECT_TRUE(index.needsReindex("src/a.h", 0LL, 1ULL));
    EXPECT_EQ(index.getDefinitionsByName("sharedFn").size(), 2ULL);
    EXPECT_EQ(index.getMembersOfType("Derived", false).size(), 3ULL);
    EXPECT_TRUE(index.getFileImports("src/a.h").empty());
    EXPECT_EQ(index.getFileImports("src/b.cpp").size(), 1ULL);

    // Removing f1 removes "onlyInA" (emptying its bucket) while keeping f2's "sharedFn" and "Derived" bucket alive
    EXPECT_TRUE(index.removeFile("./src/a.h"));
    EXPECT_FALSE(index.removeFile("src/a.h"));
    EXPECT_EQ(index.fileCount(), 1ULL);
    EXPECT_EQ(index.symbolCount(), 1ULL);
    EXPECT_TRUE(index.getDefinitionsByName("onlyInA").empty());
    ASSERT_EQ(index.getDefinitionsByName("sharedFn").size(), 1ULL);
    EXPECT_EQ(index.getDefinitionsByName("sharedFn")[0].m_filePath, "src/b.cpp");
    EXPECT_EQ(index.getMembersOfType("Derived", false).size(), 1ULL);

    // clear() resets all state
    index.clear();
    EXPECT_EQ(index.fileCount(), 0ULL);
    EXPECT_EQ(index.symbolCount(), 0ULL);
    EXPECT_FALSE(index.hasPendingCompaction());
    EXPECT_EQ(index.stringPoolSize(), 1ULL);
    EXPECT_EQ(index.getFileId("src/b.cpp"), rogue::FilePathTable::kInvalidId);
}

TEST(SymbolIndexTest, BatchedStagingTimerCompactionAndZeroNewStringsBranch)
{
    rogue::RepoSymbolIndex index;

    rogue::FileSymbols f1;
    f1.m_relativePath = "menus\\window.h";
    f1.m_mtimeNs = 100LL;
    f1.m_fileSize = 512ULL;
    f1.m_symbols = {
        makeSymbol("render", rogue::SymbolKind::MemberFunction, "Window", "void", 10U, 4U, "void render()"),
        makeSymbol("oldVar", rogue::SymbolKind::MemberVariable, "Window", "int", 12U, 4U, "int oldVar")
    };
    index.replaceFileSymbols(std::move(f1));

    rogue::FileSymbols f2;
    f2.m_relativePath = "menus/window.cpp";
    f2.m_mtimeNs = 200LL;
    f2.m_fileSize = 1024ULL;
    f2.m_symbols = {
        makeSymbol("render", rogue::SymbolKind::MemberFunction, "Window", "void", 40U, 0U, "void Window::render()", true)
    };
    index.replaceFileSymbols(std::move(f2));

    // Pre-compaction queries see staged duplicates across both files
    EXPECT_TRUE(index.hasPendingCompaction());
    EXPECT_GT(index.stagedStringCount(), 0ULL);
    EXPECT_EQ(index.getDefinitionsByName("render").size(), 2ULL);
    EXPECT_EQ(index.getMembersOfType("Window").size(), 3ULL);

    // Replace f1 removing "oldVar"
    rogue::FileSymbols f1Updated;
    f1Updated.m_relativePath = "./menus/window.h";
    f1Updated.m_mtimeNs = 300LL;
    f1Updated.m_fileSize = 600ULL;
    f1Updated.m_symbols = {
        makeSymbol("render", rogue::SymbolKind::MemberFunction, "Window", "void", 10U, 4U, "void render()")
    };
    index.replaceFileSymbols(std::move(f1Updated));

    const size_t poolBeforeCompact{ index.stringPoolSize() };

    // Timer not elapsed -> false
    const auto now{ std::chrono::steady_clock::now() };
    EXPECT_FALSE(index.compactIfDue(std::chrono::seconds(60), now));
    EXPECT_TRUE(index.hasPendingCompaction());

    // Timer elapsed -> compacts, deduplicates, prunes "oldVar"
    EXPECT_TRUE(index.compactIfDue(std::chrono::seconds(5), now + std::chrono::seconds(10)));
    EXPECT_FALSE(index.hasPendingCompaction());
    EXPECT_EQ(index.stagedStringCount(), 0ULL);
    EXPECT_LT(index.stringPoolSize(), poolBeforeCompact);

    // Second call when nothing pending -> false
    EXPECT_FALSE(index.compactIfDue(std::chrono::seconds(0), now + std::chrono::seconds(20)));

    // Adding a brand-new file whose strings are ALL already in sorted pool does NOT stage or trigger compaction
    rogue::FileSymbols f3;
    f3.m_relativePath = "menus/window_copy.h";
    f3.m_symbols = {
        makeSymbol("render", rogue::SymbolKind::MemberFunction, "Window", "void", 1U, 0U, "void render()")
    };
    index.replaceFileSymbols(std::move(f3));
    EXPECT_EQ(index.stagedStringCount(), 0ULL);
    EXPECT_FALSE(index.hasPendingCompaction());

    // Queries intact across all 3 files
    EXPECT_EQ(index.getDefinitionsByName("render").size(), 3ULL);
    EXPECT_TRUE(index.getDefinitionsByName("oldVar").empty());
    EXPECT_EQ(index.getMembersOfType("Window").size(), 3ULL);
}

TEST(SymbolIndexTest, InheritanceTraversalTransitiveDiamondCyclesAndAllSymbolKinds)
{
    rogue::RepoSymbolIndex index;

    rogue::FileSymbols file;
    file.m_relativePath = "hierarchy.h";
    file.m_inheritance = {
        { "Derived", "Left" },
        { "Derived", "Right" },
        { "Left", "Base" },
        { "Right", "Base" },
        { "Base", "Derived" }
    };
    file.m_symbols = {
        makeSymbol("m_d", rogue::SymbolKind::MemberVariable, "Derived", "int", 1U, 0U, "int m_d"),
        makeSymbol("m_l", rogue::SymbolKind::MemberFunction, "Left", "void", 2U, 0U, "void m_l()"),
        makeSymbol("m_r", rogue::SymbolKind::MemberVariable, "Right", "int", 3U, 0U, "int m_r"),
        makeSymbol("m_b", rogue::SymbolKind::MemberVariable, "Base", "int", 4U, 0U, "int m_b")
    };
    index.replaceFileSymbols(std::move(file));

    for (int pass{ 0 }; pass < 2; ++pass)
    {
        if (pass == 1) EXPECT_TRUE(index.compact());

        const auto direct{ index.getMembersOfType("Derived", false) };
        ASSERT_EQ(direct.size(), 1ULL);
        EXPECT_EQ(direct[0].m_symbol.m_name, "m_d");
        EXPECT_EQ(direct[0].m_inheritanceDepth, 0U);

        const auto all{ index.getMembersOfType("Derived", true) };
        ASSERT_EQ(all.size(), 4ULL);
        EXPECT_EQ(all[0].m_symbol.m_name, "m_d");
        EXPECT_EQ(all[0].m_inheritanceDepth, 0U);
        EXPECT_EQ(all[1].m_inheritanceDepth, 1U);
        EXPECT_EQ(all[2].m_inheritanceDepth, 1U);
        EXPECT_EQ(all[3].m_symbol.m_name, "m_b");
        EXPECT_EQ(all[3].m_inheritanceDepth, 2U);
    }
}

// =============================================================================
// 5. Binary Serialization: Round-Trip (Min/Max Values & All SymbolKinds)
// =============================================================================

TEST(SymbolIndexTest, BinarySerializationRoundTripMinMaxAndAllSymbolKinds)
{
    // 1. Empty index with min extractorVersion (0)
    rogue::RepoSymbolIndex emptySrc;
    std::vector<uint8_t> emptyBytes{ 0xAAU, 0xBBU }; // Verify saveToBytes clears outBytes
    emptySrc.saveToBytes(0U, emptyBytes);

    rogue::RepoSymbolIndex emptyDst;
    ASSERT_TRUE(emptyDst.loadFromBytes(emptyBytes.data(), emptyBytes.size(), 0U));
    EXPECT_EQ(emptyDst.fileCount(), 0ULL);
    EXPECT_EQ(emptyDst.symbolCount(), 0ULL);
    EXPECT_EQ(emptyDst.stringPoolSize(), 1ULL);

    // 2. Populated index with min/max scalars, all 9 SymbolKind values, and uncompacted vs compacted parity
    constexpr uint32_t kMaxExtractorVer{ std::numeric_limits<uint32_t>::max() };
    rogue::RepoSymbolIndex src;

    rogue::FileSymbols f1;
    f1.m_relativePath = "all_kinds.h";
    f1.m_mtimeNs = std::numeric_limits<int64_t>::min();
    f1.m_fileSize = std::numeric_limits<uint64_t>::max();
    f1.m_language = std::numeric_limits<uint8_t>::max();
    f1.m_imports = { "dep_a.h", "dep_b.h" };
    f1.m_inheritance = { { "Child", "Parent" } };

    for (uint8_t k{ 0U }; k <= static_cast<uint8_t>(rogue::SymbolKind::EnumConstant); ++k)
    {
        const bool isMax{ k == static_cast<uint8_t>(rogue::SymbolKind::EnumConstant) };
        f1.m_symbols.push_back(makeSymbol(
            "sym_" + std::to_string(k),
            static_cast<rogue::SymbolKind>(k),
            (k == 1U || k == 2U) ? "Child" : "",
            "ret_" + std::to_string(k),
            isMax ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(k),
            isMax ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(k * 2U),
            "sig_" + std::to_string(k),
            (k % 2U) == 1U
        ));
    }
    src.replaceFileSymbols(std::move(f1));

    // Add and remove a dummy file to leave dead strings in uncompacted pool
    rogue::FileSymbols deadFile;
    deadFile.m_relativePath = "temp_dead.h";
    deadFile.m_symbols.push_back(makeSymbol("dead_sym", rogue::SymbolKind::Function, "", "void", 1U, 0U, "void dead_sym()"));
    src.replaceFileSymbols(std::move(deadFile));
    ASSERT_TRUE(src.removeFile("temp_dead.h"));

    std::vector<uint8_t> uncompactedBytes;
    src.saveToBytes(kMaxExtractorVer, uncompactedBytes);

    ASSERT_TRUE(src.compact());
    std::vector<uint8_t> compactedBytes;
    src.saveToBytes(kMaxExtractorVer, compactedBytes);
    EXPECT_EQ(uncompactedBytes, compactedBytes);

    rogue::RepoSymbolIndex dst;
    ASSERT_TRUE(dst.loadFromBytes(compactedBytes.data(), compactedBytes.size(), kMaxExtractorVer));
    EXPECT_FALSE(dst.hasPendingCompaction());
    EXPECT_EQ(dst.fileCount(), 1ULL);
    EXPECT_EQ(dst.symbolCount(), 9ULL);
    EXPECT_EQ(dst.getFileId("all_kinds.h"), src.getFileId("all_kinds.h"));
    EXPECT_FALSE(dst.needsReindex("all_kinds.h", std::numeric_limits<int64_t>::min(), std::numeric_limits<uint64_t>::max()));
    EXPECT_EQ(dst.getFileImports("all_kinds.h").size(), 2ULL);

    const auto loadedSyms{ dst.getFileSymbols("all_kinds.h") };
    ASSERT_EQ(loadedSyms.size(), 9ULL);
    EXPECT_EQ(loadedSyms[0].m_kind, rogue::SymbolKind::Unknown);
    EXPECT_EQ(loadedSyms[0].m_lineNumber, 0U);
    EXPECT_EQ(loadedSyms[0].m_column, 0U);
    EXPECT_FALSE(loadedSyms[0].m_isImplementation);

    EXPECT_EQ(loadedSyms[8].m_kind, rogue::SymbolKind::EnumConstant);
    EXPECT_EQ(loadedSyms[8].m_lineNumber, std::numeric_limits<uint32_t>::max());
    EXPECT_EQ(loadedSyms[8].m_column, std::numeric_limits<uint32_t>::max());
    EXPECT_FALSE(loadedSyms[8].m_isImplementation);
    EXPECT_TRUE(loadedSyms[1].m_isImplementation);
}

// =============================================================================
// 6. Binary Deserialization: Every Structural Rejection Branch
// =============================================================================

TEST(SymbolIndexTest, DeserializationRejectsAllMalformedPayloadsAndPreservesExistingState)
{
    constexpr uint32_t kVer{ 3U };

    // Pre-populate dst so we also verify failed loads do NOT clobber existing data
    rogue::RepoSymbolIndex dst;
    rogue::FileSymbols sentinel;
    sentinel.m_relativePath = "keep.cpp";
    sentinel.m_symbols.push_back(makeSymbol("keepMe", rogue::SymbolKind::Function, "", "void", 1U, 0U, "void keepMe()"));
    dst.replaceFileSymbols(std::move(sentinel));

    auto expectRejected = [&](const std::vector<uint8_t>& bytes, const uint32_t ver = kVer) {
        EXPECT_FALSE(dst.loadFromBytes(bytes.data(), bytes.size(), ver));
        EXPECT_EQ(dst.fileCount(), 1ULL);
        EXPECT_EQ(dst.getDefinitionsByName("keepMe").size(), 1ULL);
    };

    // Null / undersized / checksum mismatch
    EXPECT_FALSE(dst.loadFromBytes(nullptr, 0ULL, kVer));
    EXPECT_FALSE(dst.loadFromBytes(nullptr, 64ULL, kVer));
    expectRejected(std::vector<uint8_t>(31ULL, 0U)); // < kHeaderSize (24) + kChecksumSize (8)

    std::vector<uint8_t> validEmpty{ finalizeWithChecksum([&] {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 1U, 0U, 1U) };
        appendString(b, "");
        return b;
    }()) };

    // Payload bit flip & checksum bit flip
    {
        auto bad{ validEmpty };
        bad[4] ^= 0x01U;
        expectRejected(bad);
    }
    {
        auto bad{ validEmpty };
        bad.back() ^= 0x80U;
        expectRejected(bad);
    }

    // 1. Bad magic (with valid checksum)
    {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 1U, 0U, 1U, "XXXX") };
        appendString(b, "");
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // 2. Bad formatVersion
    {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion + 1U, kVer, 1U, 0U, 1U) };
        appendString(b, "");
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // 3. Bad extractorVersion
    expectRejected(validEmpty, kVer + 1U);

    // 4. stringPoolCount == 0
    expectRejected(finalizeWithChecksum(makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 0U, 0U, 1U)));

    // 5. stringPoolCount > kMaxStringCount
    expectRejected(finalizeWithChecksum(makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 5U * 1024U * 1024U, 0U, 1U)));

    // 6. fileCount > kMaxFileCount
    expectRejected(finalizeWithChecksum(makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 1U, 2U * 1024U * 1024U, 1U)));

    // 7. nextFileId == 0
    {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 1U, 0U, 0U) };
        appendString(b, "");
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // 8. Truncated string length / oversized string length
    {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 1U, 0U, 1U) };
        appendU32(b, 100U); // Claims 100 bytes but 0 follow
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // 9. Unsorted string pool (loadSortedPool fails)
    {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 3U, 0U, 1U) };
        appendString(b, "");
        appendString(b, "z");
        appendString(b, "a");
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // 10. File entry with fileId == 0 or empty path or duplicate fileId
    auto makeSingleFilePayload = [&](
                                     const uint32_t fileId,
                                     const std::string_view path,
                                     const uint32_t impCount,
                                     const uint32_t impId,
                                     const uint32_t inhCount,
                                     const uint32_t derivedId,
                                     const uint32_t baseId,
                                     const uint32_t symCount,
                                     const uint8_t rawKind,
                                     const uint32_t symNameId) {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 2U, 1U, 10U) };
        appendString(b, "");
        appendString(b, "alpha");

        appendU32(b, fileId);
        appendString(b, path);
        appendU64(b, 0ULL); // mtimeNs
        appendU64(b, 0ULL); // fileSize
        appendU8(b, 1U);    // language

        appendU32(b, impCount);
        if (impCount == 1U) appendU32(b, impId);

        appendU32(b, inhCount);
        if (inhCount == 1U)
        {
            appendU32(b, derivedId);
            appendU32(b, baseId);
        }

        appendU32(b, symCount);
        if (symCount == 1U)
        {
            appendU32(b, symNameId);
            appendU8(b, rawKind);
            appendU32(b, 0U); // ownerId
            appendU32(b, 0U); // returnId
            appendU32(b, 1U); // lineNumber
            appendU32(b, 0U); // column
            appendU32(b, 0U); // sigId
            appendU8(b, 0U);  // flags
        }
        return b;
    };

    // fileId == 0
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(0U, "a.cpp", 0U, 0U, 0U, 0U, 0U, 0U, 1U, 1U)));
    // empty path
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "", 0U, 0U, 0U, 0U, 0U, 0U, 1U, 1U)));
    // importCount overflow
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 9999U, 0U, 0U, 0U, 0U, 0U, 1U, 1U)));
    // out-of-range import string ID
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 1U, 99U, 0U, 0U, 0U, 0U, 1U, 1U)));
    // inhCount overflow
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 0U, 0U, 9999U, 0U, 0U, 0U, 1U, 1U)));
    // out-of-range inheritance string ID
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 0U, 0U, 1U, 1U, 99U, 0U, 1U, 1U)));
    // symCount overflow
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 0U, 0U, 0U, 0U, 0U, 9999U, 1U, 1U)));
    // invalid SymbolKind (> EnumConstant)
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 0U, 0U, 0U, 0U, 0U, 1U, 99U, 1U)));
    // out-of-range symbol name string ID
    expectRejected(finalizeWithChecksum(makeSingleFilePayload(1U, "a.cpp", 0U, 0U, 0U, 0U, 0U, 1U, 1U, 99U)));

    // 11. Trailing garbage bytes inside checksummed payload
    {
        auto b{ makeSingleFilePayload(1U, "a.cpp", 0U, 0U, 0U, 0U, 0U, 0U, 1U, 1U) };
        appendU8(b, 0xFFU);
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // 12. Duplicate fileId across two file entries
    {
        auto b{ makeHeader(rogue::RepoSymbolIndex::kFormatVersion, kVer, 1U, 2U, 10U) };
        appendString(b, "");
        for (int i{ 0 }; i < 2; ++i)
        {
            appendU32(b, 1U); // Same fileId
            appendString(b, i == 0 ? "a.cpp" : "b.cpp");
            appendU64(b, 0ULL);
            appendU64(b, 0ULL);
            appendU8(b, 1U);
            appendU32(b, 0U);
            appendU32(b, 0U);
            appendU32(b, 0U);
        }
        expectRejected(finalizeWithChecksum(std::move(b)));
    }

    // Sanity check: patchU32 on a valid payload with recomputed checksum loads cleanly
    auto validOneFile{ makeSingleFilePayload(1U, "a.cpp", 1U, 1U, 1U, 1U, 1U, 1U, 5U, 1U) };
    patchU32(validOneFile, 8ULL, kVer);
    const auto finalValid{ finalizeWithChecksum(std::move(validOneFile)) };
    ASSERT_TRUE(dst.loadFromBytes(finalValid.data(), finalValid.size(), kVer));
    EXPECT_EQ(dst.fileCount(), 1ULL);
    EXPECT_EQ(dst.symbolCount(), 1ULL);
}

// =============================================================================
// 7. File I/O: Save, Atomic Overwrite, Missing, Undersized & Bad Parent Path
// =============================================================================

TEST(SymbolIndexTest, SaveAndLoadFileHandlesMissingUndersizedBadParentAndOverwrite)
{
    ScopedTempDir tmp{ "rogue_symbol_index_io_test" };
    const std::filesystem::path cachePath{ tmp.m_dir / "nested" / "index.rgi" };
    constexpr uint32_t kVer{ 1U };

    rogue::RepoSymbolIndex dst;
    EXPECT_FALSE(dst.loadFromFile("", kVer));
    EXPECT_FALSE(dst.loadFromFile(cachePath, kVer));
    EXPECT_FALSE(dst.saveToFile("", kVer));

    // Undersized file on disk rejected
    const std::filesystem::path tinyFile{ tmp.m_dir / "tiny.rgi" };
    {
        std::ofstream ofs{ tinyFile, std::ios::binary };
        ofs << "RGI2";
    }
    EXPECT_FALSE(dst.loadFromFile(tinyFile, kVer));

    // Saving under a parent path that is an existing regular file fails cleanly
    rogue::RepoSymbolIndex src;
    rogue::FileSymbols f1;
    f1.m_relativePath = "main.cpp";
    f1.m_symbols.push_back(makeSymbol("main", rogue::SymbolKind::Function, "", "int", 1U, 0U, "int main()"));
    src.replaceFileSymbols(std::move(f1));

    EXPECT_FALSE(src.saveToFile(tinyFile / "child.rgi", kVer));

    // Valid nested save & load
    ASSERT_TRUE(src.saveToFile(cachePath, kVer));
    ASSERT_TRUE(dst.loadFromFile(cachePath, kVer));
    EXPECT_EQ(dst.fileCount(), 1ULL);
    EXPECT_EQ(dst.symbolCount(), 1ULL);

    // Atomic overwrite of existing file
    rogue::FileSymbols f2;
    f2.m_relativePath = "util.cpp";
    f2.m_symbols.push_back(makeSymbol("helper", rogue::SymbolKind::Function, "", "void", 5U, 0U, "void helper()"));
    src.replaceFileSymbols(std::move(f2));

    ASSERT_TRUE(src.saveToFile(cachePath, kVer));
    ASSERT_TRUE(dst.loadFromFile(cachePath, kVer));
    EXPECT_EQ(dst.fileCount(), 2ULL);
    EXPECT_EQ(dst.symbolCount(), 2ULL);
    EXPECT_EQ(dst.getAllSymbols().size(), 2ULL);
}
