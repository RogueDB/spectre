#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "algorithms/history.h"

namespace
{
    struct ScopedTempPath
    {
        std::filesystem::path m_path{};

        explicit ScopedTempPath(const std::string& name)
            : m_path{ std::filesystem::temp_directory_path() / name }
        {
            std::error_code ec{};
            std::filesystem::remove_all(m_path, ec);
        }

        ~ScopedTempPath()
        {
            std::error_code ec{};
            std::filesystem::remove_all(m_path, ec);
        }
    };

    void writeDiskBytes(const std::filesystem::path& path, const std::string_view content)
    {
        std::error_code ec{};
        if (path.has_parent_path())
        {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream out{ path, std::ios::binary | std::ios::trunc };
        ASSERT_TRUE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
    }

    void appendRawU8(std::string& out, const uint8_t v)
    {
        out.push_back(static_cast<char>(v));
    }

    void appendRawU32(std::string& out, const uint32_t v)
    {
        const char b[4]{
            static_cast<char>(v & 0xFFU),
            static_cast<char>((v >> 8U) & 0xFFU),
            static_cast<char>((v >> 16U) & 0xFFU),
            static_cast<char>((v >> 24U) & 0xFFU)
        };
        out.append(b, 4ULL);
    }

    void appendRawU64(std::string& out, const uint64_t v)
    {
        const char b[8]{
            static_cast<char>(v & 0xFFULL),
            static_cast<char>((v >> 8U) & 0xFFULL),
            static_cast<char>((v >> 16U) & 0xFFULL),
            static_cast<char>((v >> 24U) & 0xFFULL),
            static_cast<char>((v >> 32U) & 0xFFULL),
            static_cast<char>((v >> 40U) & 0xFFULL),
            static_cast<char>((v >> 48U) & 0xFFULL),
            static_cast<char>((v >> 56U) & 0xFFULL)
        };
        out.append(b, 8ULL);
    }

    void appendRawString(std::string& out, const std::string_view sv)
    {
        appendRawU32(out, static_cast<uint32_t>(sv.size()));
        out.append(sv.data(), sv.size());
    }

    void appendRawHash(std::string& out, const rogue::StateHash& h)
    {
        for (const uint64_t word : h) appendRawU64(out, word);
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. Free Functions: computeStateHash, formatStateHashHex, classifyDiffAction
// -----------------------------------------------------------------------------

TEST(HistoryUtilsTest, ComputeStateHashAndFormatHexBoundaries)
{
    const rogue::StateHash emptyHash{ rogue::computeStateHash("") };
    EXPECT_EQ(
        rogue::formatStateHashHex(emptyHash, 64ULL),
        "243f6a8885a308d313198a2e037073444629901b5282fc7fea843afacc5c0ca8");

    const rogue::StateHash abcHash{ rogue::computeStateHash("abc") };
    const std::string abcFull{ "b8f46af0f000d3173c5969385afe5b249af44bea00f17c69ddefe70d2f04a9be" };
    EXPECT_NE(abcHash, emptyHash);
    EXPECT_EQ(rogue::formatStateHashHex(abcHash, 0ULL), "");
    EXPECT_EQ(rogue::formatStateHashHex(abcHash, 1ULL), "b");
    EXPECT_EQ(rogue::formatStateHashHex(abcHash), "b8f46af0f000d317"); // default = 16
    EXPECT_EQ(rogue::formatStateHashHex(abcHash, 64ULL), abcFull);
    EXPECT_EQ(rogue::formatStateHashHex(abcHash, 128ULL), abcFull);    // clamped to 64

    // Embedded null bytes must be hashed by full length, not truncated as C-strings
    const std::string_view nulls{ "\0\0\0", 3ULL };
    const rogue::StateHash nullHash{ rogue::computeStateHash(nulls) };
    EXPECT_NE(nullHash, emptyHash);
    EXPECT_NE(nullHash, abcHash);
    EXPECT_EQ(
        rogue::formatStateHashHex(nullHash, 64ULL),
        "76e505f3d8414530770e70f7c68fe021fa1f3356a1f814fbcd6289189b9a933a");
}

TEST(HistoryUtilsTest, ClassifyDiffActionAllBranches)
{
    EXPECT_EQ(rogue::classifyDiffAction(0U, ""), rogue::HistoryAction::None);
    EXPECT_EQ(rogue::classifyDiffAction(0U, "new"), rogue::HistoryAction::Insert);
    EXPECT_EQ(rogue::classifyDiffAction(1U, ""), rogue::HistoryAction::Delete);
    EXPECT_EQ(rogue::classifyDiffAction(std::numeric_limits<uint32_t>::max(), ""), rogue::HistoryAction::Delete);
    EXPECT_EQ(rogue::classifyDiffAction(3U, "rep"), rogue::HistoryAction::Change);
}

// -----------------------------------------------------------------------------
// 2. Registration, Discard, Accessors & Subtree Isolation
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, RegisterDiscardAccessorsAndSubtreeIsolation)
{
    rogue::HistoryGraph graph{};
    const rogue::HistoryGraph& cgraph{ graph };

    // Node 0 is reserved for kGlobalCommitRootId
    EXPECT_EQ(graph.m_nodes.size(), 1ULL);
    EXPECT_FALSE(graph.fileRootOfNode(rogue::kGlobalCommitRootId).has_value());
    EXPECT_FALSE(graph.fileRootOfNode(99ULL).has_value());
    EXPECT_EQ(graph.fileKeyOfNode(rogue::kGlobalCommitRootId), nullptr);
    EXPECT_EQ(graph.fileKeyOfNode(99ULL), nullptr);

    // Missing file accessors
    EXPECT_EQ(graph.subtreeFor("missing"), nullptr);
    EXPECT_EQ(cgraph.subtreeFor("missing"), nullptr);
    EXPECT_FALSE(graph.rootOfFile("missing").has_value());
    EXPECT_FALSE(graph.currentNodeOfFile("missing").has_value());

    // Register two independent files
    const uint64_t rootA{ graph.registerFile("a.txt", "") };
    const uint64_t rootB{ graph.registerFile("b.txt", "BBB\n") };
    EXPECT_EQ(rootA, 1ULL);
    EXPECT_EQ(rootB, 2ULL);
    EXPECT_EQ(graph.m_activeFile, "b.txt");
    EXPECT_EQ(graph.rootOfFile("a.txt"), std::optional<uint64_t>{ rootA });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), std::optional<uint64_t>{ rootA });
    EXPECT_EQ(graph.rootOfFile("b.txt"), std::optional<uint64_t>{ rootB });
    EXPECT_EQ(graph.currentNodeOfFile("b.txt"), std::optional<uint64_t>{ rootB });
    ASSERT_NE(cgraph.subtreeFor("b.txt"), nullptr);
    EXPECT_EQ(cgraph.subtreeFor("b.txt")->m_currentHash, rogue::computeStateHash("BBB\n"));
    EXPECT_EQ(cgraph.subtreeFor("b.txt")->m_changeCount, 0ULL);
    EXPECT_EQ(graph.childrenOf(rogue::kGlobalCommitRootId), (std::vector<uint64_t>{ rootA, rootB }));
    EXPECT_EQ(*graph.fileKeyOfNode(rootA), "a.txt");
    EXPECT_EQ(*graph.fileKeyOfNode(rootB), "b.txt");

