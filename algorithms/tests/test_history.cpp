#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "algorithms/history.h"

namespace
{
    struct ScopedTempPath
    {
        std::filesystem::path m_path{};

        explicit ScopedTempPath(const std::string& filename)
            : m_path{ std::filesystem::temp_directory_path() / filename }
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

    // Creates a commit-rooted HistoryGraph backed by an in-memory base resolver (models `jj file show`)
    [[nodiscard]] rogue::HistoryGraph makeGraphWithBases(
        std::unordered_map<std::string, std::string> baseFiles,
        std::string commitId = "test_base_commit")
    {
        return rogue::HistoryGraph{
            std::move(commitId),
            [files = std::move(baseFiles)](std::string_view, const std::string_view fileKey) -> std::optional<std::string>
            {
                const auto it{ files.find(std::string{ fileKey }) };
                return (it != files.end()) ? std::optional<std::string>{ it->second } : std::nullopt;
            }
        };
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. Free Functions & Diff Helpers: computeStateHash, formatStateHashHex,
//    classifyDiffAction, computeDiffChange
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

TEST(HistoryUtilsTest, ClassifyDiffActionAndUtf8SafeComputeDiffChange)
{
    // Min/max action classification branches
    EXPECT_EQ(rogue::classifyDiffAction(0U, ""), rogue::HistoryAction::None);
    EXPECT_EQ(rogue::classifyDiffAction(0U, "new"), rogue::HistoryAction::Insert);
    EXPECT_EQ(rogue::classifyDiffAction(1U, ""), rogue::HistoryAction::Delete);
    EXPECT_EQ(rogue::classifyDiffAction(std::numeric_limits<uint32_t>::max(), ""), rogue::HistoryAction::Delete);
    EXPECT_EQ(rogue::classifyDiffAction(3U, "rep"), rogue::HistoryAction::Change);

    // Identical strings produce a zero-op Change
    const rogue::Change noop{ rogue::HistoryGraph::computeDiffChange("same", "same") };
    EXPECT_EQ(noop.m_begin, 0U);
    EXPECT_EQ(noop.m_erasedCount, 0U);
    EXPECT_TRUE(noop.m_replacement.empty());
    EXPECT_EQ(noop.m_action, rogue::HistoryAction::None);
    EXPECT_FALSE(noop.m_isExternal);

    // Pure insertion ('i'), pure deletion ('x'), and in-place replacement ('c')
    const rogue::Change ins{ rogue::HistoryGraph::computeDiffChange("ac", "abc", std::nullopt, true) };
    EXPECT_EQ(ins.m_begin, 1U);
    EXPECT_EQ(ins.m_erasedCount, 0U);
    EXPECT_EQ(ins.m_replacement, "b");
    EXPECT_EQ(ins.m_action, rogue::HistoryAction::Insert);
    EXPECT_TRUE(ins.m_isExternal);

    const rogue::Change del{ rogue::HistoryGraph::computeDiffChange("abc", "ac", std::nullopt, true) };
    EXPECT_EQ(del.m_begin, 1U);
    EXPECT_EQ(del.m_erasedCount, 1U);
    EXPECT_TRUE(del.m_replacement.empty());
    EXPECT_EQ(del.m_action, rogue::HistoryAction::Delete);
    EXPECT_TRUE(del.m_isExternal);

    const rogue::Change chg{ rogue::HistoryGraph::computeDiffChange("abc", "aZc", std::nullopt, true) };
    EXPECT_EQ(chg.m_begin, 1U);
    EXPECT_EQ(chg.m_erasedCount, 1U);
    EXPECT_EQ(chg.m_replacement, "Z");
    EXPECT_EQ(chg.m_action, rogue::HistoryAction::Change);
    EXPECT_TRUE(chg.m_isExternal);

    // Explicit action override
    const rogue::Change explicitUndo{
        rogue::HistoryGraph::computeDiffChange("abc", "ab", rogue::HistoryAction::Undo, false)
    };
    EXPECT_EQ(explicitUndo.m_action, rogue::HistoryAction::Undo);
    EXPECT_FALSE(explicitUndo.m_isExternal);

    // UTF-8 boundary protection: shared leading byte (\xC3) or trailing continuation byte (\xA9)
    // must back off to codepoint boundaries instead of splitting multi-byte sequences
    const std::string utf8From{ "A\xC3\xA9Z" }; // A + é (U+00E9) + Z
    const std::string utf8LeadMatch{ "A\xC3\xA8Z" }; // A + è (U+00E8) + Z (shares \xC3 lead byte)
    const rogue::Change leadDiff{ rogue::HistoryGraph::computeDiffChange(utf8From, utf8LeadMatch) };
    EXPECT_EQ(leadDiff.m_begin, 1U);
    EXPECT_EQ(leadDiff.m_erasedCount, 2U);
    EXPECT_EQ(leadDiff.m_replacement, "\xC3\xA8");

    const std::string utf8TrailMatch{ "A\xC4\xA9Z" }; // A + ĩ (U+0129) + Z (shares \xA9 continuation byte)
    const rogue::Change trailDiff{ rogue::HistoryGraph::computeDiffChange(utf8From, utf8TrailMatch) };
    EXPECT_EQ(trailDiff.m_begin, 1U);
    EXPECT_EQ(trailDiff.m_erasedCount, 2U);
    EXPECT_EQ(trailDiff.m_replacement, "\xC4\xA9");
}

// -----------------------------------------------------------------------------
// 2. File Subtrees, Registration, Reanchor, Accessors & Base Resolver
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, RegisterReanchorAccessorsAndSubtreeIsolation)
{
    rogue::HistoryGraph graph{};
    const rogue::HistoryGraph& cgraph{ graph };

    // Node 0 is reserved for the global jj commit root
    EXPECT_EQ(graph.m_nodes.size(), 1ULL);
    EXPECT_FALSE(graph.fileRootOfNode(rogue::kGlobalCommitRootId).has_value());
    EXPECT_FALSE(graph.fileRootOfNode(99ULL).has_value());
    EXPECT_EQ(graph.fileKeyOfNode(rogue::kGlobalCommitRootId), nullptr);

    // Missing file accessors
    EXPECT_EQ(graph.subtreeFor("missing"), nullptr);
    EXPECT_EQ(cgraph.subtreeFor("missing"), nullptr);
    EXPECT_FALSE(graph.rootOfFile("missing").has_value());
    EXPECT_FALSE(graph.currentNodeOfFile("missing").has_value());
    EXPECT_FALSE(graph.hasExternalChanges("missing"));

    // Register empty working text (matches empty base -> rootA = 1)
    // and non-empty working text (diverges from empty base -> rootB = 2, working copy = 3)
    const uint64_t rootA{ graph.registerFile("a.txt", "") };
    const uint64_t rootB{ graph.registerFile("b.txt", "BBB\n") };
    EXPECT_EQ(rootA, 1ULL);
    EXPECT_EQ(rootB, 2ULL);
    EXPECT_EQ(graph.m_activeFile, "b.txt");
    EXPECT_EQ(graph.rootOfFile("a.txt"), std::optional<uint64_t>{ 1ULL });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), std::optional<uint64_t>{ 1ULL });
    EXPECT_EQ(graph.rootOfFile("b.txt"), std::optional<uint64_t>{ 2ULL });
    EXPECT_EQ(graph.currentNodeOfFile("b.txt"), std::optional<uint64_t>{ 3ULL });
    EXPECT_EQ(graph.m_nodes[3].m_action, rogue::HistoryAction::Insert);
    ASSERT_NE(cgraph.subtreeFor("a.txt"), nullptr);
    EXPECT_EQ(cgraph.subtreeFor("a.txt")->m_baseHash, rogue::computeStateHash(""));
    EXPECT_EQ(cgraph.resolveBaseText("a.txt"), std::optional<std::string>{ "" });
    EXPECT_EQ(graph.childrenOf(rogue::kGlobalCommitRootId), (std::vector<uint64_t>{ rootA, rootB }));

