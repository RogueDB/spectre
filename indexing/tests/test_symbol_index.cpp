#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "indexing/symbol_index.h"

namespace rogue
{
    namespace
    {
        class ScopedTempDir
        {
        public:
            ScopedTempDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_symbol_index_tests" };
                std::filesystem::create_directories(base);
                m_dir = base / "workspace";
                std::filesystem::create_directories(m_dir);
            }

            ~ScopedTempDir()
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_dir, ec);
            }

            [[nodiscard]] const std::filesystem::path& path() const noexcept
            {
                return m_dir;
            }

        private:
            std::filesystem::path m_dir{};
        };

        IndexedSymbol makeSymbol(
            std::string name,
            const SymbolKind kind,
            std::string ownerType,
            std::string returnType,
            std::string filePath,
            const uint32_t lineNumber,
            const uint32_t column,
            std::string signature,
            const bool isImpl = false)
        {
            IndexedSymbol sym{};
            sym.m_name = std::move(name);
            sym.m_kind = kind;
            sym.m_ownerType = std::move(ownerType);

            sym.m_returnType = std::move(returnType);
            sym.m_filePath = std::move(filePath);
            sym.m_lineNumber = lineNumber;
            sym.m_column = column;

            sym.m_signature = std::move(signature);
            sym.m_isImplementation = isImpl;
            return sym;
        }
    }

    // =========================================================================
    // 1. Free Functions: FNV-1a Hash, SymbolKind Validation & Sort Comparator
    // =========================================================================

    TEST(SymbolIndexTest, FreeFunctionsHashKindAndComparator)
    {
        // Empty / null input hash
        EXPECT_NE(computeIndexFnv1a64(nullptr, 0ULL), 0ULL);
        const uint8_t bytes[]{ 'a', 'b', 'c' };
        EXPECT_EQ(computeIndexFnv1a64(nullptr, sizeof(bytes)), computeIndexFnv1a64(nullptr, 0ULL));
        EXPECT_NE(computeIndexFnv1a64(bytes, sizeof(bytes)), computeIndexFnv1a64(nullptr, 0ULL));

        EXPECT_NE(computeIndexFnv1a64(bytes, 2ULL), computeIndexFnv1a64(bytes, 3ULL));

        // SymbolKind bounds: 0..8 valid, >8 invalid
        for(uint32_t raw{ 0U }; raw <= 8U; ++raw)
        {
            EXPECT_TRUE(isValidRawSymbolKind(static_cast<uint8_t>(raw))) << "raw=" << raw;
        }

        EXPECT_FALSE(isValidRawSymbolKind(9U));
        EXPECT_FALSE(isValidRawSymbolKind(std::numeric_limits<uint8_t>::max()));

        // InternedSortEntry comparator: irreflexive, text order, equal text returns false
        const InternedSortEntry a1{ "alpha", 1U };
        const InternedSortEntry a2{ "alpha", 2U };
        const InternedSortEntry b1{ "beta", 0U };

        EXPECT_FALSE(compareInternedSortEntryLess(a1, a1));
        EXPECT_FALSE(compareInternedSortEntryLess(a1, a2));
        EXPECT_FALSE(compareInternedSortEntryLess(a2, a1));
        EXPECT_TRUE(compareInternedSortEntryLess(a2, b1));

        EXPECT_FALSE(compareInternedSortEntryLess(b1, a2));
    }

    // =========================================================================
    // 2. Binary Writer & Reader
    // =========================================================================

    TEST(SymbolIndexTest, BinaryWriterAndReaderRoundTripAndTruncation)
    {
        std::vector<uint8_t> buf{};
        IndexBinaryWriter writer{ buf };

        const std::string payloadStr{ "hello_symbol_index" };
        const uint8_t rawBlob[]{ 0xDE, 0xAD, 0xBE, 0xEF };

        writer.writeU8(0U);
        writer.writeU8(std::numeric_limits<uint8_t>::max());
        writer.writeU32(0U);
        writer.writeU32(std::numeric_limits<uint32_t>::max());

        writer.writeU64(0ULL);
        writer.writeU64(std::numeric_limits<uint64_t>::max());
        writer.writeI64(std::numeric_limits<int64_t>::min());
        writer.writeI64(std::numeric_limits<int64_t>::max());

        writer.writeBytes(payloadStr.data(), payloadStr.size());
        writer.writeBytes(nullptr, 0ULL);
        writer.writeBytes(rawBlob, sizeof(rawBlob));

        EXPECT_GT(buf.size(), 0ULL);

        IndexBinaryReader reader{ buf.data(), buf.size() };
        EXPECT_EQ(reader.remaining(), buf.size());

        uint8_t u8Min{ 99U };
        uint8_t u8Max{ 0U };
        EXPECT_TRUE(reader.readU8(u8Min));
        EXPECT_TRUE(reader.readU8(u8Max));

        EXPECT_EQ(u8Min, 0U);
        EXPECT_EQ(u8Max, std::numeric_limits<uint8_t>::max());

        uint32_t u32Min{ 1U };
        uint32_t u32Max{ 0U };
        EXPECT_TRUE(reader.readU32(u32Min));
        EXPECT_TRUE(reader.readU32(u32Max));

        EXPECT_EQ(u32Min, 0U);
        EXPECT_EQ(u32Max, std::numeric_limits<uint32_t>::max());

        uint64_t u64Min{ 1ULL };
        uint64_t u64Max{ 0ULL };
        EXPECT_TRUE(reader.readU64(u64Min));
        EXPECT_TRUE(reader.readU64(u64Max));

        EXPECT_EQ(u64Min, 0ULL);
        EXPECT_EQ(u64Max, std::numeric_limits<uint64_t>::max());

        int64_t i64Min{ 0LL };
        int64_t i64Max{ 0LL };
        EXPECT_TRUE(reader.readI64(i64Min));
        EXPECT_TRUE(reader.readI64(i64Max));

        EXPECT_EQ(i64Min, std::numeric_limits<int64_t>::min());
        EXPECT_EQ(i64Max, std::numeric_limits<int64_t>::max());

        std::string readStr{};
        EXPECT_TRUE(reader.readBytes(reinterpret_cast<uint8_t*>(readStr.data()), 0ULL));

        std::string strOut(payloadStr.size(), '\0');
        EXPECT_TRUE(reader.readBytes(reinterpret_cast<uint8_t*>(strOut.data()), payloadStr.size()));
        EXPECT_EQ(strOut, payloadStr);

        uint8_t blobOut[sizeof(rawBlob)]{};
        EXPECT_TRUE(reader.readBytes(blobOut, sizeof(rawBlob)));
        EXPECT_EQ(blobOut[0], 0xDE);
        EXPECT_EQ(blobOut[3], 0xEF);

        EXPECT_EQ(reader.remaining(), 0ULL);

        // Reading past end fails cleanly
        uint8_t extra{ 0U };
        EXPECT_FALSE(reader.readU8(extra));

        // Truncated buffer rejects oversized length
        const uint8_t truncated[]{ 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
        IndexBinaryReader truncReader{ truncated, sizeof(truncated) };
        std::string badStr{};
        EXPECT_FALSE(truncReader.readString(badStr));
    }

    // =========================================================================
    // 3. FilePathTable & CompactStringTable
    // =========================================================================

    TEST(SymbolIndexTest, FilePathTableOperations)
    {
        FilePathTable table{};
        EXPECT_EQ(table.size(), 0ULL);
        EXPECT_EQ(table.findId("src/main.cpp"), FilePathTable::kInvalidId);
        EXPECT_EQ(table.findPath(FilePathTable::kInvalidId), "");

        EXPECT_EQ(table.findPath(999U), "");

        const uint32_t id1{ table.getOrAssign("src/a.cpp") };
        const uint32_t id2{ table.getOrAssign("src/b.cpp") };
        EXPECT_NE(id1, FilePathTable::kInvalidId);
        EXPECT_NE(id2, FilePathTable::kInvalidId);

        EXPECT_NE(id1, id2);
        EXPECT_EQ(table.getOrAssign("src/a.cpp"), id1);
        EXPECT_EQ(table.findPath(id1), "src/a.cpp");
        EXPECT_EQ(table.size(), 2ULL);

        // insertExact: valid vs duplicate ID vs invalid ID
        EXPECT_FALSE(table.insertExact(FilePathTable::kInvalidId, "src/invalid.cpp"));
        EXPECT_FALSE(table.insertExact(id1, "src/dup.cpp"));
        EXPECT_TRUE(table.insertExact(42U, "src/exact.cpp"));
        EXPECT_EQ(table.findPath(42U), "src/exact.cpp");

        // remove: existing vs missing
        EXPECT_TRUE(table.remove(id2));
        EXPECT_FALSE(table.remove(id2));
        EXPECT_EQ(table.findId("src/b.cpp"), FilePathTable::kInvalidId);

        // setNextId & clear
        table.setNextId(100U);
        EXPECT_EQ(table.nextId(), 100U);
        const uint32_t id100{ table.getOrAssign("src/after_set.cpp") };
        EXPECT_EQ(id100, 100U);

        table.clear();
        EXPECT_EQ(table.size(), 0ULL);
        EXPECT_EQ(table.findPath(100U), "");
    }

    TEST(SymbolIndexTest, CompactStringTableInternResolveAndCompact)
    {
        CompactStringTable st{};
        EXPECT_EQ(st.resolve(CompactStringTable::kEmptyId), "");
        EXPECT_EQ(st.resolve(CompactStringTable::kInvalidId), "");
        EXPECT_EQ(st.resolve(std::numeric_limits<uint32_t>::max()), "");

        const uint32_t eId{ st.intern("") };
        EXPECT_EQ(eId, CompactStringTable::kEmptyId);

        const uint32_t s1{ st.intern("Widget") };
        const uint32_t s2{ st.intern("Gadget") };
        const uint32_t s1Again{ st.intern("Widget") };
        EXPECT_NE(s1, s2);

        EXPECT_NE(s1, s1Again);
        EXPECT_EQ(st.resolve(s1), "Widget");
        EXPECT_EQ(st.resolve(s2), "Gadget");
        EXPECT_EQ(st.resolve(s1Again), "Widget");

        std::vector<uint32_t> foundIds{};
        st.findAllIds("Widget", foundIds);
        EXPECT_FALSE(foundIds.empty());

        std::vector<std::string> pool{};
        std::vector<uint32_t> remap{};
        const std::vector<bool> allLive(st.totalCount(), true);
        st.buildDeduplicatedPool(allLive, pool, remap);

        EXPECT_EQ(remap.size(), st.totalCount());

        const std::vector<uint32_t> compactedRemap{ st.compact(allLive) };
        EXPECT_EQ(compactedRemap.size(), allLive.size());
        EXPECT_FALSE(st.hasStaged());

        st.clear();
        EXPECT_EQ(st.totalCount(), 1ULL);

        // loadSortedPool: requires empty sentinel at index 0
        EXPECT_FALSE(st.loadSortedPool({}));
        EXPECT_FALSE(st.loadSortedPool({ "Alpha", "Beta", "Gamma" }));
        EXPECT_TRUE(st.loadSortedPool({ "", "Alpha", "Beta", "Gamma" }));
        EXPECT_EQ(st.resolve(st.intern("Beta")), "Beta");
    }

    // =========================================================================
    // 4. RepoSymbolIndex: Indexing, Queries, Inheritance, Compaction & Persistence
    // =========================================================================

    TEST(SymbolIndexTest, RepoSymbolIndexQueriesAndInheritance)
    {
        RepoSymbolIndex idx{};
        EXPECT_EQ(idx.fileCount(), 0ULL);
        EXPECT_EQ(idx.symbolCount(), 0ULL);
        EXPECT_TRUE(idx.getIndexedFilePaths().empty());

        EXPECT_TRUE(idx.getFileImports("missing.cpp").empty());
        EXPECT_TRUE(idx.getFileSymbols("missing.cpp").empty());
        EXPECT_TRUE(idx.getMembersOfType("NonExistent", true).empty());
        EXPECT_TRUE(idx.getDefinitionsByName("NonExistent").empty());

        EXPECT_TRUE(idx.getAllSymbols().empty());

        // needsReindex: new file -> true, matching mtime+size -> false, changed -> true
        EXPECT_TRUE(idx.needsReindex("a.h", 100LL, 50ULL));

        FileSymbols header{};
        header.m_relativePath = "a.h";
        header.m_mtimeNs = 100LL;
        header.m_fileSize = 50ULL;

        header.m_language = 1U;
        header.m_imports.push_back("cstdint");
        header.m_symbols.push_back(makeSymbol(
            "Base",
            SymbolKind::ClassOrStruct,
            "",
            "",
            "a.h",
            1U,
            1U,
            "struct Base",
            false));

        header.m_symbols.push_back(makeSymbol(
            "tick",
            SymbolKind::MemberFunction,
            "Base",
            "void",
            "a.h",
            2U,
            5U,
            "void tick()",
            false));
        idx.replaceFileSymbols(std::move(header));

        EXPECT_FALSE(idx.needsReindex("a.h", 100LL, 50ULL));
        EXPECT_TRUE(idx.needsReindex("a.h", 101LL, 50ULL));
        EXPECT_TRUE(idx.needsReindex("a.h", 100LL, 51ULL));

        FileSymbols impl{};
        impl.m_relativePath = "b.cpp";
        impl.m_mtimeNs = 200LL;
        impl.m_fileSize = 120ULL;

        impl.m_language = 1U;
        impl.m_inheritance.push_back(InheritanceEdge{ "Derived", "Base" });
        impl.m_symbols.push_back(makeSymbol(
            "Derived",
            SymbolKind::ClassOrStruct,
            "",
            "",
            "b.cpp",
            1U,
            1U,
            "struct Derived",
            true));

        impl.m_symbols.push_back(makeSymbol(
            "tick",
            SymbolKind::MemberFunction,
            "Derived",
            "void",
            "b.cpp",
            2U,
            5U,
            "void tick() override",
            true));
        impl.m_symbols.push_back(makeSymbol(
            "Derived",
            SymbolKind::Function,
            "",
            "",
            "b.cpp",
            5U,
            1U,
            "void Derived()",
            true));

        idx.replaceFileSymbols(std::move(impl));

        EXPECT_EQ(idx.fileCount(), 2ULL);
        EXPECT_EQ(idx.symbolCount(), 5ULL);
        EXPECT_EQ(idx.getFileImports("a.h").size(), 1ULL);
        EXPECT_EQ(idx.getFileSymbols("a.h").size(), 2ULL);

        EXPECT_EQ(idx.getAllSymbols().size(), 5ULL);

        // getDefinitionsByName: exact match vs missing
        EXPECT_EQ(idx.getDefinitionsByName("Derived").size(), 2ULL);
        EXPECT_TRUE(idx.getDefinitionsByName("MissingSymbol").empty());

        // getMembersOfType: inherited vs direct-only
        const auto withInherited{ idx.getMembersOfType("Derived", true) };
        const auto directOnly{ idx.getMembersOfType("Derived", false) };
        EXPECT_GE(withInherited.size(), directOnly.size());
        EXPECT_GE(withInherited.size(), 1ULL);

        // removeFile: existing vs missing
        EXPECT_TRUE(idx.removeFile("b.cpp"));
        EXPECT_FALSE(idx.removeFile("b.cpp"));
        EXPECT_EQ(idx.fileCount(), 1ULL);

        idx.clear();
        EXPECT_EQ(idx.fileCount(), 0ULL);
        EXPECT_EQ(idx.symbolCount(), 0ULL);
    }

    TEST(SymbolIndexTest, RepoSymbolIndexCompactionAndBinaryPersistence)
    {
        RepoSymbolIndex idx{};
        FileSymbols fs{};
        fs.m_relativePath = "widget.cpp";
        fs.m_mtimeNs = 500LL;

        fs.m_fileSize = 80ULL;
        fs.m_symbols.push_back(makeSymbol(
            "render",
            SymbolKind::MemberFunction,
            "Widget",
            "void",
            "widget.cpp",
            10U,
            3U,
            "void render()",
            true));
        idx.replaceFileSymbols(std::move(fs));

        // compactIfDue: 0 interval compacts immediately; already-compacted returns false; huge interval skips
        EXPECT_TRUE(idx.compactIfDue(std::chrono::seconds{ 0 }, std::chrono::steady_clock::now()));
        EXPECT_FALSE(idx.hasPendingCompaction());

        EXPECT_FALSE(idx.compact());
        EXPECT_FALSE(idx.compactIfDue(std::chrono::hours{ 24 }, std::chrono::steady_clock::now()));

        // Binary serialization & deserialization
        std::vector<uint8_t> encoded{};
        idx.saveToBytes(1U, encoded);
        EXPECT_FALSE(encoded.empty());

        RepoSymbolIndex loaded{};
        // Wrong extractor version or corrupted/empty bytes fail cleanly
        EXPECT_FALSE(loaded.loadFromBytes(encoded.data(), encoded.size(), 999U));
        EXPECT_FALSE(loaded.loadFromBytes(nullptr, 0ULL, 1U));
        EXPECT_FALSE(loaded.loadFromBytes(encoded.data(), 4ULL, 1U));

        // Matching extractor version succeeds
        EXPECT_TRUE(loaded.loadFromBytes(encoded.data(), encoded.size(), 1U));
        EXPECT_EQ(loaded.fileCount(), 1ULL);
        EXPECT_EQ(loaded.symbolCount(), 1ULL);
        EXPECT_EQ(loaded.getDefinitionsByName("render").size(), 1ULL);

        // File persistence round-trip
        ScopedTempDir tmp{};
        const std::filesystem::path idxPath{ tmp.path() / "symidx.bin" };
        EXPECT_TRUE(idx.saveToFile(idxPath, 1U));

        RepoSymbolIndex fromDisk{};
        EXPECT_TRUE(fromDisk.loadFromFile(idxPath, 1U));
        EXPECT_EQ(fromDisk.symbolCount(), 1ULL);
        EXPECT_FALSE(fromDisk.loadFromFile(tmp.path() / "does_not_exist.bin", 1U));
    }
}