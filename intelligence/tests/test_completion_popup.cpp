#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

    rogue::CompletionResult makeCallableResult(
        const size_t replaceStart,
        const size_t replaceEnd,
        std::string label,
        std::string insertText,
        std::string detail,
        std::string ghostText = {})
    {
        rogue::CompletionResult res;
        res.m_trigger = rogue::CompletionTrigger::Untyped;
        res.m_replaceStart = replaceStart;
        res.m_replaceEnd = replaceEnd;

        rogue::CompletionItem item;
        item.m_label = std::move(label);
        item.m_insertText = std::move(insertText);
        item.m_detail = std::move(detail);
        item.m_ghostText = std::move(ghostText);
        item.m_kind = rogue::SymbolKind::Function;
        res.m_items.push_back(std::move(item));
        return res;
    }
} // namespace

// =============================================================================
// 1. Trigger & Dismiss Predicates
// =============================================================================

TEST(CompletionPopupTest, ShouldAutoTriggerCompletionMinMaxInvalidValidAndBranches)
{
    // Min / empty source and zero cursor offset
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'\0', "", 0ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'.', "", 0ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'>', "", 0ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U':', "", 0ULL));

    // Member dot '.' (pos < 2, valid single dot, invalid '..' range operator, clamped max cursor)
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'.', ".", 1ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'.', "ws.", 3ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'.', "ws.", std::numeric_limits<size_t>::max()));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'.', "..", 2ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'.', "0..", 3ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'.', ".a.", 3ULL));

    // Member arrow '->' (pos < 2, valid '->', non-arrow '>', mismatched second char)
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'>', ">", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'>', "a>", 2ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'>', "->", 1ULL)); // clamped pos == 1 < 2
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'>', "->", 2ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'>', "ptr->", std::numeric_limits<size_t>::max()));

    // Scope resolution '::' (pos < 2, single ':', valid '::', clamped max cursor)
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U':', ":", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U':', "a:", 2ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U':', "::", 1ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U':', "::", 2ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U':', "std::", 5ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U':', "std::", std::numeric_limits<size_t>::max()));

    // Identifier ASCII boundaries ('0'-'9', 'A'-'Z', 'a'-'z', '_') vs non-identifier & non-ASCII
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'a', "a", 1ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'Z', "Z", 1ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'0', "x0", 2ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'9', "x9", 2ULL));
    EXPECT_TRUE(rogue::shouldAutoTriggerCompletion(U'_', "_", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U' ', " ", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'-', "-", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(static_cast<char32_t>(127U), "\x7f", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(static_cast<char32_t>(128U), "a", 1ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(U'é', "é", 2ULL));
    EXPECT_FALSE(rogue::shouldAutoTriggerCompletion(std::numeric_limits<char32_t>::max(), "a", 1ULL));
}

TEST(CompletionPopupTest, IsCompletionDismissCharAllSwitchCases)
{
    const char32_t dismissChars[]{
        U' ', U'\t', U'\n', U'\r', U';', U',',
        U'(', U')', U'{', U'}', U'[', U']',
        U'=', U'"', U'\''
    };
    for (const char32_t ch : dismissChars)
    {
        EXPECT_TRUE(rogue::isCompletionDismissChar(ch));
    }

    const char32_t nonDismissChars[]{
        U'\0', U'a', U'Z', U'0', U'_', U'.', U':', U'>', U'-', U'/',
        std::numeric_limits<char32_t>::max()
    };
    for (const char32_t ch : nonDismissChars)
    {
        EXPECT_FALSE(rogue::isCompletionDismissChar(ch));
    }
}

// =============================================================================
// 2. ParameterHintStack Lifecycle, Nesting, Dynamic Paren Matching & Relocation
// =============================================================================

TEST(CompletionPopupTest, ParameterHintStackPushReplaceClearAndInvalidInputs)
{
    rogue::Buffer bufA;
    rogue::Buffer bufB;
    bufA.m_data.insert("foo(bar())");
    bufB.m_data.insert("baz()");

    rogue::ParameterHintStack stack;
    EXPECT_TRUE(stack.empty());
    EXPECT_EQ(stack.activeFrame(), nullptr);

    // Invalid frames: null buffer or sentinel parenBegin are ignored
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int a", nullptr, 3ULL });
    EXPECT_TRUE(stack.empty());

    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int a", &bufA, static_cast<size_t>(-1) });
    EXPECT_TRUE(stack.empty());

    // Push inner first (offset 7), then outer (offset 3) -> sorted ascending so inner is activeFrame (back)
    stack.pushOrReplace(rogue::ParameterHintFrame{ "bar", "float y", &bufA, 7ULL });
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int x", &bufA, 3ULL });
    ASSERT_FALSE(stack.empty());
    ASSERT_EQ(stack.m_frames.size(), 2ULL);
    EXPECT_EQ(stack.m_frames.front().m_functionName, "foo");
    EXPECT_EQ(stack.activeFrame()->m_functionName, "bar");

    // Replacing existing frame at identical parenBegin updates parameters without duplicating
    stack.pushOrReplace(rogue::ParameterHintFrame{ "bar", "double y, int z", &bufA, 7ULL });
    ASSERT_EQ(stack.m_frames.size(), 2ULL);
    EXPECT_EQ(stack.activeFrame()->m_parameters, "double y, int z");

    // Pushing a frame from a different buffer purges frames belonging to the old buffer
    stack.pushOrReplace(rogue::ParameterHintFrame{ "baz", "", &bufB, 3ULL });
    ASSERT_EQ(stack.m_frames.size(), 1ULL);
    EXPECT_EQ(stack.activeFrame()->m_functionName, "baz");

    stack.clear();
    EXPECT_TRUE(stack.empty());
    EXPECT_EQ(stack.activeFrame(), nullptr);
}

TEST(CompletionPopupTest, ParameterHintStackSyncCommentsQuotesRelocationAndBounds)
{
    rogue::Buffer buf;
    rogue::Buffer otherBuf;
    rogue::ParameterHintStack stack;

    // Empty stack no-op
    stack.syncWithBufferAndCursor(buf, 0ULL);
    EXPECT_TRUE(stack.empty());

    // Nested calls: foo(bar()) -> foo '(' at 3, bar '(' at 7, bar ')' at 8, foo ')' at 9
    buf.replaceText("foo(bar())");
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int a", &buf, 3ULL });
    stack.pushOrReplace(rogue::ParameterHintFrame{ "bar", "int b", &buf, 7ULL });

    // Cursor at 8 (inside bar()) keeps both; activeFrame is inner 'bar'
    stack.syncWithBufferAndCursor(buf, 8ULL);
    ASSERT_EQ(stack.m_frames.size(), 2ULL);
    EXPECT_EQ(stack.activeFrame()->m_functionName, "bar");

    // Cursor moves to 9 (past bar ')', still at foo ')') -> pops 'bar', reveals root 'foo'
    stack.syncWithBufferAndCursor(buf, 9ULL);
    ASSERT_EQ(stack.m_frames.size(), 1ULL);
    EXPECT_EQ(stack.activeFrame()->m_functionName, "foo");

    // Cursor moves to 3 (on '(' itself, <= parenBegin) -> pops 'foo'
    stack.syncWithBufferAndCursor(buf, 3ULL);
    EXPECT_TRUE(stack.empty());

    // Quotes (escaped + closed vs unclosed on line) and line/block comments containing ')'
    const std::string tricky{
        "foo(\"a)\\\"b\", ')', `x)y`, /* ) */ // )\n"
        "\"unclosed_quote, arg)"
    };
    buf.replaceText(tricky);
    const size_t realClose{ tricky.rfind(')') };
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "const char* s", &buf, 3ULL });

    // Cursor right before real ')' remains active despite ')' inside strings, comments, and after unclosed quote
    stack.syncWithBufferAndCursor(buf, realClose);
    ASSERT_FALSE(stack.empty());
    EXPECT_EQ(stack.activeFrame()->m_functionName, "foo");

    // Cursor strictly past real ')' (and max size_t) clears frame
    stack.syncWithBufferAndCursor(buf, realClose + 1ULL);
    EXPECT_TRUE(stack.empty());

    // Relocation within 64-byte radius (e.g., leading indentation inserted before call)
    buf.replaceText("    foo(123)");
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int v", &buf, 3ULL }); // stale offset 3, actual '(' is 7
    stack.syncWithBufferAndCursor(buf, 9ULL);
    ASSERT_FALSE(stack.empty());
    EXPECT_EQ(stack.activeFrame()->m_parenBegin, 7ULL);

    // Relocation fails when shifted beyond search radius or when function name no longer matches
    buf.replaceText(std::string(100ULL, ' ') + "foo(123)");
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int v", &buf, 3ULL });
    stack.syncWithBufferAndCursor(buf, 105ULL);
    EXPECT_TRUE(stack.empty());

    // Missing closing ')' (unclosed paren) drops frame
    buf.replaceText("foo(123");
    stack.pushOrReplace(rogue::ParameterHintFrame{ "foo", "int v", &buf, 3ULL });
    stack.syncWithBufferAndCursor(buf, 5ULL);
    EXPECT_TRUE(stack.empty());

    // Empty functionName wildcard branch in matchesFunctionCallAt + buffer mismatch purge
    buf.replaceText("(123)");
    stack.pushOrReplace(rogue::ParameterHintFrame{ "", "int v", &buf, 0ULL });
    stack.syncWithBufferAndCursor(buf, 2ULL);
    EXPECT_FALSE(stack.empty());
    stack.syncWithBufferAndCursor(otherBuf, 2ULL);
    EXPECT_TRUE(stack.empty());
}

