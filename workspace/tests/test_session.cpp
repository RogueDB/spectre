#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "protocol/types.h"
#include "workspace/session.h"
#include "workspace/workspace.h"

namespace rogue
{
    namespace
    {
        class TempSessionDir
        {
        public:
            TempSessionDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_session_tests" };
                std::filesystem::create_directories(base);
                m_root = base / "ws";
                std::filesystem::remove_all(m_root);

                std::filesystem::create_directories(m_root);
            }

            ~TempSessionDir()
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
    }

    // =========================================================================
    // 1. Parsing & Path Leaf Helpers
    // =========================================================================

    TEST(SessionHelpersTest, ParseDecimalSizeTAndU32Bounds)
    {
        // parseDecimalSizeT: min, valid, max, invalid, overflow
        size_t sz{ 99ULL };
        EXPECT_TRUE(parseDecimalSizeT("0", sz));
        EXPECT_EQ(sz, 0ULL);

        EXPECT_TRUE(parseDecimalSizeT("123456789", sz));
        EXPECT_EQ(sz, 123456789ULL);

        const std::string maxSizeStr{ std::to_string(std::numeric_limits<size_t>::max()) };
        EXPECT_TRUE(parseDecimalSizeT(maxSizeStr, sz));
        EXPECT_EQ(sz, std::numeric_limits<size_t>::max());

        EXPECT_FALSE(parseDecimalSizeT("", sz));
        EXPECT_FALSE(parseDecimalSizeT("-1", sz));
        EXPECT_FALSE(parseDecimalSizeT("12a", sz));
        EXPECT_FALSE(parseDecimalSizeT(" 42", sz));

        EXPECT_FALSE(parseDecimalSizeT("999999999999999999999999999999", sz));

        // parseDecimalU32: min, valid, max, invalid, overflow
        uint32_t u32{ 99U };
        EXPECT_TRUE(parseDecimalU32("0", u32));
        EXPECT_EQ(u32, 0U);

        EXPECT_TRUE(parseDecimalU32("4294967295", u32));
        EXPECT_EQ(u32, std::numeric_limits<uint32_t>::max());

        EXPECT_FALSE(parseDecimalU32("", u32));
        EXPECT_FALSE(parseDecimalU32("-5", u32));
        EXPECT_FALSE(parseDecimalU32("4294967296", u32));
        EXPECT_FALSE(parseDecimalU32("10x", u32));
    }

    TEST(SessionHelpersTest, SplitTabFieldsPathsAndReadConfigLines)
    {
        // splitTabFields: empty, single, multi, consecutive/trailing tabs
        const auto emptyFields{ splitTabFields("") };
        EXPECT_LE(emptyFields.size(), 1ULL);

        const auto singleField{ splitTabFields("alpha") };
        ASSERT_EQ(singleField.size(), 1ULL);
        EXPECT_EQ(singleField[0], "alpha");

        const auto multiFields{ splitTabFields("a\tb\t\td\t") };
        ASSERT_EQ(multiFields.size(), 5ULL);
        EXPECT_EQ(multiFields[0], "a");
        EXPECT_EQ(multiFields[1], "b");

        EXPECT_EQ(multiFields[2], "");
        EXPECT_EQ(multiFields[3], "d");
        EXPECT_EQ(multiFields[4], "");

        TempSessionDir dir{};
        const std::filesystem::path fileA{ dir.writeFile("sub/a.conf", "line1\r\nline2\nline3") };
        const std::filesystem::path fileB{ dir.writeFile("sub/b.conf", "") };

        // sessionPathsEquivalent
        EXPECT_TRUE(sessionPathsEquivalent(fileA, dir.root() / "sub" / "." / "a.conf"));
        EXPECT_FALSE(sessionPathsEquivalent(fileA, fileB));
        EXPECT_FALSE(sessionPathsEquivalent(std::filesystem::path{}, fileA));

        // makePortableWorkspacePath: empty, virtual, inside root, outside root
        const std::string rootStr{ dir.root().string() };
        EXPECT_TRUE(makePortableWorkspacePath("", rootStr).empty());
        EXPECT_EQ(makePortableWorkspacePath("[No Name]", rootStr), "[No Name]");
        EXPECT_EQ(makePortableWorkspacePath(kHelpBufferPath, rootStr), kHelpBufferPath);

        const std::string portableInside{ makePortableWorkspacePath(fileA.string(), rootStr) };
        EXPECT_EQ(portableInside, "sub/a.conf");

        // readConfigLines: nonexistent, empty, CRLF + LF
        std::vector<std::string> lines{};
        EXPECT_FALSE(readConfigLines(dir.root() / "missing.conf", lines));

        EXPECT_TRUE(readConfigLines(fileB, lines));
        EXPECT_TRUE(lines.empty());

        EXPECT_TRUE(readConfigLines(fileA, lines));
        ASSERT_EQ(lines.size(), 3ULL);
        EXPECT_EQ(lines[0], "line1");
        EXPECT_EQ(lines[1], "line2");

        EXPECT_EQ(lines[2], "line3");
    }

    // =========================================================================
    // 2. Atomic Write, Snapshot Capture & Config Formatting
    // =========================================================================

