#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "protocol/types.h"
#include "workspace/workspace.h"

namespace rogue
{
    namespace
    {
        class TempWorkspaceDir
        {
        public:
            TempWorkspaceDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_workspace_tests" };
                std::filesystem::create_directories(base);
                m_root = base / "ws";
                std::filesystem::remove_all(m_root);

                std::filesystem::create_directories(m_root);
            }

            ~TempWorkspaceDir()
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
    // 1. LayoutNode & Path / Buffer Leaf Helpers
    // =========================================================================

    TEST(WorkspaceHelpersTest, LayoutNodeIsLeafAndPathHelpers)
    {
        LayoutNode node{};
        EXPECT_FALSE(node.isLeaf());
        node.m_windowId = 1U;
        EXPECT_TRUE(node.isLeaf());

        TempWorkspaceDir wsDir{};
        const std::string rootStr{ wsDir.root().string() };

        // resolveCanonicalDirectory: empty, ".", valid dir, nonexistent dir
        EXPECT_FALSE(resolveCanonicalDirectory("").empty());
        EXPECT_FALSE(resolveCanonicalDirectory(".").empty());
        EXPECT_FALSE(resolveCanonicalDirectory(rootStr).empty());
        EXPECT_FALSE(resolveCanonicalDirectory("/nonexistent/rogue/ws/dir/xyz").empty());

        // normalizeWorkspaceFilePath: empty, virtual bracketed path, relative, "./", nested
        EXPECT_TRUE(normalizeWorkspaceFilePath("", rootStr).empty());
        EXPECT_EQ(normalizeWorkspaceFilePath("[No Name]", rootStr), "[No Name]");
        EXPECT_EQ(normalizeWorkspaceFilePath(kHelpBufferPath, rootStr), kHelpBufferPath);

        const std::string normRel{ normalizeWorkspaceFilePath("./src/main.cpp", rootStr) };
        EXPECT_FALSE(normRel.empty());
        EXPECT_NE(normRel.find("main.cpp"), std::string::npos);

        // pathsMatchBufferFile: exact, relative vs absolute, mismatch, empty
        const std::filesystem::path filePath{ wsDir.writeFile("src/app.cpp", "int main() { return 0; }\n") };
        EXPECT_TRUE(pathsMatchBufferFile("src/app.cpp", "src/app.cpp", rootStr));
        EXPECT_TRUE(pathsMatchBufferFile("src/app.cpp", filePath.string(), rootStr));
        EXPECT_FALSE(pathsMatchBufferFile("src/app.cpp", "src/other.cpp", rootStr));

        EXPECT_FALSE(pathsMatchBufferFile("", "src/app.cpp", rootStr));
    }