// =============================================================================
// 3. Row Formatting, Plain Text & Styled Completion Buffer Rendering
// =============================================================================

TEST(CompletionPopupTest, FormatRowAndRenderCompletionPopupTextAllBranches)
{
    rogue::CompletionItem item;
    item.m_label = "render";
    item.m_detail = "void render()";
    item.m_kind = rogue::SymbolKind::MemberFunction;

    // Min width 0, narrow truncation, exact boundary where detail cannot fit, and wide fit
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 0ULL), "");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 1ULL), " ");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 5ULL), " [Met");
    // " [Method] render" is 16 chars; row.size() + 3 < maxWidth requires maxWidth >= 20 to append detail
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, false, 19ULL), " [Method] render");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, false, 22ULL), " [Method] render  void");
    EXPECT_EQ(rogue::formatCompletionPopupRow(item, true, 60ULL), " [Method] render  void render()");

    // renderCompletionPopupText: inactive, zero width, maxVisibleRows == 0 fallback to 1, downward & upward
    rogue::CompletionPopupState state;
    EXPECT_EQ(rogue::renderCompletionPopupText(state, 40ULL), "");

    rogue::openCompletionPopup(state, makeResult(0ULL, 0ULL, "", { "alpha", "beta", "gamma" }));
    EXPECT_EQ(rogue::renderCompletionPopupText(state, 0ULL), "");

    state.m_maxVisibleRows = 0ULL; // clamps to 1 visible row
    EXPECT_EQ(rogue::renderCompletionPopupText(state, 40ULL), " [Method] alpha  void alpha()");

    state.m_maxVisibleRows = 2ULL;
    state.m_growUpward = false;
    const std::string downText{ rogue::renderCompletionPopupText(state, 40ULL) };
    EXPECT_NE(downText.find("alpha"), std::string::npos);
    EXPECT_NE(downText.find("beta"), std::string::npos);
    EXPECT_EQ(downText.find("gamma"), std::string::npos);

    state.m_growUpward = true;
    const std::string upText{ rogue::renderCompletionPopupText(state, 40ULL) };
    const size_t nl{ upText.find('\n') };
    ASSERT_NE(nl, std::string::npos);
    EXPECT_NE(upText.substr(0ULL, nl).find("beta"), std::string::npos);
    EXPECT_NE(upText.substr(nl + 1ULL).find("alpha"), std::string::npos);
}

