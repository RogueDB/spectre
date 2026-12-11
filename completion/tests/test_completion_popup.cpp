#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "completion/completion_popup.h"
#include "document/appearance.h"
#include "document/buffer.h"

namespace rogue
{
    // =========================================================================
    // 1. Style, Comparator & Prefix Matching Helpers
    // =========================================================================

    TEST(CompletionPopupTest, StyleForCompletionKind)
    {
        const CompletionKindStyle fnStyle{ styleForCompletionKind(SymbolKind::Function) };
        EXPECT_EQ(fnStyle.m_badgeFg, SYNTAX_STORAGE);
        EXPECT_EQ(fnStyle.m_labelFg, SYNTAX_FUNCTION);
        EXPECT_FALSE(fnStyle.m_labelItalic);

        const CompletionKindStyle methodStyle{ styleForCompletionKind(SymbolKind::MemberFunction) };
        EXPECT_EQ(methodStyle.m_labelFg, SYNTAX_FUNCTION);

        const CompletionKindStyle memberStyle{ styleForCompletionKind(SymbolKind::MemberVariable) };
        EXPECT_EQ(memberStyle.m_badgeFg, SYNTAX_DIRECTIVE);
        EXPECT_EQ(memberStyle.m_labelFg, SYNTAX_MEMBER);

        const CompletionKindStyle paramStyle{ styleForCompletionKind(SymbolKind::Parameter) };
        EXPECT_EQ(paramStyle.m_labelFg, SYNTAX_PARAMETER);
        EXPECT_TRUE(paramStyle.m_labelItalic);

        const CompletionKindStyle localStyle{ styleForCompletionKind(SymbolKind::LocalVariable) };
        EXPECT_EQ(localStyle.m_labelFg, FOREGROUND);

        const CompletionKindStyle typeStyle{ styleForCompletionKind(SymbolKind::ClassOrStruct) };
        EXPECT_EQ(typeStyle.m_labelFg, SYNTAX_TYPE);

        const CompletionKindStyle nsStyle{ styleForCompletionKind(SymbolKind::Namespace) };
        EXPECT_EQ(nsStyle.m_labelFg, SYNTAX_NAMESPACE);

        const CompletionKindStyle enumStyle{ styleForCompletionKind(SymbolKind::EnumConstant) };
        EXPECT_EQ(enumStyle.m_labelFg, SYNTAX_CONSTANT);

        const CompletionKindStyle unknownStyle{ styleForCompletionKind(SymbolKind::Unknown) };
        EXPECT_EQ(unknownStyle.m_labelFg, FOREGROUND);

        const CompletionKindStyle invalidStyle{ styleForCompletionKind(static_cast<SymbolKind>(255U)) };
        EXPECT_EQ(invalidStyle.m_labelFg, FOREGROUND);
    }

    TEST(CompletionPopupTest, CompareParamHintFrameLess)
    {
        ParameterHintFrame a{};
        ParameterHintFrame b{};
        a.m_parenBegin = 5ULL;
        b.m_parenBegin = 10ULL;

        EXPECT_TRUE(compareParamHintFrameLess(a, b));
        EXPECT_FALSE(compareParamHintFrameLess(b, a));

        b.m_parenBegin = 5ULL;
        EXPECT_FALSE(compareParamHintFrameLess(a, b));
    }

    TEST(CompletionPopupTest, CountMatchedPrefixBytes)
    {
        EXPECT_EQ(countMatchedPrefixBytes("", ""), 0ULL);
        EXPECT_EQ(countMatchedPrefixBytes("render", ""), 0ULL);
        EXPECT_EQ(countMatchedPrefixBytes("", "render"), 0ULL);
        EXPECT_EQ(countMatchedPrefixBytes("renderFrame", "REN"), 3ULL);

        EXPECT_EQ(countMatchedPrefixBytes("ren", "render"), 3ULL);
        EXPECT_EQ(countMatchedPrefixBytes("abc", "xyz"), 0ULL);
    }

    // =========================================================================
    // 2. GapBuffer Paren & Function Call Matching
    // =========================================================================