    // Edit a.txt then discard its history -> creates a fresh root, b.txt remains untouched
    const auto a1{ graph.recordChange("a.txt", "", 0U, 0U, "hello", rogue::HistoryAction::Insert) };
    ASSERT_TRUE(a1.has_value());
    EXPECT_EQ(graph.subtreeFor("a.txt")->m_changeCount, 1ULL);

    graph.discardFileHistory("a.txt", "fresh");
    EXPECT_NE(graph.rootOfFile("a.txt"), std::optional<uint64_t>{ rootA });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), graph.rootOfFile("a.txt"));
    EXPECT_EQ(graph.subtreeFor("a.txt")->m_changeCount, 0ULL);
    EXPECT_EQ(graph.subtreeFor("a.txt")->m_currentHash, rogue::computeStateHash("fresh"));
    EXPECT_FALSE(graph.undo("a.txt", "fresh").has_value());
    EXPECT_FALSE(graph.checkoutNode("a.txt", *a1, "fresh").has_value());
    EXPECT_EQ(graph.currentNodeOfFile("b.txt"), std::optional<uint64_t>{ rootB });
}

// -----------------------------------------------------------------------------
// 3. External Change Detection: Discard Entire Undo/Redo History on Drift
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, VerifyOrDiscardExternalChangesHandlesBufferAndDiskDrift)
{
    ScopedTempPath diskFile{ "spectre_hist_ext_drift.txt" };
    writeDiskBytes(diskFile.m_path, "line1\r\nline2\r\n");

    rogue::HistoryGraph graph{};

    // Unregistered file registers cleanly and returns Clean
    EXPECT_EQ(graph.verifyOrDiscardExternalChanges("auto.txt", "init"), rogue::DriftStatus::Clean);
    ASSERT_NE(graph.subtreeFor("auto.txt"), nullptr);

    // Register tracked.txt matching normalized disk content ("line1\nline2\n")
    graph.registerFile("tracked.txt", "line1\nline2\n");
    ASSERT_TRUE(graph.recordChange("tracked.txt", "line1\nline2\n", 12U, 0U, "line3\n").has_value());
    EXPECT_EQ(graph.subtreeFor("tracked.txt")->m_changeCount, 1ULL);

    // Matching buffer with no disk path -> Clean
    EXPECT_EQ(
        graph.verifyOrDiscardExternalChanges("tracked.txt", "line1\nline2\nline3\n"),
        rogue::DriftStatus::Clean);
    EXPECT_EQ(graph.subtreeFor("tracked.txt")->m_changeCount, 1ULL);

    // Missing disk file is ignored -> Clean
    ScopedTempPath missingDisk{ "spectre_hist_missing_disk.txt" };
    EXPECT_EQ(
        graph.verifyOrDiscardExternalChanges("tracked.txt", "line1\nline2\nline3\n", missingDisk.m_path),
        rogue::DriftStatus::Clean);

    // Disk file differs from current buffer -> discards entire history and re-anchors to normalized disk text
    EXPECT_EQ(
        graph.verifyOrDiscardExternalChanges("tracked.txt", "line1\nline2\nline3\n", diskFile.m_path),
        rogue::DriftStatus::ExternalChangeDiscarded);
    EXPECT_EQ(graph.subtreeFor("tracked.txt")->m_changeCount, 0ULL);
    EXPECT_EQ(graph.subtreeFor("tracked.txt")->m_currentHash, rogue::computeStateHash("line1\nline2\n"));
    EXPECT_FALSE(graph.undo("tracked.txt", "line1\nline2\n").has_value());

    // Matching CRLF disk file normalizes to LF -> Clean
    EXPECT_EQ(
        graph.verifyOrDiscardExternalChanges("tracked.txt", "line1\nline2\n", diskFile.m_path),
        rogue::DriftStatus::Clean);

    // Buffer text mutated externally -> discards history
    ASSERT_TRUE(graph.recordChange("tracked.txt", "line1\nline2\n", 0U, 5U, "LINE1").has_value());
    EXPECT_EQ(
        graph.verifyOrDiscardExternalChanges("tracked.txt", "external_override"),
        rogue::DriftStatus::ExternalChangeDiscarded);
    EXPECT_EQ(graph.subtreeFor("tracked.txt")->m_changeCount, 0ULL);
    EXPECT_EQ(graph.subtreeFor("tracked.txt")->m_currentHash, rogue::computeStateHash("external_override"));
}