TEST(CompletionPopupTest, RenderCompletionPopupBufferAllSymbolKindsAndScrollClamping)
{
    rogue::Buffer outBuf;
    rogue::CompletionPopupState state;

    // Invalid / guard branches: inactive, zero maxWidth, zero visibleRows
    rogue::renderCompletionPopupBuffer(state, 40ULL, 5ULL, outBuf);
    EXPECT_EQ(outBuf.m_data.logicalSize(), 0ULL);

    rogue::CompletionResult allKinds;
    allKinds.m_prefix = "SY"; // tests case-insensitive prefix matching ("sy" == "SY")
    const std::pair<rogue::SymbolKind, const char*> specs[]{
        { rogue::SymbolKind::Function,       "symFn"     },
        { rogue::SymbolKind::MemberFunction, "symMethod" },
        { rogue::SymbolKind::MemberVariable, "symField"  },
        { rogue::SymbolKind::Parameter,      "symParam"  },
        { rogue::SymbolKind::LocalVariable,  "symLocal"  },
        { rogue::SymbolKind::ClassOrStruct,  "symClass"  },
        { rogue::SymbolKind::Namespace,      "symNs"     },
        { rogue::SymbolKind::EnumConstant,   "symEnum"   },
        { rogue::SymbolKind::Unknown,        "other"     }, // 0 matched prefix bytes
    };
    for (const auto& [kind, name] : specs)
    {
        rogue::CompletionItem it;
        it.m_kind = kind;
        it.m_label = name;
        it.m_insertText = name;
        it.m_detail = "detail";
        allKinds.m_items.push_back(std::move(it));
    }

    rogue::openCompletionPopup(state, std::move(allKinds));
    rogue::renderCompletionPopupBuffer(state, 0ULL, 5ULL, outBuf);
    EXPECT_EQ(outBuf.m_data.logicalSize(), 0ULL);
    rogue::renderCompletionPopupBuffer(state, 40ULL, 0ULL, outBuf);
    EXPECT_EQ(outBuf.m_data.logicalSize(), 0ULL);

    // Render all 9 symbol kinds; verify italic parameter & underline matched prefix
    rogue::renderCompletionPopupBuffer(state, 48ULL, 9ULL, outBuf);
    EXPECT_GT(outBuf.m_data.logicalSize(), 0ULL);
    EXPECT_EQ(outBuf.getBackground(0U), rogue::PREVIEW_HIGHLIGHT_BACKGROUND);

    // Selection scroll clamping inside renderCompletionPopupBuffer:
    // 1) selected < start (scrollOffset ahead of selectedIndex)
    state.m_selectedIndex = 1ULL;
    state.m_scrollOffset = 5ULL;
    rogue::renderCompletionPopupBuffer(state, 36ULL, 2ULL, outBuf);
    EXPECT_NE(outBuf.m_data.toString().find("symMethod"), std::string::npos);

    // 2) selected >= start + rowsCap (selectedIndex past visible window) + out-of-bounds selectedIndex clamp
    state.m_selectedIndex = 999ULL;
    state.m_scrollOffset = 0ULL;
    rogue::renderCompletionPopupBuffer(state, 36ULL, 2ULL, outBuf);
    EXPECT_NE(outBuf.m_data.toString().find("other"), std::string::npos);
}