    const auto a1{ graph.recordChange("a.txt", "", 0U, 0U, "hello", std::vector<char>{ 'i' }) };
    ASSERT_EQ(a1, std::optional<uint64_t>{ 4ULL });
    EXPECT_EQ(*graph.materializeNode(rootB), "");
    EXPECT_EQ(*graph.materializeNode(*graph.currentNodeOfFile("b.txt")), "BBB\n");
    EXPECT_EQ(*graph.materializeNode(*a1), "hello");

    // Re-anchoring a.txt creates a new file root (id 5) + working copy delta (id 6),
    // preserves prior vertices, and rejects checking out orphaned node a1 under a.txt
    graph.reanchorFile("a.txt", "fresh");
    EXPECT_EQ(graph.rootOfFile("a.txt"), std::optional<uint64_t>{ 5ULL });
    EXPECT_EQ(graph.currentNodeOfFile("a.txt"), std::optional<uint64_t>{ 6ULL });
    EXPECT_EQ(graph.m_nodes.size(), 7ULL);
    EXPECT_EQ(*graph.materializeNode(5ULL), "");
    EXPECT_EQ(*graph.materializeNode(6ULL), "fresh");
    EXPECT_FALSE(graph.checkoutNode("a.txt", *a1, "fresh").has_value());
    EXPECT_EQ(*graph.materializeNode(*graph.currentNodeOfFile("b.txt")), "BBB\n");

    // Re-anchoring an unregistered file registers it cleanly (root = 7, working copy = 8)
    graph.reanchorFile("c.txt", "CCC");
    EXPECT_EQ(graph.rootOfFile("c.txt"), std::optional<uint64_t>{ 7ULL });
    EXPECT_EQ(graph.currentNodeOfFile("c.txt"), std::optional<uint64_t>{ 8ULL });
    EXPECT_EQ(*graph.materializeNode(8ULL), "CCC");

    // setBaseResolver switches dynamic base lookup cleanly
    graph.setBaseResolver([](std::string_view, std::string_view key) -> std::optional<std::string> {
        if (key == "resolved.txt") return std::string{ "from_jj\n" };
        return std::nullopt;
    });
    EXPECT_EQ(graph.resolveBaseText("resolved.txt"), std::optional<std::string>{ "from_jj\n" });
    EXPECT_EQ(graph.resolveBaseText("untracked.txt"), std::optional<std::string>{ "" });
}

// -----------------------------------------------------------------------------
// 3. Replay-Based External Change Detection & Diff Classification ('i','x','c')
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, SyncExternalChangesAndVerifyIntegrityCoverBufferDiskAndBaseMismatch)
{
    ScopedTempPath diskFile{ "spectre_hist_ext_sync.txt" };
    writeDiskBytes(diskFile.m_path, "line1\r\nline2\r\n");

    std::string dynamicBase{ "base\n" };
    rogue::HistoryGraph graph{
        "commit_1",
        [&](std::string_view, std::string_view key) -> std::optional<std::string>
        {
            if (key == "tracked.txt") return dynamicBase;
            return std::nullopt;
        }
    };

    // Unregistered file auto-registers via verifyIntegrity / syncExternalChanges
    EXPECT_EQ(graph.verifyIntegrity("auto.txt", "init"), rogue::DriftStatus::Clean);
    EXPECT_EQ(graph.rootOfFile("auto.txt"), std::optional<uint64_t>{ 1ULL });
    EXPECT_FALSE(graph.syncExternalChanges("auto2.txt", "abc").has_value());
    EXPECT_TRUE(graph.rootOfFile("auto2.txt").has_value());

    // Register tracked.txt matching dynamicBase
    const uint64_t root{ graph.registerFile("tracked.txt", "base\n") };
    EXPECT_EQ(graph.currentNodeOfFile("tracked.txt"), std::optional<uint64_t>{ root });
    EXPECT_FALSE(graph.hasExternalChanges("tracked.txt"));
    EXPECT_FALSE(graph.isExternalNode(999ULL));

    // 1. External insertion ('i') in buffer
    const auto extInsId{ graph.syncExternalChanges("tracked.txt", "base\nadded\n") };
    ASSERT_TRUE(extInsId.has_value());
    EXPECT_TRUE(graph.isExternalNode(*extInsId));
    EXPECT_TRUE(graph.hasExternalChanges("tracked.txt"));
    EXPECT_EQ(graph.m_nodes[*extInsId].m_action, rogue::HistoryAction::Insert);
    EXPECT_EQ(*graph.materializeNode(*extInsId), "base\nadded\n");

    // 2. External deletion ('x') in buffer
    const auto extDelId{ graph.syncExternalChanges("tracked.txt", "base\n") };
    ASSERT_TRUE(extDelId.has_value());
    EXPECT_EQ(graph.m_nodes[*extDelId].m_action, rogue::HistoryAction::Delete);
    EXPECT_TRUE(graph.isExternalNode(*extDelId));
    EXPECT_EQ(*graph.materializeNode(*extDelId), "base\n");

    // 3. External in-place modification ('c') in buffer
    const auto extChgId{ graph.syncExternalChanges("tracked.txt", "BASE\n") };
    ASSERT_TRUE(extChgId.has_value());
    EXPECT_EQ(graph.m_nodes[*extChgId].m_action, rogue::HistoryAction::Change);
    EXPECT_TRUE(graph.isExternalNode(*extChgId));
    EXPECT_EQ(*graph.materializeNode(*extChgId), "BASE\n");

    // Rewinding to extDelId and re-syncing with "BASE\n" reuses existing matching external child
    ASSERT_EQ(graph.checkoutNode("tracked.txt", *extDelId, "BASE\n"), std::optional<std::string>{ "base\n" });
    const size_t nodeCountBeforeReuse{ graph.m_nodes.size() };
    EXPECT_FALSE(graph.syncExternalChanges("tracked.txt", "BASE\n").has_value());
    EXPECT_EQ(graph.m_nodes.size(), nodeCountBeforeReuse);
    EXPECT_EQ(graph.currentNodeOfFile("tracked.txt"), extChgId);

    // 4. Tracked disk file with CRLF normalizes to LF and creates an external side-branch without moving current head
    const uint64_t headBeforeDisk{ *graph.currentNodeOfFile("tracked.txt") };
    const auto diskSideId{ graph.syncExternalChanges("tracked.txt", "BASE\n", diskFile.m_path) };
    ASSERT_TRUE(diskSideId.has_value());
    EXPECT_EQ(graph.currentNodeOfFile("tracked.txt"), std::optional<uint64_t>{ headBeforeDisk });
    EXPECT_TRUE(graph.isExternalNode(*diskSideId));
    EXPECT_EQ(*graph.materializeNode(*diskSideId), "line1\nline2\n");

    // Calling again with identical disk content reuses side-branch instead of duplicating it
    const size_t countAfterSide{ graph.m_nodes.size() };
    EXPECT_FALSE(graph.syncExternalChanges("tracked.txt", "BASE\n", diskFile.m_path).has_value());
    EXPECT_EQ(graph.m_nodes.size(), countAfterSide);

    // Missing disk file is ignored cleanly
    ScopedTempPath missingDisk{ "spectre_hist_missing_disk.txt" };
    EXPECT_EQ(graph.verifyIntegrity("tracked.txt", "BASE\n", missingDisk.m_path), rogue::DriftStatus::Clean);

    // 5. Broken current node re-anchors cleanly during syncExternalChanges
    graph.subtreeFor("tracked.txt")->m_currentNodeId = 9999ULL;
    EXPECT_FALSE(graph.syncExternalChanges("tracked.txt", "recovered\n").has_value());
    EXPECT_EQ(*graph.materializeNode(*graph.currentNodeOfFile("tracked.txt")), "recovered\n");

    // 6. verifyIntegrity detects BaseHashMismatch if resolver shifts after sync
    bool flipOnSecondResolve{ false };
    rogue::HistoryGraph driftGraph{
        "commit_2",
        [&](std::string_view, std::string_view) -> std::optional<std::string>
        {
            if (flipOnSecondResolve) return std::string{ "mutated_base" };
            flipOnSecondResolve = true;
            return std::string{ "orig_base" };
        }
    };
    driftGraph.registerFile("f.txt", "orig_base");
    flipOnSecondResolve = false; // 1st call inside materializeNode -> "orig_base", 2nd inside verifyIntegrity -> "mutated_base"
    EXPECT_EQ(driftGraph.verifyIntegrity("f.txt", "orig_base"), rogue::DriftStatus::BaseHashMismatch);
}

