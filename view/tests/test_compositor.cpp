#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "document/appearance.h"
#include "document/buffer.h"
#include "protocol/types.h"
#include "view/compositor.h"
#include "view/graph_menu_model.h"
#include "view/menu_model.h"
#include "view/window.h"

namespace rogue
{
    namespace
    {
        class PipeCapture
        {
        public:
            PipeCapture()
            {
#ifdef _WIN32
                if(_pipe(m_fds, 65536, _O_BINARY) != 0)
                {
                    m_fds[0] = -1;
                    m_fds[1] = -1;
                }
#else
                if(::pipe(m_fds) == 0)
                {
                    const int flags{ ::fcntl(m_fds[0], F_GETFL, 0) };
                    if(flags >= 0) ::fcntl(m_fds[0], F_SETFL, flags | O_NONBLOCK);
                }
                else
                {
                    m_fds[0] = -1;
                    m_fds[1] = -1;
                }
#endif
            }

            ~PipeCapture()
            {
                closeAll();
            }

            [[nodiscard]] int32_t writeFd() const noexcept
            {
                return m_fds[1];
            }

            [[nodiscard]] std::string drain()
            {
                std::string out{};
                if(m_fds[0] < 0) return out;

#ifdef _WIN32
                // Close write end before reading on Windows to avoid blocking
                if(m_fds[1] >= 0)
                {
                    _close(m_fds[1]);
                    m_fds[1] = -1;
                }
                std::array<char, 4096> buf{};
                for(;;)
                {
                    const int n{ _read(m_fds[0], buf.data(), static_cast<unsigned int>(buf.size())) };
                    if(n <= 0) break;

                    out.append(buf.data(), static_cast<size_t>(n));
                }
#else
                std::array<char, 4096> buf{};
                for(;;)
                {
                    const ssize_t n{ ::read(m_fds[0], buf.data(), buf.size()) };
                    if(n <= 0) break;

                    out.append(buf.data(), static_cast<size_t>(n));
                }
#endif
                return out;
            }

        private:
            void closeAll() noexcept
            {
#ifdef _WIN32
                if(m_fds[0] >= 0)
                { _close(m_fds[0]); m_fds[0] = -1; }
                if(m_fds[1] >= 0)
                { _close(m_fds[1]); m_fds[1] = -1; }
#else
                if(m_fds[0] >= 0)
                { ::close(m_fds[0]); m_fds[0] = -1; }
                if(m_fds[1] >= 0)
                { ::close(m_fds[1]); m_fds[1] = -1; }
#endif
            }

            int m_fds[2]{ -1, -1 };
        };

        [[nodiscard]] Buffer makeBuffer(const std::string_view text, const std::string_view path = "main.cpp")
        {
            Buffer buf{};
            buf.m_id = 1U;
            buf.setFilePath(path);
            if(!text.empty())
            {
                buf.m_data.insert(text);
                buf.m_data.moveCursor(0ULL);
            }

            return buf;
        }
    }

    // =========================================================================
    // 1. Free Helpers: Sanitization, UTF-8, Decimal Emission & FD Write
    // =========================================================================

    TEST(CompositorHelpersTest, SanitizeAndEncodeUtf8Bytes)
    {
        // Printable ASCII & valid Unicode pass through
        EXPECT_EQ(sanitizeTerminalCodepoint(U'A'), U'A');
        EXPECT_EQ(sanitizeTerminalCodepoint(U' '), U' ');
        EXPECT_EQ(sanitizeTerminalCodepoint(U'\u00E9'), U'\u00E9');

        // Control chars, DEL, surrogates, and > U+10FFFF sanitized
        EXPECT_NE(sanitizeTerminalCodepoint(U'\0'), U'\0');
        EXPECT_NE(sanitizeTerminalCodepoint(static_cast<char32_t>(0x1BU)), static_cast<char32_t>(0x1BU));
        EXPECT_NE(sanitizeTerminalCodepoint(static_cast<char32_t>(0x7FU)), static_cast<char32_t>(0x7FU));
        EXPECT_NE(sanitizeTerminalCodepoint(static_cast<char32_t>(0xD800U)), static_cast<char32_t>(0xD800U));

        EXPECT_NE(sanitizeTerminalCodepoint(static_cast<char32_t>(0x110000U)), static_cast<char32_t>(0x110000U));
        EXPECT_NE(sanitizeTerminalCodepoint(std::numeric_limits<char32_t>::max()), std::numeric_limits<char32_t>::max());

        // encodeUtf8Bytes: 1, 2, 3, and 4 byte encodings
        char buf[4]{};
        EXPECT_EQ(encodeUtf8Bytes(U'Z', buf), 1ULL);
        EXPECT_EQ(buf[0], 'Z');

        EXPECT_EQ(encodeUtf8Bytes(U'\u00E9', buf), 2ULL);
        EXPECT_EQ(static_cast<uint8_t>(buf[0]), 0xC3U);
        EXPECT_EQ(static_cast<uint8_t>(buf[1]), 0xA9U);

        EXPECT_EQ(encodeUtf8Bytes(U'\u2713', buf), 3ULL);
        EXPECT_EQ(static_cast<uint8_t>(buf[0]), 0xE2U);
        EXPECT_EQ(static_cast<uint8_t>(buf[1]), 0x9CU);
        EXPECT_EQ(static_cast<uint8_t>(buf[2]), 0x93U);

        EXPECT_EQ(encodeUtf8Bytes(U'\U0001F600', buf), 4ULL);
        EXPECT_EQ(static_cast<uint8_t>(buf[0]), 0xF0U);
        EXPECT_EQ(static_cast<uint8_t>(buf[1]), 0x9FU);
        EXPECT_EQ(static_cast<uint8_t>(buf[2]), 0x98U);

        EXPECT_EQ(static_cast<uint8_t>(buf[3]), 0x80U);

        // Out-of-range codepoint does not crash or exceed 4 bytes
        const size_t invalidLen{ encodeUtf8Bytes(static_cast<char32_t>(0x110000U), buf) };
        EXPECT_LE(invalidLen, 4ULL);
    }