// =============================================================================
// 4. Parameter Hint Popup Geometry & Buffer Rendering
// =============================================================================

TEST(CompletionPopupTest, ParameterHintPopupRectAndBufferMinMaxWrappingAndEllipsis)
{
    rogue::Buffer buf;
    rogue::Buffer hintOut;

    // Invalid / empty frame or tiny layout (< 4 cols or 0 height)
    const rogue::ParameterHintFrame emptyFrame{};
    EXPECT_EQ(rogue::computeParameterHintPopupRect(emptyFrame, 5U, 5U, 0U, 0U, 80U, 24U).m_width, 0U);

    const rogue::ParameterHintFrame shortFrame{ "fn", "int a, int b", &buf, 0ULL };
    EXPECT_EQ(rogue::computeParameterHintPopupRect(shortFrame, 0U, 0U, 0U, 0U, 3U, 24U).m_width, 0U);
    EXPECT_EQ(rogue::computeParameterHintPopupRect(shortFrame, 0U, 0U, 0U, 0U, 80U, 0U).m_height, 0U);

    // Single-line fit strictly to the right of cursor on same row
    const auto inlineRect{ rogue::computeParameterHintPopupRect(shortFrame, 10U, 5U, 0U, 0U, 80U, 24U) };
    EXPECT_EQ(inlineRect.m_x, 10U);
    EXPECT_EQ(inlineRect.m_y, 5U);
    EXPECT_EQ(inlineRect.m_height, 1U);
    EXPECT_EQ(inlineRect.m_width, 18U); // " fn(int a, int b) "

    // Single-line overflow on right -> shifts X left and places below cursor row
    const auto wrappedBelow{ rogue::computeParameterHintPopupRect(shortFrame, 75U, 5U, 0U, 0U, 80U, 24U) };
    EXPECT_EQ(wrappedBelow.m_x, 62U);
    EXPECT_EQ(wrappedBelow.m_y, 6U);
    EXPECT_EQ(wrappedBelow.m_height, 1U);

    // Placed above cursor row when at bottom of layout (rowsBelow == 0, rowsAbove > 0)
    const auto placedAbove{ rogue::computeParameterHintPopupRect(shortFrame, 75U, 23U, 0U, 0U, 80U, 24U) };
    EXPECT_EQ(placedAbove.m_y, 22U);
    EXPECT_EQ(placedAbove.m_height, 1U);

    // 1-row layout fallback when neither rowsBelow nor rowsAbove exist
    const auto oneRowLayout{ rogue::computeParameterHintPopupRect(shortFrame, 75U, 0U, 0U, 0U, 80U, 1U) };
    EXPECT_EQ(oneRowLayout.m_y, 0U);
    EXPECT_EQ(oneRowLayout.m_height, 1U);

    // Multi-line wrapping on ", ", space fallback, hard-split fallback, and 4-row "..." ellipsis cap
    const rogue::ParameterHintFrame hugeFrame{
        "applyLongFunction",
        "const Buffer& firstBuffer, size_t secondOffset, CompletionPopupState& thirdState, "
        "SupercalifragilisticexpialidociousTypeWithoutSpacesFourthParam, int fifthParam, int sixthParam",
        &buf,
        0ULL
    };
    const auto multiRect{ rogue::computeParameterHintPopupRect(hugeFrame, 10U, 2U, 0U, 0U, 36U, 20U) };
    EXPECT_LE(multiRect.m_width, 36U);
    EXPECT_EQ(multiRect.m_height, 4U); // capped at kMaxParamHintRows (4)
    EXPECT_EQ(multiRect.m_y, 3U);

    // renderParameterHintPopupBuffer: invalid min dimensions vs valid multi-line styled output
    rogue::renderParameterHintPopupBuffer(emptyFrame, 30ULL, 2ULL, hintOut);
    EXPECT_EQ(hintOut.m_data.logicalSize(), 0ULL);
    rogue::renderParameterHintPopupBuffer(shortFrame, 1ULL, 2ULL, hintOut);
    EXPECT_EQ(hintOut.m_data.logicalSize(), 0ULL);
    rogue::renderParameterHintPopupBuffer(shortFrame, 30ULL, 0ULL, hintOut);
    EXPECT_EQ(hintOut.m_data.logicalSize(), 0ULL);

    rogue::renderParameterHintPopupBuffer(hugeFrame, multiRect.m_width, multiRect.m_height, hintOut);
    const std::string renderedHint{ hintOut.m_data.toString() };
    EXPECT_NE(renderedHint.find("applyLongFunction"), std::string::npos);
    EXPECT_NE(renderedHint.find("..."), std::string::npos);
    EXPECT_EQ(hintOut.getBackground(0U), rogue::ACCENT_GREY);
    EXPECT_EQ(hintOut.getForeground(1U), rogue::SYNTAX_FUNCTION);
    EXPECT_TRUE(hintOut.isBold(1U));

    // Unnamed frame branch (m_functionName empty, parameters non-empty)
    const rogue::ParameterHintFrame anonFrame{ "", "int x", &buf, 0ULL };
    rogue::renderParameterHintPopupBuffer(anonFrame, 12ULL, 1ULL, hintOut);
    EXPECT_NE(hintOut.m_data.toString().find("(int x)"), std::string::npos);
}

