#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include <string>

#include "compositor/session.h"

namespace fs = std::filesystem;

class SessionTest : public ::testing::Test
{
protected:
    fs::path m_dir{};
    fs::path m_confPath{};
    fs::path m_validFile{};

    void SetUp() override
    {
        m_dir = fs::temp_directory_path() / "rogue_session_unit_test";
        fs::remove_all(m_dir);
        fs::create_directories(m_dir);

        m_confPath = m_dir / "spectre.conf";
        m_validFile = m_dir / "sample.cpp";

        std::ofstream ofs{ m_validFile, std::ios::binary };
        ofs << "line1\nline2\nline3\n";
    }

    void TearDown() override
    {
        std::error_code ec{};
        fs::remove_all(m_dir, ec);
    }
};

TEST_F(SessionTest, SaveAndLoadRoundTripRestoresWorkspacesBuffersAndTags)
{
    {
        rogue::Compositor comp{};
        rogue::Workspace& ws = comp.getActiveWorkspace();
        rogue::Buffer& buf = ws.createBuffer(m_validFile.string());
        buf.m_data.insert("line1\nline2\nline3\n");
        buf.m_savedCursorOffset = 6ULL;
        buf.m_savedScrollOffset = 1U;
        buf.m_savedPreferredColumn = 2U;

        comp.getUser().toggleTag(buf, 6ULL); // Line 2

        rogue::Session session{ m_confPath };
        ASSERT_TRUE(session.save(comp));
    }

    {
        rogue::Compositor restored{};
        rogue::Session session{ m_confPath };
        const auto result = session.load(restored);

        EXPECT_TRUE(result.m_loaded);
        EXPECT_TRUE(result.m_warnings.empty());

        rogue::Buffer* buf = restored.getActiveWorkspace().findBufferByPath(m_validFile.string());
        ASSERT_NE(buf, nullptr);
        EXPECT_EQ(buf->m_savedCursorOffset, 6ULL);
        EXPECT_EQ(buf->m_savedScrollOffset, 1U);
        EXPECT_TRUE(buf->isLineTagged(2U));
        ASSERT_EQ(restored.getUser().m_tags.size(), 1ULL);
        EXPECT_EQ(restored.getUser().m_tags[0].m_line, 2U);
    }
}

TEST_F(SessionTest, BestEffortRecoveryDiscardsInvalidStateAndEmitsPopupWarnings)
{
    {
        std::ofstream out{ m_confPath, std::ios::binary };
        out << "version=1\n"
            << "active_workspace=99\n"
            << "[workspace]\n"
            << "dir=/nonexistent_dir_xyz\n"
            << "buffer=/nonexistent_file_xyz.cpp\t0\t0\t0\n"
            << "buffer=" << m_validFile.string() << "\t999999\t0\t0\n"
            << "[tags]\n"
            << "tag=" << m_validFile.string() << "\t999\t0\n"
            << "tag=/missing_tagged_file.cpp\t1\t0\n";
    }

    rogue::Compositor comp{};
    rogue::Session session{ m_confPath };
    const auto result = session.load(comp);

    EXPECT_TRUE(result.m_loaded);
    EXPECT_FALSE(result.m_warnings.empty());
    EXPECT_EQ(comp.m_activeWorkspaceIndex, 0ULL);

    // Invalid cursor clamped/reset to 0; out-of-range and missing tags discarded
    rogue::Buffer* buf = comp.getActiveWorkspace().findBufferByPath(m_validFile.string());
    ASSERT_NE(buf, nullptr);
    EXPECT_EQ(buf->m_savedCursorOffset, 0ULL);
    EXPECT_TRUE(comp.getUser().m_tags.empty());

    rogue::Session::presentWarningsPopup(comp, result.m_warnings);
    EXPECT_EQ(comp.getUser().m_mode, rogue::Mode::Menu);
    EXPECT_EQ(comp.getActiveMenu().m_model.m_options.size(), result.m_warnings.size());
}

TEST_F(SessionTest, MultiWindowBspLayoutRestoresAllWindowsAndSeparatesSpectreHist)
{
    const std::filesystem::path histPath{ m_confPath.parent_path() / "spectre.hist" };
    const std::filesystem::path file2{ m_validFile.parent_path() / "second_win.txt" };
    {
        std::ofstream out{ file2, std::ios::binary | std::ios::trunc };
        out << "second window content\n";
    }

    {
        rogue::Compositor comp{};
        rogue::Workspace& ws{ comp.getActiveWorkspace() };
        rogue::Buffer& b1{ ws.createBuffer(m_validFile.string()) };
        b1.m_data.insert("line1\nline2\nline3\n");
        ws.getActiveWindow().setDocument(b1);
        ws.getActiveWindow().m_cursorIndex = 6ULL;

        rogue::Buffer& b2{ ws.createBuffer(file2.string()) };
        b2.m_data.insert("second window content\n");
        rogue::Window* splitWin{ ws.splitActiveWindow(rogue::SplitDirection::Vertical, b2) };
        ASSERT_NE(splitWin, nullptr);
        splitWin->m_cursorIndex = 7ULL;

        rogue::Session session{ m_confPath, histPath };
        ASSERT_TRUE(session.save(comp));
    }

    rogue::Compositor restored{};
    rogue::Session session{ m_confPath, histPath };
    const auto result{ session.load(restored) };

    EXPECT_TRUE(result.m_loaded);
    EXPECT_TRUE(result.m_warnings.empty());

    rogue::Workspace& ws{ restored.getActiveWorkspace() };
    ASSERT_NE(ws.m_root, nullptr);
    EXPECT_FALSE(ws.m_root->isLeaf());
    EXPECT_EQ(ws.m_root->m_split, rogue::SplitDirection::Vertical);
    ASSERT_NE(ws.m_root->m_first, nullptr);
    ASSERT_NE(ws.m_root->m_second, nullptr);
    EXPECT_EQ(ws.m_root->m_first->m_window->getDocument().m_filePath, m_validFile.string());
    EXPECT_EQ(ws.m_root->m_first->m_window->m_cursorIndex, 6ULL);
    EXPECT_EQ(ws.m_root->m_second->m_window->getDocument().m_filePath, file2.string());
    EXPECT_EQ(ws.m_root->m_second->m_window->m_cursorIndex, 7ULL);
    EXPECT_EQ(ws.m_activeWindow, ws.m_root->m_second->m_window);

    std::error_code ec{};
    std::filesystem::remove(file2, ec);
    std::filesystem::remove(histPath, ec);
}
