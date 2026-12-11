#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "history/history.h"
#include "menus/graph_dag.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        class ScopedTempDir
        {
        public:
            explicit ScopedTempDir(const std::string_view suffix)
            {
                m_path = std::filesystem::temp_directory_path() / ("rogue_hist_test_" + std::string{ suffix });
                std::error_code ec{};
                std::filesystem::remove_all(m_path, ec);
                std::filesystem::create_directories(m_path, ec);
            }

            ~ScopedTempDir() noexcept
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_path, ec);
            }

            ScopedTempDir(const ScopedTempDir&) = delete;
            ScopedTempDir& operator=(const ScopedTempDir&) = delete;

            [[nodiscard]] const std::filesystem::path& path() const noexcept
            {
                return m_path;
            }

        private:
            std::filesystem::path m_path{};
        };

        void writeRawFile(const std::filesystem::path& p, const std::string_view data)
        {
            std::ofstream ofs{ p, std::ios::binary | std::ios::trunc };
            ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
        }
    }

    // =========================================================================
    // 1. Hashing, Formatting & Action Classification Free Functions
    // =========================================================================

    TEST(HistoryTest, ComputeStateHashAndFormatHex)
    {
        const StateHash hEmpty1{ computeStateHash("") };
        const StateHash hEmpty2{ computeStateHash("") };
        const StateHash hA{ computeStateHash("a") };
        const StateHash hB{ computeStateHash("b") };

        EXPECT_EQ(hEmpty1, hEmpty2);
        EXPECT_NE(hEmpty1, hA);
        EXPECT_NE(hA, hB);

        // Min (0), default (16), and max/over-max (>= 64) hex char counts
        EXPECT_EQ(formatStateHashHex(hA, 0ULL), "");
        EXPECT_EQ(formatStateHashHex(hA, 16ULL).size(), 16ULL);
        EXPECT_EQ(formatStateHashHex(hA, 64ULL).size(), 64ULL);
        EXPECT_EQ(formatStateHashHex(hA, 999ULL).size(), 64ULL);

        const std::string hex{ formatStateHashHex(hA, 64ULL) };
        for(const char ch : hex)
        {
            const bool isHex{ (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') };
            EXPECT_TRUE(isHex);
        }
    }

    TEST(HistoryTest, ClassifySpanActionAndMapLeadCommand)
    {
        // Empty spans -> None
        const std::vector<UndoSpanDelta> empty{};
        EXPECT_EQ(classifySpanAction(empty), HistoryAction::None);

        // Insert only
        const std::vector<UndoSpanDelta> insertOnly{ UndoSpanDelta{ 0ULL, "", "abc" } };
        EXPECT_EQ(classifySpanAction(insertOnly), HistoryAction::Insert);

        // Delete only
        const std::vector<UndoSpanDelta> deleteOnly{ UndoSpanDelta{ 0ULL, "abc", "" } };
        EXPECT_EQ(classifySpanAction(deleteOnly), HistoryAction::Delete);

        // Mixed / replace -> Change
        const std::vector<UndoSpanDelta> replaceSpan{ UndoSpanDelta{ 0ULL, "ab", "cd" } };
        EXPECT_EQ(classifySpanAction(replaceSpan), HistoryAction::Change);

        // mapLeadCommandToAction overrides & fallback to classifySpanAction
        EXPECT_EQ(mapLeadCommandToAction('i', deleteOnly), HistoryAction::Insert);
        EXPECT_EQ(mapLeadCommandToAction('a', deleteOnly), HistoryAction::Insert);
        EXPECT_EQ(mapLeadCommandToAction('o', deleteOnly), HistoryAction::Insert);
        EXPECT_EQ(mapLeadCommandToAction('x', insertOnly), HistoryAction::Delete);

        EXPECT_EQ(mapLeadCommandToAction('d', insertOnly), HistoryAction::Delete);
        EXPECT_EQ(mapLeadCommandToAction('c', insertOnly), HistoryAction::Change);
        EXPECT_EQ(mapLeadCommandToAction('\0', insertOnly), HistoryAction::Insert);
        EXPECT_EQ(mapLeadCommandToAction('?', deleteOnly), HistoryAction::Delete);
    }

    // =========================================================================
    // 2. Span Application, Disk Normalization & Node Summarization
    // =========================================================================

    TEST(HistoryTest, ApplyHistoryChangeSpansForwardInverseAndInvalid)
    {
        // Empty spans is a valid no-op
        std::string text{ "hello world" };
        const HistoryChange emptyChange{};
        EXPECT_TRUE(applyHistoryChangeSpans(text, emptyChange, false));
        EXPECT_EQ(text, "hello world");

        // Forward replace "world" -> "rogue", then inverse back to "world"
        HistoryChange replaceChange{};
        replaceChange.m_spans.push_back(UndoSpanDelta{ 6ULL, "world", "rogue" });
        EXPECT_TRUE(applyHistoryChangeSpans(text, replaceChange, false));
        EXPECT_EQ(text, "hello rogue");

        EXPECT_TRUE(applyHistoryChangeSpans(text, replaceChange, true));
        EXPECT_EQ(text, "hello world");

        // 1. In ApplyHistoryChangeSpansForwardInverseAndInvalid:
        // Out-of-bounds offset and length overflow fail safely (forward & inverse)
        HistoryChange oobChange{};
        oobChange.m_spans.push_back(UndoSpanDelta{ 999ULL, "x", "y" });
        EXPECT_FALSE(applyHistoryChangeSpans(text, oobChange, false));

        HistoryChange overflowChange{};
        overflowChange.m_spans.push_back(UndoSpanDelta{ 6ULL, "way_too_long_erased_text", "rogue" });
        EXPECT_FALSE(applyHistoryChangeSpans(text, overflowChange, false));
        EXPECT_FALSE(applyHistoryChangeSpans(text, oobChange, true));    }

    TEST(HistoryTest, ReadNormalizedHistoryDiskFileAndSummarize)
    {
        ScopedTempDir tmp{ "disk_norm" };
        std::string out{};

        // Missing file -> false
        EXPECT_FALSE(readNormalizedHistoryDiskFile(tmp.path() / "does_not_exist.txt", out));

        // CRLF normalization -> LF
        const std::filesystem::path crlfFile{ tmp.path() / "sample.txt" };
        writeRawFile(crlfFile, "line1\r\nline2\r\nline3");
        EXPECT_TRUE(readNormalizedHistoryDiskFile(crlfFile, out));
        EXPECT_EQ(out, "line1\nline2\nline3");

        // summarizeHistoryNode across root, merge, and action kinds
        HistoryChange ch{};
        ch.m_action = HistoryAction::Insert;
        ch.m_spans.push_back(UndoSpanDelta{ 0ULL, "", "hello" });

        const std::string rootSummary{ summarizeHistoryNode("main.cpp", ch, true, 0ULL) };
        const std::string editSummary{ summarizeHistoryNode("main.cpp", ch, false, 1ULL) };
        const std::string mergeSummary{ summarizeHistoryNode("main.cpp", ch, false, 2ULL) };
        EXPECT_FALSE(rootSummary.empty());

        EXPECT_FALSE(editSummary.empty());
        EXPECT_FALSE(mergeSummary.empty());
        EXPECT_NE(rootSummary, editSummary);
    }

    // =========================================================================
    // 3. Registration, Lineage, Parents/Children, Undo, Redo & Checkout
    // =========================================================================

    TEST(HistoryTest, RegisterCommitUndoRedoBranchingAndCheckout)
    {
        HistoryGraph graph{};

        // Unregistered file queries
        EXPECT_EQ(graph.subtreeFor("missing.cpp"), nullptr);
        EXPECT_TRUE(graph.parentsOf(kNoHistoryNode).empty());
        EXPECT_TRUE(graph.childrenOf(kNoHistoryNode).empty());
        EXPECT_TRUE(graph.lineageToNode(kNoHistoryNode).empty());

        // 2. In RegisterCommitUndoRedoBranchingAndCheckout:
        // Register file creates root node and initializes subtree state
        const uint64_t rootId{ graph.registerFile("a.cpp", "hello") };
        const FileSubtreeState* sub{ graph.subtreeFor("a.cpp") };
        ASSERT_NE(sub, nullptr);
        EXPECT_EQ(sub->m_rootNodeId, rootId);

        EXPECT_EQ(sub->m_currentNodeId, rootId);
        
        // Undo / redo at root -> nullopt
        EXPECT_FALSE(graph.undo("a.cpp", "hello").has_value());
        EXPECT_FALSE(graph.redo("a.cpp", "hello").has_value());

        // Commit 1: "hello" -> "hello world"
        std::string buf{ "hello world" };
        const auto c1{ graph.recordCommit(
            "a.cpp",
            buf,
            5ULL,
            11ULL,
            { UndoSpanDelta{ 5ULL, "", " world" } },
            HistoryAction::Insert) };
        ASSERT_TRUE(c1.has_value());

        EXPECT_EQ(graph.parentsOf(*c1), (std::vector<uint64_t>{ rootId }));
        EXPECT_EQ(graph.childrenOf(rootId), (std::vector<uint64_t>{ *c1 }));
        EXPECT_FALSE(graph.lineageToNode(*c1).empty());

        // Commit 2 via recordSingleSpanBeforeEdit: "hello world" -> "hello rogue"
        const auto c2{ graph.recordSingleSpanBeforeEdit("a.cpp", buf, 6U, 5U, "rogue", 'c') };
        ASSERT_TRUE(c2.has_value());
        buf = "hello rogue";

        // Undo c2 -> "hello world"
        size_t restoredCursor{ 0ULL };
        const auto u1{ graph.undo("a.cpp", buf, &restoredCursor) };
        ASSERT_TRUE(u1.has_value());
        EXPECT_EQ(*u1, "hello world");

        buf = *u1;

        // Branch from c1: "hello world" -> "hello branch"
        const auto c3{ graph.recordSingleSpanBeforeEdit("a.cpp", buf, 6U, 5U, "branch", 'c') };
        ASSERT_TRUE(c3.has_value());
        buf = "hello branch";
        EXPECT_EQ(graph.childrenOf(*c1).size(), 2ULL);

        // Checkout c2 directly across branches
        const auto co{ graph.checkoutNode("a.cpp", *c2, buf, &restoredCursor) };
        ASSERT_TRUE(co.has_value());
        EXPECT_EQ(*co, "hello rogue");
        buf = *co;

        // Undo then redo selecting branch index 1 (c3)
        const auto u2{ graph.undo("a.cpp", buf) };
        ASSERT_TRUE(u2.has_value());
        buf = *u2;
        const auto r1{ graph.redo("a.cpp", buf, 1ULL) };

        ASSERT_TRUE(r1.has_value());
        EXPECT_EQ(*r1, "hello branch");

        // Invalid checkout target -> nullopt
        EXPECT_FALSE(graph.checkoutNode("a.cpp", kNoHistoryNode, *r1).has_value());
        EXPECT_FALSE(graph.checkoutNode("missing.cpp", rootId, *r1).has_value());
    }

    // =========================================================================
    // 4. External Drift Detection & Discard
    // =========================================================================

    TEST(HistoryTest, VerifyOrDiscardExternalChangesAndDiscard)
    {
        ScopedTempDir tmp{ "drift" };
        const std::filesystem::path diskPath{ tmp.path() / "doc.txt" };
        writeRawFile(diskPath, "v1");

        HistoryGraph graph{};
        (void)graph.registerFile("doc.txt", "v1");
        EXPECT_EQ(graph.verifyOrDiscardExternalChanges("doc.txt", "v1", diskPath), DriftStatus::Clean);

        // Buffer diverges from tracked hash -> ExternalChangeDiscarded
        EXPECT_EQ(graph.verifyOrDiscardExternalChanges(
            "doc.txt",
            "externally modified",
            diskPath), DriftStatus::ExternalChangeDiscarded);

        EXPECT_EQ(graph.subtreeFor("doc.txt")->m_currentHash, computeStateHash("externally modified"));

        // discardFileHistory resets change count and hash
        graph.discardFileHistory("doc.txt", "fresh");
        EXPECT_EQ(graph.subtreeFor("doc.txt")->m_changeCount, 0ULL);
        EXPECT_EQ(graph.subtreeFor("doc.txt")->m_currentHash, computeStateHash("fresh"));
    }

    // =========================================================================
    // 5. DAG Projection, Node Preview & ExecuteDagOperation
    // =========================================================================

    TEST(HistoryTest, DagProjectionPreviewAndOperations)
    {
        HistoryGraph graph{};
        const uint64_t rootId{ graph.registerFile("app.cpp", "int x = 1;") };
        const auto c1{ graph.recordSingleSpanBeforeEdit("app.cpp", "int x = 1;", 8U, 1U, "2", 'c') };
        ASSERT_TRUE(c1.has_value());

        const auto c2{ graph.recordSingleSpanBeforeEdit("app.cpp", "int x = 2;", 8U, 1U, "3", 'c') };
        ASSERT_TRUE(c2.has_value());

        // Projection with empty and non-empty filter
        const DagProjectionOutput fullProj{ graph.buildDagProjection("app.cpp", "") };
        EXPECT_FALSE(fullProj.m_rows.empty());
        const DagProjectionOutput filteredProj{ graph.buildDagProjection("app.cpp", "nonexistent_filter_xyz") };
        EXPECT_LE(filteredProj.m_rows.size(), fullProj.m_rows.size());

        // Preview: full snapshot vs diff preview + invalid node
        size_t focusLine{ 0ULL };
        const std::string fullPrev{ graph.buildNodePreview(*c1, "int x = 3;", false, focusLine) };
        const std::string diffPrev{ graph.buildNodePreview(*c1, "int x = 3;", true, focusLine) };
        EXPECT_EQ(fullPrev, "int x = 2;");

        EXPECT_FALSE(diffPrev.empty());
        // 3. In DagProjectionPreviewAndOperations:
        EXPECT_EQ(graph.buildNodePreview(kNoHistoryNode, "int x = 3;", false, focusLine), "(invalid history node)");

        // executeDagOperation: None is a no-op; Rewind to rootId restores initial text
        std::string status{};
        size_t restoredCursor{ 0ULL };
        EXPECT_FALSE(graph.executeDagOperation(
            GraphOpKind::None,
            "app.cpp",
            rootId,
            std::nullopt,
            std::nullopt,
            {},
            "int x = 3;",
            status,
            &restoredCursor).has_value());

        const auto opRes{ graph.executeDagOperation(
            GraphOpKind::Rewind,
            "app.cpp",
            rootId,
            std::nullopt,
            std::nullopt,
            {},
            "int x = 3;",
            status,
            &restoredCursor) };
        ASSERT_TRUE(opRes.has_value());

        EXPECT_EQ(*opRes, "int x = 1;");
        EXPECT_FALSE(status.empty());
    }

    // =========================================================================
    // 6. Binary Codec & Disk Save / Load Persistence
    // =========================================================================

    TEST(HistoryTest, BinaryCodecAndDiskPersistence)
    {
        ScopedTempDir tmp{ "persist" };
        HistoryGraph graph{};
        const uint64_t rootId{ graph.registerFile("src/main.cpp", "alpha") };
        const auto c1{ graph.recordSingleSpanBeforeEdit("src/main.cpp", "alpha", 5U, 0U, " beta", 'a') };

        ASSERT_TRUE(c1.has_value());

        // resolveFileHistoryPath produces a non-empty path under workspaceRoot
        const std::filesystem::path histPath{ HistoryGraph::resolveFileHistoryPath(tmp.path(), "src/main.cpp") };
        EXPECT_FALSE(histPath.empty());

        // Direct encode/decode round-trip + invalid/corrupt payload guards
        const FileSubtreeState* sub{ graph.subtreeFor("src/main.cpp") };
        ASSERT_NE(sub, nullptr);
        const std::vector<uint64_t> opIds{ *c1 };
        const std::string encoded{ encodeFileHistoryBinary(*sub, opIds, graph) };

        EXPECT_FALSE(encoded.empty());

        uint32_t currentLocal{ 0U };
        std::vector<ParsedHistoryRecord> decoded{};
        EXPECT_TRUE(decodeFileHistoryBinary(encoded, computeStateHash("alpha beta"), currentLocal, decoded));
        EXPECT_EQ(decoded.size(), 1ULL);

        // Corrupt / empty / hash-mismatched payloads fail cleanly
        EXPECT_FALSE(decodeFileHistoryBinary("", computeStateHash("alpha beta"), currentLocal, decoded));
        EXPECT_FALSE(decodeFileHistoryBinary("BAD!", computeStateHash("alpha beta"), currentLocal, decoded));
        EXPECT_FALSE(decodeFileHistoryBinary(encoded, computeStateHash("wrong text"), currentLocal, decoded));

        // Serialize / deserialize round-trip
        const std::string serialized{ graph.serializeFileHistory("src/main.cpp") };
        EXPECT_FALSE(serialized.empty());
        EXPECT_TRUE(graph.serializeFileHistory("unknown.cpp").empty());

        HistoryGraph restored{};
        EXPECT_TRUE(restored.deserializeFileHistory("src/main.cpp", serialized, "alpha beta"));
        const auto undone{ restored.undo("src/main.cpp", "alpha beta") };
        ASSERT_TRUE(undone.has_value());

        EXPECT_EQ(*undone, "alpha");

        // Save / load to disk
        EXPECT_TRUE(graph.saveFileHistory(tmp.path(), "src/main.cpp"));
        EXPECT_FALSE(graph.saveFileHistory(tmp.path(), "unknown.cpp"));

        HistoryGraph loaded{};
        EXPECT_TRUE(loaded.loadFileHistory(tmp.path(), "src/main.cpp", "alpha beta"));
        EXPECT_FALSE(loaded.loadFileHistory(tmp.path(), "never_saved.cpp", "alpha beta"));
        const auto loadedUndo{ loaded.undo("src/main.cpp", "alpha beta") };

        ASSERT_TRUE(loadedUndo.has_value());
        EXPECT_EQ(*loadedUndo, "alpha");
        (void)rootId;
    }
}