// -----------------------------------------------------------------------------
// 4. recordChange: Action Mapping, Min/Max Boundaries & Invalid Payloads
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, RecordChangeActionOverloadsBoundariesAndExactPayload)
{
    rogue::HistoryGraph graph{};

    // Auto-registers untracked file "f" with working text "abc":
    // node 0 = global root, node 1 = file root (""), node 2 = initial working copy ("abc"), node 3 = change ("Xabc")
    const auto n1{ graph.recordChange("f", "abc", 0U, 0U, "X", std::vector<char>{ 'I', 'X' }) };
    ASSERT_EQ(n1, std::optional<uint64_t>{ 3ULL });
    EXPECT_EQ(*graph.materializeNode(3ULL), "Xabc");
    EXPECT_EQ(graph.m_nodes[3].m_begin, 0U);
    EXPECT_EQ(graph.m_nodes[3].m_erasedCount, 0U);
    EXPECT_EQ(graph.m_nodes[3].m_replacement, "X");
    EXPECT_EQ(graph.m_nodes[3].m_action, rogue::HistoryAction::Insert);
    EXPECT_FALSE(graph.m_nodes[3].m_isExternal);
    ASSERT_EQ(graph.m_edges.size(), 3ULL);
    EXPECT_EQ(graph.m_edges[2].m_from, 2ULL);
    EXPECT_EQ(graph.m_edges[2].m_to, 3ULL);

    // Max valid insertion offset: begin == text.size(), explicit HistoryAction overload
    const auto n2{ graph.recordChange("f", "Xabc", 4U, 0U, "Y", rogue::HistoryAction::Insert) };
    ASSERT_EQ(n2, std::optional<uint64_t>{ 4ULL });
    EXPECT_EQ(*graph.materializeNode(4ULL), "XabcY");

    // Command-vector mapping coverage: 'c'/'r' -> Change, 'd'/'x' -> Delete, 'u' -> Undo, 'U' -> Redo, 'm' -> Merge, unknown -> fallback
    const auto n3{ graph.recordChange("f", "XabcY", 1U, 3U, "Z", std::vector<char>{ 'c', 'w' }) };
    ASSERT_TRUE(n3.has_value());
    EXPECT_EQ(graph.m_nodes[*n3].m_action, rogue::HistoryAction::Change);

    const auto n4{ graph.recordChange("f", "XZY", 1U, 1U, "", std::vector<char>{ 'x' }) };
    ASSERT_TRUE(n4.has_value());
    EXPECT_EQ(graph.m_nodes[*n4].m_action, rogue::HistoryAction::Delete);

    const auto n5{ graph.recordChange("f", "XY", 2U, 0U, "!", std::vector<char>{ '?' }) }; // unknown command falls back to classifyDiffAction
    ASSERT_TRUE(n5.has_value());
    EXPECT_EQ(graph.m_nodes[*n5].m_action, rogue::HistoryAction::Insert);

    const auto n6{ graph.recordChange("f", "XY!", 0U, 3U, "") }; // default HistoryAction::None auto-classifies Delete
    ASSERT_TRUE(n6.has_value());
    EXPECT_EQ(graph.m_nodes[*n6].m_action, rogue::HistoryAction::Delete);
    EXPECT_EQ(*graph.materializeNode(*n6), "");

    // Invalid offsets on empty and non-empty states must not mutate graph
    const size_t nodesBeforeBad{ graph.m_nodes.size() };
    const size_t edgesBeforeBad{ graph.m_edges.size() };
    EXPECT_FALSE(graph.recordChange("f", "", 1U, 0U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("f", "", 0U, 1U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("f", "", std::numeric_limits<uint32_t>::max(), 1U, "bad").has_value());
    EXPECT_EQ(graph.m_nodes.size(), nodesBeforeBad);
    EXPECT_EQ(graph.m_edges.size(), edgesBeforeBad);
}

// -----------------------------------------------------------------------------
// 5. undo: Non-Destructive Forking, Edge Deltas & External Reconciliation
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, UndoCreatesExactForkVertexAndHandlesBoundaries)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({
        { "main.cpp", "int x = 1;\n" },
        { "ins", "abc" },
        { "del", "xyz" }
    }) };
    EXPECT_FALSE(graph.undo("missing", "").has_value());

    const uint64_t root{ graph.registerFile("main.cpp", "int x = 1;\n") };
    EXPECT_EQ(root, 1ULL);
    // Cannot undo at file root (jj base commit boundary)
    EXPECT_FALSE(graph.undo("main.cpp", "int x = 1;\n").has_value());
    EXPECT_EQ(graph.m_nodes.size(), 2ULL);
    EXPECT_EQ(graph.m_edges.size(), 1ULL);

    // Normal replacement undo
    const auto n1{ graph.recordChange("main.cpp", "int x = 1;\n", 8U, 1U, "42", std::vector<char>{ 'c', 'l' }) };
    ASSERT_EQ(n1, std::optional<uint64_t>{ 2ULL });
    const auto undone{ graph.undo("main.cpp", "int x = 42;\n") };
    ASSERT_TRUE(undone.has_value());
    EXPECT_EQ(*undone, "int x = 1;\n");

    // Exact vertex & edge verification: node 3 is a child of node 2 with Undo action
    EXPECT_EQ(graph.m_nodes.size(), 4ULL);
    EXPECT_EQ(graph.currentNodeOfFile("main.cpp"), std::optional<uint64_t>{ 3ULL });
    ASSERT_EQ(graph.m_edges.size(), 3ULL);
    EXPECT_EQ(graph.m_edges[2].m_from, 2ULL);
    EXPECT_EQ(graph.m_edges[2].m_to, 3ULL);
    EXPECT_EQ(graph.m_nodes[3].m_begin, 8U);
    EXPECT_EQ(graph.m_nodes[3].m_erasedCount, 2U);
    EXPECT_EQ(graph.m_nodes[3].m_replacement, "1");
    EXPECT_EQ(graph.m_nodes[3].m_action, rogue::HistoryAction::Undo);
    EXPECT_EQ(*graph.materializeNode(3ULL), "int x = 1;\n");

    // Undo of pure insertion at end of buffer (begin == parent.size())
    graph.registerFile("ins", "abc"); // node 4
    ASSERT_EQ(graph.recordChange("ins", "abc", 3U, 0U, "def", std::vector<char>{ 'A' }), std::optional<uint64_t>{ 5ULL });
    const auto undoneIns{ graph.undo("ins", "abcdef") };
    ASSERT_TRUE(undoneIns.has_value());
    EXPECT_EQ(*undoneIns, "abc");
    EXPECT_EQ(graph.m_nodes[6].m_begin, 3U);
    EXPECT_EQ(graph.m_nodes[6].m_erasedCount, 3U);
    EXPECT_EQ(graph.m_nodes[6].m_replacement, "");
    EXPECT_EQ(graph.m_nodes[6].m_action, rogue::HistoryAction::Undo);

    // Undo of full deletion (replacement == "")
    graph.registerFile("del", "xyz"); // node 7
    ASSERT_EQ(graph.recordChange("del", "xyz", 0U, 3U, "", std::vector<char>{ 'd' }), std::optional<uint64_t>{ 8ULL });
    const auto undoneDel{ graph.undo("del", "") };
    ASSERT_TRUE(undoneDel.has_value());
    EXPECT_EQ(*undoneDel, "xyz");
    EXPECT_EQ(graph.m_nodes[9].m_begin, 0U);
    EXPECT_EQ(graph.m_nodes[9].m_erasedCount, 0U);
    EXPECT_EQ(graph.m_nodes[9].m_replacement, "xyz");

    // Undo when buffer has external text reconciles external node (10) then undoes back to "xyz" (11)
    const auto undoneExternal{ graph.undo("del", "tampered") };
    ASSERT_TRUE(undoneExternal.has_value());
    EXPECT_EQ(*undoneExternal, "xyz");
    EXPECT_TRUE(graph.hasExternalChanges("del"));
    EXPECT_TRUE(graph.isExternalNode(10ULL));
    EXPECT_EQ(*graph.materializeNode(10ULL), "tampered");
}

