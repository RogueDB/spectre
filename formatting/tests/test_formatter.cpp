#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "ast/ast.h"
#include "formatting/formatter.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        class TestParser
        {
        public:
            explicit TestParser(const Language lang = Language::None) noexcept
                : m_parser{ ts_parser_new() }
            {
                if(m_parser != nullptr && lang != Language::None)
                {
                    // Non-empty seed ensures the Tree-sitter language is bound on m_parser
                    (void)formatSourceText(m_parser, "x", lang);
                }
            }

            ~TestParser() noexcept
            {
                if(m_parser != nullptr)
                {
                    ts_parser_delete(m_parser);
                }
            }

            TestParser(const TestParser&) = delete;
            TestParser& operator=(const TestParser&) = delete;

            [[nodiscard]] bool valid() const noexcept
            {
                return m_parser != nullptr;
            }

            [[nodiscard]] TSParser* get() const noexcept
            {
                return m_parser;
            }

        private:
            TSParser* m_parser{ nullptr };
        };

        TSNode findFirstNodeOfType(const TSNode root, const std::string_view targetType) noexcept
        {
            if(ts_node_is_null(root)) return TSNode{};

            if(std::string_view{ ts_node_type(root) } == targetType) return root;

            const uint32_t count{ ts_node_child_count(root) };
            for(uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode found{ findFirstNodeOfType(ts_node_child(root, i), targetType) };
                if(!ts_node_is_null(found)) return found;
            }
            return TSNode{};
        }
    }

    // =========================================================================
    // 1. Language, Operator & AST Node Kind Predicates
    // =========================================================================

    TEST(FormatterTest, AllowsNewlineBeforeOpenBrace)
    {
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::C));
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::Cpp));
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::CSharp));
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::Java));

        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::Rust));
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::JavaScript));
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::TypeScript));
        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::Python));

        EXPECT_TRUE(allowsNewlineBeforeOpenBrace(Language::Proto));

        EXPECT_FALSE(allowsNewlineBeforeOpenBrace(Language::Go));
        EXPECT_FALSE(allowsNewlineBeforeOpenBrace(Language::Markdown));
        EXPECT_FALSE(allowsNewlineBeforeOpenBrace(Language::None));
    }

    TEST(FormatterTest, OperatorAndNodeKindPredicates)
    {
        // isFormatLogicalOp
        EXPECT_TRUE(isFormatLogicalOp("&&"));
        EXPECT_TRUE(isFormatLogicalOp("||"));
        EXPECT_TRUE(isFormatLogicalOp("and"));
        EXPECT_TRUE(isFormatLogicalOp("or"));

        EXPECT_FALSE(isFormatLogicalOp(""));
        EXPECT_FALSE(isFormatLogicalOp("&"));
        EXPECT_FALSE(isFormatLogicalOp("|"));
        EXPECT_FALSE(isFormatLogicalOp("=="));

        EXPECT_FALSE(isFormatLogicalOp("+"));

        // isFormatBinarySpacingOp (logical && / || handled separately by isFormatLogicalOp)
        EXPECT_TRUE(isFormatBinarySpacingOp("+"));
        EXPECT_TRUE(isFormatBinarySpacingOp("-"));
        EXPECT_TRUE(isFormatBinarySpacingOp("*"));
        EXPECT_TRUE(isFormatBinarySpacingOp("/"));

        EXPECT_TRUE(isFormatBinarySpacingOp("%"));
        EXPECT_TRUE(isFormatBinarySpacingOp("=="));
        EXPECT_TRUE(isFormatBinarySpacingOp("!="));
        EXPECT_TRUE(isFormatBinarySpacingOp("<="));

        EXPECT_TRUE(isFormatBinarySpacingOp(">="));
        EXPECT_TRUE(isFormatBinarySpacingOp("="));
        EXPECT_TRUE(isFormatBinarySpacingOp("+="));
        EXPECT_FALSE(isFormatBinarySpacingOp("&&"));

        EXPECT_FALSE(isFormatBinarySpacingOp("||"));
        EXPECT_FALSE(isFormatBinarySpacingOp(""));
        EXPECT_FALSE(isFormatBinarySpacingOp("."));
        EXPECT_FALSE(isFormatBinarySpacingOp("->"));

        EXPECT_FALSE(isFormatBinarySpacingOp("::"));
        EXPECT_FALSE(isFormatBinarySpacingOp("++"));

        // isFormatBlockKind
        EXPECT_TRUE(isFormatBlockKind("compound_statement"));
        EXPECT_TRUE(isFormatBlockKind("block"));
        EXPECT_TRUE(isFormatBlockKind("statement_block"));
        EXPECT_TRUE(isFormatBlockKind("field_declaration_list"));

        EXPECT_TRUE(isFormatBlockKind("class_body"));
        EXPECT_FALSE(isFormatBlockKind(""));
        EXPECT_FALSE(isFormatBlockKind("identifier"));
        EXPECT_FALSE(isFormatBlockKind("if_statement"));

        // isFormatArgOrParamListKind
        EXPECT_TRUE(isFormatArgOrParamListKind("argument_list"));
        EXPECT_TRUE(isFormatArgOrParamListKind("parameter_list"));
        EXPECT_TRUE(isFormatArgOrParamListKind("formal_parameters"));
        EXPECT_FALSE(isFormatArgOrParamListKind(""));

        EXPECT_FALSE(isFormatArgOrParamListKind("compound_statement"));

        // isFormatControlStatementKind
        EXPECT_TRUE(isFormatControlStatementKind("if_statement"));
        EXPECT_TRUE(isFormatControlStatementKind("for_statement"));
        EXPECT_TRUE(isFormatControlStatementKind("while_statement"));
        EXPECT_TRUE(isFormatControlStatementKind("switch_statement"));

        EXPECT_FALSE(isFormatControlStatementKind(""));
        EXPECT_FALSE(isFormatControlStatementKind("return_statement"));

        // isFormatConditionalGroupKind
        EXPECT_TRUE(isFormatConditionalGroupKind("if_statement"));
        EXPECT_TRUE(isFormatConditionalGroupKind("switch_statement"));
        EXPECT_TRUE(isFormatConditionalGroupKind("match_expression"));
        EXPECT_TRUE(isFormatConditionalGroupKind("try_statement"));

        EXPECT_FALSE(isFormatConditionalGroupKind(""));
        EXPECT_FALSE(isFormatConditionalGroupKind("identifier"));
        EXPECT_FALSE(isFormatConditionalGroupKind("binary_expression"));
    }

    TEST(FormatterTest, CompareFormatTextEditLess)
    {
        const FormatTextEdit earlyShort{ 5U, 10U, "a" };
        const FormatTextEdit earlyLong{ 5U, 12U, "b" };
        const FormatTextEdit lateShort{ 8U, 10U, "c" };
        const FormatTextEdit minEdit{ 0U, 0U, "" };

        const FormatTextEdit maxEdit{ UINT32_MAX, UINT32_MAX, "" };

        // Smaller m_start comes first
        EXPECT_TRUE(compareFormatTextEditLess(earlyShort, lateShort));
        EXPECT_FALSE(compareFormatTextEditLess(lateShort, earlyShort));
        EXPECT_TRUE(compareFormatTextEditLess(minEdit, maxEdit));
        EXPECT_FALSE(compareFormatTextEditLess(maxEdit, minEdit));

        // Same m_start: larger m_end comes first
        EXPECT_TRUE(compareFormatTextEditLess(earlyLong, earlyShort));
        EXPECT_FALSE(compareFormatTextEditLess(earlyShort, earlyLong));

        // Strict weak ordering irreflexivity
        EXPECT_FALSE(compareFormatTextEditLess(earlyShort, earlyShort));
    }

    // =========================================================================
    // 2. Indentation, Whitespace & Span Projection Helpers
    // =========================================================================

    TEST(FormatterTest, MakeIndentUnit)
    {
        EXPECT_EQ(makeIndentUnit(FormatConfig{ .m_indentWidth = 0U, .m_useTabs = false }), "");
        EXPECT_EQ(makeIndentUnit(FormatConfig{ .m_indentWidth = 1U, .m_useTabs = false }), " ");
        EXPECT_EQ(makeIndentUnit(FormatConfig{ .m_indentWidth = 2U, .m_useTabs = false }), std::string(2ULL, ' '));
        EXPECT_EQ(makeIndentUnit(FormatConfig{ .m_indentWidth = 4U, .m_useTabs = false }), std::string(4ULL, ' '));

        EXPECT_EQ(makeIndentUnit(FormatConfig{ .m_indentWidth = 0U, .m_useTabs = true }), "\t");
        EXPECT_EQ(makeIndentUnit(FormatConfig{ .m_indentWidth = 4U, .m_useTabs = true }), "\t");
    }

    TEST(FormatterTest, LineIndentPrefixAtByte)
    {
        EXPECT_EQ(lineIndentPrefixAtByte("", 0U), "");
        EXPECT_EQ(lineIndentPrefixAtByte("", UINT32_MAX), "");

        const std::string src{ "int a;\n\t" + std::string(2ULL, ' ') + "int b;\nnoIndent();" };
        EXPECT_EQ(lineIndentPrefixAtByte(src, 0U), "");
        EXPECT_EQ(lineIndentPrefixAtByte(src, 6U), "");
        EXPECT_EQ(lineIndentPrefixAtByte(src, 7U), "\t" + std::string(2ULL, ' '));

        EXPECT_EQ(lineIndentPrefixAtByte(src, 12U), "\t" + std::string(2ULL, ' '));
        EXPECT_EQ(lineIndentPrefixAtByte(src, UINT32_MAX), "");
    }

    TEST(FormatterTest, CollapseInlineSpaces)
    {
        EXPECT_EQ(collapseInlineSpaces(""), "");
        EXPECT_EQ(collapseInlineSpaces("int x = 1;"), "int x = 1;");
        EXPECT_EQ(collapseInlineSpaces("int" + std::string(4ULL, ' ') + "x" + std::string(3ULL, ' ') + "= 1;"), "int x = 1;");

        EXPECT_EQ(collapseInlineSpaces(std::string(5ULL, ' ')), "");
    }

    TEST(FormatterTest, ProjectedLineLengthWithSpan)
    {
        EXPECT_EQ(projectedLineLengthWithSpan("", 0U, 0U, 0ULL), 0ULL);
        EXPECT_EQ(projectedLineLengthWithSpan("", 0U, 0U, 10ULL), 10ULL);

        // Line 2 is "    call(a, b);" (indices 6..21, length 15); span "call(a, b)" is [10, 20)
        const std::string src{ "first\n" + std::string(4ULL, ' ') + "call(a, b);" };
        // Prefix (4) + replacement (25) + suffix ";" (1) = 30
        EXPECT_EQ(projectedLineLengthWithSpan(src, 10U, 20U, 25ULL), 30ULL);
        // Zero-length replacement shrinks line to prefix (4) + suffix (1) = 5
        EXPECT_EQ(projectedLineLengthWithSpan(src, 10U, 20U, 0ULL), 5ULL);
        // Out-of-bounds clamps to end of line 2 (15) + replacement (5) = 20
        EXPECT_EQ(projectedLineLengthWithSpan(src, UINT32_MAX, UINT32_MAX, 5ULL), 20ULL);
    }

    TEST(FormatterTest, SpanContainsBlankLine)
    {
        EXPECT_FALSE(spanContainsBlankLine("", 0U, 0U));
        EXPECT_FALSE(spanContainsBlankLine("", 0U, UINT32_MAX));
        EXPECT_FALSE(spanContainsBlankLine("a\n\nb", 3U, 1U)); // inverted range
        EXPECT_FALSE(spanContainsBlankLine("a\nb\nc", 0U, 5U)); // no blank line

        EXPECT_TRUE(spanContainsBlankLine("a\n\nb", 0U, 4U));
        EXPECT_TRUE(spanContainsBlankLine("a\n" + std::string(3ULL, ' ') + "\t \nb", 0U, 10U));
        EXPECT_TRUE(spanContainsBlankLine("a\r\n\r\nb", 0U, 6U));
        EXPECT_TRUE(spanContainsBlankLine("a\n\nb", 0U, UINT32_MAX)); // clamps to end
    }

    // =========================================================================
    // 3. AST Operand Flattening, Pass Collection & Non-Overlapping Edit Apply
    // =========================================================================

    TEST(FormatterTest, FlattenLogicalOperandsAndCollectPassEdits)
    {
        TestParser parser{ Language::Cpp };
        ASSERT_TRUE(parser.valid());

        // Empty parsed tree (min valid TSNode)
        TSTree* emptyTree{ ts_parser_parse_string(parser.get(), nullptr, "", 0U) };
        ASSERT_NE(emptyTree, nullptr);
        const TSNode emptyRoot{ ts_tree_root_node(emptyTree) };

        std::vector<LogicalOperand> operands{};
        operands.push_back(LogicalOperand{ "stale", emptyRoot });
        flattenLogicalOperands("", emptyRoot, operands);
        ASSERT_EQ(operands.size(), 1ULL);

        EXPECT_EQ(operands[0].m_leadingOp, "");

        std::vector<FormatTextEdit> edits{};
        collectFormatPassEdits("", emptyRoot, Language::Cpp, FormatConfig{}, edits);
        EXPECT_TRUE(edits.empty());
        ts_tree_delete(emptyTree);

        // Chained logical binary expression: a && b || c -> 3 flattened operands
        const std::string src{ "bool ok = (a && b && c);" };
        TSTree* tree{ ts_parser_parse_string(parser.get(), nullptr, src.c_str(), static_cast<uint32_t>(src.size())) };
        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree) };
        const TSNode binExpr{ findFirstNodeOfType(root, "binary_expression") };
        ASSERT_FALSE(ts_node_is_null(binExpr));

        flattenLogicalOperands(src, binExpr, operands);
        ASSERT_EQ(operands.size(), 3ULL);
        EXPECT_EQ(operands[0].m_leadingOp, "");
        EXPECT_EQ(operands[1].m_leadingOp, "&&");

        EXPECT_EQ(operands[2].m_leadingOp, "&&");

        ts_tree_delete(tree);
    }

    TEST(FormatterTest, ApplyNonOverlappingFormatEdits)
    {
        // Empty edits -> unchanged
        std::vector<FormatTextEdit> emptyEdits{};
        EXPECT_EQ(applyNonOverlappingFormatEdits("", emptyEdits), "");
        EXPECT_EQ(applyNonOverlappingFormatEdits("abc", emptyEdits), "abc");

        // Unsorted, overlapping, and out-of-bounds edits
        std::vector<FormatTextEdit> edits{
            FormatTextEdit{ 4U, 5U, "Y" },
            FormatTextEdit{ 0U, 1U, "X" },
            FormatTextEdit{ 0U, 3U, "WIDER" }, // same start, larger end -> wins over [0, 1)
            FormatTextEdit{ 2U, 4U, "SKIP" }   // overlaps [0, 3) -> skipped
        };
        const std::string applied{ applyNonOverlappingFormatEdits("a b c", edits) };

        EXPECT_EQ(applied, "WIDER Y");
    }

    // =========================================================================
    // 4. Cursor Offset <-> Non-Whitespace Count Mapping
    // =========================================================================

    TEST(FormatterTest, NonWhitespaceCursorMapping)
    {
        EXPECT_EQ(countNonWhitespaceBeforeOffset("", 0ULL), 0ULL);
        EXPECT_EQ(countNonWhitespaceBeforeOffset("", SIZE_MAX), 0ULL);
        EXPECT_EQ(byteOffsetForNonWhitespaceCount("", 0ULL), 0ULL);
        EXPECT_EQ(byteOffsetForNonWhitespaceCount("", SIZE_MAX), 0ULL);

        const std::string raw{
            "int" + std::string(3ULL, ' ') + "x" + std::string(2ULL, ' ') + "=" + std::string(2ULL, ' ') + "42;\n"
        };
        const std::string clean{ "int x = 42;\n" };

        const size_t pos4InRaw{ raw.find('4') };
        const size_t nonWsBefore4{ countNonWhitespaceBeforeOffset(raw, pos4InRaw) };
        EXPECT_EQ(nonWsBefore4, 5ULL); // "intx="

        // Returns byte immediately after the 5th non-whitespace char ('=' at index 6 -> 7)
        const size_t mappedInClean{ byteOffsetForNonWhitespaceCount(clean, nonWsBefore4) };
        EXPECT_EQ(mappedInClean, clean.find('=') + 1ULL);

        // Max / past-end clamping
        EXPECT_EQ(countNonWhitespaceBeforeOffset(clean, SIZE_MAX), 8ULL);
        EXPECT_EQ(byteOffsetForNonWhitespaceCount(clean, SIZE_MAX), clean.size());
    }

    // =========================================================================
    // 5. End-to-End formatSourceText
    // =========================================================================

    TEST(FormatterTest, FormatSourceTextGuardsAndSyntaxErrors)
    {
        // Null parser -> unchanged, no crash
        const FormatResult nullRes{ formatSourceText(nullptr, "int x=1;", Language::Cpp) };
        EXPECT_FALSE(nullRes.m_changed);
        EXPECT_FALSE(nullRes.m_skippedDueToSyntaxError);
        EXPECT_EQ(nullRes.m_formattedText, "int x=1;");

        TestParser cppParser{ Language::Cpp };
        ASSERT_TRUE(cppParser.valid());

        // Unsupported language -> unchanged
        const FormatResult noneRes{ formatSourceText(cppParser.get(), "hello world", Language::None) };
        EXPECT_FALSE(noneRes.m_changed);
        EXPECT_EQ(noneRes.m_formattedText, "hello world");

        // Empty source with cursor mapping
        const std::vector<size_t> emptyCursors{ 0ULL };
        const FormatResult emptyRes{ formatSourceText(cppParser.get(), "", Language::Cpp, emptyCursors) };
        EXPECT_FALSE(emptyRes.m_changed);
        EXPECT_EQ(emptyRes.m_formattedText, "");

        ASSERT_EQ(emptyRes.m_mappedCursors.size(), 1ULL);
        EXPECT_EQ(emptyRes.m_mappedCursors[0], 0ULL);

        // Syntax error -> skippedDueToSyntaxError = true, original text & cursors preserved
        const std::string broken{ "int main( { return ;;;" };
        const std::vector<size_t> brokenCursors{ 4ULL, 15ULL };
        const FormatResult errRes{ formatSourceText(cppParser.get(), broken, Language::Cpp, brokenCursors) };
        EXPECT_TRUE(errRes.m_skippedDueToSyntaxError);

        EXPECT_FALSE(errRes.m_changed);
        EXPECT_EQ(errRes.m_formattedText, broken);
        EXPECT_EQ(errRes.m_mappedCursors, brokenCursors);
    }

    TEST(FormatterTest, FormatSourceTextCppAllmanSpacingSplittingAndCursors)
    {
        TestParser cppParser{ Language::Cpp };
        ASSERT_TRUE(cppParser.valid());

        const std::string messy{
            "int compute(int alpha, int beta) {\n"
            "int sum=alpha+beta;\n"
            "\n\n\n\n"
            "return sum;\n"
            "}\n"
        };
        const size_t returnPos{ messy.find("return") };

        const std::vector<size_t> cursors{ 0ULL, returnPos, messy.size(), SIZE_MAX };

        const FormatResult res{ formatSourceText(cppParser.get(), messy, Language::Cpp, cursors) };
        EXPECT_FALSE(res.m_skippedDueToSyntaxError);
        EXPECT_TRUE(res.m_changed);

        // Allman brace on new line and binary operators spaced
        EXPECT_NE(res.m_formattedText.find("int compute(int alpha, int beta)\n{"), std::string::npos);
        EXPECT_NE(res.m_formattedText.find("alpha + beta;"), std::string::npos);

        // Mapped cursors land immediately after the preceding non-whitespace token
        ASSERT_EQ(res.m_mappedCursors.size(), 4ULL);
        EXPECT_EQ(res.m_mappedCursors[0], 0ULL);
        EXPECT_EQ(res.m_mappedCursors[1], res.m_formattedText.find("alpha + beta;") + 13ULL);
        EXPECT_EQ(res.m_mappedCursors[2], res.m_formattedText.rfind('}') + 1ULL);

        EXPECT_EQ(res.m_mappedCursors[3], res.m_formattedText.rfind('}') + 1ULL);

        // Long call splits onto multiple lines when exceeding m_minSplitLineLength
        const std::string longCall{
            "void run()\n{\n"
            + std::string(4ULL, ' ')
            + "executeOperation(firstLongArgument, secondLongArgument, thirdLongArgument);\n"
            "}\n"
        };
        FormatConfig narrowCfg{};

        narrowCfg.m_minSplitLineLength = 35U;
        narrowCfg.m_useTabs = true;
        const FormatResult splitRes{ formatSourceText(cppParser.get(), longCall, Language::Cpp, {}, narrowCfg) };
        EXPECT_TRUE(splitRes.m_changed);

        EXPECT_NE(splitRes.m_formattedText.find("\n" + std::string(4ULL, ' ') + "\tfirstLongArgument,"), std::string::npos);
    }

    TEST(FormatterTest, FormatSourceTextNonAllmanLanguage)
    {
        TestParser goParser{ Language::Go };
        ASSERT_TRUE(goParser.valid());

        const std::string goSrc{ "package main\n\nfunc add(a int, b int) int {\n\treturn a+b\n}\n" };
        const FormatResult res{ formatSourceText(goParser.get(), goSrc, Language::Go) };
        EXPECT_FALSE(res.m_skippedDueToSyntaxError);
        EXPECT_EQ(res.m_formattedText.find("int\n{"), std::string::npos);

        EXPECT_NE(res.m_formattedText.find("a + b"), std::string::npos);
    }
}