    TEST(CompositorHelpersTest, EmitRawBytesUintDecimalDecodeUtf8AndWriteFd)
    {
        // emitRawBytes: zero length and normal copy
        char outBuf[64]{};
        char* ptr{ outBuf };
        emitRawBytes(ptr, "abc", 0ULL);
        EXPECT_EQ(ptr, outBuf);

        emitRawBytes(ptr, "hello", 5ULL);
        EXPECT_EQ(ptr - outBuf, 5);
        EXPECT_EQ(std::string_view(outBuf, 5ULL), "hello");

        // emitUintDecimal: 0, single digit, multi-digit, UINT32_MAX
        auto formatU32 = [](const uint32_t v) -> std::string
        {
            char tmp[32]{};
            char* p{ tmp };
            emitUintDecimal(p, v);
            return std::string{ tmp, static_cast<size_t>(p - tmp) };
        };
        EXPECT_EQ(formatU32(0U), "0");

        EXPECT_EQ(formatU32(7U), "7");
        EXPECT_EQ(formatU32(42U), "42");
        EXPECT_EQ(formatU32(1000U), "1000");
        EXPECT_EQ(formatU32(std::numeric_limits<uint32_t>::max()), "4294967295");

        // decodeUtf8ToCodepoints: empty, mixed ASCII/UTF-8, malformed bytes
        std::vector<char32_t> cps{ U'X' };
        decodeUtf8ToCodepoints("", cps);
        EXPECT_TRUE(cps.empty());

        decodeUtf8ToCodepoints("A\xC3\xA9\xE2\x9C\x93\xF0\x9F\x98\x80", cps);
        ASSERT_EQ(cps.size(), 4ULL);
        EXPECT_EQ(cps[0], U'A');
        EXPECT_EQ(cps[1], U'\u00E9');

        EXPECT_EQ(cps[2], U'\u2713');
        EXPECT_EQ(cps[3], U'\U0001F600');

        // Malformed UTF-8 must not hang or crash
        decodeUtf8ToCodepoints("\xFF\xFE\xC3", cps);
        EXPECT_FALSE(cps.empty());

        // writeToTerminalFd: invalid fd & zero size are safe no-ops
        writeToTerminalFd(-1, "ignored", 7ULL);
        writeToTerminalFd(-1, nullptr, 0ULL);

        PipeCapture pipe{};
        ASSERT_GE(pipe.writeFd(), 0);
        writeToTerminalFd(pipe.writeFd(), "ping", 4ULL);
        EXPECT_EQ(pipe.drain(), "ping");
    }

    // =========================================================================
    // 2. Compositor Geometry, Resize & Clear
    // =========================================================================