// -----------------------------------------------------------------------------
// 6. redo, checkoutNode, replayOnto & materializeNode
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, RedoCheckoutReplayAndMaterializeVerifyPreferredBranchesAndGuards)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "a", "0123" }, { "b", "BBBB" } }) };
    const uint64_t rootA{ graph.registerFile("a", "0123") }; // 1
    const uint64_t rootB{ graph.registerFile("b", "BBBB") }; // 2

    // Create two sibling branches under rootA: branch 0 -> "X123" (id 3), branch 1 -> "012Y" (id 4)
    const auto b0{ graph.recordChange("a", "0123", 0U, 1U, "X", rogue::HistoryAction::Change) };
    ASSERT_EQ(b0, std::optional<uint64_t>{ 3ULL });

    // Leaf node cannot redo
    EXPECT_FALSE(graph.redo("a", "X123").has_value());
    EXPECT_FALSE(graph.redo("missing", "X123").has_value());

    // Checkout back to rootA and fork branch 1
    ASSERT_EQ(graph.checkoutNode("a", rootA, "X123"), std::optional<std::string>{ "0123" });
    const auto b1{ graph.recordChange("a", "0123", 3U, 1U, "Y", rogue::HistoryAction::Change) };
    ASSERT_EQ(b1, std::optional<uint64_t>{ 4ULL });

    // Checkout rootA; preferred child is b1 (4)
    ASSERT_EQ(graph.checkoutNode("a", rootA, "012Y"), std::optional<std::string>{ "0123" });

    // Invalid redo branch index (out of bounds)
    EXPECT_FALSE(graph.redo("a", "0123", 2ULL).has_value());
    EXPECT_EQ(graph.currentNodeOfFile("a"), std::optional<uint64_t>{ rootA });

    // Explicit branch index 0 selects b0 (id 3) and updates preferred child to 3
    EXPECT_EQ(graph.redo("a", "0123", 0ULL), std::optional<std::string>{ "X123" });
    EXPECT_EQ(graph.currentNodeOfFile("a"), std::optional<uint64_t>{ 3ULL });
    EXPECT_EQ(graph.m_preferredChild[rootA], std::optional<uint64_t>{ 3ULL });

    // Default redo from rootA now follows preferred child (3)
    ASSERT_EQ(graph.checkoutNode("a", rootA, "X123"), std::optional<std::string>{ "0123" });
    EXPECT_EQ(graph.redo("a", "0123"), std::optional<std::string>{ "X123" });

    // Explicit branch index 1 (max) selects b1 (id 4)
    ASSERT_EQ(graph.checkoutNode("a", rootA, "X123"), std::optional<std::string>{ "0123" });
    EXPECT_EQ(graph.redo("a", "0123", 1ULL), std::optional<std::string>{ "012Y" });

    // replayOnto: valid cherry-pick of b1 onto b0 -> "X12Y", plus invalid guards
    EXPECT_FALSE(graph.replayOnto("missing", *b0, { *b1 }, "012Y").has_value());
    EXPECT_FALSE(graph.replayOnto("a", *b0, {}, "012Y").has_value());                 // empty source list
    EXPECT_FALSE(graph.replayOnto("a", rootB, { *b1 }, "012Y").has_value());           // cross-file target
    EXPECT_FALSE(graph.replayOnto("a", *b0, { rootA }, "012Y").has_value());           // cannot replay file root
    EXPECT_FALSE(graph.replayOnto("a", *b0, { rootB }, "012Y").has_value());           // cross-file source

    const auto replayed{ graph.replayOnto("a", *b0, { *b1 }, "012Y") };
    ASSERT_TRUE(replayed.has_value());
    EXPECT_EQ(replayed->m_text, "X12Y");
    EXPECT_EQ(*graph.materializeNode(replayed->m_headNodeId), "X12Y");
    EXPECT_FALSE(graph.isExternalNode(replayed->m_headNodeId));

    // Out-of-bounds delta during replayOnto fails atomically
    const auto shrink{ graph.recordChange("a", "X12Y", 0U, 4U, "Z", rogue::HistoryAction::Change) };
    ASSERT_TRUE(shrink.has_value());
    EXPECT_FALSE(graph.replayOnto("a", *shrink, { *b1 }, "Z").has_value());

    // Invalid checkoutNode: unknown file, out-of-bounds ID, cross-file ID
    EXPECT_FALSE(graph.checkoutNode("missing", rootA, "Z").has_value());
    EXPECT_FALSE(graph.checkoutNode("a", 99ULL, "Z").has_value());
    EXPECT_FALSE(graph.checkoutNode("a", rootB, "Z").has_value());

    // Invalid materializeNode: OOB and tampered file base SHA-256 hash
    EXPECT_FALSE(graph.materializeNode(graph.m_nodes.size()).has_value());
    EXPECT_FALSE(graph.materializeNode(rogue::kNoHistoryNode).has_value());
    graph.subtreeFor("a")->m_baseHash[0] ^= 1ULL;
    EXPECT_FALSE(graph.materializeNode(*b0).has_value());
}

// -----------------------------------------------------------------------------
// 7. splitBetweenBranches: Multi-Element Sorting, Empty Branch, Atomicity & Guards
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, SplitBetweenBranchesSortsMultipleChangesAndIsAtomicOnFailure)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "split.txt", "a b c d\n" }, { "other.txt", "x" } }) };
    const uint64_t root{ graph.registerFile("split.txt", "a b c d\n") }; // 1
    const uint64_t otherRoot{ graph.registerFile("other.txt", "x") };    // 2

    // Build 4-step chain with descending offsets: 6, 4, 2, 0
    std::string buf{ "a b c d\n" };
    const auto c1{ graph.recordChange("split.txt", buf, 6U, 1U, "D", rogue::HistoryAction::Change) }; // 3
    buf = *graph.materializeNode(*c1);
    const auto c2{ graph.recordChange("split.txt", buf, 4U, 1U, "C", rogue::HistoryAction::Change) }; // 4
    buf = *graph.materializeNode(*c2);
    const auto c3{ graph.recordChange("split.txt", buf, 2U, 1U, "B", rogue::HistoryAction::Change) }; // 5
    buf = *graph.materializeNode(*c3);
    const auto c4{ graph.recordChange("split.txt", buf, 0U, 1U, "A", rogue::HistoryAction::Change) }; // 6
    buf = *graph.materializeNode(*c4);
    ASSERT_EQ(buf, "A B C D\n");

    const auto sortByBeginAsc = [](const rogue::Change& lhs, const rogue::Change& rhs)
    {
        return lhs.m_begin < rhs.m_begin;
    };

    // Invalid splits: same source/target (empty pool), reversed lineage, cross-file, unknown file
    EXPECT_FALSE(graph.splitBetweenBranches("missing", root, root, *c4, { 0ULL }, { 1ULL }, sortByBeginAsc, buf).has_value());
    EXPECT_FALSE(graph.splitBetweenBranches("split.txt", root, *c4, *c4, { 0ULL }, { 1ULL }, sortByBeginAsc, buf).has_value());
    EXPECT_FALSE(graph.splitBetweenBranches("split.txt", root, *c4, root, { 0ULL }, { 1ULL }, sortByBeginAsc, buf).has_value());
    EXPECT_FALSE(graph.splitBetweenBranches("split.txt", otherRoot, root, *c4, { 0ULL }, { 1ULL }, sortByBeginAsc, buf).has_value());

    // Atomicity: valid Branch A + out-of-bounds Branch B must leave m_nodes and m_edges untouched
    const size_t nodesBeforeFail{ graph.m_nodes.size() };
    const size_t edgesBeforeFail{ graph.m_edges.size() };
    EXPECT_FALSE(graph.splitBetweenBranches("split.txt", root, root, *c4, { 0ULL, 2ULL }, { 99ULL }, sortByBeginAsc, buf).has_value());
    EXPECT_EQ(graph.m_nodes.size(), nodesBeforeFail);
    EXPECT_EQ(graph.m_edges.size(), edgesBeforeFail);
    EXPECT_EQ(graph.currentNodeOfFile("split.txt"), std::optional<uint64_t>{ *c4 });

    // Valid multi-element split verifying sort actually reorders {6, 2} -> {2, 6} and {4, 0} -> {0, 4}
    const auto split{ graph.splitBetweenBranches(
        "split.txt", root, root, *c4, { 0ULL, 2ULL }, { 1ULL, 3ULL }, sortByBeginAsc, buf) };
    ASSERT_TRUE(split.has_value());
    EXPECT_EQ(split->m_branchAHead, 8ULL);
    EXPECT_EQ(split->m_branchBHead, 10ULL);
    EXPECT_EQ(split->m_branchAText, "a B c D\n");
    EXPECT_EQ(split->m_branchBText, "A b C d\n");
    EXPECT_EQ(*graph.materializeNode(8ULL), "a B c D\n");
    EXPECT_EQ(*graph.materializeNode(10ULL), "A b C d\n");
    EXPECT_EQ(graph.currentNodeOfFile("split.txt"), std::optional<uint64_t>{ 10ULL });

    // Verify exact sorted order of vertices created on Branch A (7 -> 8) and Branch B (9 -> 10)
    EXPECT_EQ(graph.m_nodes[7].m_begin, 2U);
    EXPECT_EQ(graph.m_nodes[8].m_begin, 6U);
    EXPECT_EQ(graph.m_nodes[9].m_begin, 0U);
    EXPECT_EQ(graph.m_nodes[10].m_begin, 4U);
    EXPECT_EQ(graph.childrenOf(root), (std::vector<uint64_t>{ 3ULL, 7ULL, 9ULL }));

    // Empty branchAIndices + nullptr sort comparator keeps Branch A at splitBaseNodeId
    const auto emptyASplit{ graph.splitBetweenBranches(
        "split.txt", root, root, *c4, {}, { 0ULL }, nullptr, split->m_branchBText) };
    ASSERT_TRUE(emptyASplit.has_value());
    EXPECT_EQ(emptyASplit->m_branchAHead, root);
    EXPECT_EQ(emptyASplit->m_branchAText, "a b c d\n");
    EXPECT_EQ(emptyASplit->m_branchBText, "a b c D\n");
}

