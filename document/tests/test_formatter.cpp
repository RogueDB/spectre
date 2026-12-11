#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "document/buffer.h"
#include "document/formatter.h"
#include "document/tree_sitter_wrapper.h"

namespace rogue
{
    class FormatterTest : public ::testing::Test
    {
    protected:
        struct ParsedTree
        {
            TSParser* m_parser{ nullptr };
            TSTree* m_tree{ nullptr };

            ParsedTree() = default;
            ParsedTree(const ParsedTree&) = delete;
            ParsedTree& operator=(const ParsedTree&) = delete;

            ParsedTree(ParsedTree&& other) noexcept
                : m_parser(other.m_parser)
                , m_tree(other.m_tree)
            {
                other.m_parser = nullptr;
                other.m_tree = nullptr;
            }

            ~ParsedTree()
            {
                if (m_tree) ts_tree_delete(m_tree);
                if (m_parser) ts_parser_delete(m_parser);
            }

            [[nodiscard]] TSNode root() const noexcept
            {
                return ts_tree_root_node(m_tree);
            }
        };

        [[nodiscard]] static const TSLanguage* resolveTestLanguage(const Language lang) noexcept
        {
            switch (lang)
            {
                case Language::Cpp: return tree_sitter_cpp();
                case Language::Go:  return tree_sitter_go();
                default:            return nullptr;
            }
        }

        [[nodiscard]] static ParsedTree parseWith(const std::string_view src, const Language lang)
        {
            ParsedTree pt{};
            const TSLanguage* tsLang{ resolveTestLanguage(lang) };
            if (!tsLang) return pt;

            pt.m_parser = ts_parser_new();
            ts_parser_set_language(pt.m_parser, tsLang);
            pt.m_tree = ts_parser_parse_string(
                pt.m_parser, nullptr, src.data(), static_cast<uint32_t>(src.size()));
            return pt;
        }

        [[nodiscard]] static TSNode findFirstNodeOfKind(const TSNode node, const std::string_view targetKind) noexcept
        {
            if (ts_node_is_null(node)) return node;
            if (std::string_view{ ts_node_type(node) } == targetKind) return node;

            const uint32_t count{ ts_node_child_count(node) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode found{ findFirstNodeOfKind(ts_node_child(node, i), targetKind) };
                if (!ts_node_is_null(found)) return found;
            }
            return TSNode{};
        }
    };

    // =========================================================================
    // 1. Classification & String Helpers
    // =========================================================================

    TEST_F(FormatterTest, SupportsAllmanBraces_AllLanguageBranches)
    {
        EXPECT_TRUE(supportsAllmanBraces(Language::C));
        EXPECT_TRUE(supportsAllmanBraces(Language::Cpp));
        EXPECT_TRUE(supportsAllmanBraces(Language::CSharp));
        EXPECT_TRUE(supportsAllmanBraces(Language::Java));
        EXPECT_TRUE(supportsAllmanBraces(Language::Rust));
        EXPECT_TRUE(supportsAllmanBraces(Language::JavaScript));
        EXPECT_TRUE(supportsAllmanBraces(Language::TypeScript));
        EXPECT_TRUE(supportsAllmanBraces(Language::Proto));

        EXPECT_FALSE(supportsAllmanBraces(Language::Go));
        EXPECT_FALSE(supportsAllmanBraces(Language::Python));
        EXPECT_FALSE(supportsAllmanBraces(Language::Markdown));
        EXPECT_FALSE(supportsAllmanBraces(Language::None));
    }

    TEST_F(FormatterTest, IsFormatterWhitespace_ValidInvalidBoundaries)
    {
        EXPECT_TRUE(isFormatterWhitespace(' '));
        EXPECT_TRUE(isFormatterWhitespace('\t'));
        EXPECT_TRUE(isFormatterWhitespace('\r'));
        EXPECT_TRUE(isFormatterWhitespace('\n'));

        EXPECT_FALSE(isFormatterWhitespace('\0'));
        EXPECT_FALSE(isFormatterWhitespace('\v'));
        EXPECT_FALSE(isFormatterWhitespace('a'));
        EXPECT_FALSE(isFormatterWhitespace(static_cast<char>(0x7F)));
    }