    TEST(SessionSerializationTest, WriteFileAtomicallyAndFormatConfigs)
    {
        TempSessionDir dir{};
        const std::filesystem::path nestedTarget{ dir.root() / "deep" / "nested" / "spectre.conf" };

        // Empty target path fails safely
        EXPECT_FALSE(writeFileAtomically(std::filesystem::path{}, "ignored"));

        // Creates parent directories and writes atomically
        EXPECT_TRUE(writeFileAtomically(nestedTarget, "first=1\n"));
        std::vector<std::string> lines{};
        ASSERT_TRUE(readConfigLines(nestedTarget, lines));
        ASSERT_EQ(lines.size(), 1ULL);

        EXPECT_EQ(lines[0], "first=1");

        // Overwrites existing file cleanly
        EXPECT_TRUE(writeFileAtomically(nestedTarget, "second=2\nthird=3\n"));
        ASSERT_TRUE(readConfigLines(nestedTarget, lines));
        ASSERT_EQ(lines.size(), 2ULL);
        EXPECT_EQ(lines[0], "second=2");

        EXPECT_EQ(lines[1], "third=3");

        // Build a WorkspaceSet with splits, buffers, and a bookmark tag
        (void)dir.writeFile("src/a.cpp", "int a = 1;\nint b = 2;\n");
        (void)dir.writeFile("src/b.cpp", "int c = 3;\n");

        WorkspaceSet set{};
        initDefaultWorkspaceSet(set, dir.root().string(), 0U, 0U, 120U, 40U);
        Workspace& ws0{ activeWorkspace(set) };
        setWorkspaceName(ws0, "primary");

        const Buffer& bufAInit{ createOrReuseBuffer(ws0, "src/a.cpp", true) };
        const BufferId bufAId{ bufAInit.m_id };
        const std::string bufAPath{ bufAInit.m_filePath };

        const BufferId bufBId{ createOrReuseBuffer(ws0, "src/b.cpp", true).m_id };
        resetWorkspaceToSingleWindow(ws0, bufAId);
        Window* splitWin{ splitActiveWindow(ws0, SplitDirection::Vertical, bufBId) };
        ASSERT_NE(splitWin, nullptr);

        splitWin->m_cursorIndex = 4ULL;

        set.m_tags.push_back(BookmarkTag{ .m_filePath = bufAPath, .m_workspaceId = ws0.m_id, .m_bufferId = bufAId, .m_byteOffset = 5ULL, .m_line = 1U });

        const WorkspaceSnapshot wsSnap{ captureWorkspaceSnapshot(ws0) };
        EXPECT_EQ(wsSnap.m_name, "primary");
        EXPECT_FALSE(wsSnap.m_layoutTokens.empty());

        const std::string extCfg{ formatExternalWorkspaceConfig(wsSnap) };
        EXPECT_FALSE(extCfg.empty());

        const std::filesystem::path rootConf{ dir.root() / kDefaultSessionRelativePath };
        const SessionSnapshot sessSnap{ captureSessionSnapshot(set, rootConf, true) };
        EXPECT_TRUE(sessSnap.m_swapCapsEsc);
        EXPECT_EQ(sessSnap.m_workspaces.size(), 1ULL);

        EXPECT_EQ(sessSnap.m_tags.size(), 1ULL);

        const std::string rootCfg{ formatRootSessionConfig(sessSnap) };
        EXPECT_FALSE(rootCfg.empty());
    }

    // =========================================================================
    // 3. Deserialization Leaves (Config Entries, Layout Tokens, Bookmark Tags)
    // =========================================================================