// -----------------------------------------------------------------------------
// 8. mergeBranches: Length-Changing OT, Insertions, Conflicts, Guards & Undo
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, MergeBranchesHandlesLengthChangingMultiStepEditsAndConflicts)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({
        { "m1", "aa bb cc\n" },
        { "m2", "aa bb cc\n" },
        { "m3", "mid" },
        { "m4", "012345" }
    }) };

    // Case 1: Multi-step Branch A grows (+2) then shrinks (-1) before Branch B's offset
    const uint64_t base1{ graph.registerFile("m1", "aa bb cc\n") }; // 1
    const auto a1{ graph.recordChange("m1", "aa bb cc\n", 0U, 2U, "AAAA", rogue::HistoryAction::Change) };   // 2
    const auto a2{ graph.recordChange("m1", "AAAA bb cc\n", 5U, 2U, "B", rogue::HistoryAction::Change) };    // 3
    ASSERT_TRUE(a1.has_value() && a2.has_value());

    ASSERT_EQ(graph.checkoutNode("m1", base1, "AAAA B cc\n"), std::optional<std::string>{ "aa bb cc\n" });
    const auto b1{ graph.recordChange("m1", "aa bb cc\n", 6U, 2U, "CCCCCC", rogue::HistoryAction::Change) }; // 4
    ASSERT_TRUE(b1.has_value());

    const rogue::MergeResult m1{ graph.mergeBranches("m1", *a2, *b1, "aa bb CCCCCC\n") };
    EXPECT_EQ(m1.m_status, rogue::MergeStatus::Merged);
    ASSERT_EQ(m1.m_mergedNodeId, std::optional<uint64_t>{ 5ULL });
    EXPECT_EQ(m1.m_mergedText, std::optional<std::string>{ "AAAA B CCCCCC\n" });
    EXPECT_EQ(*graph.materializeNode(5ULL), "AAAA B CCCCCC\n");
    EXPECT_EQ(graph.parentsOf(5ULL), (std::vector<uint64_t>{ *a2, *b1 }));
    EXPECT_EQ(graph.m_nodes[5].m_action, rogue::HistoryAction::Merge);
    // Minimal merge diff only stores "CCCCCC" replacing "cc", not the whole buffer
    EXPECT_EQ(graph.m_nodes[5].m_begin, 7U);
    EXPECT_EQ(graph.m_nodes[5].m_erasedCount, 2U);
    EXPECT_EQ(graph.m_nodes[5].m_replacement, "CCCCCC");

    // Post-merge edit and undo of merge node work cleanly
    const auto postMerge{ graph.recordChange("m1", "AAAA B CCCCCC\n", 13U, 0U, "!", rogue::HistoryAction::Insert) };
    ASSERT_EQ(postMerge, std::optional<uint64_t>{ 6ULL });
    EXPECT_EQ(*graph.materializeNode(6ULL), "AAAA B CCCCCC!\n");
    ASSERT_EQ(graph.checkoutNode("m1", 5ULL, "AAAA B CCCCCC!\n"), std::optional<std::string>{ "AAAA B CCCCCC\n" });
    EXPECT_EQ(graph.undo("m1", "AAAA B CCCCCC\n"), std::optional<std::string>{ "AAAA B cc\n" });

    // Case 2: Branch B modifies both BEFORE (-1) and AFTER (+1) Branch A (+3)
    const uint64_t base2{ graph.registerFile("m2", "aa bb cc\n") };
    const auto m2a{ graph.recordChange("m2", "aa bb cc\n", 3U, 2U, "BBBBB", rogue::HistoryAction::Change) };
    ASSERT_TRUE(m2a.has_value());
    ASSERT_TRUE(graph.checkoutNode("m2", base2, "aa BBBBB cc\n").has_value());
    const auto m2b1{ graph.recordChange("m2", "aa bb cc\n", 0U, 2U, "A", rogue::HistoryAction::Change) };
    const auto m2b2{ graph.recordChange("m2", "A bb cc\n", 5U, 2U, "CCC", rogue::HistoryAction::Change) };
    ASSERT_TRUE(m2b1.has_value() && m2b2.has_value());

    const rogue::MergeResult m2{ graph.mergeBranches("m2", *m2a, *m2b2, "A bb CCC\n") };
    EXPECT_EQ(m2.m_status, rogue::MergeStatus::Merged);
    EXPECT_EQ(m2.m_mergedText, std::optional<std::string>{ "A BBBBB CCC\n" });
    EXPECT_EQ(*graph.materializeNode(*m2.m_mergedNodeId), "A BBBBB CCC\n");
    EXPECT_EQ(graph.m_nodes[*m2.m_mergedNodeId].m_action, rogue::HistoryAction::Merge);

    // Case 3: Pure insertions at distinct positions merge; identical insertions at same offset conflict
    const uint64_t base3{ graph.registerFile("m3", "mid") };
    const auto insL{ graph.recordChange("m3", "mid", 0U, 0U, "L-") };
    ASSERT_TRUE(graph.checkoutNode("m3", base3, "L-mid").has_value());
    const auto insR{ graph.recordChange("m3", "mid", 3U, 0U, "-R") };
    const rogue::MergeResult m3{ graph.mergeBranches("m3", *insL, *insR, "mid-R") };
    EXPECT_EQ(m3.m_status, rogue::MergeStatus::Merged);
    EXPECT_EQ(m3.m_mergedText, std::optional<std::string>{ "L-mid-R" });

    ASSERT_TRUE(graph.checkoutNode("m3", base3, "L-mid-R").has_value());
    const auto sameA{ graph.recordChange("m3", "mid", 0U, 0U, "X") };
    ASSERT_TRUE(graph.checkoutNode("m3", base3, "Xmid").has_value());
    const auto sameB{ graph.recordChange("m3", "mid", 0U, 0U, "X") };
    const size_t nodesBeforeConflict{ graph.m_nodes.size() };
    const rogue::MergeResult sameConflict{ graph.mergeBranches("m3", *sameA, *sameB, "Xmid") };
    EXPECT_EQ(sameConflict.m_status, rogue::MergeStatus::ConflictDetected);
    EXPECT_FALSE(sameConflict.m_mergedNodeId.has_value());
    EXPECT_EQ(graph.m_nodes.size(), nodesBeforeConflict);

    // Case 4: Partial overlap conflict ([1,4) vs [3,5)), InvalidBranch, and external buffer reconciliation
    const uint64_t base4{ graph.registerFile("m4", "012345") };
    const auto ovA{ graph.recordChange("m4", "012345", 1U, 3U, "ABC") };
    ASSERT_TRUE(graph.checkoutNode("m4", base4, "0ABC45").has_value());
    const auto ovB{ graph.recordChange("m4", "012345", 3U, 2U, "XY") };
    EXPECT_EQ(graph.mergeBranches("m4", *ovA, *ovB, "012XY5").m_status, rogue::MergeStatus::ConflictDetected);

    EXPECT_EQ(graph.mergeBranches("missing", *ovA, *ovB, "012XY5").m_status, rogue::MergeStatus::InvalidBranch);
    EXPECT_EQ(graph.mergeBranches("m4", *ovA, *m2a, "012XY5").m_status, rogue::MergeStatus::InvalidBranch);
    EXPECT_EQ(graph.mergeBranches("m4", *ovA, 999ULL, "012XY5").m_status, rogue::MergeStatus::InvalidBranch);

    // Passing external buffer text reconciles it into [ext] history and evaluates branch conflict cleanly
    EXPECT_EQ(graph.mergeBranches("m4", *ovA, *ovB, "tampered").m_status, rogue::MergeStatus::ConflictDetected);
    EXPECT_TRUE(graph.hasExternalChanges("m4"));
}