    TEST(CompletionPopupTest, MatchesFunctionCallAtGapOffset)
    {
        GapBuffer data{};
        data.insert("foo(bar(1, 2))");

        // Valid matches
        EXPECT_TRUE(matchesFunctionCallAtGapOffset(data, 3ULL, "foo"));
        EXPECT_TRUE(matchesFunctionCallAtGapOffset(data, 3ULL, ""));
        EXPECT_TRUE(matchesFunctionCallAtGapOffset(data, 7ULL, "bar"));

        // Mismatched name, wrong char, underflow, or out-of-bounds
        EXPECT_FALSE(matchesFunctionCallAtGapOffset(data, 3ULL, "baz"));
        EXPECT_FALSE(matchesFunctionCallAtGapOffset(data, 3ULL, "longfoo"));
        EXPECT_FALSE(matchesFunctionCallAtGapOffset(data, 0ULL, "foo"));
        EXPECT_FALSE(matchesFunctionCallAtGapOffset(data, data.logicalSize(), "foo"));

        EXPECT_FALSE(matchesFunctionCallAtGapOffset(data, SIZE_MAX, "foo"));
    }

    TEST(CompletionPopupTest, FindMatchingCloseParenInGap)
    {
        // Simple, nested, string literals, escaped quotes, and comments
        GapBuffer data{};
        data.insert("call(a, \"in)str\\\"still)\", /* ) */ (1 + 2) // )\n, b)");

        const size_t openPos{ 4ULL };
        EXPECT_EQ(findMatchingCloseParenInGap(data, openPos), data.logicalSize() - 1ULL);

        // Nested inner paren
        const size_t innerOpen{ data.toString().find("(1 + 2)") };
        EXPECT_EQ(findMatchingCloseParenInGap(data, innerOpen), innerOpen + 6ULL);

        // Unclosed paren, non-paren offset, and out-of-bounds
        GapBuffer unclosed{};
        unclosed.insert("call(a, b");
        EXPECT_EQ(findMatchingCloseParenInGap(unclosed, 4ULL), SIZE_MAX);
        EXPECT_EQ(findMatchingCloseParenInGap(unclosed, 0ULL), SIZE_MAX);

        EXPECT_EQ(findMatchingCloseParenInGap(unclosed, unclosed.logicalSize()), SIZE_MAX);
    }

    TEST(CompletionPopupTest, WrapParameterHintLines)
    {
        ParameterHintFrame frame{};
        frame.m_functionName = "compute";
        frame.m_parameters = "int alpha, double beta, const std::string& gamma, bool delta";

        // Zero width -> empty
        EXPECT_TRUE(wrapParameterHintLines(frame, 0ULL).empty());

        // Wide enough for single line
        const auto single{ wrapParameterHintLines(frame, 120ULL) };
        ASSERT_EQ(single.size(), 1ULL);
        EXPECT_EQ(single[0], "compute(int alpha, double beta, const std::string& gamma, bool delta)");

        // Narrow width wraps on ", " and caps at kMaxParamHintRows with "..."
        const auto wrapped{ wrapParameterHintLines(frame, 16ULL) };
        ASSERT_EQ(wrapped.size(), kMaxParamHintRows);
        EXPECT_TRUE(wrapped.back().ends_with("..."));
        for (const std::string& line : wrapped)
        {
            EXPECT_LE(line.size(), 16ULL);
        }
    }

    // =========================================================================
    // 3. ParameterHintStack Lifecycle & Sync
    // =========================================================================