    TEST_F(FormatterTest, IsFormatterHorizSpace_ValidInvalidBoundaries)
    {
        EXPECT_TRUE(isFormatterHorizSpace(' '));
        EXPECT_TRUE(isFormatterHorizSpace('\t'));

        EXPECT_FALSE(isFormatterHorizSpace('\r'));
        EXPECT_FALSE(isFormatterHorizSpace('\n'));
        EXPECT_FALSE(isFormatterHorizSpace('\0'));
        EXPECT_FALSE(isFormatterHorizSpace('x'));
    }

    TEST_F(FormatterTest, ExtractNodeText_ValidAndInvalidBounds)
    {
        const std::string src{ "int x = 42;" };
        const ParsedTree pt{ parseWith(src, Language::Cpp) };
        ASSERT_NE(pt.m_tree, nullptr);

        const TSNode numNode{ findFirstNodeOfKind(pt.root(), "number_literal") };
        ASSERT_FALSE(ts_node_is_null(numNode));
        EXPECT_EQ(extractNodeText(src, numNode), "42");

        EXPECT_EQ(extractNodeText("", numNode), "");
        EXPECT_EQ(extractNodeText("int", numNode), "");
        EXPECT_EQ(extractNodeText(std::string_view{ src }.substr(0ULL, 9ULL), numNode), "4");
    }

    TEST_F(FormatterTest, MakeIndent_MinMaxSpacesAndTabs)
    {
        FormatConfig spaceCfg{ 4U, false, 4U, 120U };
        EXPECT_EQ(makeIndent(0U, spaceCfg), "");
        EXPECT_EQ(makeIndent(1U, spaceCfg), "    ");
        EXPECT_EQ(makeIndent(3U, spaceCfg), "            ");

        FormatConfig zeroWidthCfg{ 0U, false, 4U, 120U };
        EXPECT_EQ(makeIndent(5U, zeroWidthCfg), "");

        FormatConfig tabCfg{ 4U, true, 4U, 120U };
        EXPECT_EQ(makeIndent(0U, tabCfg), "");
        EXPECT_EQ(makeIndent(1U, tabCfg), "\t");
        EXPECT_EQ(makeIndent(3U, tabCfg), "\t\t\t");
    }

    TEST_F(FormatterTest, LineIndentAtByte_MinMaxEmptyAndMultiline)
    {
        EXPECT_EQ(lineIndentAtByte("", 0U), "");
        EXPECT_EQ(lineIndentAtByte("", 99U), "");

        const std::string s{ "    int a = 1;\n\t\tint b = 2;\nnoIndent();" };
        EXPECT_EQ(lineIndentAtByte(s, 0U), "    ");
        EXPECT_EQ(lineIndentAtByte(s, 2U), "    ");
        EXPECT_EQ(lineIndentAtByte(s, 8U), "    ");

        EXPECT_EQ(lineIndentAtByte(s, 15U), "\t\t");
        EXPECT_EQ(lineIndentAtByte(s, 20U), "\t\t");

        EXPECT_EQ(lineIndentAtByte(s, 28U), "");
        EXPECT_EQ(lineIndentAtByte(s, 9999U), "");
    }

    TEST_F(FormatterTest, OneMoreIndent_SpacesAndTabs)
    {
        EXPECT_EQ(oneMoreIndent("", FormatConfig{ 4U, false, 4U, 120U }), "    ");
        EXPECT_EQ(oneMoreIndent("    ", FormatConfig{ 4U, false, 4U, 120U }), "        ");
        EXPECT_EQ(oneMoreIndent("\t", FormatConfig{ 4U, true, 4U, 120U }), "\t\t");
    }

    TEST_F(FormatterTest, CollapseAndTrimWhitespace_AllBranches)
    {
        EXPECT_EQ(collapseInlineWhitespace(""), "");
        EXPECT_EQ(collapseInlineWhitespace("   \t\r\n  "), "");
        EXPECT_EQ(collapseInlineWhitespace("foo"), "foo");
        EXPECT_EQ(collapseInlineWhitespace("  foo  "), "foo");
        EXPECT_EQ(collapseInlineWhitespace("a   +\t\nb\r\n  *   c"), "a + b * c");

        EXPECT_EQ(trimFormatterWhitespace(""), "");
        EXPECT_EQ(trimFormatterWhitespace("   \t\r\n  "), "");
        EXPECT_EQ(trimFormatterWhitespace("  \n  a\n    b \t "), "a\n    b");
    }

