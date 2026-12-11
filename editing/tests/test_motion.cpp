#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

#include "document/gap_buffer.h"
#include "editing/motion.h"

namespace rogue
{
    namespace
    {
        GapBuffer makeGap(const std::string_view text)
        {
            GapBuffer g{};
            g.insert(text);
            return g;
        }
    }

    // =========================================================================
    // 1. Character Classification & Tab Width Leaves
    // =========================================================================

    TEST(MotionTest, CharacterClassificationLeaves)
    {
        // classifyTokenCodepoint
        EXPECT_EQ(classifyTokenCodepoint(U' '), TokenCharClass::Whitespace);
        EXPECT_EQ(classifyTokenCodepoint(U'\t'), TokenCharClass::Whitespace);
        EXPECT_EQ(classifyTokenCodepoint(U'\n'), TokenCharClass::Whitespace);
        EXPECT_EQ(classifyTokenCodepoint(U'a'), TokenCharClass::Word);

        EXPECT_EQ(classifyTokenCodepoint(U'Z'), TokenCharClass::Word);
        EXPECT_EQ(classifyTokenCodepoint(U'9'), TokenCharClass::Word);
        EXPECT_EQ(classifyTokenCodepoint(U'_'), TokenCharClass::Word);
        EXPECT_EQ(classifyTokenCodepoint(U'.'), TokenCharClass::Punctuation);

        EXPECT_EQ(classifyTokenCodepoint(U'('), TokenCharClass::Punctuation);
        EXPECT_EQ(classifyTokenCodepoint(U'\0'), TokenCharClass::Punctuation);

        // isHorizontalSpaceByte
        EXPECT_TRUE(isHorizontalSpaceByte(' '));
        EXPECT_TRUE(isHorizontalSpaceByte('\t'));
        EXPECT_FALSE(isHorizontalSpaceByte('\n'));
        EXPECT_FALSE(isHorizontalSpaceByte('a'));

        // isBlankLineByte
        EXPECT_TRUE(isBlankLineByte(' '));
        EXPECT_TRUE(isBlankLineByte('\t'));
        EXPECT_TRUE(isBlankLineByte('\r'));
        EXPECT_FALSE(isBlankLineByte('\n'));

        EXPECT_FALSE(isBlankLineByte('x'));

        // isWordByte
        EXPECT_TRUE(isWordByte('a'));
        EXPECT_TRUE(isWordByte('Z'));
        EXPECT_TRUE(isWordByte('0'));
        EXPECT_TRUE(isWordByte('_'));

        EXPECT_FALSE(isWordByte('-'));
        EXPECT_FALSE(isWordByte(' '));
        EXPECT_FALSE(isWordByte('\0'));
        EXPECT_TRUE(isWordByte(static_cast<char>(0xFF)));

        // tabAwareGlyphWidth (tab stops at multiples of 4)
        EXPECT_EQ(tabAwareGlyphWidth(U'\t', 0U), 4U);
        EXPECT_EQ(tabAwareGlyphWidth(U'\t', 1U), 3U);
        EXPECT_EQ(tabAwareGlyphWidth(U'\t', 3U), 1U);
        EXPECT_EQ(tabAwareGlyphWidth(U'\t', 4U), 4U);

        EXPECT_EQ(tabAwareGlyphWidth(U'a', 0U), 1U);
        EXPECT_EQ(tabAwareGlyphWidth(U'\n', 2U), 1U);
    }

    // =========================================================================
    // 2. Line Boundaries & Visual Column Mapping
    // =========================================================================

    TEST(MotionTest, LineBoundariesAndVisualColumns)
    {
        const GapBuffer empty{};
        EXPECT_EQ(findLineStartByte(empty, 0ULL), 0ULL);
        EXPECT_EQ(findLineEndByte(empty, 0ULL), 0ULL);
        EXPECT_EQ(computeVisualColumn(empty, 0ULL), 0U);

        EXPECT_EQ(offsetForPreferredColumn(empty, 0ULL, 10U), 0ULL);

        // Line 0: "\tabc" (bytes 0..4, '\n' at 4)
        // Line 1: "xy"    (bytes 5..7)
        const GapBuffer g{ makeGap("\tabc\nxy") };

        EXPECT_EQ(findLineStartByte(g, 0ULL), 0ULL);
        EXPECT_EQ(findLineStartByte(g, 3ULL), 0ULL);
        EXPECT_EQ(findLineStartByte(g, 4ULL), 0ULL);
        EXPECT_EQ(findLineStartByte(g, 5ULL), 5ULL);

        EXPECT_EQ(findLineStartByte(g, SIZE_MAX), 5ULL);

        EXPECT_EQ(findLineEndByte(g, 0ULL), 4ULL);
        EXPECT_EQ(findLineEndByte(g, 4ULL), 4ULL);
        EXPECT_EQ(findLineEndByte(g, 5ULL), 7ULL);
        EXPECT_EQ(findLineEndByte(g, SIZE_MAX), 7ULL);

        // '\t' at col 0 advances to col 4; 'a' is col 4, 'b' is col 5
        EXPECT_EQ(computeVisualColumn(g, 0ULL), 0U);
        EXPECT_EQ(computeVisualColumn(g, 1ULL), 4U);
        EXPECT_EQ(computeVisualColumn(g, 2ULL), 5U);
        EXPECT_EQ(computeVisualColumn(g, 6ULL), 1U);

        EXPECT_EQ(offsetForPreferredColumn(g, 0ULL, 0U), 0ULL);
        EXPECT_EQ(offsetForPreferredColumn(g, 0ULL, 4U), 1ULL);
        EXPECT_EQ(offsetForPreferredColumn(g, 0ULL, 5U), 2ULL);
        EXPECT_EQ(offsetForPreferredColumn(g, 0ULL, 99U), 4ULL);

        EXPECT_EQ(offsetForPreferredColumn(g, 5ULL, 1U), 6ULL);
    }