    TEST(WorkspaceHelpersTest, PopulateHelpHydrateAndShiftOffset)
    {
        TempWorkspaceDir wsDir{};
        const std::string rootStr{ wsDir.root().string() };
        (void)wsDir.writeFile("hello.txt", "line1\nline2\n");

        // populateHelpBuffer
        Buffer helpBuf{};
        populateHelpBuffer(helpBuf);
        EXPECT_GT(helpBuf.m_data.logicalSize(), 0ULL);

        // hydrateBufferFromDisk: already-hot buffer returns true without disk I/O
        Buffer hotBuf{};
        hotBuf.setFilePath("hello.txt");
        EXPECT_FALSE(hotBuf.m_isColdEvicted);
        EXPECT_TRUE(hydrateBufferFromDisk(hotBuf, rootStr));

        EXPECT_TRUE(hotBuf.m_data.toString().empty());

        // Cold-evicted valid file hydrates from disk
        Buffer diskBuf{};
        diskBuf.setFilePath("hello.txt");
        diskBuf.m_isColdEvicted = true;
        EXPECT_TRUE(hydrateBufferFromDisk(diskBuf, rootStr));

        EXPECT_FALSE(diskBuf.m_isColdEvicted);
        EXPECT_EQ(diskBuf.m_data.toString(), "line1\nline2\n");

        // Cold-evicted nonexistent file returns false
        Buffer missingBuf{};
        missingBuf.setFilePath("does_not_exist.txt");
        missingBuf.m_isColdEvicted = true;
        EXPECT_FALSE(hydrateBufferFromDisk(missingBuf, rootStr));

        // Cold-evicted virtual buffer clears cold flag and returns true
        Buffer virtualBuf{};
        virtualBuf.setFilePath("[No Name]");
        virtualBuf.m_isColdEvicted = true;
        EXPECT_TRUE(hydrateBufferFromDisk(virtualBuf, rootStr));

        EXPECT_FALSE(virtualBuf.m_isColdEvicted);

        // shiftOffsetForEditDelta: before edit, inside deleted span, after insert, after delete, clamped
        EXPECT_EQ(shiftOffsetForEditDelta(2ULL, 5ULL, 3ULL, 6ULL, 100ULL), 2ULL);
        EXPECT_EQ(shiftOffsetForEditDelta(5ULL, 5ULL, 3ULL, 6ULL, 100ULL), 5ULL);
        EXPECT_EQ(shiftOffsetForEditDelta(6ULL, 5ULL, 4ULL, 2ULL, 100ULL), 7ULL);
        EXPECT_EQ(shiftOffsetForEditDelta(10ULL, 5ULL, 2ULL, 7ULL, 100ULL), 15ULL);

        EXPECT_EQ(shiftOffsetForEditDelta(10ULL, 5ULL, 4ULL, 1ULL, 100ULL), 7ULL);
        EXPECT_EQ(shiftOffsetForEditDelta(50ULL, 5ULL, 0ULL, 100ULL, 20ULL), 20ULL);
        EXPECT_EQ(shiftOffsetForEditDelta(0ULL, 0ULL, 0ULL, 0ULL, 0ULL), 0ULL);
    }

    // =========================================================================
    // 2. Single-Workspace Init, Lookups, Layout, Buffers & Windows
    // =========================================================================

    TEST(WorkspaceTest, InitLookupsNameDirectoryAndLayoutBounds)
    {
        TempWorkspaceDir wsDir{};
        Workspace ws{};

        // Empty workspace lookups return nullptr
        EXPECT_EQ(findWorkspaceBuffer(ws, kInvalidId), nullptr);
        EXPECT_EQ(findWorkspaceBufferConst(ws, 1U), nullptr);
        EXPECT_EQ(findWorkspaceBufferByPath(ws, "a.cpp"), nullptr);
        EXPECT_EQ(findWorkspaceWindow(ws, kInvalidId), nullptr);

        EXPECT_EQ(findWorkspaceWindowConst(ws, 1U), nullptr);

        // Init with valid dimensions
        initWorkspace(ws, 1U, wsDir.root().string(), "main", 0U, 0U, 120U, 40U);
        EXPECT_EQ(ws.m_id, 1U);
        EXPECT_EQ(ws.m_name, "main");
        EXPECT_FALSE(ws.m_buffers.empty());

        EXPECT_FALSE(ws.m_windows.empty());
        EXPECT_NE(ws.m_activeWindowId, kInvalidId);
        EXPECT_NE(findWorkspaceWindow(ws, ws.m_activeWindowId), nullptr);
        EXPECT_NE(findWorkspaceWindowConst(ws, ws.m_activeWindowId), nullptr);

        // Name & directory updates (empty + valid)
        setWorkspaceName(ws, "");
        setWorkspaceName(ws, "renamed");
        EXPECT_EQ(ws.m_name, "renamed");

        setWorkspaceDirectory(ws, wsDir.root().string());
        EXPECT_FALSE(ws.m_resolvedDirectory.empty());

        // Min (0x0) and large layout recalculations
        recalculateWorkspaceLayout(ws, 0U, 0U, 0U, 0U);
        recalculateWorkspaceLayout(ws, 2U, 3U, 200U, 80U);
        EXPECT_EQ(ws.m_layoutX, 2U);
        EXPECT_EQ(ws.m_layoutY, 3U);

        EXPECT_EQ(ws.m_layoutWidth, 200U);
        EXPECT_EQ(ws.m_layoutHeight, 80U);
    }