    TEST(CompletionPopupTest, ParameterHintStackPushSyncAndClear)
    {
        ParameterHintStack stack{};
        EXPECT_TRUE(stack.empty());
        EXPECT_EQ(stack.activeFrame(), nullptr);

        // Invalid frames ignored
        stack.pushOrReplace(ParameterHintFrame{ "fn", "int a", kInvalidId, 2ULL });
        stack.pushOrReplace(ParameterHintFrame{ "fn", "int a", 1U, SIZE_MAX });
        EXPECT_TRUE(stack.empty());

        // Push outer and inner frames out-of-order; stack sorts by m_parenBegin ascending
        stack.pushOrReplace(ParameterHintFrame{ "inner", "int x", 1U, 11ULL });
        stack.pushOrReplace(ParameterHintFrame{ "outer", "int a, int b", 1U, 5ULL });
        ASSERT_EQ(stack.m_frames.size(), 2ULL);
        EXPECT_EQ(stack.activeFrame()->m_functionName, "inner");

        // Replacing same parenBegin updates in-place
        stack.pushOrReplace(ParameterHintFrame{ "inner", "int updated", 1U, 11ULL });
        ASSERT_EQ(stack.m_frames.size(), 2ULL);
        EXPECT_EQ(stack.activeFrame()->m_parameters, "int updated");

        // Sync with buffer while cursor is inside inner() -> keeps both
        GapBuffer data{};
        data.insert("outer(inner(42))");
        stack.syncWithBufferAndCursor(1U, data, 13ULL);
        ASSERT_EQ(stack.m_frames.size(), 2ULL);

        EXPECT_EQ(stack.activeFrame()->m_functionName, "inner");

        // Move cursor outside inner() but still inside outer() -> pops inner
        stack.syncWithBufferAndCursor(1U, data, 15ULL);
        ASSERT_EQ(stack.m_frames.size(), 1ULL);
        EXPECT_EQ(stack.activeFrame()->m_functionName, "outer");

        // Different bufferId drops all frames
        stack.syncWithBufferAndCursor(2U, data, 7ULL);
        EXPECT_TRUE(stack.empty());

        stack.pushOrReplace(ParameterHintFrame{ "outer", "int a", 1U, 5ULL });
        stack.clear();
        EXPECT_TRUE(stack.empty());
    }

    // =========================================================================
    // 4. Trigger & Dismiss Predicates
    // =========================================================================

    TEST(CompletionPopupTest, ShouldAutoTriggerAndIsDismissChar)
    {
        // Member dot `.` triggers, range `..` does not
        EXPECT_TRUE(shouldAutoTriggerCompletion(U'.', "obj."));
        EXPECT_FALSE(shouldAutoTriggerCompletion(U'.', "a.."));

        // Arrow `->` triggers, bare `>` does not
        EXPECT_TRUE(shouldAutoTriggerCompletion(U'>', "ptr->"));
        EXPECT_FALSE(shouldAutoTriggerCompletion(U'>', "a >"));

        // Scope `::` triggers, single `:` does not
        EXPECT_TRUE(shouldAutoTriggerCompletion(U':', "ns::"));
        EXPECT_FALSE(shouldAutoTriggerCompletion(U':', "a:"));

        // Identifier chars trigger; punctuation & non-ASCII do not
        EXPECT_TRUE(shouldAutoTriggerCompletion(U'a', "a"));
        EXPECT_TRUE(shouldAutoTriggerCompletion(U'_', "_"));
        EXPECT_TRUE(shouldAutoTriggerCompletion(U'9', "x9"));
        EXPECT_FALSE(shouldAutoTriggerCompletion(U' ', "a "));

        EXPECT_FALSE(shouldAutoTriggerCompletion(U'\u00E9', ""));

        // Dismiss chars
        EXPECT_TRUE(isCompletionDismissChar(U' '));
        EXPECT_TRUE(isCompletionDismissChar(U'\t'));
        EXPECT_TRUE(isCompletionDismissChar(U'\n'));
        EXPECT_TRUE(isCompletionDismissChar(U';'));

        EXPECT_TRUE(isCompletionDismissChar(U')'));
        EXPECT_TRUE(isCompletionDismissChar(U'"'));
        EXPECT_FALSE(isCompletionDismissChar(U'a'));
        EXPECT_FALSE(isCompletionDismissChar(U'.'));

        EXPECT_FALSE(isCompletionDismissChar(U'_'));
    }

    // =========================================================================
    // 5. Popup Geometry & Styled Buffer Rendering
    // =========================================================================