// -----------------------------------------------------------------------------
// 4. recordChange: Direct Before/After Capture, Overloads & Bounds/Overflow
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, RecordChangeDirectCaptureActionOverloadsAndBounds)
{
    rogue::HistoryGraph graph{};

    // Auto-registers untracked file "f" with "abc", inserts "X" at 0
    const auto n1{ graph.recordChange("f", "abc", 0U, 0U, "X", std::vector<char>{ 'I', 'X' }) };
    ASSERT_TRUE(n1.has_value());
    EXPECT_EQ(graph.m_nodes[*n1].m_begin, 0U);
    EXPECT_EQ(graph.m_nodes[*n1].m_erasedCount, 0U);
    EXPECT_EQ(graph.m_nodes[*n1].m_beforeText, "");
    EXPECT_EQ(graph.m_nodes[*n1].m_replacement, "X");
    EXPECT_EQ(graph.m_nodes[*n1].m_action, rogue::HistoryAction::Insert);

    // Max valid insertion offset: begin == text.size()
    const auto n2{ graph.recordChange("f", "Xabc", 4U, 0U, "Y", rogue::HistoryAction::Insert) };
    ASSERT_TRUE(n2.has_value());
    EXPECT_EQ(graph.m_nodes[*n2].m_begin, 4U);
    EXPECT_EQ(graph.m_nodes[*n2].m_beforeText, "");
    EXPECT_EQ(graph.m_nodes[*n2].m_replacement, "Y");

    // Change: directly captures m_beforeText == "abc"
    const auto n3{ graph.recordChange("f", "XabcY", 1U, 3U, "Z", std::vector<char>{ 'c', 'w' }) };
    ASSERT_TRUE(n3.has_value());
    EXPECT_EQ(graph.m_nodes[*n3].m_beforeText, "abc");
    EXPECT_EQ(graph.m_nodes[*n3].m_replacement, "Z");
    EXPECT_EQ(graph.m_nodes[*n3].m_action, rogue::HistoryAction::Change);

    // Delete via command vector
    const auto n4{ graph.recordChange("f", "XZY", 1U, 1U, "", std::vector<char>{ 'x' }) };
    ASSERT_TRUE(n4.has_value());
    EXPECT_EQ(graph.m_nodes[*n4].m_beforeText, "Z");
    EXPECT_EQ(graph.m_nodes[*n4].m_action, rogue::HistoryAction::Delete);

    // Command mapping: unknown char falls back to classifyDiffAction
    const auto n5{ graph.recordChange("f", "XY", 2U, 0U, "!", std::vector<char>{ '?' }) };
    ASSERT_TRUE(n5.has_value());
    EXPECT_EQ(graph.m_nodes[*n5].m_action, rogue::HistoryAction::Insert);

    // Command mapping: empty vector + default HistoryAction::None auto-classifies Delete
    const auto n6{ graph.recordChange("f", "XY!", 0U, 3U, "") };
    ASSERT_TRUE(n6.has_value());
    EXPECT_EQ(graph.m_nodes[*n6].m_beforeText, "XY!");
    EXPECT_EQ(graph.m_nodes[*n6].m_action, rogue::HistoryAction::Delete);

    // Invalid offsets & unsigned overflow guards must leave graph untouched
    constexpr uint32_t kMaxU32{ std::numeric_limits<uint32_t>::max() };
    const size_t nodesBefore{ graph.m_nodes.size() };
    const size_t edgesBefore{ graph.m_edges.size() };
    EXPECT_FALSE(graph.recordChange("f", "", 1U, 0U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("f", "", 0U, 1U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("f", "", kMaxU32, 1U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("f", "", 1U, kMaxU32, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("f", "", kMaxU32, kMaxU32, "bad").has_value());
    EXPECT_EQ(graph.m_nodes.size(), nodesBefore);
    EXPECT_EQ(graph.m_edges.size(), edgesBefore);
}

// -----------------------------------------------------------------------------
// 5. Rolling 500-Change Cap Per File
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, PrunesFileHistoryAtMaxChangesPerFileCap)
{
    rogue::HistoryGraph graph{};
    graph.registerFile("other.txt", "keep");
    ASSERT_TRUE(graph.recordChange("other.txt", "keep", 4U, 0U, "!").has_value());

    std::string text{};
    graph.registerFile("capped.txt", text);

    // Record exactly kMaxChangesPerFile (500) changes -> no prune yet
    for (size_t i{ 0ULL }; i < rogue::kMaxChangesPerFile; ++i)
    {
        const uint32_t pos{ static_cast<uint32_t>(text.size()) };
        ASSERT_TRUE(graph.recordChange("capped.txt", text, pos, 0U, "a").has_value());
        text.push_back('a');
    }
    EXPECT_EQ(graph.subtreeFor("capped.txt")->m_changeCount, rogue::kMaxChangesPerFile);

    // 501st change triggers rolling prune, keeping exactly 500 most recent changes
    ASSERT_TRUE(graph.recordChange("capped.txt", text, static_cast<uint32_t>(text.size()), 0U, "b").has_value());
    text.push_back('b');
    EXPECT_EQ(graph.subtreeFor("capped.txt")->m_changeCount, rogue::kMaxChangesPerFile);

    // All 500 retained changes can be undone cleanly, stopping at the pruned root ("a")
    size_t undoCount{ 0ULL };
    while (const auto prev{ graph.undo("capped.txt", text) })
    {
        text = *prev;
        ++undoCount;
    }
    EXPECT_EQ(undoCount, rogue::kMaxChangesPerFile);
    EXPECT_EQ(text, "a");

    // Unrelated file's history survived the rebuild intact
    EXPECT_EQ(graph.undo("other.txt", "keep!"), std::optional<std::string>{ "keep" });
}

// -----------------------------------------------------------------------------
// 6. Undo, Redo, Branching & CheckoutNode
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, UndoRedoBranchingAndCheckoutAcrossLCA)
{
    rogue::HistoryGraph graph{};
    EXPECT_FALSE(graph.undo("missing", "").has_value());
    EXPECT_FALSE(graph.redo("missing", "").has_value());

    const uint64_t rootA{ graph.registerFile("a.txt", "0123") };
    const uint64_t rootB{ graph.registerFile("b.txt", "BBBB") };

    // At root: undo and redo both return nullopt
    EXPECT_FALSE(graph.undo("a.txt", "0123").has_value());
    EXPECT_FALSE(graph.redo("a.txt", "0123").has_value());

    // Branch 0: "0123" -> "X123"
    const auto b0{ graph.recordChange("a.txt", "0123", 0U, 1U, "X", rogue::HistoryAction::Change) };
    ASSERT_TRUE(b0.has_value());
    EXPECT_FALSE(graph.redo("a.txt", "X123").has_value());

    // Undo back to "0123", then redo via redoStack back to "X123"
    EXPECT_EQ(graph.undo("a.txt", "X123"), std::optional<std::string>{ "0123" });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), std::optional<uint64_t>{ rootA });
    EXPECT_EQ(graph.redo("a.txt", "0123"), std::optional<std::string>{ "X123" });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), b0);

    // Undo back to rootA and fork Branch 1: "0123" -> "012Y" (clears redoStack)
    ASSERT_EQ(graph.undo("a.txt", "X123"), std::optional<std::string>{ "0123" });
    const auto b1{ graph.recordChange("a.txt", "0123", 3U, 1U, "Y", rogue::HistoryAction::Change) };
    ASSERT_TRUE(b1.has_value());
    EXPECT_FALSE(graph.redo("a.txt", "012Y").has_value());

    // Checkout rootA and test explicit childBranchIdx: OOB fails, 0 -> b0, 1 -> b1
    ASSERT_EQ(graph.checkoutNode("a.txt", rootA, "012Y"), std::optional<std::string>{ "0123" });
    EXPECT_FALSE(graph.redo("a.txt", "0123", 2ULL).has_value());
    EXPECT_EQ(graph.redo("a.txt", "0123", 0ULL), std::optional<std::string>{ "X123" });
    EXPECT_EQ(graph.m_preferredChild[rootA], b0);

    // Default redo from rootA follows preferredChild (b0)
    ASSERT_EQ(graph.checkoutNode("a.txt", rootA, "X123"), std::optional<std::string>{ "0123" });
    EXPECT_EQ(graph.redo("a.txt", "0123"), std::optional<std::string>{ "X123" });

    // Checkout across siblings (b0 -> b1) via LCA (rootA)
    EXPECT_EQ(graph.checkoutNode("a.txt", *b1, "X123"), std::optional<std::string>{ "012Y" });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), b1);

    // Checkout same node returns current text unchanged
    EXPECT_EQ(graph.checkoutNode("a.txt", *b1, "012Y"), std::optional<std::string>{ "012Y" });

    // Invalid checkoutNode guards: missing file, OOB ID, cross-file ID
    EXPECT_FALSE(graph.checkoutNode("missing", rootA, "012Y").has_value());
    EXPECT_FALSE(graph.checkoutNode("a.txt", 999ULL, "012Y").has_value());
    EXPECT_FALSE(graph.checkoutNode("a.txt", rootB, "012Y").has_value());

    // External buffer mismatch during undo/redo/checkout discards history and returns nullopt
    EXPECT_FALSE(graph.undo("a.txt", "tampered").has_value());
    EXPECT_EQ(graph.subtreeFor("a.txt")->m_changeCount, 0ULL);
    EXPECT_FALSE(graph.redo("a.txt", "tampered_again").has_value());
    EXPECT_FALSE(graph.checkoutNode("a.txt", *graph.rootOfFile("a.txt"), "tampered_third").has_value());
}