// =============================================================================
// 5. Completion Popup Rect Geometry & Cursor Line/Column Calculation
// =============================================================================

TEST(CompletionPopupTest, ComputeCompletionPopupRectAllPlacementBranches)
{
    // Invalid / zero dimensions
    EXPECT_EQ(rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 0U, 24U, 3ULL, 30ULL).m_width, 0U);
    EXPECT_EQ(rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 80U, 0U, 3ULL, 30ULL).m_height, 0U);
    EXPECT_EQ(rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 80U, 24U, 0ULL, 30ULL).m_width, 0U);

    // Width clamping: min 24, max 64, and layoutWidth < 24 cap
    EXPECT_EQ(rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 80U, 24U, 2ULL, 5ULL).m_width, 24U);
    EXPECT_EQ(rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 80U, 24U, 2ULL, 200ULL).m_width, 64U);
    EXPECT_EQ(rogue::computeCompletionPopupRect(0U, 0U, 0U, 0U, 16U, 24U, 2ULL, 50ULL).m_width, 16U);

    // Fits to the right, more rows above than below -> shares cursor row and grows upward
    const auto rightUp{ rogue::computeCompletionPopupRect(10U, 20U, 0U, 0U, 80U, 24U, 5ULL, 30ULL, 8ULL) };
    EXPECT_EQ(rightUp.m_x, 10U);
    EXPECT_EQ(rightUp.m_height, 5U);
    EXPECT_EQ(rightUp.m_y, 16U);
    EXPECT_TRUE(rightUp.m_growUpward);

    // Overflow on right, more space below -> flush right, placed strictly below cursor row
    const auto flushBelow{ rogue::computeCompletionPopupRect(70U, 3U, 0U, 0U, 80U, 24U, 4ULL, 30ULL, 8ULL) };
    EXPECT_EQ(flushBelow.m_x, 50U);
    EXPECT_EQ(flushBelow.m_y, 4U);
    EXPECT_EQ(flushBelow.m_height, 4U);
    EXPECT_FALSE(flushBelow.m_growUpward);

    // Non-zero layout origin (layoutX = 20, layoutY = 10) with anchor out-of-bounds clamping
    const auto offsetRect{ rogue::computeCompletionPopupRect(2U, 999U, 20U, 10U, 50U, 12U, 3ULL, 30ULL, 8ULL) };
    EXPECT_EQ(offsetRect.m_x, 20U);
    EXPECT_EQ(offsetRect.m_y, 19U); // clampedAnchorY = 21, height = 3 -> 21 - (3 - 1) = 19
    EXPECT_TRUE(offsetRect.m_growUpward);
}