// -----------------------------------------------------------------------------
// 9. Tree / Lineage Helpers: parentOf, parentsOf, childrenOf, lineageToNode, LCA
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, TreeAndLineageQueriesCoverRootsCousinsCrossFileAndOob)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "A", "ab" }, { "B", "xy" } }) };
    const uint64_t rA{ graph.registerFile("A", "ab") }; // 1
    const uint64_t rB{ graph.registerFile("B", "xy") }; // 2

    const auto a1{ graph.recordChange("A", "ab", 0U, 1U, "A") }; // 3: "Ab"
    const auto a2{ graph.recordChange("A", "Ab", 1U, 1U, "B") }; // 4: "AB"
    ASSERT_TRUE(graph.checkoutNode("A", *a1, "AB").has_value());
    const auto a3{ graph.recordChange("A", "Ab", 1U, 1U, "C") }; // 5: "AC"

    // parentOf & parentsOf (file roots report no parent within the file subtree)
    EXPECT_FALSE(graph.parentOf(rogue::kGlobalCommitRootId).has_value());
    EXPECT_FALSE(graph.parentOf(rA).has_value());
    EXPECT_TRUE(graph.parentsOf(rA).empty());
    EXPECT_FALSE(graph.parentOf(999ULL).has_value());
    EXPECT_EQ(graph.parentOf(*a2), std::optional<uint64_t>{ *a1 });
    EXPECT_EQ(graph.parentsOf(*a2), (std::vector<uint64_t>{ *a1 }));

    // childrenOf
    EXPECT_EQ(graph.childrenOf(rA), (std::vector<uint64_t>{ *a1 }));
    EXPECT_EQ(graph.childrenOf(*a1), (std::vector<uint64_t>{ *a2, *a3 }));
    EXPECT_TRUE(graph.childrenOf(*a3).empty());
    EXPECT_TRUE(graph.childrenOf(999ULL).empty());

    // lineageToNode
    EXPECT_EQ(graph.lineageToNode(rA), (std::vector<uint64_t>{ rA }));
    EXPECT_EQ(graph.lineageToNode(*a3), (std::vector<uint64_t>{ rA, *a1, *a3 }));
    EXPECT_TRUE(graph.lineageToNode(rogue::kGlobalCommitRootId).empty());
    EXPECT_TRUE(graph.lineageToNode(999ULL).empty());

    // lowestCommonAncestor: self, ancestor/descendant, siblings, cross-file, OOB
    EXPECT_EQ(graph.lowestCommonAncestor(*a2, *a2), std::optional<uint64_t>{ *a2 });
    EXPECT_EQ(graph.lowestCommonAncestor(rA, *a3), std::optional<uint64_t>{ rA });
    EXPECT_EQ(graph.lowestCommonAncestor(*a2, *a3), std::optional<uint64_t>{ *a1 });
    EXPECT_FALSE(graph.lowestCommonAncestor(*a2, rB).has_value());
    EXPECT_FALSE(graph.lowestCommonAncestor(*a2, 999ULL).has_value());
}

// -----------------------------------------------------------------------------
// 10. Regression Tests: Delta Overflow Guard, Self-Merges & Multi-Step Undo/Redo
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, RecordChangeGuardsAgainstUnsignedOffsetOverflow)
{
    constexpr uint32_t kMaxU32{ std::numeric_limits<uint32_t>::max() };
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "ovf.txt", "abc" } }) };
    const uint64_t root{ graph.registerFile("ovf.txt", "abc") };
    ASSERT_EQ(root, 1ULL);

    // Every combination that could wrap (begin + erasedCount) must cleanly return nullopt
    EXPECT_FALSE(graph.recordChange("ovf.txt", "abc", 1U, kMaxU32, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("ovf.txt", "abc", kMaxU32, 1U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("ovf.txt", "abc", kMaxU32, kMaxU32, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("ovf.txt", "abc", 3U, 1U, "bad").has_value());
    EXPECT_FALSE(graph.recordChange("ovf.txt", "abc", 4U, 0U, "bad").has_value());

    // Graph state remains untouched
    EXPECT_EQ(graph.m_nodes.size(), 2ULL);
    EXPECT_EQ(graph.m_edges.size(), 1ULL);
    EXPECT_EQ(graph.currentNodeOfFile("ovf.txt"), std::optional<uint64_t>{ root });
}

TEST(HistoryGraphTest, MergeBranchesRejectsSelfMergeAndPreservesAdjacentCommutativity)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "self.txt", "012345" } }) };
    const uint64_t root{ graph.registerFile("self.txt", "012345") }; // 1

    // Self-merge on root is rejected without mutating nodes, edges, or currentNodeId
    const rogue::MergeResult selfRoot{ graph.mergeBranches("self.txt", root, root, "012345") };
    EXPECT_EQ(selfRoot.m_status, rogue::MergeStatus::InvalidBranch);
    EXPECT_FALSE(selfRoot.m_mergedNodeId.has_value());
    EXPECT_FALSE(selfRoot.m_mergedText.has_value());
    EXPECT_EQ(graph.m_nodes.size(), 2ULL);
    EXPECT_EQ(graph.m_edges.size(), 1ULL);

    // Self-merge on a non-root vertex is also rejected without adding duplicate edges
    const auto n1{ graph.recordChange("self.txt", "012345", 0U, 3U, "AB", std::vector<char>{ 'c' }) }; // 2: "AB345"
    ASSERT_EQ(n1, std::optional<uint64_t>{ 2ULL });
    const size_t nodesBeforeSelf{ graph.m_nodes.size() };
    const size_t edgesBeforeSelf{ graph.m_edges.size() };

    const rogue::MergeResult selfNode{ graph.mergeBranches("self.txt", *n1, *n1, "AB345") };
    EXPECT_EQ(selfNode.m_status, rogue::MergeStatus::InvalidBranch);
    EXPECT_FALSE(selfNode.m_mergedNodeId.has_value());
    EXPECT_EQ(graph.m_nodes.size(), nodesBeforeSelf);
    EXPECT_EQ(graph.m_edges.size(), edgesBeforeSelf);
    EXPECT_EQ(graph.currentNodeOfFile("self.txt"), std::optional<uint64_t>{ *n1 });

    // Ancestor/descendant merge (distinct vertices) succeeds with two distinct parents
    const rogue::MergeResult ancMerge{ graph.mergeBranches("self.txt", root, *n1, "AB345") };
    EXPECT_EQ(ancMerge.m_status, rogue::MergeStatus::Merged);
    ASSERT_TRUE(ancMerge.m_mergedNodeId.has_value());
    EXPECT_EQ(ancMerge.m_mergedText, std::optional<std::string>{ "AB345" });
    EXPECT_EQ(graph.parentsOf(*ancMerge.m_mergedNodeId), (std::vector<uint64_t>{ root, *n1 }));
    EXPECT_EQ(*graph.materializeNode(*ancMerge.m_mergedNodeId), "AB345");

    // Adjacent boundary edit [0,3)->"AB" and insertion at offset 3->"X" commute in both (A,B) and (B,A) orders
    ASSERT_EQ(graph.checkoutNode("self.txt", root, "AB345"), std::optional<std::string>{ "012345" });
    const auto insAtBoundary{ graph.recordChange("self.txt", "012345", 3U, 0U, "X", std::vector<char>{ 'i' }) };
    ASSERT_TRUE(insAtBoundary.has_value());

    const rogue::MergeResult ab{ graph.mergeBranches("self.txt", *n1, *insAtBoundary, "012X345") };
    ASSERT_EQ(ab.m_status, rogue::MergeStatus::Merged);
    EXPECT_EQ(ab.m_mergedText, std::optional<std::string>{ "ABX345" });
    EXPECT_EQ(*graph.materializeNode(*ab.m_mergedNodeId), "ABX345");

    ASSERT_EQ(graph.checkoutNode("self.txt", *insAtBoundary, "ABX345"), std::optional<std::string>{ "012X345" });
    const rogue::MergeResult ba{ graph.mergeBranches("self.txt", *insAtBoundary, *n1, "012X345") };
    ASSERT_EQ(ba.m_status, rogue::MergeStatus::Merged);
    EXPECT_EQ(ba.m_mergedText, std::optional<std::string>{ "ABX345" });
    EXPECT_EQ(*graph.materializeNode(*ba.m_mergedNodeId), "ABX345");
}