    TEST(CompletionPopupTest, ComputeCompletionPopupRect)
    {
        // Degenerate inputs return empty rect
        const PopupRect empty1{ computeCompletionPopupRect(5U, 5U, 0U, 0U, 80U, 24U, 0ULL, 30ULL) };
        EXPECT_EQ(empty1.m_width, 0U);
        const PopupRect empty2{ computeCompletionPopupRect(5U, 5U, 0U, 0U, 0U, 24U, 5ULL, 30ULL) };
        EXPECT_EQ(empty2.m_width, 0U);

        // Plenty of space below -> grows downward at anchor
        const PopupRect down{ computeCompletionPopupRect(10U, 3U, 0U, 0U, 80U, 24U, 5ULL, 32ULL, 8ULL) };
        EXPECT_EQ(down.m_x, 10U);
        EXPECT_EQ(down.m_y, 3U);
        EXPECT_EQ(down.m_width, 32U);

        EXPECT_EQ(down.m_height, 5U);
        EXPECT_FALSE(down.m_growUpward);

        // Near bottom edge -> grows upward
        const PopupRect up{ computeCompletionPopupRect(10U, 22U, 0U, 0U, 80U, 24U, 6ULL, 32ULL, 8ULL) };
        EXPECT_TRUE(up.m_growUpward);
        EXPECT_EQ(up.m_height, 6U);
        EXPECT_EQ(up.m_y, 22U - 5U);

        // Near right edge -> clamps X left
        const PopupRect rightClamp{ computeCompletionPopupRect(75U, 3U, 0U, 0U, 80U, 24U, 4ULL, 40ULL, 8ULL) };
        EXPECT_EQ(rightClamp.m_x, 40U);
        EXPECT_EQ(rightClamp.m_width, 40U);
    }

    TEST(CompletionPopupTest, ComputeAndRenderParameterHintPopup)
    {
        ParameterHintFrame emptyFrame{};
        const PopupRect emptyRect{ computeParameterHintPopupRect(emptyFrame, 5U, 5U, 0U, 0U, 80U, 24U) };
        EXPECT_EQ(emptyRect.m_width, 0U);

        ParameterHintFrame frame{ "draw", "int x, int y", 1U, 4ULL };
        const PopupRect rect{ computeParameterHintPopupRect(frame, 10U, 5U, 0U, 0U, 80U, 24U) };
        EXPECT_GT(rect.m_width, 0U);
        EXPECT_EQ(rect.m_height, 1U);

        Buffer outBuf{};
        renderParameterHintPopupBuffer(frame, rect.m_width, rect.m_height, outBuf);
        EXPECT_EQ(outBuf.m_filePath, "[Params]");
        EXPECT_FALSE(outBuf.m_modified);

        EXPECT_NE(outBuf.m_data.toString().find("draw(int x, int y)"), std::string::npos);
        EXPECT_TRUE(outBuf.isBold(1U));
    }

    TEST(CompletionPopupTest, RenderCompletionPopupBuffer)
    {
        CompletionPopupState state{};
        Buffer outBuf{};

        // Inactive state clears buffer
        renderCompletionPopupBuffer(state, 40ULL, 6ULL, outBuf);
        EXPECT_TRUE(outBuf.m_data.empty());

        CompletionResult res{};
        res.m_prefix = "re";
        res.m_items.push_back(CompletionItem{ .m_label = "render", .m_insertText = "render()", .m_detail = "void render()", .m_kind = SymbolKind::MemberFunction });
        res.m_items.push_back(CompletionItem{ .m_label = "reset", .m_insertText = "reset()", .m_detail = "void reset()", .m_kind = SymbolKind::Function });

        openCompletionPopup(state, std::move(res));

        renderCompletionPopupBuffer(state, 40ULL, 6ULL, outBuf);
        EXPECT_EQ(outBuf.m_filePath, "[Completion]");
        EXPECT_FALSE(outBuf.m_modified);
        const std::string rendered{ outBuf.m_data.toString() };

        EXPECT_NE(rendered.find("[Method] render"), std::string::npos);
        EXPECT_NE(rendered.find("[Fn] reset"), std::string::npos);
        EXPECT_FALSE(outBuf.m_foreground.empty());
        EXPECT_FALSE(outBuf.m_background.empty());
    }

    // =========================================================================
    // 6. Popup Lifecycle, Navigation & Incremental Buffer Application
    // =========================================================================

