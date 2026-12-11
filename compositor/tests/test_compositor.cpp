#include <gtest/gtest.h>
#include <cstdio>
#include <fcntl.h>
#include <string>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "compositor/compositor.h"
#include "document/appearance.h"

namespace
{
    [[nodiscard]] int32_t openNullSinkFd() noexcept
    {
#ifdef _WIN32
        return static_cast<int32_t>(_open("NUL", _O_WRONLY));
#else
        return static_cast<int32_t>(::open("/dev/null", O_WRONLY));
#endif
    }

    void closeSinkFd(const int32_t fd) noexcept
    {
        if (fd < 0) return;
#ifdef _WIN32
        _close(fd);
#else
        ::close(fd);
#endif
    }
}

class CompositorTest : public ::testing::Test
{
protected:
    rogue::Compositor m_compositor{};
    int32_t m_nullFd{ -1 };

    void SetUp() override
    {
        m_nullFd = openNullSinkFd();
        if (m_nullFd >= 0) m_compositor.m_outputFd = m_nullFd;
    }

    void TearDown() override
    {
        closeSinkFd(m_nullFd);
    }
};

TEST_F(CompositorTest, WorkspaceInvariantSwitchingAndAgentOwnership)
{
    EXPECT_EQ(m_compositor.m_workspaces.size(), 1ULL);
    EXPECT_FALSE(m_compositor.removeWorkspace(0ULL));
    EXPECT_FALSE(m_compositor.setActiveWorkspace(99ULL));

    rogue::Workspace& ws2 = m_compositor.addWorkspace("sub");
    EXPECT_TRUE(m_compositor.setActiveWorkspace(1ULL));
    EXPECT_EQ(&m_compositor.getActiveWorkspace(), &ws2);
    EXPECT_EQ(ws2.getUser(), &m_compositor.getUser());

    rogue::Agent& agent = m_compositor.addAgent("refactor-bot");
    EXPECT_EQ(agent.m_id, 1U);

    EXPECT_TRUE(m_compositor.removeWorkspace(0ULL));
    EXPECT_EQ(m_compositor.m_workspaces.size(), 1ULL);
}

TEST_F(CompositorTest, ResizeInvalidatesFrontBufferAndCompositesZLayers)
{
    m_compositor.resize(5U, 5U);
    const uint32_t topRow{ m_compositor.contentTopRow() };
    const uint32_t contentH{ m_compositor.contentHeight() };
    const uint32_t firstContentIdx{ topRow * 5U };

    rogue::Window& baseWin = m_compositor.getActiveWorkspace().getActiveWindow();
    baseWin.setBounds(0U, topRow, 5U, contentH, 0U);
    baseWin.m_back.clear(rogue::ACCENT_BLUE);
    m_compositor.compositeAndPresent();
    EXPECT_EQ(m_compositor.m_physicalFront.m_background[firstContentIdx], rogue::ACCENT_BLUE);

    m_compositor.resize(10U, 10U);
    EXPECT_EQ(m_compositor.m_physicalFront.m_codepoints[0], 0xFFFFFFFFU);

    const uint32_t resizedContentIdx{ topRow * 10U };
    baseWin.setBounds(0U, topRow, 5U, 5U, 0U);
    baseWin.m_back.clear(rogue::BACKGROUND);
    baseWin.m_back.m_codepoints[0] = U'B';

    rogue::Buffer overlayBuf{};
    rogue::Window& overlay = m_compositor.getActiveWorkspace().m_overlays.emplace_back(overlayBuf);
    overlay.setBounds(0U, topRow, 2U, 2U, 5U);
    overlay.m_back.clear(rogue::BAR_BACKGROUND);
    overlay.m_back.m_codepoints[0] = U'F';

    m_compositor.compositeAndPresent();
    EXPECT_EQ(m_compositor.m_physicalBack.m_codepoints[resizedContentIdx], U'F');
    EXPECT_EQ(m_compositor.m_physicalBack.m_background[resizedContentIdx], rogue::BAR_BACKGROUND);
}

TEST_F(CompositorTest, EncodesUtf8AndAnsiStylesToOutputDescriptor)
{
    std::FILE* tmpFile = std::tmpfile();
    ASSERT_NE(tmpFile, nullptr);
#ifdef _WIN32
    m_compositor.m_outputFd = static_cast<int32_t>(_fileno(tmpFile));
#else
    m_compositor.m_outputFd = static_cast<int32_t>(fileno(tmpFile));
#endif

    m_compositor.resize(3U, 6U);
    m_compositor.clear(rogue::BACKGROUND);

    const uint32_t topRow{ m_compositor.contentTopRow() };
    const uint32_t contentH{ m_compositor.contentHeight() };
    rogue::Window& win = m_compositor.getActiveWorkspace().getActiveWindow();
    win.setBounds(0U, topRow, 6U, contentH, 0U);
    win.m_back.clear(rogue::BACKGROUND);
    win.m_back.m_codepoints[0] = U'€';
    win.m_back.m_codepoints[1] = U'🚀';
    win.m_back.m_bold[0] |= 1ULL;

    m_compositor.compositeAndPresent();

    std::fflush(tmpFile);
    std::rewind(tmpFile);
    std::string output(2048ULL, '\0');
    const size_t n = std::fread(output.data(), 1ULL, output.size(), tmpFile);
    output.resize(n);
    std::fclose(tmpFile);

    EXPECT_NE(output.find("€"), std::string::npos);
    EXPECT_NE(output.find("🚀"), std::string::npos);
    EXPECT_NE(output.find("\033[1m"), std::string::npos);
    EXPECT_NE(output.find("\033[?2026h"), std::string::npos);
    EXPECT_NE(output.find("\033[?2026l"), std::string::npos);
}