TEST(HistoryGraphTest, MultiStepForkUndoRedoAndBranchingWalkLineageWithoutDeletingVertices)
{
    const std::string fileKey{ "chain.txt" };
    rogue::HistoryGraph graph{ makeGraphWithBases({ { fileKey, "a" } }) };
    const uint64_t root{ graph.registerFile(fileKey, "a") }; // 1: "a"

    ASSERT_EQ(graph.recordChange(fileKey, "a", 1U, 0U, "b", std::vector<char>{ 'a' }), std::optional<uint64_t>{ 2ULL });
    ASSERT_EQ(graph.recordChange(fileKey, "ab", 2U, 0U, "c", std::vector<char>{ 'a' }), std::optional<uint64_t>{ 3ULL });
    ASSERT_EQ(graph.recordChange(fileKey, "abc", 3U, 0U, "d", std::vector<char>{ 'a' }), std::optional<uint64_t>{ 4ULL });

    // Consecutive undos step 4 -> 3 -> 2 -> 1 while stacking non-destructive fork vertices 5, 6, 7
    EXPECT_EQ(graph.undo(fileKey, "abcd"), std::optional<std::string>{ "abc" }); // node 5
    EXPECT_EQ(graph.undo(fileKey, "abc"), std::optional<std::string>{ "ab" });   // node 6
    EXPECT_EQ(graph.undo(fileKey, "ab"), std::optional<std::string>{ "a" });     // node 7
    EXPECT_FALSE(graph.undo(fileKey, "a").has_value());                          // stops at file root
    EXPECT_EQ(graph.m_nodes.size(), 8ULL);
    EXPECT_EQ(graph.currentNodeOfFile(fileKey), std::optional<uint64_t>{ 7ULL });

    // Consecutive redos walk back forward "a" -> "ab" -> "abc" -> "abcd" with Redo action
    EXPECT_EQ(graph.redo(fileKey, "a"), std::optional<std::string>{ "ab" });     // node 8
    EXPECT_EQ(graph.m_nodes[8].m_action, rogue::HistoryAction::Redo);
    EXPECT_EQ(graph.undo(fileKey, "ab"), std::optional<std::string>{ "a" });     // interleaved undo -> node 9
    EXPECT_EQ(graph.redo(fileKey, "a"), std::optional<std::string>{ "ab" });     // node 10
    EXPECT_EQ(graph.redo(fileKey, "ab"), std::optional<std::string>{ "abc" });   // node 11
    EXPECT_EQ(graph.redo(fileKey, "abc"), std::optional<std::string>{ "abcd" }); // node 12
    EXPECT_FALSE(graph.redo(fileKey, "abcd").has_value());

    // Undo twice to "ab", fork with a new edit "abX", then undo all the way back to root "a"
    ASSERT_EQ(graph.undo(fileKey, "abcd"), std::optional<std::string>{ "abc" }); // node 13
    ASSERT_EQ(graph.undo(fileKey, "abc"), std::optional<std::string>{ "ab" });   // node 14
    const auto forked{ graph.recordChange(fileKey, "ab", 2U, 0U, "X", std::vector<char>{ 'a' }) };
    ASSERT_TRUE(forked.has_value());
    EXPECT_EQ(*graph.materializeNode(*forked), "abX");
    EXPECT_FALSE(graph.redo(fileKey, "abX").has_value()); // redo stack cleared on new fork

    EXPECT_EQ(graph.undo(fileKey, "abX"), std::optional<std::string>{ "ab" });
    EXPECT_EQ(graph.undo(fileKey, "ab"), std::optional<std::string>{ "a" });
    EXPECT_FALSE(graph.undo(fileKey, "a").has_value());
    EXPECT_EQ(*graph.materializeNode(root), "a");
    EXPECT_EQ(*graph.materializeNode(4ULL), "abcd"); // original branch intact
}

// -----------------------------------------------------------------------------
// 11. Raw Binary SHG2 Serialization: Round-Trip, Multi-Parent, Empty & Corrupt
// -----------------------------------------------------------------------------