// -----------------------------------------------------------------------------
// 7. Tree & Lineage Queries: parentOf, parentsOf, childrenOf, lineageToNode, LCA
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, TreeAndLineageQueriesCoverRootsSiblingsCrossFileAndOob)
{
    rogue::HistoryGraph graph{};
    const uint64_t rA{ graph.registerFile("A", "ab") };
    const uint64_t rB{ graph.registerFile("B", "xy") };

    const auto a1{ graph.recordChange("A", "ab", 0U, 1U, "A") }; // "Ab"
    const auto a2{ graph.recordChange("A", "Ab", 1U, 1U, "B") }; // "AB"
    ASSERT_TRUE(graph.checkoutNode("A", *a1, "AB").has_value());
    const auto a3{ graph.recordChange("A", "Ab", 1U, 1U, "C") }; // "AC"

    EXPECT_FALSE(graph.parentOf(rogue::kGlobalCommitRootId).has_value());
    EXPECT_FALSE(graph.parentOf(rA).has_value());
    EXPECT_TRUE(graph.parentsOf(rA).empty());
    EXPECT_FALSE(graph.parentOf(999ULL).has_value());
    EXPECT_EQ(graph.parentOf(*a2), a1);
    EXPECT_EQ(graph.parentsOf(*a2), (std::vector<uint64_t>{ *a1 }));

    EXPECT_EQ(graph.childrenOf(rA), (std::vector<uint64_t>{ *a1 }));
    EXPECT_EQ(graph.childrenOf(*a1), (std::vector<uint64_t>{ *a2, *a3 }));
    EXPECT_TRUE(graph.childrenOf(*a3).empty());
    EXPECT_TRUE(graph.childrenOf(999ULL).empty());

    EXPECT_EQ(graph.lineageToNode(rA), (std::vector<uint64_t>{ rA }));
    EXPECT_EQ(graph.lineageToNode(*a3), (std::vector<uint64_t>{ rA, *a1, *a3 }));
    EXPECT_TRUE(graph.lineageToNode(rogue::kGlobalCommitRootId).empty());
    EXPECT_TRUE(graph.lineageToNode(999ULL).empty());

    EXPECT_EQ(graph.lowestCommonAncestor(*a2, *a2), a2);
    EXPECT_EQ(graph.lowestCommonAncestor(rA, *a3), std::optional<uint64_t>{ rA });
    EXPECT_EQ(graph.lowestCommonAncestor(*a2, *a3), a1);
    EXPECT_FALSE(graph.lowestCommonAncestor(*a2, rB).has_value());
    EXPECT_FALSE(graph.lowestCommonAncestor(*a2, 999ULL).has_value());
}