    TEST(WorkspaceTest, BuffersSplitCloseFocusReconcileAndRenderScene)
    {
        TempWorkspaceDir wsDir{};
        (void)wsDir.writeFile("a.cpp", "int a = 1;\nint b = 2;\n");
        (void)wsDir.writeFile("b.cpp", "int c = 3;\n");

        Workspace ws{};
        initWorkspace(ws, 1U, wsDir.root().string(), "dev", 0U, 0U, 120U, 40U);

        // createOrReuseBuffer: creates new, then reuses same BufferId on second call
        Buffer& bufA{ createOrReuseBuffer(ws, "a.cpp", true) };
        const BufferId idA{ bufA.m_id };
        EXPECT_NE(idA, kInvalidId);
        EXPECT_EQ(bufA.m_data.toString(), "int a = 1;\nint b = 2;\n");

        Buffer& bufAReused{ createOrReuseBuffer(ws, "a.cpp", false) };
        EXPECT_EQ(bufAReused.m_id, idA);
        EXPECT_EQ(findWorkspaceBuffer(ws, idA), &bufAReused);
        EXPECT_EQ(findWorkspaceBufferByPath(ws, "a.cpp"), &bufAReused);

        Buffer& bufB{ createOrReuseBuffer(ws, "b.cpp", true) };
        const BufferId idB{ bufB.m_id };
        EXPECT_NE(idB, idA);

        // Reset to single window viewing bufA
        resetWorkspaceToSingleWindow(ws, idA);
        ASSERT_EQ(ws.m_windows.size(), 1ULL);
        EXPECT_EQ(ws.m_windows[0].m_bufferId, idA);

        // Split vertically (bufA | bufB), then horizontally
        Window* rightWin{ splitActiveWindow(ws, SplitDirection::Vertical, idB) };
        ASSERT_NE(rightWin, nullptr);
        const WindowId rightId{ rightWin->m_id };
        EXPECT_EQ(ws.m_windows.size(), 2ULL);

        EXPECT_FALSE(ws.m_separators.empty());

        Window* bottomWin{ splitActiveWindow(ws, SplitDirection::Horizontal, idA) };
        ASSERT_NE(bottomWin, nullptr);
        EXPECT_EQ(ws.m_windows.size(), 3ULL);

        // Focus navigation across all 4 directions
        (void)focusWindowInDirection(ws, FocusDirection::Left);
        (void)focusWindowInDirection(ws, FocusDirection::Right);
        (void)focusWindowInDirection(ws, FocusDirection::Up);
        (void)focusWindowInDirection(ws, FocusDirection::Down);

        // Reconcile sibling cursors on non-active windows after a buffer edit delta
        if(Buffer* aPtr{ findWorkspaceBuffer(ws, idA) })
        {
            for(Window& w : ws.m_windows)
            {
                if(w.m_id != ws.m_activeWindowId && w.m_bufferId == idA)
                {
                    w.m_cursorIndex = 9999ULL;
                }
            }
            aPtr->m_pendingDeltas.push_back(BufferEditDelta{ .m_begin = 0ULL, .m_oldLen = 0ULL, .m_newLen = 0ULL });

            reconcileSiblingCursors(ws);
            EXPECT_TRUE(aPtr->m_pendingDeltas.empty());
        }

        for(const Window& w : ws.m_windows)
        {
            const Buffer* b{ findWorkspaceBufferConst(ws, w.m_bufferId) };
            ASSERT_NE(b, nullptr);
            EXPECT_LE(w.m_cursorIndex, b->m_data.logicalSize());
        }

        // Prepare render scene
        std::vector<const Window*> renderOrder{};
        prepareWorkspaceRenderScene(ws, renderOrder, DamageFull);
        EXPECT_EQ(renderOrder.size(), ws.m_windows.size());

        // Close invalid window/buffer IDs -> false
        EXPECT_FALSE(closeWindowInWorkspace(ws, kInvalidId));
        EXPECT_FALSE(closeWindowInWorkspace(ws, 99999U));
        EXPECT_FALSE(closeBufferInWorkspace(ws, kInvalidId));
        EXPECT_FALSE(closeBufferInWorkspace(ws, 99999U));

        // Close valid split window & valid buffer
        EXPECT_TRUE(closeWindowInWorkspace(ws, rightId));
        EXPECT_EQ(ws.m_windows.size(), 2ULL);

        EXPECT_TRUE(closeBufferInWorkspace(ws, idB));
        EXPECT_EQ(findWorkspaceBuffer(ws, idB), nullptr);
    }