    TEST_F(FormatterTest, SingleLineLengthAtSpan_BoundsAndCalculation)
    {
        EXPECT_EQ(singleLineLengthAtSpan("", 0U, 0U, "abc"), 3ULL);
        EXPECT_EQ(singleLineLengthAtSpan("    g(\n        a,\n        b);", 5U, 28U, "(a, b)"), 12ULL);
        EXPECT_EQ(singleLineLengthAtSpan("short", 99U, 150U, "x"), 6ULL);
    }

    // =========================================================================
    // 2. AST Node Predicates
    // =========================================================================

    TEST_F(FormatterTest, IsLogicalOp_ValidAndInvalid)
    {
        EXPECT_TRUE(isLogicalOp("&&"));
        EXPECT_TRUE(isLogicalOp("||"));

        EXPECT_FALSE(isLogicalOp(""));
        EXPECT_FALSE(isLogicalOp("&"));
        EXPECT_FALSE(isLogicalOp("|"));
        EXPECT_FALSE(isLogicalOp("=="));
        EXPECT_FALSE(isLogicalOp("and"));
    }

    TEST_F(FormatterTest, IsMathOrComparisonOp_AllBranches)
    {
        const std::vector<std::string_view> validOps{
            "+", "-", "*", "/", "%",
            "==", "!=", "<", ">", "<=", ">=",
            "&", "|", "^", "<<", ">>",
            "=", "+=", "-=", "*=", "/=", "%="
        };
        for (const std::string_view op : validOps)
        {
            EXPECT_TRUE(isMathOrComparisonOp(op)) << "Expected true for: " << op;
        }

        EXPECT_FALSE(isMathOrComparisonOp(""));
        EXPECT_FALSE(isMathOrComparisonOp("&&"));
        EXPECT_FALSE(isMathOrComparisonOp("||"));
        EXPECT_FALSE(isMathOrComparisonOp("->"));
        EXPECT_FALSE(isMathOrComparisonOp("::"));
    }

    TEST_F(FormatterTest, IsConditionalKeyword_ValidAndInvalid)
    {
        EXPECT_TRUE(isConditionalKeyword("if"));
        EXPECT_TRUE(isConditionalKeyword("while"));
        EXPECT_TRUE(isConditionalKeyword("for"));
        EXPECT_TRUE(isConditionalKeyword("switch"));

        EXPECT_FALSE(isConditionalKeyword(""));
        EXPECT_FALSE(isConditionalKeyword("else"));
        EXPECT_FALSE(isConditionalKeyword("do"));
        EXPECT_FALSE(isConditionalKeyword("return"));
    }

    TEST_F(FormatterTest, IsConditionalStatementKind_ValidAndInvalid)
    {
        EXPECT_TRUE(isConditionalStatementKind("if_statement"));
        EXPECT_TRUE(isConditionalStatementKind("switch_statement"));
        EXPECT_TRUE(isConditionalStatementKind("match_expression"));

        EXPECT_FALSE(isConditionalStatementKind(""));
        EXPECT_FALSE(isConditionalStatementKind("while_statement"));
        EXPECT_FALSE(isConditionalStatementKind("for_statement"));
    }

    TEST_F(FormatterTest, IsBlockKind_ValidAndInvalid)
    {
        EXPECT_TRUE(isBlockKind("compound_statement"));
        EXPECT_TRUE(isBlockKind("block"));
        EXPECT_TRUE(isBlockKind("statement_block"));
        EXPECT_TRUE(isBlockKind("declaration_list"));
        EXPECT_TRUE(isBlockKind("field_declaration_list"));
        EXPECT_TRUE(isBlockKind("enumerator_list"));
        EXPECT_TRUE(isBlockKind("switch_body"));

        EXPECT_FALSE(isBlockKind(""));
        EXPECT_FALSE(isBlockKind("expression_statement"));
    }