// -----------------------------------------------------------------------------
// 8. Per-File Persistence: .spectre/history/<hash>.hist, SHG3 & Corrupt Payloads
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, PerFilePersistenceRoundTripAndExternalDiscard)
{
    ScopedTempPath workspaceDir{ "spectre_hist_workspace_test" };

    // Path resolution boundaries
    EXPECT_TRUE(rogue::HistoryGraph::resolveFileHistoryPath({}, "src/main.cpp").empty());
    EXPECT_TRUE(rogue::HistoryGraph::resolveFileHistoryPath(workspaceDir.m_path, "").empty());
    const std::filesystem::path resolved{
        rogue::HistoryGraph::resolveFileHistoryPath(workspaceDir.m_path, "src/main.cpp")
    };
    EXPECT_EQ(resolved.parent_path(), workspaceDir.m_path / ".spectre" / "history");
    EXPECT_EQ(resolved.extension(), ".hist");
    EXPECT_EQ(resolved.stem().string().size(), 16ULL);

    // Build branched history for src/main.cpp
    rogue::HistoryGraph graph{};
    const uint64_t root{ graph.registerFile("src/main.cpp", "int x = 1;\n") };
    const auto n1{ graph.recordChange("src/main.cpp", "int x = 1;\n", 8U, 1U, "42", rogue::HistoryAction::Change) };
    ASSERT_TRUE(n1.has_value());
    ASSERT_TRUE(graph.checkoutNode("src/main.cpp", root, "int x = 42;\n").has_value());
    const auto n2{ graph.recordChange("src/main.cpp", "int x = 1;\n", 8U, 1U, "99", rogue::HistoryAction::Change) };
    ASSERT_TRUE(n2.has_value());

    // Invalid save guards: empty key, virtual help buffer, missing file, empty workspace
    EXPECT_FALSE(graph.saveFileHistory(workspaceDir.m_path, ""));
    EXPECT_FALSE(graph.saveFileHistory(workspaceDir.m_path, "[Help - Keybindings]"));
    EXPECT_FALSE(graph.saveFileHistory(workspaceDir.m_path, "unregistered.cpp"));
    EXPECT_FALSE(graph.saveFileHistory({}, "src/main.cpp"));
    EXPECT_TRUE(graph.serializeFileHistory("unregistered.cpp").empty());

    // Save to .spectre/history/<hash>.hist
    ASSERT_TRUE(graph.saveFileHistory(workspaceDir.m_path, "src/main.cpp"));
    EXPECT_TRUE(std::filesystem::is_regular_file(resolved));

    // Load into a fresh HistoryGraph with matching buffer text -> full undo/branching works
    rogue::HistoryGraph restored{};
    ASSERT_TRUE(restored.loadFileHistory(workspaceDir.m_path, "src/main.cpp", "int x = 99;\n"));
    EXPECT_EQ(restored.subtreeFor("src/main.cpp")->m_changeCount, 2ULL);
    EXPECT_EQ(restored.undo("src/main.cpp", "int x = 99;\n"), std::optional<std::string>{ "int x = 1;\n" });
    EXPECT_EQ(restored.redo("src/main.cpp", "int x = 1;\n", 0ULL), std::optional<std::string>{ "int x = 42;\n" });

    // Load with externally modified buffer text -> returns false and discards history
    rogue::HistoryGraph externalLoaded{};
    EXPECT_FALSE(externalLoaded.loadFileHistory(workspaceDir.m_path, "src/main.cpp", "externally changed\n"));
    ASSERT_NE(externalLoaded.subtreeFor("src/main.cpp"), nullptr);
    EXPECT_EQ(externalLoaded.subtreeFor("src/main.cpp")->m_changeCount, 0ULL);
    EXPECT_FALSE(externalLoaded.undo("src/main.cpp", "externally changed\n").has_value());

    // Load missing file or empty workspace -> returns false and initializes clean root
    EXPECT_FALSE(externalLoaded.loadFileHistory(workspaceDir.m_path, "does_not_exist.cpp", "abc"));
    EXPECT_FALSE(externalLoaded.loadFileHistory({}, "src/main.cpp", "abc"));
}