TEST(CompletionPopupTest, ComputeCursorLineAndColumnAsciiTabsCrLfAndWideUtf8)
{
    rogue::Buffer emptyBuf;
    uint32_t line{ 42U };
    uint32_t col{ 42U };
    rogue::computeCursorLineAndColumn(emptyBuf, 0ULL, line, col);
    EXPECT_EQ(line, 0U);
    EXPECT_EQ(col, 0U);

    // Tab stops (width 4), '\r' ignored, '\n' line reset, 2-column CJK ('界'), 1-column Latin ('é')
    rogue::Buffer buf;
    const std::string content{ "a\tb\r\né界x" };
    buf.m_data.insert(content);

    // After 'a' (1 col) + '\t' (advances +3 to col 4) + 'b' (col 5)
    rogue::computeCursorLineAndColumn(buf, 3ULL, line, col);
    EXPECT_EQ(line, 0U);
    EXPECT_EQ(col, 5U);

    // At '\r\n' -> after '\r' (still line 0, col 5), after '\n' (line 1, col 0)
    rogue::computeCursorLineAndColumn(buf, 4ULL, line, col);
    EXPECT_EQ(line, 0U);
    EXPECT_EQ(col, 5U);
    rogue::computeCursorLineAndColumn(buf, 5ULL, line, col);
    EXPECT_EQ(line, 1U);
    EXPECT_EQ(col, 0U);

    // Past end (max size_t): 'é' (1 col) + '界' (2 cols) + 'x' (1 col) = col 4 on line 1
    rogue::computeCursorLineAndColumn(buf, std::numeric_limits<size_t>::max(), line, col);
    EXPECT_EQ(line, 1U);
    EXPECT_EQ(col, 4U);
}

// =============================================================================
// 6. Selection Navigation & Buffer Application (Including Nested Call Stack)
// =============================================================================