    // =========================================================================
    // 3. Directional Motions (Left, Right, Up, Down)
    // =========================================================================

    TEST(MotionTest, DirectionalMotions)
    {
        const GapBuffer empty{};
        EXPECT_EQ(motionLeft(empty, 0ULL, 1U), 0ULL);
        EXPECT_EQ(motionRight(empty, 0ULL, 1U), 0ULL);
        EXPECT_EQ(motionUp(empty, 0ULL, 0U, 1U), 0ULL);

        EXPECT_EQ(motionDown(empty, 0ULL, 0U, 1U), 0ULL);

        const GapBuffer g{ makeGap("abcd\nef\nghij") };

        // Left / Right with count 0 (clamped to 1), normal, and line-end clamp
        EXPECT_EQ(motionLeft(g, 2ULL, 0U), 1ULL);
        EXPECT_EQ(motionLeft(g, 2ULL, 1U), 1ULL);
        EXPECT_EQ(motionLeft(g, 2ULL, 99U), 0ULL);

        EXPECT_EQ(motionRight(g, 0ULL, 0U), 1ULL);
        EXPECT_EQ(motionRight(g, 0ULL, 2U), 2ULL);
        EXPECT_EQ(motionRight(g, 0ULL, 99U), 4ULL); // stops at '\n'

        // Down preserves preferred column across shorter middle line
        const size_t down1{ motionDown(g, 3ULL, 3U, 1U) }; // "ef" -> clamped to '\n' at 7
        EXPECT_EQ(down1, 7ULL);
        const size_t down2{ motionDown(g, down1, 3U, 1U) }; // "ghij" -> 'j' at 11
        EXPECT_EQ(down2, 11ULL);

        EXPECT_EQ(motionDown(g, down2, 3U, 5U), 11ULL); // already on last line

        // Up from line 2 col 3 -> line 0 col 3 in 2 steps
        EXPECT_EQ(motionUp(g, 11ULL, 3U, 2U), 3ULL);
        EXPECT_EQ(motionUp(g, 3ULL, 3U, 5U), 3ULL); // already on first line
    }

    // =========================================================================
    // 4. Word Motions
    // =========================================================================

    TEST(MotionTest, WordMotions)
    {
        const GapBuffer empty{};
        EXPECT_EQ(motionWordStartNext(empty, 0ULL, 1U), 0ULL);
        EXPECT_EQ(motionWordEndNext(empty, 0ULL, 1U), 0ULL);
        EXPECT_EQ(motionWordStartPrev(empty, 0ULL, 1U), 0ULL);

        EXPECT_EQ(motionWordEndPrev(empty, 0ULL, 1U), 0ULL);

        // "foo bar.baz qux"
        //  0   4  78   12
        const GapBuffer g{ makeGap("foo bar.baz qux") };

        EXPECT_EQ(motionWordStartNext(g, 0ULL, 1U), 4ULL);  // 'b'
        EXPECT_EQ(motionWordStartNext(g, 0ULL, 2U), 7ULL);  // '.'
        EXPECT_EQ(motionWordStartNext(g, 0ULL, 3U), 8ULL);  // 'b' of baz
        EXPECT_EQ(motionWordStartNext(g, 0ULL, 4U), 12ULL); // 'q'

        EXPECT_EQ(motionWordEndNext(g, 0ULL, 1U), 2ULL);  // 'o' of foo
        EXPECT_EQ(motionWordEndNext(g, 2ULL, 1U), 6ULL);  // 'r' of bar

        EXPECT_EQ(motionWordStartPrev(g, 12ULL, 1U), 8ULL); // 'b' of baz
        EXPECT_EQ(motionWordStartPrev(g, 8ULL, 1U), 7ULL);  // '.'
        EXPECT_EQ(motionWordStartPrev(g, 7ULL, 1U), 4ULL);  // 'b' of bar
        EXPECT_EQ(motionWordStartPrev(g, 0ULL, 1U), 0ULL);

        EXPECT_EQ(motionWordEndPrev(g, 12ULL, 1U), 10ULL); // 'z' of baz
        EXPECT_EQ(motionWordEndPrev(g, 0ULL, 1U), 0ULL);
    }