TEST(HistoryGraphTest, DeserializeFileHistoryRejectsMalformedPayloadsAndPrunesOversized)
{
    rogue::HistoryGraph src{};
    src.registerFile("f.txt", "abc");
    ASSERT_TRUE(src.recordChange("f.txt", "abc", 0U, 1U, "X", rogue::HistoryAction::Change).has_value());
    const std::string validBlob{ src.serializeFileHistory("f.txt") };
    ASSERT_TRUE(validBlob.starts_with("SHG3"));

    rogue::HistoryGraph target{};

    // 1. Empty, bad magic, and every prefix truncation of a valid payload
    EXPECT_FALSE(target.deserializeFileHistory("f.txt", "", "Xbc"));
    EXPECT_FALSE(target.deserializeFileHistory("f.txt", "SHG2xxxx", "Xbc"));
    for (size_t cut{ 0ULL }; cut < validBlob.size(); ++cut)
    {
        EXPECT_FALSE(target.deserializeFileHistory("f.txt", std::string_view{ validBlob }.substr(0ULL, cut), "Xbc"));
    }

    // 2. Trailing garbage byte after valid payload
    EXPECT_FALSE(target.deserializeFileHistory("f.txt", validBlob + std::string{ '\0' }, "Xbc"));

    // 3. Invalid header fields: currentLocal > opCount and opCount > kMaxSerializedCount
    {
        std::string badCur{ "SHG3" };
        appendRawHash(badCur, rogue::computeStateHash("Xbc"));
        appendRawU32(badCur, 2U); // currentLocal = 2
        appendRawU32(badCur, 0U); // opCount = 0
        EXPECT_FALSE(target.deserializeFileHistory("f.txt", badCur, "Xbc"));

        std::string badCount{ "SHG3" };
        appendRawHash(badCount, rogue::computeStateHash("Xbc"));
        appendRawU32(badCount, 0U);
        appendRawU32(badCount, 2U * 1024U * 1024U); // > kMaxSerializedCount
        EXPECT_FALSE(target.deserializeFileHistory("f.txt", badCount, "Xbc"));
    }

    // 4. Invalid parent index (parent > i) inside op record
    {
        std::string badParent{ "SHG3" };
        appendRawHash(badParent, rogue::computeStateHash("Xbc"));
        appendRawU32(badParent, 1U);
        appendRawU32(badParent, 1U);
        appendRawU32(badParent, 1U); // invalid: op 0 cannot have parent 1
        appendRawU32(badParent, UINT32_MAX);
        appendRawU32(badParent, UINT32_MAX);
        appendRawU32(badParent, 0U);
        appendRawU32(badParent, 1U);
        appendRawU8(badParent, static_cast<uint8_t>(rogue::HistoryAction::Change));
        appendRawString(badParent, "a");
        appendRawString(badParent, "X");
        EXPECT_FALSE(target.deserializeFileHistory("f.txt", badParent, "Xbc"));
    }

    // 5. Payload with > 500 ops loads and prunes down to kMaxChangesPerFile (500)
    {
        constexpr uint32_t kOverCap{ static_cast<uint32_t>(rogue::kMaxChangesPerFile + 5ULL) };
        const std::string finalText(kOverCap, 'z');
        std::string overBlob{ "SHG3" };
        appendRawHash(overBlob, rogue::computeStateHash(finalText));
        appendRawU32(overBlob, kOverCap);
        appendRawU32(overBlob, kOverCap);
        for (uint32_t i{ 0U }; i < kOverCap; ++i)
        {
            appendRawU32(overBlob, i);          // parent = i
            appendRawU32(overBlob, i);          // undoParent = i
            appendRawU32(overBlob, UINT32_MAX); // prefChild = none
            appendRawU32(overBlob, i);          // begin = i
            appendRawU32(overBlob, 0U);         // erasedCount = 0
            appendRawU8(overBlob, static_cast<uint8_t>(rogue::HistoryAction::Insert));
            appendRawString(overBlob, "");      // beforeText
            appendRawString(overBlob, "z");     // replacement
        }

        ASSERT_TRUE(target.deserializeFileHistory("over.txt", overBlob, finalText));
        EXPECT_EQ(target.subtreeFor("over.txt")->m_changeCount, rogue::kMaxChangesPerFile);
    }
}
