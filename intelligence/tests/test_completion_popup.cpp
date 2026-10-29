#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <string_view>

#include "document/appearance.h"
#include "document/buffer.h"
#include "intelligence/completion_popup.h"

namespace
{
    rogue::CompletionResult makeResult(
        const size_t replaceStart,
        const size_t replaceEnd,
        std::string prefix,
        std::vector<std::string> names)
    {
        rogue::CompletionResult res;
        res.m_trigger = rogue::CompletionTrigger::MemberDot;
        res.m_replaceStart = replaceStart;
        res.m_replaceEnd = replaceEnd;
        res.m_prefix = std::move(prefix);

        for (const std::string& n : names)
        {
            rogue::CompletionItem item;
            item.m_label = n;
            item.m_insertText = n;
            item.m_detail = "void " + n + "()";
            item.m_kind = rogue::SymbolKind::MemberFunction;
            res.m_items.push_back(std::move(item));
        }
        return res;
    }
}

TEST(CompletionPopupTest, TriggerAndDismissPredicatesAllBranches)
{
    // Dot triggers, double-dot does not
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'.', "ws.", 3ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'.', "0..", 3ULL));

    // Arrow triggers only after '-'
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'>', "w->", 3ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'>', "a >", 3ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'>', ">", 1ULL));

    // Scope resolution triggers only after ':'
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U':', "std::", 5ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U':', "a:", 2ULL));

    // Identifier chars trigger, non-ASCII / punctuation do not
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'a', "a", 1ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'_', "_", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U' ', " ", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'é', "é", 1ULL));

    // Dismiss chars
    EXPECT_TRUE(rogue::isCompletionDismissChar(U' '));
    EXPECT_TRUE(rogue::isCompletionDismissChar(U';'));
    EXPECT_TRUE(rogue::isCompletionDismissChar(U'('));
    EXPECT_TRUE(rogue::isCompletionDismissChar(U'\n'));
    EXPECT_FALSE(rogue::isCompletionDismissChar(U'a'));
    EXPECT_FALSE(rogue::isCompletionDismissChar(U'.'));
}

TEST(CompletionPopupTest, FormatRowRenderTextAndGeometryBoundaries)
{
    rogue::CompletionItem item;
    item.m_label = "render";
    item.m_detail = "void render()";
    item.m_kind = rogue::SymbolKind::MemberFunction;

    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 0ULL), "");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 5ULL), " [Met");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 60ULL), " [Method] render  void render()");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, false, 60ULL), " [Method] render  void render()");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 60ULL).find('>'), std::string::npos);

    // Inactive / empty / zero width render empty text
    rogue::CompletionPopupState state;
    EXPECT_EQ(rogue::renderCompletionPopupText(state, 40ULL), "");

    rogue::openCompletionPopup(state, makeResult(0ULL, 0ULL, "", { "a", "b", "c" }));
    state.m_maxVisibleRows = 2ULL;
    EXPECT_EQ(rogue::renderCompletionPopupText(state, 0ULL), "");
    const std::string rendered{ rogue::renderCompletionPopupText(state, 40ULL) };
    EXPECT_EQ(rendered.find('>'), std::string::npos);
    EXPECT_NE(rendered.find(" [Method] a"), std::string::npos);
    EXPECT_NE(rendered.find(" [Method] b"), std::string::npos);
    EXPECT_EQ(rendered.find(" [Method] c"), std::string::npos);

    // Geometry: invalid zero cases
    const auto emptyRect{ rogue::computeCompletionPopupRect(5U, 5U, 0U, 0U, 80U, 24U, 0ULL, 40ULL) };
    EXPECT_EQ(emptyRect.m_width, 0U);
    EXPECT_EQ(emptyRect.m_height, 0U);

    const auto zeroLayout{ rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 0U, 0U, 5ULL, 40ULL) };
    EXPECT_EQ(zeroLayout.m_width, 0U);

    // Anchors top row on cursor row (y = 5) and grows downward when more space below
    const auto below{ rogue::computeCompletionPopupRect(10U, 5U, 0U, 0U, 80U, 24U, 4ULL, 30ULL, 8ULL) };
    EXPECT_EQ(below.m_x, 10U);
    EXPECT_EQ(below.m_y, 5U);
    EXPECT_EQ(below.m_width, 30U);
    EXPECT_EQ(below.m_height, 4U);
    EXPECT_FALSE(below.m_growUpward);

    // Anchors bottom row on cursor row (y = 22 - (5 - 1) = 18), grows upward, and places X left of cursor (75 - 1 - 40 = 34)
    const auto above{ rogue::computeCompletionPopupRect(75U, 22U, 0U, 0U, 80U, 24U, 5ULL, 40ULL, 8ULL) };
    EXPECT_EQ(above.m_y, 18U);
    EXPECT_EQ(above.m_height, 5U);
    EXPECT_EQ(above.m_x, 34U);
    EXPECT_TRUE(above.m_growUpward);

    // Styled buffer reverses row order when m_growUpward is true so closest match sits on bottom (cursor) row, without '>'
    state.m_growUpward = true;
    rogue::Buffer popupBuf{};
    rogue::renderCompletionPopupBuffer(state, 30ULL, 2ULL, popupBuf);
    const std::string bufStr{ popupBuf.m_data.toString() };
    EXPECT_EQ(bufStr.find('>'), std::string::npos);
    EXPECT_EQ(popupBuf.getBackground(0U), rogue::ACCENT_GREY); // Top row = unselected ("b")
    const size_t newlinePos{ bufStr.find('\n') };
    ASSERT_NE(newlinePos, std::string::npos);
    EXPECT_EQ(popupBuf.getBackground(static_cast<uint32_t>(newlinePos + 1ULL)), rogue::PREVIEW_HIGHLIGHT_BACKGROUND); // Bottom row = selected ("a")
    EXPECT_NE(bufStr.substr(0ULL, newlinePos).find(" [Method] b"), std::string::npos);
    EXPECT_NE(bufStr.substr(newlinePos + 1ULL).find(" [Method] a"), std::string::npos);

    // Single-row terminal fallback
    const auto tiny{ rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 10U, 1U, 3ULL, 40ULL, 0ULL) };
    EXPECT_EQ(tiny.m_width, 10U);
    EXPECT_EQ(tiny.m_height, 1U);
    EXPECT_EQ(tiny.m_y, 0U);
}

