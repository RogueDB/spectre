#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "document/buffer.h"
#include "view/menu_model.h"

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
    }

    // =========================================================================
    // 1. Free Helpers: countMenuPreviewLines & UTF-8 Codepoint Helpers
    // =========================================================================

    TEST(MenuModelHelpersTest, CountMenuPreviewLinesAndUtf8Helpers)
    {
        // countMenuPreviewLines: empty, single line, trailing newline, multi-line
        const Buffer emptyBuf{ makeBuffer("") };
        EXPECT_LE(countMenuPreviewLines(emptyBuf), 1U);

        const Buffer singleLine{ makeBuffer("hello") };
        EXPECT_EQ(countMenuPreviewLines(singleLine), 1U);

        const Buffer threeLines{ makeBuffer("a\nb\nc") };
        EXPECT_EQ(countMenuPreviewLines(threeLines), 3U);

        const Buffer trailingNl{ makeBuffer("a\nb\n") };
        EXPECT_GE(countMenuPreviewLines(trailingNl), 2U);

        // appendCodepointUtf8: 1-byte ASCII, 2-byte, 3-byte, 4-byte, invalid/out-of-range
        std::string s{};
        EXPECT_TRUE(appendCodepointUtf8(s, U'A'));               // 1 byte: 0x41
        EXPECT_TRUE(appendCodepointUtf8(s, U'\u00E9'));          // 2 bytes: C3 A9
        EXPECT_TRUE(appendCodepointUtf8(s, U'\u2713'));          // 3 bytes: E2 9C 93

        EXPECT_TRUE(appendCodepointUtf8(s, U'\U0001F600'));      // 4 bytes: F0 9F 98 80
        EXPECT_EQ(s.size(), 10ULL);

        // Surrogate & > U+10FFFF rejected
        EXPECT_FALSE(appendCodepointUtf8(s, static_cast<char32_t>(0xD800U)));
        EXPECT_FALSE(appendCodepointUtf8(s, static_cast<char32_t>(0xDFFFU)));
        EXPECT_FALSE(appendCodepointUtf8(s, static_cast<char32_t>(0x110000U)));
        EXPECT_EQ(s.size(), 10ULL);

        // popLastCodepointUtf8: pops 4-byte, 3-byte, 2-byte, 1-byte, then false on empty
        EXPECT_TRUE(popLastCodepointUtf8(s));
        EXPECT_EQ(s.size(), 6ULL);
        EXPECT_TRUE(popLastCodepointUtf8(s));
        EXPECT_EQ(s.size(), 3ULL);

        EXPECT_TRUE(popLastCodepointUtf8(s));
        EXPECT_EQ(s.size(), 1ULL);
        EXPECT_TRUE(popLastCodepointUtf8(s));
        EXPECT_TRUE(s.empty());

        EXPECT_FALSE(popLastCodepointUtf8(s));

        // Malformed stray continuation bytes do not underflow
        std::string stray{ "\x80\x80" };
        EXPECT_TRUE(popLastCodepointUtf8(stray));
        EXPECT_TRUE(stray.empty());
    }

    // =========================================================================
    // 2. Selection, Clamping, Scrolling & Reset
    // =========================================================================

    TEST(MenuModelTest, SelectionClampingMovementScrollingAndReset)
    {
        MenuModel model{};

        // Empty options: safe no-ops
        EXPECT_EQ(model.selectedOption(), nullptr);
        model.m_selectedIndex = 5ULL;
        model.m_scrollOffset = 3ULL;
        model.clampSelection();

        EXPECT_EQ(model.m_selectedIndex, 0ULL);
        EXPECT_EQ(model.m_scrollOffset, 0ULL);

        model.moveSelectionBy(1);
        model.moveSelectionBy(-1);
        model.syncScrollToSelection(0ULL);
        model.syncScrollToSelection(10ULL);

        EXPECT_EQ(model.selectedOption(), nullptr);

        // Populate 5 options
        for(size_t i{ 0ULL }; i < 5ULL; ++i)
        {
            model.m_options.push_back(MenuOption{ .m_label = "opt_" + std::to_string(i), .m_targetLine = i + 1ULL });
        }

        // Clamp out-of-range index
        model.m_selectedIndex = 99ULL;
        model.clampSelection();
        EXPECT_EQ(model.m_selectedIndex, 4ULL);
        ASSERT_NE(model.selectedOption(), nullptr);

        EXPECT_EQ(model.selectedOption()->m_label, "opt_4");

        // moveSelectionBy: zero, negative, underflow, overflow, large int64 deltas
        model.moveSelectionBy(0);
        EXPECT_EQ(model.m_selectedIndex, 4ULL);

        model.moveSelectionBy(-2);
        EXPECT_EQ(model.m_selectedIndex, 2ULL);

        model.moveSelectionBy(std::numeric_limits<int64_t>::min());
        EXPECT_EQ(model.m_selectedIndex, 0ULL);

        model.moveSelectionBy(std::numeric_limits<int64_t>::max());
        EXPECT_EQ(model.m_selectedIndex, 4ULL);

        // syncScrollToSelection with 0 visibleRows and small window (visibleRows = 2)
        model.syncScrollToSelection(0ULL);
        model.syncScrollToSelection(2ULL);
        EXPECT_EQ(model.m_scrollOffset, 3ULL); // shows indices 3, 4

        model.m_selectedIndex = 1ULL;
        model.syncScrollToSelection(2ULL);
        EXPECT_EQ(model.m_scrollOffset, 1ULL);

        // reset clears all transient state
        model.m_visible = true;
        model.m_title = "Find";
        model.m_query = "abc";
        model.m_focusInPreview = true;

        model.m_previewScrollOffset = 10U;
        model.m_previewHorizontalOffset = 5U;
        model.reset();

        EXPECT_FALSE(model.m_visible);
        EXPECT_TRUE(model.m_options.empty());
        EXPECT_TRUE(model.m_query.empty());
        EXPECT_EQ(model.m_selectedIndex, 0ULL);

        EXPECT_EQ(model.m_scrollOffset, 0ULL);
        EXPECT_FALSE(model.m_focusInPreview);
        EXPECT_EQ(model.m_previewScrollOffset, 0U);
        EXPECT_EQ(model.m_previewHorizontalOffset, 0U);
    }

    // =========================================================================
    // 3. Preview Focus & Vertical / Horizontal Scrolling
    // =========================================================================

    TEST(MenuModelTest, PreviewFocusAndScrolling)
    {
        MenuModel model{};

        // Without preview buffer or with m_showPreview == false -> cannot focus
        EXPECT_FALSE(model.canFocusPreview());

        std::string text{};
        for(int i{ 0 }; i < 40; ++i)
        {
            text += "preview_line_" + std::to_string(i) + "\n";
        }

        const Buffer previewBuf{ makeBuffer(text) };

        model.m_previewBuffer = &previewBuf;
        model.m_showPreview = false;
        EXPECT_FALSE(model.canFocusPreview());

        model.m_showPreview = true;
        EXPECT_TRUE(model.canFocusPreview());

        // Auto preview scroll follows selected option's target line
        model.m_options.push_back(MenuOption{ .m_label = "hit", .m_targetLine = 25ULL });
        model.m_selectedIndex = 0ULL;
        model.m_previewScrollManual = false;
        model.syncAutoPreviewScroll(10ULL);

        EXPECT_GT(model.m_previewScrollOffset, 0U);

        // Manual vertical scroll overrides auto-scroll and clamps at 0 and max
        model.scrollPreviewVertical(5, 10U);
        EXPECT_TRUE(model.m_previewScrollManual);
        const uint32_t scrolledDown{ model.m_previewScrollOffset };

        model.scrollPreviewVertical(std::numeric_limits<int32_t>::min(), 10U);
        EXPECT_EQ(model.m_previewScrollOffset, 0U);

        model.scrollPreviewVertical(10000, 10U);
        EXPECT_GE(model.m_previewScrollOffset, scrolledDown);

        // Horizontal scroll clamps at 0 on negative delta and increments on positive
        model.scrollPreviewHorizontal(-10);
        EXPECT_EQ(model.m_previewHorizontalOffset, 0U);
        model.scrollPreviewHorizontal(8);
        EXPECT_EQ(model.m_previewHorizontalOffset, 8U);

        model.scrollPreviewHorizontal(-3);
        EXPECT_EQ(model.m_previewHorizontalOffset, 5U);

        // resetPreviewScroll clears offsets and manual flag
        model.resetPreviewScroll();
        EXPECT_EQ(model.m_previewScrollOffset, 0U);
        EXPECT_EQ(model.m_previewHorizontalOffset, 0U);
        EXPECT_FALSE(model.m_previewScrollManual);
    }

    // =========================================================================
    // 4. Dual-Input Replace Fields & Toggle Replace Selection
    // =========================================================================

    TEST(MenuModelTest, DualInputEditingAndToggleReplaceSelection)
    {
        MenuModel model{};

        // Single-input mode: sourceValue/targetValue empty, append/backspace mutate m_query
        EXPECT_TRUE(model.sourceValue().empty());
        EXPECT_TRUE(model.targetValue().empty());
        EXPECT_TRUE(model.appendInputChar(U'x'));
        EXPECT_TRUE(model.appendInputChar(U'y'));

        EXPECT_EQ(model.m_query, "xy");
        EXPECT_TRUE(model.backspaceInputChar());
        EXPECT_EQ(model.m_query, "x");

        // Configure dual input
        model.configureDualInput("Find:", "Replace:");
        ASSERT_EQ(model.m_inputs.size(), 2ULL);
        EXPECT_EQ(model.m_inputs[0].m_label, "Find:");
        EXPECT_EQ(model.m_inputs[1].m_label, "Replace:");

        EXPECT_EQ(model.m_activeInputIndex, 0ULL);

        // Type into source field (index 0)
        EXPECT_TRUE(model.appendInputChar(U'f'));
        EXPECT_TRUE(model.appendInputChar(U'o'));
        EXPECT_TRUE(model.appendInputChar(U'o'));
        EXPECT_EQ(model.sourceValue(), "foo");

        EXPECT_EQ(model.m_query, "foo");

        // Switch to target field (index 1) and sync
        model.m_activeInputIndex = 1ULL;
        model.syncQueryFromActiveInput();
        EXPECT_TRUE(model.m_query.empty());

        EXPECT_TRUE(model.appendInputChar(U'b'));
        EXPECT_TRUE(model.appendInputChar(U'a'));
        EXPECT_TRUE(model.appendInputChar(U'r'));
        EXPECT_EQ(model.targetValue(), "bar");

        EXPECT_EQ(model.m_query, "bar");

        EXPECT_TRUE(model.backspaceInputChar());
        EXPECT_EQ(model.targetValue(), "ba");
        EXPECT_EQ(model.m_query, "ba");

        // Toggle replace selection: empty options -> false
        EXPECT_FALSE(model.toggleReplaceSelection());

        // Populate toggleable replace options (e.g. "All" toggle + individual items)
        model.m_replaceMatches.push_back(ReplaceMatchItem{ .m_label = "m0", .m_enabled = true });
        model.m_replaceMatches.push_back(ReplaceMatchItem{ .m_label = "m1", .m_enabled = true });

        model.m_options.push_back(MenuOption{ .m_label = "All", .m_toggleable = true, .m_checked = true });
        model.m_options.push_back(MenuOption{ .m_label = "m0", .m_toggleable = true, .m_checked = true });
        model.m_options.push_back(MenuOption{ .m_label = "m1", .m_toggleable = true, .m_checked = true });

		// Toggle individual item (index 1 -> m_replaceMatches[0])
      model.m_selectedIndex = 1ULL;
      EXPECT_TRUE(model.toggleReplaceSelection());
      EXPECT_FALSE(model.m_replaceMatches[0].m_enabled);
      EXPECT_FALSE(model.m_allChecked);

      // Toggle "All" row (index 0 -> flips m_allChecked to true for all items)
      model.m_selectedIndex = 0ULL;
      EXPECT_TRUE(model.toggleReplaceSelection());
      EXPECT_TRUE(model.m_allChecked);
      EXPECT_TRUE(model.m_replaceMatches[0].m_enabled);

      EXPECT_TRUE(model.m_replaceMatches[1].m_enabled);
    }
}