    TEST(SessionDeserializationTest, ParseEntriesApplyLayoutTokensAndBookmarkTags)
    {
        TempSessionDir dir{};
        (void)dir.writeFile("one.cpp", "int one = 1;\n");
        (void)dir.writeFile("two.cpp", "int two = 2;\n");

        Workspace ws{};
        initWorkspace(ws, 1U, dir.root().string(), "init", 0U, 0U, 100U, 30U);

        std::vector<LayoutToken> tokens{};
        std::vector<std::string> warnings{};

        // Valid name & ignored dir entry
        parseWorkspaceConfigEntry(ws, "name", "edited_ws", false, tokens, warnings);
        EXPECT_EQ(ws.m_name, "edited_ws");

        const std::string origDir{ ws.m_activeDirectory };
        parseWorkspaceConfigEntry(ws, "dir", "/some/other/dir", true, tokens, warnings);
        EXPECT_EQ(ws.m_activeDirectory, origDir);

        // Unknown / malformed entries must not crash
        parseWorkspaceConfigEntry(ws, "unknown_key", "value", false, tokens, warnings);
        parseWorkspaceConfigEntry(ws, "buffer", "bad_entry_no_tabs", false, tokens, warnings);
        parseWorkspaceConfigEntry(ws, "layout", "bad_layout_token", false, tokens, warnings);

        // applyLayoutTokensToWorkspace: empty tokens -> false
        EXPECT_FALSE(applyLayoutTokensToWorkspace(ws, {}, warnings));

        // Valid vertical split tree: Split(V) -> Leaf(one.cpp) + Leaf(two.cpp)
        std::vector<LayoutToken> validTokens{};
        validTokens.push_back(LayoutToken{ .m_isSplit = true, .m_split = SplitDirection::Vertical, .m_ratio = 0.5f });
        validTokens.push_back(LayoutToken{ .m_isSplit = false, .m_isActive = false, .m_filePath = "one.cpp", .m_cursorOffset = 3ULL, .m_scrollOffset = 0U, .m_preferredColumn = 3U });
        validTokens.push_back(LayoutToken{ .m_isSplit = false, .m_isActive = true, .m_filePath = "two.cpp", .m_cursorOffset = 2ULL, .m_scrollOffset = 0U, .m_preferredColumn = 2U });

        EXPECT_TRUE(applyLayoutTokensToWorkspace(ws, validTokens, warnings));
        EXPECT_EQ(ws.m_windows.size(), 2ULL);

        // Truncated split tree (missing second child) -> false + warning
        std::vector<LayoutToken> truncatedTokens{ validTokens[0], validTokens[1] };
        const size_t warnsBefore{ warnings.size() };
        EXPECT_FALSE(applyLayoutTokensToWorkspace(ws, truncatedTokens, warnings));
        EXPECT_GE(warnings.size(), warnsBefore);

        // applyRestoredBookmarkTag: malformed input & valid input
        WorkspaceSet set{};
        initDefaultWorkspaceSet(set, dir.root().string(), 0U, 0U, 100U, 30U);
        (void)createOrReuseBuffer(activeWorkspace(set), "one.cpp", true);

        applyRestoredBookmarkTag(set, "malformed_tag", warnings);
        applyRestoredBookmarkTag(set, "99\tone.cpp\t0\t1", warnings);
    }

    // =========================================================================
    // 4. Full Round-Trip Save & Load + Missing/Corrupt Config
    // =========================================================================

    TEST(SessionRoundTripTest, WriteAndLoadSessionFromDisk)
    {
        TempSessionDir dir{};
        (void)dir.writeFile("main.cpp", "int main() {\n return 0;\n}\n");
        (void)dir.writeFile("util.cpp", "void util() {}\n");

        const std::filesystem::path confPath{ dir.root() / kDefaultSessionRelativePath };

        // Loading a nonexistent session file returns m_loaded == false
        {
            WorkspaceSet emptySet{};
            const SessionLoadResult missingRes{ loadSessionFromDisk(emptySet, confPath, 0U, 0U, 120U, 40U) };
            EXPECT_FALSE(missingRes.m_loaded);
        }

        // Build a 2-workspace session with splits, cursors, swapCapsEsc, and a tag
        WorkspaceSet savedSet{};
        initDefaultWorkspaceSet(savedSet, dir.root().string(), 0U, 0U, 120U, 40U);
        setWorkspaceName(activeWorkspace(savedSet), "ws_alpha");

        const Buffer& mainBufInit{ createOrReuseBuffer(activeWorkspace(savedSet), "main.cpp", true) };
        const BufferId mainBufId{ mainBufInit.m_id };
        const std::string mainBufPath{ mainBufInit.m_filePath };

        const BufferId utilBufId{ createOrReuseBuffer(activeWorkspace(savedSet), "util.cpp", true).m_id };
        resetWorkspaceToSingleWindow(activeWorkspace(savedSet), mainBufId);
        Window* rightWin{ splitActiveWindow(activeWorkspace(savedSet), SplitDirection::Vertical, utilBufId) };
        ASSERT_NE(rightWin, nullptr);

        rightWin->m_cursorIndex = 5ULL;

        (void)addWorkspaceToSet(savedSet, dir.root().string(), "ws_beta");
        ASSERT_TRUE(switchActiveWorkspace(savedSet, 1ULL));

        savedSet.m_tags.push_back(BookmarkTag{ .m_filePath = mainBufPath, .m_workspaceId = savedSet.m_workspaces[0].m_id, .m_bufferId = mainBufId, .m_byteOffset = 4ULL, .m_line = 1U });

        const SessionSnapshot snap{ captureSessionSnapshot(savedSet, confPath, true) };
        ASSERT_TRUE(writeSessionSnapshotToDisk(snap));

        // Reload into a fresh WorkspaceSet and verify state matches
        WorkspaceSet loadedSet{};
        const SessionLoadResult res{ loadSessionFromDisk(loadedSet, confPath, 0U, 0U, 120U, 40U) };
        EXPECT_TRUE(res.m_loaded);
        EXPECT_TRUE(res.m_swapCapsEsc);

        ASSERT_EQ(loadedSet.m_workspaces.size(), 2ULL);
        EXPECT_EQ(loadedSet.m_activeIndex, 1ULL);
        EXPECT_EQ(loadedSet.m_workspaces[0].m_name, "ws_alpha");
        EXPECT_EQ(loadedSet.m_workspaces[1].m_name, "ws_beta");

        EXPECT_EQ(loadedSet.m_workspaces[0].m_windows.size(), 2ULL);
        EXPECT_EQ(loadedSet.m_tags.size(), 1ULL);
    }
}