TEST(CompletionPopupTest, SelectionWrappingScrollingCursorCoordsAndAtomicApply)
{
    rogue::CompletionPopupState state;
    EXPECT_EQ(rogue::selectedCompletionItem(state), nullptr);
    EXPECT_FALSE(rogue::moveCompletionSelection(state, 1));

    // Opening with empty result stays dismissed
    rogue::openCompletionPopup(state, rogue::CompletionResult{});
    EXPECT_FALSE(state.m_active);

    // Wrapping & scrolling
    state.m_maxVisibleRows = 2ULL;
    rogue::openCompletionPopup(state, makeResult(3ULL, 6ULL, "ren", { "render", "reset", "resize" }));
    EXPECT_TRUE(state.m_active);
    EXPECT_EQ(rogue::selectedCompletionItem(state)->m_label, "render");
    EXPECT_FALSE(rogue::moveCompletionSelection(state, 0));

    EXPECT_TRUE(rogue::moveCompletionSelection(state, -1)); // wraps to last ("resize")
    EXPECT_EQ(state.m_selectedIndex, 2ULL);
    EXPECT_EQ(state.m_scrollOffset, 1ULL);

    EXPECT_TRUE(rogue::moveCompletionSelection(state, 1)); // wraps back to 0 ("render")
    EXPECT_EQ(state.m_selectedIndex, 0ULL);
    EXPECT_EQ(state.m_scrollOffset, 0ULL);

    // computeCursorLineAndColumn: min, mid, max
    rogue::Buffer buf;
    buf.m_data.insert("ws.ren\nline2");
    uint32_t line{ 99U };
    uint32_t col{ 99U };
    rogue::computeCursorLineAndColumn(buf, 0ULL, line, col);
    EXPECT_EQ(line, 0U);
    EXPECT_EQ(col, 0U);

    rogue::computeCursorLineAndColumn(buf, std::numeric_limits<size_t>::max(), line, col);
    EXPECT_EQ(line, 1U);
    EXPECT_EQ(col, 5U);

    // applyCompletionToBuffer replaces only [replaceStart, replaceEnd)
    size_t cursor{ 6ULL };
    ASSERT_TRUE(rogue::applyCompletionToBuffer(buf, cursor, state));
    EXPECT_EQ(buf.m_data.toString(), "ws.render\nline2");
    EXPECT_EQ(cursor, 9ULL);

    // Invalid state (dismissed or inverted range) returns false safely
    rogue::dismissCompletionPopup(state);
    EXPECT_FALSE(rogue::applyCompletionToBuffer(buf, cursor, state));

    rogue::openCompletionPopup(state, makeResult(10ULL, 5ULL, "", { "bad" }));
    EXPECT_FALSE(rogue::applyCompletionToBuffer(buf, cursor, state));
}