    // =========================================================================
    // 3. Multi-Workspace Set Operations
    // =========================================================================

    TEST(WorkspaceSetTest, MultiWorkspaceLifecycleSwitchCycleCloseAndTabs)
    {
        TempWorkspaceDir wsDir{};
        WorkspaceSet set{};

        initDefaultWorkspaceSet(set, wsDir.root().string(), 0U, 0U, 100U, 30U);
        ASSERT_EQ(set.m_workspaces.size(), 1ULL);
        EXPECT_EQ(set.m_activeIndex, 0ULL);
        EXPECT_EQ(&activeWorkspace(set), &set.m_workspaces[0]);

        EXPECT_EQ(&activeWorkspaceConst(set), &set.m_workspaces[0]);

        // Single workspace: toggle/cycle/close-last edge cases
        EXPECT_FALSE(togglePreviousWorkspace(set));
        EXPECT_TRUE(switchActiveWorkspace(set, 0ULL));
        EXPECT_FALSE(switchActiveWorkspace(set, 99ULL));
        EXPECT_FALSE(closeWorkspaceAt(set, 0ULL));

        EXPECT_FALSE(closeWorkspaceAt(set, 99ULL));

        // Resize viewport (min 0x0 and normal)
        resizeWorkspaceSetViewport(set, 0U, 0U, 0U, 0U);
        resizeWorkspaceSetViewport(set, 1U, 2U, 140U, 50U);
        EXPECT_EQ(set.m_viewWidth, 140U);
        EXPECT_EQ(set.m_viewHeight, 50U);

        // Add two more workspaces (index after both emplace_backs to avoid dangling refs)
        (void)addWorkspaceToSet(set, wsDir.root().string(), "second");
        (void)addWorkspaceToSet(set, wsDir.root().string(), "");
        ASSERT_EQ(set.m_workspaces.size(), 3ULL);
        EXPECT_EQ(set.m_workspaces[1].m_name, "second");

        EXPECT_TRUE(set.m_workspaces[2].m_name.empty());

        // Switch & toggle previous
        EXPECT_TRUE(switchActiveWorkspace(set, 2ULL));
        EXPECT_EQ(set.m_activeIndex, 2ULL);

        EXPECT_TRUE(switchActiveWorkspace(set, 0ULL));
        EXPECT_EQ(set.m_activeIndex, 0ULL);

        EXPECT_TRUE(togglePreviousWorkspace(set));
        EXPECT_EQ(set.m_activeIndex, 2ULL);

        // Cycle forward, backward, zero delta, and wrap-around
        EXPECT_FALSE(cycleActiveWorkspace(set, 0));
        EXPECT_TRUE(cycleActiveWorkspace(set, 1));
        EXPECT_EQ(set.m_activeIndex, 0ULL);
        EXPECT_TRUE(cycleActiveWorkspace(set, -1));

        EXPECT_EQ(set.m_activeIndex, 2ULL);

        // Build tab views
        std::vector<WorkspaceTabView> tabs{};
        buildWorkspaceTabViews(set, tabs);
        ASSERT_EQ(tabs.size(), 3ULL);

        // Close middle workspace and verify active index remains valid
        EXPECT_TRUE(closeWorkspaceAt(set, 1ULL));
        EXPECT_EQ(set.m_workspaces.size(), 2ULL);
        EXPECT_LT(set.m_activeIndex, set.m_workspaces.size());
    }
}