TEST(CompositorMultiCursorTest, MultiCursorActiveColorAndWorkspaceSwitchExit)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    comp.resize(10U, 30U);

    rogue::Workspace& ws0{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws0.createBuffer("[No Name]") };
    buf.replaceText("abc\ndef\n");
    rogue::Window& win0{ ws0.getActiveWindow() };
    win0.setDocument(buf);
    ws0.calculateLayout(0U, 0U, 30U, 10U);

    // Primary/roaming at offset 0 ('a'), pinned secondary at offset 4 ('d')
    win0.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win0.addSecondaryCursor(4ULL, 0U));
    comp.getUser().m_mode = rogue::Mode::MultiCursor;

    ws0.renderWindows();
    comp.compositeAndPresent();

    // Active roaming cursor at (row 1, col gutter+0) uses FOREGROUND; pinned secondary at (row 2, col gutter+0) uses ACCENT_BLUE
    const uint32_t primaryIdx{ comp.getPhysicalIndex(1U, win0.m_gutterWidth) };
    const uint32_t secondaryIdx{ comp.getPhysicalIndex(2U, win0.m_gutterWidth) };
    EXPECT_EQ(comp.m_physicalBack.m_background[primaryIdx], rogue::FOREGROUND);
    EXPECT_EQ(comp.m_physicalBack.m_foreground[primaryIdx], rogue::BACKGROUND);
    EXPECT_EQ(comp.m_physicalBack.m_background[secondaryIdx], rogue::ACCENT_BLUE);

    // Switching workspaces exits Mode::MultiCursor and snaps previous window to its first cursor
    comp.addWorkspace(".");
    EXPECT_TRUE(comp.setActiveWorkspace(1ULL));
    EXPECT_EQ(comp.getUser().m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(win0.m_isMultiCursorMode);
    EXPECT_EQ(win0.m_cursorIndex, 4ULL); // Promoted pinned secondary cursor
    EXPECT_TRUE(win0.m_secondaryCursors.empty());

    // Removing the active workspace while in Mode::MultiCursor resets user mode to Normal
    comp.getUser().m_mode = rogue::Mode::MultiCursor;
    EXPECT_TRUE(comp.removeWorkspace(1ULL));
    EXPECT_EQ(comp.getUser().m_mode, rogue::Mode::Normal);
}

TEST(CompositorVisualModeTest, VisualActiveCursorColorAndWorkspaceSwitchExit)
{
    rogue::Compositor comp{ STDOUT_FILENO, "." };
    comp.resize(10U, 30U);

    rogue::Workspace& ws0{ comp.getActiveWorkspace() };
    rogue::Buffer& buf{ ws0.createBuffer("[No Name]") };
    buf.replaceText("abcd\nefgh\n");
    rogue::Window& win0{ ws0.getActiveWindow() };
    win0.setDocument(buf);
    ws0.calculateLayout(0U, 0U, 30U, 10U);

    // Primary selects "ab" (anchor=0, cursor=1); secondary selects "ef" (anchor=5, cursor=6)
    win0.m_cursorIndex = 0ULL;
    ASSERT_TRUE(win0.addSecondaryCursor(5ULL, 0U));
    win0.enterVisualMode(false);
    win0.m_cursorIndex = 1ULL;
    win0.m_secondaryCursors[0].m_offset = 6ULL;
    comp.getUser().m_mode = rogue::Mode::Visual;

    ws0.renderWindows();
    comp.compositeAndPresent();

    const uint32_t selCell{ comp.getPhysicalIndex(1U, win0.m_gutterWidth + 0U) };     // 'a'
    const uint32_t primaryCell{ comp.getPhysicalIndex(1U, win0.m_gutterWidth + 1U) }; // 'b'
    const uint32_t secSelCell{ comp.getPhysicalIndex(2U, win0.m_gutterWidth + 0U) };  // 'e'
    const uint32_t secCell{ comp.getPhysicalIndex(2U, win0.m_gutterWidth + 1U) };     // 'f'

    EXPECT_EQ(comp.m_physicalBack.m_background[selCell], rogue::BAR_BACKGROUND);
    EXPECT_EQ(comp.m_physicalBack.m_background[primaryCell], rogue::ACCENT_YELLOW);
    EXPECT_EQ(comp.m_physicalBack.m_foreground[primaryCell], rogue::BACKGROUND);
    EXPECT_EQ(comp.m_physicalBack.m_background[secSelCell], rogue::BAR_BACKGROUND);
    EXPECT_EQ(comp.m_physicalBack.m_background[secCell], rogue::ACCENT_BLUE);

    // Switching workspaces exits Mode::Visual and clears previous window's visual state
    comp.addWorkspace(".");
    EXPECT_TRUE(comp.setActiveWorkspace(1ULL));
    EXPECT_EQ(comp.getUser().m_mode, rogue::Mode::Normal);
    EXPECT_FALSE(win0.m_isVisualMode);
    EXPECT_FALSE(win0.m_isVisualLineMode);

    // Removing the active workspace while in Mode::Visual resets user mode to Normal
    comp.getUser().m_mode = rogue::Mode::Visual;
    EXPECT_TRUE(comp.removeWorkspace(1ULL));
    EXPECT_EQ(comp.getUser().m_mode, rogue::Mode::Normal);
}

