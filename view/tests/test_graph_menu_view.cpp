#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "document/appearance.h"
#include "document/buffer.h"
#include "protocol/types.h"
#include "view/graph_menu_model.h"
#include "view/graph_menu_view.h"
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
            return vb;
        }

        [[nodiscard]] AsyncGraphRow makeGraphRow(
            const uint64_t nodeId,
            const std::string_view summary,
            const bool isCurrent = false,
            const bool isRoot = false,
            const bool selected = false,
            const std::string_view graphRail = "* ",
            const std::string_view connectorRail = "")
        {
            AsyncGraphRow row{};
            row.m_nodeId = nodeId;
            row.m_fileKey = "src/main.cpp";
            row.m_revisionId = "rev" + std::to_string(nodeId);

            row.m_graphRail = std::string{ graphRail };
            row.m_connectorRail = std::string{ connectorRail };
            row.m_summary = std::string{ summary };
            row.m_isCurrent = isCurrent;

            row.m_isRoot = isRoot;
            row.m_selected = selected;
            return row;
        }
    }

    // =========================================================================
    // 1. Leaf Helpers: blitGraphUtf8Span, classifyGraphPreviewLine & Backgrounds
    // =========================================================================

    TEST(GraphMenuViewHelpersTest, BlitGraphUtf8SpanBoundsUnicodeAndRails)
    {
        constexpr uint32_t kCols{ 20U };
        constexpr uint32_t kRows{ 6U };
        ViewBuffer vb{ makeViewBuffer(kCols, kRows) };

        // Out-of-bounds row, startCol >= colLimit, empty text, and 0x0 buffer
        EXPECT_EQ(blitGraphUtf8Span(vb, kCols, kRows, kRows, 0U, "abc", FOREGROUND, BACKGROUND, false, kCols), 0U);
        EXPECT_EQ(blitGraphUtf8Span(vb, kCols, kRows, 0U, 10U, "abc", FOREGROUND, BACKGROUND, false, 10U), 10U);
        EXPECT_EQ(blitGraphUtf8Span(vb, kCols, kRows, 0U, 2U, "", FOREGROUND, BACKGROUND, false, kCols), 2U);

        ViewBuffer emptyVb{};
        EXPECT_EQ(blitGraphUtf8Span(emptyVb, 0U, 0U, 0U, 0U, "abc", FOREGROUND, BACKGROUND, false, 10U), 0U);

        // Normal ASCII + bold + clipping at colLimit
        const uint32_t endCol{
            blitGraphUtf8Span(vb, kCols, kRows, 1U, 2U, "HelloWorld", FOREGROUND, BACKGROUND, true, 7U)
        };
        EXPECT_EQ(endCol, 7U);

        EXPECT_EQ(vb.m_codepoints[1U * kCols + 2U], U'H');
        EXPECT_EQ(vb.m_codepoints[1U * kCols + 6U], U'o');

        // Multi-byte UTF-8 + Unicode rail styling (root & cursor variants)
        const uint32_t railEnd{
            blitGraphUtf8Span(
                vb,
                kCols,
                kRows,
                2U,
                0U,
                "\xE2\x94\x82\xE2\x97\x8F rev",
                FOREGROUND,
                BACKGROUND,
                false,
                kCols,
                true,
                true,
                true)
        };
        EXPECT_GT(railEnd, 0U);

        EXPECT_LE(railEnd, kCols);

        // Malformed UTF-8 sequence must not hang or crash
        const uint32_t badEnd{
            blitGraphUtf8Span(vb, kCols, kRows, 3U, 0U, "\xFF\xFE\xC3", FOREGROUND, BACKGROUND, false, kCols)
        };
        EXPECT_LE(badEnd, kCols);
    }

    TEST(GraphMenuViewHelpersTest, ClassifyGraphPreviewLineAndBackgrounds)
    {
        constexpr std::string_view kDiffText{
            "  context\n"
            "+ added line\n"
            "- removed line\n" };

        const Buffer diffBuf{ makeBuffer(kDiffText) };
        const size_t addOffset{ kDiffText.find("+ ") };
        const size_t delOffset{ kDiffText.find("- ") };
        ASSERT_NE(addOffset, std::string_view::npos);

        ASSERT_NE(delOffset, std::string_view::npos);

        // Diff mode classifications
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, 0ULL, 1ULL, 0ULL, true), GraphPreviewLineKind::Normal);
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, addOffset, 2ULL, 0ULL, true), GraphPreviewLineKind::DiffAdd);
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, delOffset, 3ULL, 0ULL, true), GraphPreviewLineKind::DiffDel);

        // Out-of-bounds lineStart returns Normal
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, 999ULL, 10ULL, 10ULL, true), GraphPreviewLineKind::Normal);

        // Snapshot mode (showDiffPreview == false): FocusLine when lineNum == focusLine
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, addOffset, 2ULL, 2ULL, false), GraphPreviewLineKind::FocusLine);
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, addOffset, 2ULL, 3ULL, false), GraphPreviewLineKind::Normal);
        EXPECT_EQ(classifyGraphPreviewLine(diffBuf, addOffset, 2ULL, 0ULL, false), GraphPreviewLineKind::Normal);

        // Background colors for all enum kinds
        const uint32_t bgNormal{ graphPreviewLineBackground(GraphPreviewLineKind::Normal) };
        const uint32_t bgAdd{ graphPreviewLineBackground(GraphPreviewLineKind::DiffAdd) };
        const uint32_t bgDel{ graphPreviewLineBackground(GraphPreviewLineKind::DiffDel) };
        const uint32_t bgFocus{ graphPreviewLineBackground(GraphPreviewLineKind::FocusLine) };

        EXPECT_NE(bgAdd, bgNormal);
        EXPECT_NE(bgDel, bgNormal);
        EXPECT_NE(bgFocus, bgNormal);
    }

    // =========================================================================
    // 2. Disjoint Section Painters
    // =========================================================================

    TEST(GraphMenuViewTest, SectionPaintersValidAndEdgeBounds)
    {
        constexpr uint32_t kCols{ 80U };
        constexpr uint32_t kRows{ 24U };
        ViewBuffer vb{ makeViewBuffer(kCols, kRows) };

        const Buffer previewBuf{ makeBuffer(" line 1\n" "+ added line 2\n" "- deleted line 3\n" " line 4\n") };

        GraphMenuModel model{};
        model.m_visible = true;
        model.m_title = "History Graph";
        model.m_fileKey = "src/main.cpp";

        model.m_fileFilterQuery = "main";
        model.m_showFilterCaret = true;
        model.m_statusMessage = "Ready";
        model.m_showDiffPreview = true;

        model.m_previewBuffer = &previewBuf;
        model.m_focusLine = 2ULL;
        model.m_hasAnchorA = true;
        model.m_anchorA = 1ULL;

        model.m_hasAnchorB = true;
        model.m_anchorB = 2ULL;

        model.m_rows.push_back(makeGraphRow(2ULL, "Latest edit", true, false, true, "\xE2\x97\x8F ", "\xE2\x94\x82"));
        model.m_rows.push_back(makeGraphRow(1ULL, "Initial root", false, true, false, "\xE2\x97\x8B ", ""));
        model.m_cursor = 0ULL;

        const MenuRect rect{ 2U, 2U, 76U, 20U };
        const uint32_t sepCol{ 38U };

        // Backdrop & dividers (valid + zero-sized rect)
        paintGraphBackdropAndDividers(model, vb, kCols, kRows, rect, sepCol);
        paintGraphBackdropAndDividers(model, vb, kCols, kRows, MenuRect{ 0U, 0U, 0U, 0U }, 0U);

        // Header & legend (with filter caret, anchors, and narrow limits)
        paintGraphHeaderAndLegend(model, vb, kCols, kRows, rect, sepCol, rect.m_x + rect.m_width);
        paintGraphHeaderAndLegend(model, vb, kCols, kRows, rect, rect.m_x, rect.m_x);

        // DAG pane (populated, maxVisible == 0, and empty rows)
        paintGraphDagPane(model, vb, kCols, kRows, rect.m_x + 1U, rect.m_y + 3U, 34U, sepCol, 12ULL);
        paintGraphDagPane(model, vb, kCols, kRows, rect.m_x + 1U, rect.m_y + 3U, 34U, sepCol, 0ULL);

        GraphMenuModel emptyModel{};
        paintGraphDagPane(emptyModel, vb, kCols, kRows, rect.m_x + 1U, rect.m_y + 3U, 34U, sepCol, 12ULL);

        // Preview pane: diff mode, snapshot mode, scrolled, focused, null buffer, maxVisible == 0
        paintGraphPreviewPane(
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

        model.m_showDiffPreview = false;
        model.m_focusInPreview = true;
        model.m_previewScrollOffset = 1U;
        model.m_previewHorizontalOffset = 2U;

        paintGraphPreviewPane(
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
        paintGraphPreviewPane(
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
        paintGraphPreviewPane(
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

        // Status bar (populated + empty message)
        paintGraphStatusBar(model, vb, kCols, kRows, rect, rect.m_x + rect.m_width - 1U);
        model.m_statusMessage.clear();
        paintGraphStatusBar(model, vb, kCols, kRows, rect, rect.m_x + rect.m_width - 1U);
    }

    // =========================================================================
    // 3. Top-Level Entry Point: renderGraphMenuSurface
    // =========================================================================

    TEST(GraphMenuViewTest, RenderGraphMenuSurfaceAllBranches)
    {
        GraphMenuModel model{};
        ViewBuffer vb{ makeViewBuffer(80U, 24U) };

        // Invisible model is a no-op
        model.m_visible = false;
        renderGraphMenuSurface(model, vb, 80U, 24U);

        // Visible model on 0x0 and tiny screens must not crash
        model.m_visible = true;
        model.m_title = "History";
        model.m_rows.push_back(makeGraphRow(1ULL, "Root", true, true, false));

        ViewBuffer zeroVb{};
        renderGraphMenuSurface(model, zeroVb, 0U, 0U);

        ViewBuffer tinyVb{ makeViewBuffer(8U, 4U) };
        renderGraphMenuSurface(model, tinyVb, 8U, 4U);

        // Full render on 80x24 with diff preview
        const Buffer diffBuf{ makeBuffer(" ctx\n+ new line\n- old line\n") };
        model.m_previewBuffer = &diffBuf;
        model.m_showDiffPreview = true;
        renderGraphMenuSurface(model, vb, 80U, 24U);

        // Verify surface actually painted non-default content into the ViewBuffer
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
    }
}