TEST(HistoryGraphTest, BinarySerializationRoundTripCoversActionsExternalAndMerges)
{
    std::unordered_map<std::string, std::string> jjCommitFiles{
        { "src/a.cpp", "int a = 1;\nint b = 2;\n" },
        { "src/b.cpp", "hello\n" }
    };

    auto resolver = [&](std::string_view commitId, std::string_view fileKey) -> std::optional<std::string>
    {
        EXPECT_EQ(commitId, "commit_abc123");
        const auto it{ jjCommitFiles.find(std::string{ fileKey }) };
        return (it != jjCommitFiles.end()) ? std::optional<std::string>{ it->second } : std::nullopt;
    };

    // Empty graph round-trip (min files = 0)
    rogue::HistoryGraph emptyGraph{ "commit_abc123", resolver };
    const std::string emptyBlob{ emptyGraph.serializeHistoryLog() };
    ASSERT_TRUE(emptyBlob.starts_with("SHG2"));
    rogue::HistoryGraph emptyRestored{ "", resolver };
    ASSERT_TRUE(emptyRestored.deserializeHistoryLog(emptyBlob));
    EXPECT_EQ(emptyRestored.m_baseCommitId, "commit_abc123");
    EXPECT_TRUE(emptyRestored.m_files.empty());

    // Populated graph with multi-parent merge, undo node, preferred child, and external node
    rogue::HistoryGraph graph{ "commit_abc123", resolver };
    const uint64_t rootA{ graph.registerFile("src/a.cpp", "int a = 1;\nint b = 2;\n") };
    const uint64_t rootB{ graph.registerFile("src/b.cpp", "hello\n") };
    EXPECT_EQ(graph.childrenOf(rogue::kGlobalCommitRootId), (std::vector<uint64_t>{ rootA, rootB }));

    const auto aLeft{ graph.recordChange("src/a.cpp", "int a = 1;\nint b = 2;\n", 8U, 1U, "9", std::vector<char>{ 'c' }) };
    ASSERT_TRUE(aLeft.has_value());
    ASSERT_TRUE(graph.checkoutNode("src/a.cpp", rootA, "int a = 9;\nint b = 2;\n").has_value());
    const auto aRight{ graph.recordChange("src/a.cpp", "int a = 1;\nint b = 2;\n", 19U, 1U, "8", std::vector<char>{ 'c' }) };
    ASSERT_TRUE(aRight.has_value());
    const rogue::MergeResult merged{ graph.mergeBranches("src/a.cpp", *aLeft, *aRight, "int a = 1;\nint b = 8;\n") };
    ASSERT_EQ(merged.m_status, rogue::MergeStatus::Merged);

    const auto extId{ graph.syncExternalChanges("src/b.cpp", "hello world\n") };
    ASSERT_TRUE(extId.has_value());
    EXPECT_TRUE(graph.isExternalNode(*extId));

    const std::string blob{ graph.serializeHistoryLog() };
    EXPECT_TRUE(blob.starts_with("SHG2"));
    EXPECT_EQ(blob.find("int a = 1;"), std::string::npos); // base text never serialized

    rogue::HistoryGraph restored{ "", resolver };
    ASSERT_TRUE(restored.deserializeHistoryLog(blob));
    EXPECT_EQ(restored.m_baseCommitId, "commit_abc123");
    EXPECT_EQ(*restored.fileKeyOfNode(*merged.m_mergedNodeId), "src/a.cpp");
    EXPECT_EQ(*restored.materializeNode(*merged.m_mergedNodeId), "int a = 9;\nint b = 8;\n");
    EXPECT_EQ(restored.parentsOf(*merged.m_mergedNodeId), (std::vector<uint64_t>{ *aLeft, *aRight }));
    EXPECT_EQ(restored.m_nodes[*merged.m_mergedNodeId].m_action, rogue::HistoryAction::Merge);
    EXPECT_FALSE(restored.isExternalNode(*aLeft));
    EXPECT_TRUE(restored.isExternalNode(*extId));
    EXPECT_EQ(restored.m_nodes[*extId].m_action, rogue::HistoryAction::Insert);
    EXPECT_EQ(*restored.materializeNode(*extId), "hello world\n");

    // jj new resets history onto new commit ID
    restored.resetForNewCommit("commit_def456");
    EXPECT_EQ(restored.m_baseCommitId, "commit_def456");
    EXPECT_EQ(restored.m_nodes.size(), 1ULL);
    EXPECT_TRUE(restored.m_files.empty());
}

TEST(HistoryGraphTest, DeserializeHistoryLogRejectsMalformedAndOutOfBoundsPayloads)
{
    rogue::HistoryGraph graph{ makeGraphWithBases({ { "f.txt", "abc" } }, "c1") };
    graph.registerFile("f.txt", "abc");
    ASSERT_TRUE(graph.recordChange("f.txt", "abc", 0U, 1U, "X", rogue::HistoryAction::Change).has_value());
    const std::string validBlob{ graph.serializeHistoryLog() };

    rogue::HistoryGraph target{};

    // 1. Empty, bad magic, and every prefix truncation of a valid payload
    EXPECT_FALSE(target.deserializeHistoryLog(""));
    EXPECT_FALSE(target.deserializeHistoryLog("SHG1xxxx"));
    for (size_t cut{ 0ULL }; cut < validBlob.size(); ++cut)
    {
        EXPECT_FALSE(target.deserializeHistoryLog(std::string_view{ validBlob }.substr(0ULL, cut)));
    }

    // 2. Trailing garbage byte after valid payload
    EXPECT_FALSE(target.deserializeHistoryLog(validBlob + std::string{ '\0' }));

    // 3. Excessive fileCount (> kMaxSerializedCount)
    {
        std::string bad{ "SHG2" };
        appendRawString(bad, "c1");
        appendRawU32(bad, 17U * 1024U * 1024U);
        EXPECT_FALSE(target.deserializeHistoryLog(bad));
    }

    // 4. Empty fileKey and invalid rootNodeId == 0
    {
        std::string emptyKey{ "SHG2" };
        appendRawString(emptyKey, "c1");
        appendRawU32(emptyKey, 1U);
        appendRawString(emptyKey, "");
        EXPECT_FALSE(target.deserializeHistoryLog(emptyKey));

        std::string zeroRoot{ "SHG2" };
        appendRawString(zeroRoot, "c1");
        appendRawU32(zeroRoot, 1U);
        appendRawString(zeroRoot, "f.txt");
        appendRawU64(zeroRoot, 0ULL); // kGlobalCommitRootId forbidden
        appendRawU64(zeroRoot, 1ULL);
        appendRawHash(zeroRoot, rogue::computeStateHash(""));
        appendRawU32(zeroRoot, 0U);
        EXPECT_FALSE(target.deserializeHistoryLog(zeroRoot));
    }

    // 5. Unpopulated currentNodeId (root = 1, current = 5, opCount = 0)
    {
        std::string unpopCur{ "SHG2" };
        appendRawString(unpopCur, "c1");
        appendRawU32(unpopCur, 1U);
        appendRawString(unpopCur, "f.txt");
        appendRawU64(unpopCur, 1ULL);
        appendRawU64(unpopCur, 5ULL);
        appendRawHash(unpopCur, rogue::computeStateHash(""));
        appendRawU32(unpopCur, 0U);
        EXPECT_FALSE(target.deserializeHistoryLog(unpopCur));
    }

    // 6. Invalid op: parentCount == 0, parent == 0, and extRaw > 1
    auto makeSingleOpBlob = [](const uint64_t opId, const std::vector<uint64_t>& parents, const uint8_t extRaw)
    {
        std::string out{ "SHG2" };
        appendRawString(out, "c1");
        appendRawU32(out, 1U);
        appendRawString(out, "f.txt");
        appendRawU64(out, 1ULL);
        appendRawU64(out, opId);
        appendRawHash(out, rogue::computeStateHash(""));
        appendRawU32(out, 1U);
        appendRawU64(out, opId);
        appendRawU32(out, static_cast<uint32_t>(parents.size()));
        for (const uint64_t p : parents) appendRawU64(out, p);
        appendRawU64(out, 1ULL);
        appendRawU64(out, rogue::kNoHistoryNode);
        appendRawU32(out, 0U);
        appendRawU32(out, 0U);
        appendRawU8(out, static_cast<uint8_t>(rogue::HistoryAction::Insert));
        appendRawU8(out, extRaw);
        appendRawString(out, "x");
        return out;
    };

    EXPECT_FALSE(target.deserializeHistoryLog(makeSingleOpBlob(1ULL, { 1ULL }, 0U))); // opId == rootNodeId
    EXPECT_FALSE(target.deserializeHistoryLog(makeSingleOpBlob(2ULL, {}, 0U)));       // parentCount == 0
    EXPECT_FALSE(target.deserializeHistoryLog(makeSingleOpBlob(2ULL, { 0ULL }, 0U))); // parent == global root 0
    EXPECT_FALSE(target.deserializeHistoryLog(makeSingleOpBlob(2ULL, { 1ULL }, 2U))); // extRaw > 1

    // 7. Duplicate node ID across two file blocks
    {
        std::string dup{ "SHG2" };
        appendRawString(dup, "c1");
        appendRawU32(dup, 2U);
        for (const char* name : { "a.txt", "b.txt" })
        {
            appendRawString(dup, name);
            appendRawU64(dup, 1ULL); // colliding rootNodeId = 1
            appendRawU64(dup, 1ULL);
            appendRawHash(dup, rogue::computeStateHash(""));
            appendRawU32(dup, 0U);
        }
        EXPECT_FALSE(target.deserializeHistoryLog(dup));
    }
}
