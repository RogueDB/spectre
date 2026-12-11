#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "document/appearance.h"
#include "document/buffer.h"
#include "view/menu_model.h"
#include "view/menu_view.h"
#include "view/view_buffer.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] Buffer makeBuffer(const std::string_view text)
        {
            Buffer buf{};
            buf.m_id = 1U;
            if(!text.empty())
            {
                buf.m_data.insert(text);
                buf.m_data.moveCursor(0ULL);
            }

            return buf;
        }

        [[nodiscard]] ViewBuffer makeViewBuffer(const uint32_t cols, const uint32_t rows)
        {
            ViewBuffer vb{};
            vb.resize(static_cast<size_t>(cols) * static_cast<size_t>(rows));
            vb.clear(BACKGROUND);
            return vb;
        }
    }

    // =========================================================================
    // 1. Leaf Primitives: menuInputRowCount, fillMenuRect & blitMenuSpan
    // =========================================================================

    TEST(MenuViewHelpersTest, InputRowCountAndFillMenuRect)
    {
        MenuModel model{};
        EXPECT_EQ(menuInputRowCount(model), 1U);

        model.configureDualInput("Find:", "Replace:");
        EXPECT_EQ(menuInputRowCount(model), 2U);

        constexpr uint32_t kCols{ 16U };
        constexpr uint32_t kRows{ 8U };
        ViewBuffer vb{ makeViewBuffer(kCols, kRows) };

        // 0x0 buffer & zero-sized rect are safe no-ops
        ViewBuffer emptyVb{};
        fillMenuRect(emptyVb, 0U, 0U, MenuRect{ 0U, 0U, 4U, 4U }, FOREGROUND, 0x112233U);
        fillMenuRect(vb, kCols, kRows, MenuRect{ 2U, 2U, 0U, 0U }, FOREGROUND, 0x112233U);

        // Normal rect fills interior cells and leaves exterior cells untouched
        constexpr uint32_t kFillBg{ 0x223344U };
        fillMenuRect(vb, kCols, kRows, MenuRect{ 2U, 1U, 4U, 3U }, FOREGROUND, kFillBg);
        EXPECT_EQ(vb.m_background[1U * kCols + 2U], kFillBg);
        EXPECT_EQ(vb.m_background[3U * kCols + 5U], kFillBg);

        EXPECT_EQ(vb.m_background[0U], BACKGROUND);
        EXPECT_EQ(vb.m_background[4U * kCols + 2U], BACKGROUND);

        // Partially / fully out-of-bounds rect clips safely
        fillMenuRect(vb, kCols, kRows, MenuRect{ 14U, 6U, 10U, 10U }, FOREGROUND, kFillBg);
        EXPECT_EQ(vb.m_background[7U * kCols + 15U], kFillBg);
        fillMenuRect(vb, kCols, kRows, MenuRect{ 50U, 50U, 5U, 5U }, FOREGROUND, kFillBg);
    }

    TEST(MenuViewHelpersTest, BlitMenuSpanBoundsTabsAndUtf8)
    {
        constexpr uint32_t kCols{ 24U };
        constexpr uint32_t kRows{ 6U };
        ViewBuffer vb{ makeViewBuffer(kCols, kRows) };

        // Out-of-bounds row, col >= maxCol, empty text, and 0x0 buffer
        EXPECT_EQ(blitMenuSpan(vb, kCols, kRows, kRows, 0U, 0U, "abc", FOREGROUND, BACKGROUND, false, kCols), 0U);
        EXPECT_EQ(blitMenuSpan(vb, kCols, kRows, 0U, 10U, 0U, "abc", FOREGROUND, BACKGROUND, false, 10U), 10U);
        EXPECT_EQ(blitMenuSpan(vb, kCols, kRows, 0U, 2U, 0U, "", FOREGROUND, BACKGROUND, false, kCols), 2U);

        ViewBuffer emptyVb{};
        EXPECT_EQ(blitMenuSpan(emptyVb, 0U, 0U, 0U, 0U, 0U, "abc", FOREGROUND, BACKGROUND, false, 10U), 0U);

        // ASCII + bold + clipping at maxCol
        const uint32_t endCol{
            blitMenuSpan(vb, kCols, kRows, 1U, 2U, 2U, "HelloWorld", FOREGROUND, BACKGROUND, true, 7U)
        };
        EXPECT_EQ(endCol, 7U);

        EXPECT_EQ(vb.m_codepoints[1U * kCols + 2U], U'H');
        EXPECT_EQ(vb.m_codepoints[1U * kCols + 6U], U'o');

        // Tab expansion aligns to kMenuTabStopWidth relative to tabOriginCol
        const uint32_t tabEnd{
            blitMenuSpan(vb, kCols, kRows, 2U, 2U, 2U, "a\tb", FOREGROUND, BACKGROUND, false, kCols)
        };
        EXPECT_EQ(tabEnd, 2U + kMenuTabStopWidth + 1U);

        EXPECT_EQ(vb.m_codepoints[2U * kCols + 2U], U'a');
        EXPECT_EQ(vb.m_codepoints[2U * kCols + 2U + kMenuTabStopWidth], U'b');

        // Multi-byte UTF-8 and malformed UTF-8 do not crash or exceed maxCol
        const uint32_t utf8End{
            blitMenuSpan(vb, kCols, kRows, 3U, 0U, 0U, "A\xC3\xA9\xE2\x9C\x93", FOREGROUND, BACKGROUND, false, kCols)
        };
        EXPECT_GT(utf8End, 0U);

        EXPECT_LE(utf8End, kCols);

        const uint32_t badEnd{
            blitMenuSpan(vb, kCols, kRows, 4U, 0U, 0U, "\xFF\xFE\xC3", FOREGROUND, BACKGROUND, false, kCols)
        };
        EXPECT_LE(badEnd, kCols);
    }

    // =========================================================================
    // 2. Disjoint Section Painters
    // =========================================================================

    TEST(MenuViewTest, SectionPaintersValidAndEdgeBounds)
    {
        constexpr uint32_t kCols{ 80U };
        constexpr uint32_t kRows{ 24U };
        ViewBuffer vb{ makeViewBuffer(kCols, kRows) };

        const Buffer previewBuf{ makeBuffer("line 1\nline 2\nline 3\nline 4\n") };

        MenuModel model{};
        model.m_visible = true;
        model.m_title = "Find File";
        model.m_query = "main";

        model.m_showInputCaret = true;
        model.m_previewBuffer = &previewBuf;
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = true;

        model.m_options.push_back(MenuOption{ .m_label = "src/main.cpp", .m_detail = "line 2", .m_targetLine = 2ULL, .m_expandable = true });
        model.m_options.push_back(MenuOption{ .m_label = "include/", .m_isDirectory = true });

        model.m_options.push_back(MenuOption{ .m_label = "disabled_item", .m_isDisabled = true });

        model.m_options.push_back(MenuOption{ .m_label = "toggle_item", .m_toggleable = true, .m_checked = true });
        model.m_selectedIndex = 0ULL;

        const MenuRect rect{ 2U, 2U, 76U, 20U };
        const uint32_t sepCol{ 38U };

        // Header & inputs: single-input mode, then dual-input mode, then narrow limit
        paintMenuHeaderAndInputs(model, vb, kCols, kRows, rect.m_x, rect.m_y, sepCol, BAR_BACKGROUND, BACKGROUND);
        paintMenuHeaderAndInputs(model, vb, kCols, kRows, rect.m_x, rect.m_y, rect.m_x, BAR_BACKGROUND, BACKGROUND);

        MenuModel dualModel{};
        dualModel.m_title = "Replace";
        dualModel.configureDualInput("Find:", "Replace:");
        dualModel.appendInputChar(U'a');

        dualModel.m_activeInputIndex = 1ULL;
        dualModel.appendInputChar(U'b');
        paintMenuHeaderAndInputs(dualModel, vb, kCols, kRows, rect.m_x, rect.m_y, sepCol, BAR_BACKGROUND, BACKGROUND);

        // Dividers: with vertical split, without split, and zero-sized rect
        paintMenuDividers(model, vb, kCols, kRows, rect, 2U, sepCol, true);
        paintMenuDividers(model, vb, kCols, kRows, rect, 2U, sepCol, false);
        paintMenuDividers(model, vb, kCols, kRows, MenuRect{ 0U, 0U, 0U, 0U }, 0U, 0U, true);

        // Options list: populated, maxVisible == 0, and empty options (empty hint)
        paintMenuOptionsList(model, vb, kCols, kRows, rect.m_x + 1U, rect.m_y + 3U, 34U, sepCol, 12ULL, BACKGROUND);
        paintMenuOptionsList(model, vb, kCols, kRows, rect.m_x + 1U, rect.m_y + 3U, 34U, sepCol, 0ULL, BACKGROUND);

        MenuModel emptyModel{};
        paintMenuOptionsList(
            emptyModel,
            vb,
            kCols,
            kRows,
            rect.m_x + 1U,
            rect.m_y + 3U,
            34U,
            sepCol,
            12ULL,
            BACKGROUND);

        // Preview pane: populated, focused + scrolled, maxVisible == 0, and null buffer
        paintMenuPreviewPane(
            model,
            vb,
            kCols,
            kRows,
            sepCol + 1U,
            rect.m_y + 1U,
            rect.m_y + 3U,
            36U,
            rect.m_x + rect.m_width - 1U,
            12ULL);

        model.m_focusInPreview = true;
        model.m_previewScrollOffset = 1U;
        model.m_previewHorizontalOffset = 2U;
        paintMenuPreviewPane(
            model,
            vb,
            kCols,
            kRows,
            sepCol + 1U,
            rect.m_y + 1U,
            rect.m_y + 3U,
            36U,
            rect.m_x + rect.m_width - 1U,
            12ULL);

        paintMenuPreviewPane(
            model,
            vb,
            kCols,
            kRows,
            sepCol + 1U,
            rect.m_y + 1U,
            rect.m_y + 3U,
            36U,
            rect.m_x + rect.m_width - 1U,
            0ULL);

        model.m_previewBuffer = nullptr;
        paintMenuPreviewPane(
            model,
            vb,
            kCols,
            kRows,
            sepCol + 1U,
            rect.m_y + 1U,
            rect.m_y + 3U,
            36U,
            rect.m_x + rect.m_width - 1U,
            12ULL);
    }

    // =========================================================================
    // 3. Top-Level Entry Point: renderMenuSurface
    // =========================================================================

    TEST(MenuViewTest, RenderMenuSurfaceAllBranches)
    {
        MenuModel model{};
        ViewBuffer vb{ makeViewBuffer(80U, 24U) };

        // Invisible model is a no-op
        model.m_visible = false;
        renderMenuSurface(model, vb, 80U, 24U);

        // Visible model on 0x0 and tiny screens must not crash
        model.m_visible = true;
        model.m_title = "Find";
        model.m_options.push_back(MenuOption{ .m_label = "main.cpp", .m_targetLine = 1ULL });

        ViewBuffer zeroVb{};
        renderMenuSurface(model, zeroVb, 0U, 0U);

        ViewBuffer tinyVb{ makeViewBuffer(6U, 4U) };
        renderMenuSurface(model, tinyVb, 6U, 4U);

        // Full render on 80x24 with preview
        const Buffer previewBuf{ makeBuffer("int main() {\n return 0;\n}\n") };
        model.m_previewBuffer = &previewBuf;
        model.m_showPreview = true;
        renderMenuSurface(model, vb, 80U, 24U);

        bool anyNonSpace{ false };
        for(const char32_t cp : vb.m_codepoints)
        {
            if(cp != U' ' && cp != U'\0')
            {
                anyNonSpace = true;
                break;
            }
        }
        EXPECT_TRUE(anyNonSpace);

        // Render dual-input mode without preview
        model.configureDualInput("Find:", "Replace:");
        model.m_visible = true;
        model.m_showPreview = false;
        model.m_options.push_back(MenuOption{ .m_label = "All", .m_toggleable = true, .m_checked = true });

        renderMenuSurface(model, vb, 80U, 24U);
    }
}