    TEST(CompletionPopupTest, OpenDismissMoveAndSelect)
    {
        CompletionPopupState state{};
        EXPECT_EQ(selectedCompletionItem(state), nullptr);
        EXPECT_FALSE(moveCompletionSelection(state, 1));

        // Empty result dismisses immediately
        openCompletionPopup(state, CompletionResult{});
        EXPECT_FALSE(state.m_active);

        CompletionResult res{};
        res.m_items.push_back(CompletionItem{ .m_label = "a", .m_insertText = "a" });
        res.m_items.push_back(CompletionItem{ .m_label = "b", .m_insertText = "b" });
        res.m_items.push_back(CompletionItem{ .m_label = "c", .m_insertText = "c" });

        state.m_maxVisibleRows = 2ULL;

        openCompletionPopup(state, std::move(res));
        ASSERT_TRUE(state.m_active);
        EXPECT_EQ(selectedCompletionItem(state)->m_label, "a");

        // Zero delta is no-op
        EXPECT_FALSE(moveCompletionSelection(state, 0));

        // Wrap backward from 0 -> 2
        EXPECT_TRUE(moveCompletionSelection(state, -1));
        EXPECT_EQ(state.m_selectedIndex, 2ULL);
        EXPECT_EQ(state.m_scrollOffset, 1ULL);

        // Wrap forward from 2 -> 0
        EXPECT_TRUE(moveCompletionSelection(state, 1));
        EXPECT_EQ(state.m_selectedIndex, 0ULL);
        EXPECT_EQ(state.m_scrollOffset, 0ULL);

        // Upward growth inverts delta direction
        state.m_growUpward = true;
        EXPECT_TRUE(moveCompletionSelection(state, 1));
        EXPECT_EQ(state.m_selectedIndex, 2ULL);

        dismissCompletionPopup(state);
        EXPECT_FALSE(state.m_active);
        EXPECT_EQ(selectedCompletionItem(state), nullptr);
    }

    TEST(CompletionPopupTest, ApplyCompletionToBufferCallableAndPlainAndUndoDelta)
    {
        Buffer buf{};
        buf.m_id = 7U;
        buf.replaceText("obj.st", false);
        size_t cursor{ 6ULL };

        CompletionPopupState state{};
        // Inactive -> false
        EXPECT_FALSE(applyCompletionToBuffer(buf, cursor, state));

        // Callable completion inserts "start()", places cursor inside parens, and pushes ParameterHintFrame
        CompletionResult res{};
        res.m_replaceStart = 4ULL;
        res.m_replaceEnd = 6ULL;
        res.m_items.push_back(CompletionItem{ .m_label = "start", .m_insertText = "start()", .m_ghostText = "int rpm", .m_detail = "void start(int rpm)", .m_kind = SymbolKind::MemberFunction });

        openCompletionPopup(state, std::move(res));

        UndoSpanDelta delta{};
        EXPECT_TRUE(applyCompletionToBuffer(buf, cursor, state, &delta));
        EXPECT_EQ(buf.m_data.toString(), "obj.start()");
        EXPECT_EQ(cursor, 10ULL); // inside "start(|)"

        EXPECT_EQ(delta.m_offset, 4ULL);
        EXPECT_EQ(delta.m_erasedText, "st");
        EXPECT_EQ(delta.m_insertedText, "start()");

        ASSERT_FALSE(state.m_parameterHints.empty());
        EXPECT_EQ(state.m_parameterHints.activeFrame()->m_functionName, "start");
        EXPECT_EQ(state.m_parameterHints.activeFrame()->m_parameters, "int rpm");
        EXPECT_EQ(state.m_parameterHints.activeFrame()->m_bufferId, 7U);

        // Non-callable completion inside parens moves cursor to end of inserted identifier
        CompletionResult argRes{};
        argRes.m_replaceStart = 10ULL;
        argRes.m_replaceEnd = 10ULL;
        argRes.m_items.push_back(CompletionItem{ .m_label = "kMaxRpm", .m_insertText = "kMaxRpm", .m_kind = SymbolKind::LocalVariable });

        openCompletionPopup(state, std::move(argRes));

        EXPECT_TRUE(applyCompletionToBuffer(buf, cursor, state));
        EXPECT_EQ(buf.m_data.toString(), "obj.start(kMaxRpm)");
        EXPECT_EQ(cursor, 17ULL);
        EXPECT_FALSE(state.m_parameterHints.empty());
    }
}