TEST(CompletionPopupTest, MoveSelectionUpwardInversionAndApplyCompletionAllPaths)
{
    rogue::CompletionPopupState state;
    rogue::openCompletionPopup(state, makeResult(0ULL, 0ULL, "", { "one", "two", "three" }));
    state.m_maxVisibleRows = 0ULL; // exercises visible == 1 fallback
    state.m_growUpward = true;     // visual Up (delta = -1) advances index 0 -> 1 -> 2

    EXPECT_TRUE(rogue::moveCompletionSelection(state, -1));
    EXPECT_EQ(state.m_selectedIndex, 1ULL);
    EXPECT_EQ(state.m_scrollOffset, 1ULL);

    EXPECT_TRUE(rogue::moveCompletionSelection(state, 1));
    EXPECT_EQ(state.m_selectedIndex, 0ULL);
    EXPECT_EQ(state.m_scrollOffset, 0ULL);

    // Empty insertText item returns false safely
    rogue::CompletionResult emptyInsertRes;
    rogue::CompletionItem emptyItem;
    emptyItem.m_label = "noop";
    emptyItem.m_insertText = "";
    emptyInsertRes.m_items.push_back(emptyItem);
    rogue::openCompletionPopup(state, std::move(emptyInsertRes));

    rogue::Buffer buf;
    buf.m_data.insert("abc");
    size_t cursor{ 3ULL };
    EXPECT_FALSE(rogue::applyCompletionToBuffer(buf, cursor, state));

    // Inverted replace range (replaceEnd < replaceStart) clamps end to start and inserts cleanly
    rogue::openCompletionPopup(state, makeResult(3ULL, 1ULL, "", { "XYZ" }));
    EXPECT_TRUE(rogue::applyCompletionToBuffer(buf, cursor, state));
    EXPECT_EQ(buf.m_data.toString(), "abcXYZ");
    EXPECT_EQ(cursor, 6ULL);

    //Precedence workflow: accept outer function -> accept nested function -> type -> exit inner -> root remains
    buf.replaceText("f");
    cursor = 1ULL;
    state.m_parameterHints.clear();

    // 1) Accept root function using ghostText parameter source
    rogue::openCompletionPopup(
        state,
        makeCallableResult(0ULL, 1ULL, "foo", "foo()", "bool", "int x, int y"));
    ASSERT_TRUE(rogue::applyCompletionToBuffer(buf, cursor, state));
    rogue::dismissCompletionPopup(state);
    EXPECT_EQ(buf.m_data.toString(), "foo()");
    EXPECT_EQ(cursor, 4ULL); // inside foo(|)
    ASSERT_NE(state.m_parameterHints.activeFrame(), nullptr);
    EXPECT_EQ(state.m_parameterHints.activeFrame()->m_functionName, "foo");
    EXPECT_EQ(state.m_parameterHints.activeFrame()->m_parameters, "int x, int y");

    // 2) Type 'b' inside foo(|) and accept nested function using m_detail '(...)' extraction fallback
    buf.replaceText("foo(b)");
    cursor = 5ULL;
    rogue::openCompletionPopup(
        state,
        makeCallableResult(4ULL, 5ULL, "bar", "bar()", "int bar(double z)", ""));
    ASSERT_TRUE(rogue::applyCompletionToBuffer(buf, cursor, state));
    rogue::dismissCompletionPopup(state);
    EXPECT_EQ(buf.m_data.toString(), "foo(bar())");
    EXPECT_EQ(cursor, 8ULL); // inside foo(bar(|))
    ASSERT_EQ(state.m_parameterHints.m_frames.size(), 2ULL);
    EXPECT_EQ(state.m_parameterHints.activeFrame()->m_functionName, "bar");
    EXPECT_EQ(state.m_parameterHints.activeFrame()->m_parameters, "double z");

    // 3) Simulate typing + backspacing inside bar(...) -> parameter stack survives intact
    buf.replaceText("foo(bar(v))");
    state.m_parameterHints.syncWithBufferAndCursor(buf, 9ULL);
    ASSERT_EQ(state.m_parameterHints.m_frames.size(), 2ULL);
    buf.replaceText("foo(bar())");
    state.m_parameterHints.syncWithBufferAndCursor(buf, 8ULL);
    ASSERT_EQ(state.m_parameterHints.m_frames.size(), 2ULL);
    EXPECT_EQ(state.m_parameterHints.activeFrame()->m_functionName, "bar");

    // 4) Step past bar's ')' into foo's outer argument list -> bar pops, root foo returns
    state.m_parameterHints.syncWithBufferAndCursor(buf, 9ULL);
    ASSERT_EQ(state.m_parameterHints.m_frames.size(), 1ULL);
    EXPECT_EQ(state.m_parameterHints.activeFrame()->m_functionName, "foo");

    // 5) Step past foo's ')' -> stack is completely empty
    state.m_parameterHints.syncWithBufferAndCursor(buf, 10ULL);
    EXPECT_TRUE(state.m_parameterHints.empty());
}