    TEST(CompositorTest, GeometryResizeAndClear)
    {
        Compositor comp{ -1 };
        EXPECT_EQ(comp.m_outputFd, -1);
        EXPECT_EQ(comp.m_rows, 0U);
        EXPECT_EQ(comp.m_columns, 0U);

        EXPECT_EQ(comp.contentTopRow(), 0U);
        EXPECT_EQ(comp.contentHeight(), 0U);

        // Height == kWorkspaceBarHeight (1): contentTopRow is 0, contentHeight is 1
        comp.resize(1U, 10U);
        EXPECT_EQ(comp.contentTopRow(), 0U);
        EXPECT_EQ(comp.contentHeight(), 1U);
        EXPECT_EQ(comp.getPhysicalIndex(0U, 5U), 5U);

        // Normal dimensions (24x80)
        comp.resize(24U, 80U);
        EXPECT_EQ(comp.m_rows, 24U);
        EXPECT_EQ(comp.m_columns, 80U);
        EXPECT_EQ(comp.contentTopRow(), Compositor::kWorkspaceBarHeight);

        EXPECT_EQ(comp.contentHeight(), 23U);
        EXPECT_EQ(comp.getPhysicalIndex(2U, 5U), 2U * 80U + 5U);
        EXPECT_EQ(comp.m_physicalBack.m_codepoints.size(), 24ULL * 80ULL);
        EXPECT_EQ(comp.m_physicalFront.m_codepoints.size(), 24ULL * 80ULL);

        // clear fills back buffer with spaces & target background
        comp.clear(0x112233U);
        EXPECT_EQ(comp.m_physicalBack.m_codepoints[0], U' ');
        EXPECT_EQ(comp.m_physicalBack.m_background[0], 0x112233U);

        // Resize back to 0x0
        comp.resize(0U, 0U);
        EXPECT_EQ(comp.m_rows, 0U);
        EXPECT_EQ(comp.m_columns, 0U);
    }

    // =========================================================================
    // 3. presentFrame: Tabs, Windows, Separators, Cursor, Overlays & Diffing
    // =========================================================================

    TEST(CompositorTest, PresentFrameRendersAndDiffsCleanly)
    {
        PipeCapture pipe{};
        ASSERT_GE(pipe.writeFd(), 0);

        Compositor comp{ pipe.writeFd() };

        // 0x0 presentFrame is a safe no-op
        FrameSceneView emptyScene{};
        comp.presentFrame(emptyScene, DamageFull);

        comp.resize(12U, 40U);

        // DamageNone emits nothing
        comp.presentFrame(emptyScene, DamageNone);
        EXPECT_TRUE(pipe.drain().empty());

        // Build a full scene: 2 workspace tabs, 1 rendered window (with wide char),
        // vertical & horizontal separators (including out-of-bounds), and cursor highlight
        const Buffer doc{ makeBuffer("Hello \xE4\xB8\xAD\xE6\x96\x87\nSecond line\n", "main.cpp") };
        Window win{ 1U, doc.m_id };
        win.setBounds(0U, comp.contentTopRow(), 30U, comp.contentHeight(), 0U);
        win.render(doc, true, true);

        const std::array<WorkspaceTabView, 2> tabs{
            WorkspaceTabView{ "dev", "/tmp/dev" },
            WorkspaceTabView{ "", "/tmp/other" }
        };

        const std::array<const Window*, 1> windows{ &win };
        const std::array<SplitSeparator, 3> seps{
            SplitSeparator{ 30U, comp.contentTopRow(), comp.contentHeight(), true },
            SplitSeparator{ 0U, 6U, 40U, false },
            SplitSeparator{ 999U, 999U, 10U, true } // out-of-bounds clipped safely
        };

        FrameSceneView scene{};
        scene.m_workspaces = tabs;
        scene.m_activeWorkspaceIndex = 0ULL;
        scene.m_windowsByZ = windows;

        scene.m_separators = seps;
        scene.m_cursor = CursorHighlight{ true, 2U, 8U, ACCENT_BLUE };

        // First full present emits ANSI escape output
        comp.presentFrame(scene, DamageFull);
        const std::string firstFrame{ pipe.drain() };
        EXPECT_FALSE(firstFrame.empty());

        // Second identical present with no changes produces minimal/empty diff
        comp.presentFrame(scene, DamageFull);
        const std::string secondFrame{ pipe.drain() };
        EXPECT_LT(secondFrame.size(), firstFrame.size());

        // Present with visible MenuModel overlay
        MenuModel menu{};
        menu.m_visible = true;
        menu.m_title = "Find File";
        menu.m_options.push_back(MenuOption{ .m_label = "main.cpp" });

        scene.m_activeMenu = &menu;
        comp.presentFrame(scene, DamageFull);
        EXPECT_FALSE(pipe.drain().empty());

        // Present with visible GraphMenuModel overlay (and out-of-bounds cursor)
        scene.m_activeMenu = nullptr;
        GraphMenuModel graph{};
        graph.m_visible = true;
        graph.m_title = "History";

        graph.m_rows.push_back(AsyncGraphRow{ .m_nodeId = 1ULL, .m_fileKey = "main.cpp", .m_summary = "init" });
        scene.m_activeGraphMenu = &graph;
        scene.m_cursor = CursorHighlight{ true, 999U, 999U, ACCENT_BLUE };
        comp.presentFrame(scene, DamageFull);

        EXPECT_FALSE(pipe.drain().empty());
    }
}