    // =========================================================================
    // 5. Block Match & Find Char Forward / Backward
    // =========================================================================

    TEST(MotionTest, BlockMatchAndFindChar)
    {
        const GapBuffer g{ makeGap("fn(a[0], (b + c))") };

        // Outer '(' at 2 <-> ')' at 16
        EXPECT_EQ(motionBlockMatch(g, 2ULL), 16ULL);
        EXPECT_EQ(motionBlockMatch(g, 16ULL), 2ULL);

        // Inner '[' at 4 <-> ']' at 6
        EXPECT_EQ(motionBlockMatch(g, 4ULL), 6ULL);
        EXPECT_EQ(motionBlockMatch(g, 6ULL), 4ULL);

        // Bracketless line scans to line end; out-of-bounds returns unchanged
        const GapBuffer noBrackets{ makeGap("plain text") };
        EXPECT_EQ(motionBlockMatch(noBrackets, 0ULL), noBrackets.logicalSize());
        EXPECT_EQ(motionBlockMatch(g, g.logicalSize()), g.logicalSize());

        // Unmatched bracket returns unchanged
        const GapBuffer unmatched{ makeGap("(abc") };
        EXPECT_EQ(motionBlockMatch(unmatched, 0ULL), 0ULL);

        // FindCharForward / Backward
        const GapBuffer line{ makeGap("abacad\nx") };
        EXPECT_EQ(motionFindCharForward(line, 0ULL, U'a', 1U), 2ULL);
        EXPECT_EQ(motionFindCharForward(line, 0ULL, U'a', 2U), 4ULL);
        EXPECT_EQ(motionFindCharForward(line, 0ULL, U'x', 1U), 0ULL); // stops at '\n'

        EXPECT_EQ(motionFindCharForward(line, 0ULL, U'z', 1U), 0ULL);

        EXPECT_EQ(motionFindCharBackward(line, 5ULL, U'a', 1U), 4ULL);
        EXPECT_EQ(motionFindCharBackward(line, 5ULL, U'a', 2U), 2ULL);
        EXPECT_EQ(motionFindCharBackward(line, 5ULL, U'a', 3U), 0ULL);
        EXPECT_EQ(motionFindCharBackward(line, 5ULL, U'z', 1U), 5ULL);
    }

    // =========================================================================
    // 6. Enclosing Brace, Inner Context, EvaluateMotion & Operator Spans
    // =========================================================================

    TEST(MotionTest, ContextSpansEvaluateAndOperatorSpan)
    {
        const GapBuffer code{ makeGap("void f(int x) {\n int y = 1;\n}\n") };

        // Enclosing brace span from inside body
        const size_t bodyStart{ code.toString().find(" int y") };
        const ByteSpan braceSpan{ computeEnclosingBraceSpan(code, bodyStart) };
        EXPECT_LT(braceSpan.m_begin, braceSpan.m_end);

        // Inner context inside "(int x)"
        const size_t insideParen{ code.toString().find("int x") };
        const ByteSpan innerParen{ computeInnerContextSpan(code, insideParen) };
        EXPECT_EQ(code.toString().substr(innerParen.m_begin, innerParen.m_end - innerParen.m_begin), "int x");

        // evaluateMotionOffset across kinds
        bool updateCol{ false };
        EXPECT_EQ(evaluateMotionOffset(code, MotionKind::TopFile, bodyStart, 0U, 1U, 0, updateCol), 0ULL);
        EXPECT_TRUE(updateCol);

        const size_t bot{ evaluateMotionOffset(code, MotionKind::BottomFile, 0ULL, 0U, 1U, 0, updateCol) };
        EXPECT_GT(bot, 0ULL);

        EXPECT_EQ(evaluateMotionOffset( code, MotionKind::LineStart, bodyStart + 4ULL, 0U, 1U, 0, updateCol), bodyStart);

        // computeOperatorSpan for '%' (BlockMatch) is inclusive of closing '}'
        const size_t openBrace{ code.toString().find('{') };
        const size_t closeBrace{ code.toString().find('}') };
        const ByteSpan blockOp{
            computeOperatorSpan(code, MotionKind::BlockMatch, openBrace, 0U, 1U, 0, false)
        };

        EXPECT_EQ(blockOp.m_begin, openBrace);
        EXPECT_EQ(blockOp.m_end, closeBrace + 1ULL);

        // computeOperatorSpan for Down spans past the first line
        const ByteSpan downOp{
            computeOperatorSpan(code, MotionKind::Down, 0ULL, 0U, 1U, 0, false)
        };
        EXPECT_FALSE(downOp.m_linewise);

        EXPECT_EQ(downOp.m_begin, 0ULL);
        EXPECT_GT(downOp.m_end, openBrace);
    }
}