    TEST_F(FormatterTest, IsArgOrParamListKind_ValidAndInvalid)
    {
        EXPECT_TRUE(isArgOrParamListKind("argument_list"));
        EXPECT_TRUE(isArgOrParamListKind("arguments"));
        EXPECT_TRUE(isArgOrParamListKind("parameter_list"));
        EXPECT_TRUE(isArgOrParamListKind("formal_parameters"));
        EXPECT_TRUE(isArgOrParamListKind("parameters"));

        EXPECT_FALSE(isArgOrParamListKind(""));
        EXPECT_FALSE(isArgOrParamListKind("initializer_list"));
    }

    // =========================================================================
    // 3. AST Edit Collectors
    // =========================================================================

    TEST_F(FormatterTest, CollectLogicalOperands_SingleMultiAndParenthesized)
    {
        {
            const std::string src{ "void f() { if(a) {} }" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            const TSNode cond{ findFirstNodeOfKind(pt.root(), "condition_clause") };
            std::vector<LogicalOperand> ops{};
            collectLogicalOperands(src, ts_node_named_child(cond, 0U), ops, "");
            ASSERT_EQ(ops.size(), 1ULL);
            EXPECT_EQ(ops[0].m_leadingOp, "");
            EXPECT_EQ(extractNodeText(src, ops[0].m_node), "a");
        }

        {
            const std::string src{ "void f() { if((a && b) || c) {} }" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            const TSNode cond{ findFirstNodeOfKind(pt.root(), "condition_clause") };
            std::vector<LogicalOperand> ops{};
            collectLogicalOperands(src, ts_node_named_child(cond, 0U), ops, "");
            ASSERT_EQ(ops.size(), 3ULL);
            EXPECT_EQ(ops[0].m_leadingOp, "");
            EXPECT_EQ(extractNodeText(src, ops[0].m_node), "a");
            EXPECT_EQ(ops[1].m_leadingOp, "&&");
            EXPECT_EQ(extractNodeText(src, ops[1].m_node), "b");
            EXPECT_EQ(ops[2].m_leadingOp, "||");
            EXPECT_EQ(extractNodeText(src, ops[2].m_node), "c");
        }
    }

    TEST_F(FormatterTest, CollectMathSpacingEdits_AddsMissingAndSkipsAlreadySpacedOrMultiline)
    {
        {
            const std::string src{ "int f() { return a+b; }" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectMathSpacingEdits(src, pt.root(), edits);
            EXPECT_EQ(edits.size(), 2ULL);
            EXPECT_EQ(applyNonOverlappingEdits(src, edits), "int f() { return a + b; }");
        }

        {
            const std::string src{ "int f() { return a + b; }" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectMathSpacingEdits(src, pt.root(), edits);
            EXPECT_TRUE(edits.empty());
        }

        {
            const std::string src{ "int f() { return a\n+ b; }" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectMathSpacingEdits(src, pt.root(), edits);
            EXPECT_TRUE(edits.empty());
        }
    }

    TEST_F(FormatterTest, CollectArgListEdits_ParameterCountOnlyAnd120CharThreshold)
    {
        const FormatConfig cfg{ 4U, false, 4U, 120U };

        // 0 args -> no edits
        {
            const std::string src{ "void f() { g(); }" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectArgListEdits(src, pt.root(), cfg, edits);
            EXPECT_TRUE(edits.empty());
        }

        // 2 args (even with nested call or binary op) stay on 1 line regardless of length
        {
            const std::string src{
                "void f() {\n"
                "    veryLongObjectName.veryLongMethodName(firstLongArgumentWithNestedCall(x), (secondLongOperand - thirdLongOperand));\n"
                "}"
            };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectArgListEdits(src, pt.root(), cfg, edits);
            EXPECT_TRUE(edits.empty());
        }

        // 2 args previously split across lines -> collapsed onto 1 line
        {
            const std::string src{ "void f() {\n    g(\n        a,\n        b);\n}" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectArgListEdits(src, pt.root(), cfg, edits);
            ASSERT_EQ(edits.size(), 1ULL);
            EXPECT_EQ(applyNonOverlappingEdits(src, edits), "void f() {\n    g(a, b);\n}");
        }

        // 3 args below 120 chars -> ignored (stays on 1 line)
        {
            const std::string src{ "void f() {\n    g(a, b, c);\n}" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectArgListEdits(src, pt.root(), cfg, edits);
            EXPECT_TRUE(edits.empty());
        }

        // 3 args at or above 120 chars -> split with closing ')' on last argument
        {
            const std::string src{
                "void f() {\n"
                "    someVeryLongReceiverInstance.invokeMethodWithLongName(firstLongArgumentValue, secondLongArgumentValue, thirdLongArgumentValue);\n"
                "}"
            };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectArgListEdits(src, pt.root(), cfg, edits);
            ASSERT_EQ(edits.size(), 1ULL);
            EXPECT_EQ(
                applyNonOverlappingEdits(src, edits),
                "void f() {\n"
                "    someVeryLongReceiverInstance.invokeMethodWithLongName(\n"
                "        firstLongArgumentValue,\n"
                "        secondLongArgumentValue,\n"
                "        thirdLongArgumentValue);\n"
                "}");
        }

        // Function definition with 3 params at or above 120 chars -> closing ')' on last parameter
        {
            const std::string src{
                "void someVeryLongFunctionDeclarationName(const VeryLongTypeNameA& firstParam, const VeryLongTypeNameB& secondParam, const VeryLongTypeNameC& thirdParam)\n{\n}"
            };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectArgListEdits(src, pt.root(), cfg, edits);
            ASSERT_EQ(edits.size(), 1ULL);
            EXPECT_EQ(
                applyNonOverlappingEdits(src, edits),
                "void someVeryLongFunctionDeclarationName(\n"
                "    const VeryLongTypeNameA& firstParam,\n"
                "    const VeryLongTypeNameB& secondParam,\n"
                "    const VeryLongTypeNameC& thirdParam)\n{\n}");
        }
    }

    TEST_F(FormatterTest, CollectConditionalEdits_OperandCountOnlyAnd120CharThreshold)
    {
        const FormatConfig cfg{ 4U, false, 4U, 120U };

        // Rule 5: remove space between if and '('; 2 operands (even with function call) stay on 1 line
        {
            const std::string src{
                "void f() {\n"
                "    if (veryLongConditionFlagOne && checkSomeExtremelyLongConditionPredicateFunction(firstArg, secondArg))\n"
                "    {\n"
                "    }\n"
                "}"
            };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectConditionalEdits(src, pt.root(), cfg, edits);
            EXPECT_EQ(
                applyNonOverlappingEdits(src, edits),
                "void f() {\n"
                "    if(veryLongConditionFlagOne && checkSomeExtremelyLongConditionPredicateFunction(firstArg, secondArg))\n"
                "    {\n"
                "    }\n"
                "}");
        }

        // 3 operands below 120 chars -> stays on 1 line
        {
            const std::string src{ "void f() {\n    if(a && b || c)\n    {\n    }\n}" };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectConditionalEdits(src, pt.root(), cfg, edits);
            EXPECT_TRUE(edits.empty());
        }

        // 3 operands at or above 120 chars -> split with leading operator indented +1
        {
            const std::string src{
                "void f() {\n"
                "    if(firstVeryLongBooleanConditionVariable && secondVeryLongBooleanConditionVariable || thirdVeryLongBooleanConditionVariable)\n"
                "    {\n"
                "    }\n"
                "}"
            };
            const ParsedTree pt{ parseWith(src, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectConditionalEdits(src, pt.root(), cfg, edits);
            EXPECT_EQ(
                applyNonOverlappingEdits(src, edits),
                "void f() {\n"
                "    if(firstVeryLongBooleanConditionVariable\n"
                "        && secondVeryLongBooleanConditionVariable\n"
                "        || thirdVeryLongBooleanConditionVariable)\n"
                "    {\n"
                "    }\n"
                "}");
        }
    }

    TEST_F(FormatterTest, CollectStructuralEdits_AllmanSwitchBlankAfterCondAndMax4Lines)
    {
        const FormatConfig cfg{ 4U, false, 4U, 120U };

        // Rule 1: Allman braces in C++ vs preserved K&R in Go
        {
            const std::string cppSrc{ "void f() {\n    int x = 1;\n}" };
            const ParsedTree pt{ parseWith(cppSrc, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectStructuralEdits(cppSrc, pt.root(), Language::Cpp, cfg, edits);
            EXPECT_EQ(applyNonOverlappingEdits(cppSrc, edits), "void f()\n{\n    int x = 1;\n}");
        }
        {
            const std::string goSrc{ "package main\nfunc f() {\n    x := 1\n    _ = x\n}" };
            const ParsedTree pt{ parseWith(goSrc, Language::Go) };
            std::vector<FormatTextEdit> edits{};
            collectStructuralEdits(goSrc, pt.root(), Language::Go, cfg, edits);
            EXPECT_EQ(applyNonOverlappingEdits(goSrc, edits), goSrc);
        }

        // Rule 10: case aligned with switch
        {
            const std::string swSrc{
                "void f(int x)\n{\n    switch(x)\n    {\n        case 1:\n            break;\n    }\n}"
            };
            const ParsedTree pt{ parseWith(swSrc, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectStructuralEdits(swSrc, pt.root(), Language::Cpp, cfg, edits);
            EXPECT_EQ(
                applyNonOverlappingEdits(swSrc, edits),
                "void f(int x)\n{\n    switch(x)\n    {\n    case 1:\n            break;\n    }\n}");
        }

        // Rule 11: blank line after conditional group before next statement
        {
            const std::string condSrc{
                "void f(bool ok)\n{\n    if(ok)\n    {\n        g();\n    }\n    h();\n}"
            };
            const ParsedTree pt{ parseWith(condSrc, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectStructuralEdits(condSrc, pt.root(), Language::Cpp, cfg, edits);
            EXPECT_EQ(
                applyNonOverlappingEdits(condSrc, edits),
                "void f(bool ok)\n{\n    if(ok)\n    {\n        g();\n    }\n\n    h();\n}");
        }

        // Rule 12: 5 consecutive lines split after 4th line
        {
            const std::string fiveLines{
                "void f()\n{\n    a();\n    b();\n    c();\n    d();\n    e();\n}"
            };
            const ParsedTree pt{ parseWith(fiveLines, Language::Cpp) };
            std::vector<FormatTextEdit> edits{};
            collectStructuralEdits(fiveLines, pt.root(), Language::Cpp, cfg, edits);
            EXPECT_EQ(
                applyNonOverlappingEdits(fiveLines, edits),
                "void f()\n{\n    a();\n    b();\n    c();\n    d();\n\n    e();\n}");
        }
    }

    // =========================================================================
    // 4. Edit Application & Cursor Remapping
    // =========================================================================

    TEST_F(FormatterTest, ApplyNonOverlappingEdits_EmptyValidOverlappingAndInvalid)
    {
        {
            std::vector<FormatTextEdit> edits{};
            EXPECT_EQ(applyNonOverlappingEdits("abcdef", edits), "abcdef");
        }

        {
            std::vector<FormatTextEdit> edits{
                { 4U, 6U, "EF" },
                { 0U, 2U, "AB" },
                { 1U, 3U, "OVERLAP" },
                { 5U, 3U, "INVERTED" },
                { 0U, 99U, "OOB" }
            };
            EXPECT_EQ(applyNonOverlappingEdits("abcdef", edits), "ABcdEF");
        }
    }

    TEST_F(FormatterTest, CursorRemapping_MinMaxAndWhitespaceInvariance)
    {
        EXPECT_EQ(countNonWhitespaceBefore("", 0ULL), 0ULL);
        EXPECT_EQ(countNonWhitespaceBefore("   ", 3ULL), 0ULL);
        EXPECT_EQ(countNonWhitespaceBefore("a b c", 999ULL), 3ULL);
        EXPECT_EQ(countNonWhitespaceBefore("  a\tb\nc", 5ULL), 2ULL);

        EXPECT_EQ(offsetForNonWhitespaceCount("", 0ULL), 0ULL);
        EXPECT_EQ(offsetForNonWhitespaceCount("abc", 0ULL), 0ULL);
        EXPECT_EQ(offsetForNonWhitespaceCount("  a  b  ", 1ULL), 3ULL);
        EXPECT_EQ(offsetForNonWhitespaceCount("  a  b  ", 2ULL), 6ULL);
        EXPECT_EQ(offsetForNonWhitespaceCount("  a  b  ", 999ULL), 8ULL);
    }

    // =========================================================================
    // 5. End-to-End Entry Points: formatSource & formatBuffer
    // =========================================================================

    TEST_F(FormatterTest, FormatSource_InvalidAndUnsupportedInputs)
    {
        const TSLanguage* cppLang{ resolveTestLanguage(Language::Cpp) };
        ASSERT_NE(cppLang, nullptr);

        {
            const FormatResult r{ formatSource("int x=1;", Language::Cpp, nullptr, { 3ULL }) };
            EXPECT_FALSE(r.m_changed);
            EXPECT_FALSE(r.m_skippedDueToSyntaxError);
            EXPECT_EQ(r.m_formattedText, "int x=1;");
            ASSERT_EQ(r.m_mappedCursors.size(), 1ULL);
            EXPECT_EQ(r.m_mappedCursors[0], 3ULL);
        }

        {
            const FormatResult r{ formatSource("", Language::Cpp, cppLang) };
            EXPECT_FALSE(r.m_changed);
            EXPECT_EQ(r.m_formattedText, "");
        }

        {
            const FormatResult r1{ formatSource("a+b", Language::None, cppLang) };
            EXPECT_FALSE(r1.m_changed);
            const FormatResult r2{ formatSource("# heading", Language::Markdown, cppLang) };
            EXPECT_FALSE(r2.m_changed);
        }

        {
            const std::string broken{ "void f( { if(a &&" };
            const FormatResult r{ formatSource(broken, Language::Cpp, cppLang, { 5ULL }) };
            EXPECT_FALSE(r.m_changed);
            EXPECT_TRUE(r.m_skippedDueToSyntaxError);
            EXPECT_EQ(r.m_formattedText, broken);
            ASSERT_EQ(r.m_mappedCursors.size(), 1ULL);
            EXPECT_EQ(r.m_mappedCursors[0], 5ULL);
        }
    }

    TEST_F(FormatterTest, FormatSource_CombinedRulesAndCursorPreservation)
    {
        const TSLanguage* cppLang{ resolveTestLanguage(Language::Cpp) };
        ASSERT_NE(cppLang, nullptr);

        const std::string input{
            "void f(int a, int b) {\n"
            "    if (firstVeryLongBooleanConditionFlag && secondVeryLongBooleanConditionFlag && thirdVeryLongBooleanConditionFlag(x+1)) {\n"
            "        call(1, 2, 3);\n"
            "    }\n"
            "    done();\n"
            "}\n"
        };

        const size_t donePos{ input.find("done") + 4ULL };
        const FormatResult r{ formatSource(input, Language::Cpp, cppLang, { donePos }) };

        EXPECT_TRUE(r.m_changed);
        EXPECT_FALSE(r.m_skippedDueToSyntaxError);
        EXPECT_NE(r.m_formattedText.find("void f(int a, int b)\n{"), std::string::npos);
        EXPECT_NE(r.m_formattedText.find("if(firstVeryLongBooleanConditionFlag\n"), std::string::npos);
        EXPECT_NE(r.m_formattedText.find("        && secondVeryLongBooleanConditionFlag\n"), std::string::npos);
        EXPECT_NE(r.m_formattedText.find("x + 1"), std::string::npos);
        EXPECT_NE(r.m_formattedText.find("        call(1, 2, 3);\n"), std::string::npos);
        EXPECT_NE(r.m_formattedText.find("}\n\n    done();"), std::string::npos);

        ASSERT_EQ(r.m_mappedCursors.size(), 1ULL);
        const size_t mapped{ r.m_mappedCursors[0] };
        ASSERT_GE(mapped, 4ULL);
        EXPECT_EQ(r.m_formattedText.substr(mapped - 4ULL, 4ULL), "done");
    }

    TEST_F(FormatterTest, FormatBuffer_DelegatesToFormatSource)
    {
        const TSLanguage* cppLang{ resolveTestLanguage(Language::Cpp) };
        ASSERT_NE(cppLang, nullptr);

        Buffer buf{};
        buf.setFilePath("sample.cpp");
        buf.replaceText("int f() { return a+b; }");

        const FormatResult r{ formatBuffer(buf, cppLang, { 0ULL }) };
        EXPECT_TRUE(r.m_changed);
        EXPECT_EQ(r.m_formattedText, "int f()\n{ return a + b; }");
    }
}