#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "ai/graph_rag.h"
#include "document/tree_sitter_wrapper.h"

namespace rogue
{
    class GraphRagTest : public ::testing::Test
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

        [[nodiscard]] static ParsedTree parseCpp(const std::string_view src)
        {
            ParsedTree pt{};
            pt.m_parser = ts_parser_new();
            ts_parser_set_language(pt.m_parser, tree_sitter_cpp());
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
    // 1. AST Node Classification Predicates
    // =========================================================================

    TEST_F(GraphRagTest, IsAstFunctionNodeKind_AllBranches)
    {
        const std::vector<std::string_view> valid{
            "function_definition", "method_definition", "method_declaration",
            "function_declaration", "function_item", "constructor_declaration",
            "destructor_declaration"
        };
        for (const std::string_view kind : valid)
        {
            EXPECT_TRUE(isAstFunctionNodeKind(kind)) << kind;
        }

        EXPECT_FALSE(isAstFunctionNodeKind(""));
        EXPECT_FALSE(isAstFunctionNodeKind("class_specifier"));
        EXPECT_FALSE(isAstFunctionNodeKind("call_expression"));
    }

    TEST_F(GraphRagTest, IsAstClassNodeKind_AllBranches)
    {
        const std::vector<std::string_view> valid{
            "class_specifier", "struct_specifier", "class_declaration",
            "struct_declaration", "interface_declaration", "struct_item",
            "trait_item", "impl_item", "class_definition", "type_spec"
        };
        for (const std::string_view kind : valid)
        {
            EXPECT_TRUE(isAstClassNodeKind(kind)) << kind;
        }

        EXPECT_FALSE(isAstClassNodeKind(""));
        EXPECT_FALSE(isAstClassNodeKind("function_definition"));
        EXPECT_FALSE(isAstClassNodeKind("namespace_definition"));
    }

    TEST_F(GraphRagTest, IsAstBodyNodeKind_AllBranches)
    {
        const std::vector<std::string_view> valid{
            "compound_statement", "block", "statement_block", "function_body",
            "field_declaration_list", "declaration_list", "class_body", "body"
        };
        for (const std::string_view kind : valid)
        {
            EXPECT_TRUE(isAstBodyNodeKind(kind)) << kind;
        }

        EXPECT_FALSE(isAstBodyNodeKind(""));
        EXPECT_FALSE(isAstBodyNodeKind("identifier"));
    }

    TEST_F(GraphRagTest, IsAstMemberOrTopLevelDeclKind_AllBranches)
    {
        const std::vector<std::string_view> valid{
            "field_declaration", "declaration", "variable_declaration",
            "lexical_declaration", "const_item", "static_item",
            "field_definition", "property_declaration", "type_definition",
            "alias_declaration", "using_declaration", "enum_specifier",
            "enum_declaration", "enum_item", "var_declaration", "const_declaration"
        };
        for (const std::string_view kind : valid)
        {
            EXPECT_TRUE(isAstMemberOrTopLevelDeclKind(kind)) << kind;
        }

        EXPECT_FALSE(isAstMemberOrTopLevelDeclKind(""));
        EXPECT_FALSE(isAstMemberOrTopLevelDeclKind("return_statement"));
    }

    TEST_F(GraphRagTest, IsAstCallNodeKind_AllBranches)
    {
        EXPECT_TRUE(isAstCallNodeKind("call_expression"));
        EXPECT_TRUE(isAstCallNodeKind("call"));
        EXPECT_TRUE(isAstCallNodeKind("method_invocation"));
        EXPECT_TRUE(isAstCallNodeKind("invocation_expression"));

        EXPECT_FALSE(isAstCallNodeKind(""));
        EXPECT_FALSE(isAstCallNodeKind("function_definition"));
    }

    TEST_F(GraphRagTest, IsAstScopeWrapperKind_AllBranches)
    {
        EXPECT_TRUE(isAstScopeWrapperKind("namespace_definition"));
        EXPECT_TRUE(isAstScopeWrapperKind("declaration_list"));
        EXPECT_TRUE(isAstScopeWrapperKind("export_statement"));
        EXPECT_TRUE(isAstScopeWrapperKind("linkage_specification"));
        EXPECT_TRUE(isAstScopeWrapperKind("template_declaration"));

        EXPECT_FALSE(isAstScopeWrapperKind(""));
        EXPECT_FALSE(isAstScopeWrapperKind("compound_statement"));
    }

    // =========================================================================
    // 2. Text & AST Extraction Helpers
    // =========================================================================

    TEST_F(GraphRagTest, ComputeLineNumberAtOffset_MinMaxAndBoundaries)
    {
        EXPECT_EQ(computeLineNumberAtOffset("", 0ULL), 1U);
        EXPECT_EQ(computeLineNumberAtOffset("", std::numeric_limits<size_t>::max()), 1U);

        const std::string_view src{ "line1\nline2\nline3" };
        EXPECT_EQ(computeLineNumberAtOffset(src, 0ULL), 1U);
        EXPECT_EQ(computeLineNumberAtOffset(src, 5ULL), 1U); // on '\n'
        EXPECT_EQ(computeLineNumberAtOffset(src, 6ULL), 2U); // start of line2
        EXPECT_EQ(computeLineNumberAtOffset(src, 12ULL), 3U);
        EXPECT_EQ(computeLineNumberAtOffset(src, 9999ULL), 3U);
    }

    TEST_F(GraphRagTest, SliceNodeText_NullValidAndOutOfBounds)
    {
        const TSNode nullNode{};
        EXPECT_EQ(sliceNodeText("int x = 1;", nullNode), "");

        const std::string src{ "int value = 42;" };
        const ParsedTree pt{ parseCpp(src) };
        const TSNode numNode{ findFirstNodeOfKind(pt.root(), "number_literal") };
        ASSERT_FALSE(ts_node_is_null(numNode));

        EXPECT_EQ(sliceNodeText(src, numNode), "42");
        EXPECT_EQ(sliceNodeText("", numNode), "");
        EXPECT_EQ(sliceNodeText("int", numNode), "");
        EXPECT_EQ(sliceNodeText(std::string_view{ src }.substr(0ULL, 13ULL), numNode), "4");
    }

    TEST_F(GraphRagTest, TrimContextWhitespace_AllBranches)
    {
        EXPECT_EQ(trimContextWhitespace(""), "");
        EXPECT_EQ(trimContextWhitespace(" \t\r\n "), "");
        EXPECT_EQ(trimContextWhitespace("exact"), "exact");
        EXPECT_EQ(trimContextWhitespace(" \n\t hello world \r\n "), "hello world");
    }

    TEST_F(GraphRagTest, ExtractAstNodeName_NullFunctionQualifiedClassAndMember)
    {
        const TSNode nullNode{};
        EXPECT_EQ(extractAstNodeName("int f() {}", nullNode), "");

        const std::string src{
            "namespace ns {\n"
            "class Widget {\n"
            "public:\n"
            "    ~Widget() {}\n"
            "    void run();\n"
            "};\n"
            "void Widget::run() { obj.compute(); }\n"
            "}\n"
        };
        const ParsedTree pt{ parseCpp(src) };

        const TSNode clsNode{ findFirstNodeOfKind(pt.root(), "class_specifier") };
        ASSERT_FALSE(ts_node_is_null(clsNode));
        EXPECT_EQ(extractAstNodeName(src, clsNode), "Widget");

        const TSNode fieldExpr{ findFirstNodeOfKind(pt.root(), "field_expression") };
        ASSERT_FALSE(ts_node_is_null(fieldExpr));
        EXPECT_EQ(extractAstNodeName(src, fieldExpr), "compute");

        const TSNode qualId{ findFirstNodeOfKind(pt.root(), "qualified_identifier") };
        ASSERT_FALSE(ts_node_is_null(qualId));
        EXPECT_EQ(extractAstNodeName(src, qualId), "run");
    }

    TEST_F(GraphRagTest, ExtractFunctionSignature_NullBodyNoBodyAndEmptySource)
    {
        const TSNode nullNode{};
        EXPECT_EQ(extractFunctionSignature("void f() {}", nullNode), "");

        const std::string src{
            "int compute(int a, int b) {\n"
            "    int hidden_body = a + b;\n"
            "    return hidden_body;\n"
            "}\n"
        };
        const ParsedTree pt{ parseCpp(src) };
        const TSNode fnNode{ findFirstNodeOfKind(pt.root(), "function_definition") };
        ASSERT_FALSE(ts_node_is_null(fnNode));

        EXPECT_EQ(extractFunctionSignature(src, fnNode), "int compute(int a, int b)");
        EXPECT_EQ(extractFunctionSignature("", fnNode), "");
    }

    TEST_F(GraphRagTest, ExtractClassOutline_NullForwardDeclAndFullClassWithoutBodies)
    {
        const TSNode nullNode{};
        EXPECT_EQ(extractClassOutline("class A {};", nullNode), "");

        // Forward declaration (no body)
        {
            const std::string fwdSrc{ "class ForwardOnly;" };
            const ParsedTree pt{ parseCpp(fwdSrc) };
            const TSNode clsNode{ findFirstNodeOfKind(pt.root(), "class_specifier") };
            ASSERT_FALSE(ts_node_is_null(clsNode));
            EXPECT_EQ(extractClassOutline(fwdSrc, clsNode), "class ForwardOnly;");
        }

        // Full class with access specifiers, fields, inline method, template method, and nested struct
        {
            const std::string clsSrc{
                "class Engine {\n"
                "public:\n"
                "    struct Config { int threads; };\n"
                "    int m_count{ 0 };\n"
                "    int run(int x) {\n"
                "        int SECRET_IMPL_DETAIL = x * 2;\n"
                "        return SECRET_IMPL_DETAIL;\n"
                "    }\n"
                "    template <typename T>\n"
                "    T identity(T v) { return v; }\n"
                "private:\n"
                "    bool m_ready{ false };\n"
                "};\n"
            };
            const ParsedTree pt{ parseCpp(clsSrc) };
            const TSNode clsNode{ findFirstNodeOfKind(pt.root(), "class_specifier") };
            ASSERT_FALSE(ts_node_is_null(clsNode));

            const std::string outline{ extractClassOutline(clsSrc, clsNode) };
            EXPECT_NE(outline.find("class Engine"), std::string::npos);
            EXPECT_NE(outline.find("public:"), std::string::npos);
            EXPECT_NE(outline.find("struct Config;"), std::string::npos);
            EXPECT_NE(outline.find("int m_count{ 0 };"), std::string::npos);
            EXPECT_NE(outline.find("int run(int x);"), std::string::npos);
            EXPECT_NE(outline.find("T identity(T v);"), std::string::npos);
            EXPECT_NE(outline.find("private:"), std::string::npos);
            EXPECT_NE(outline.find("bool m_ready{ false };"), std::string::npos);
            EXPECT_EQ(outline.find("SECRET_IMPL_DETAIL"), std::string::npos);
        }
    }

    TEST_F(GraphRagTest, ExtractFileOutline_NullEmptyAndNamespaceWithDecls)
    {
        const TSNode nullNode{};
        EXPECT_EQ(extractFileOutline("int x = 1;", nullNode), "");

        const std::string src{
            "namespace app {\n"
            "constexpr int kLimit = 10;\n"
            "struct Point {\n"
            "    int x;\n"
            "    int norm() { return x * x; }\n"
            "};\n"
            "int helper(int a) {\n"
            "    int HIDDEN_BODY = a + 1;\n"
            "    return HIDDEN_BODY;\n"
            "}\n"
            "}\n"
        };
        const ParsedTree pt{ parseCpp(src) };

        EXPECT_EQ(extractFileOutline("", pt.root()), "");

        const std::string outline{ extractFileOutline(src, pt.root()) };
        EXPECT_NE(outline.find("constexpr int kLimit = 10;"), std::string::npos);
        EXPECT_NE(outline.find("struct Point"), std::string::npos);
        EXPECT_NE(outline.find("int norm();"), std::string::npos);
        EXPECT_NE(outline.find("int helper(int a);"), std::string::npos);
        EXPECT_EQ(outline.find("HIDDEN_BODY"), std::string::npos);
        EXPECT_EQ(outline.find("x * x"), std::string::npos);
    }

    TEST_F(GraphRagTest, ExtractDirectCalleeNames_NullEmptyNoneUniqueAndMemberCalls)
    {
        const TSNode nullNode{};
        EXPECT_TRUE(extractDirectCalleeNames("void f() { g(); }", nullNode).empty());

        const std::string src{
            "void noCalls() { int x = 1; }\n"
            "void withCalls() {\n"
            "    alpha();\n"
            "    obj.beta(1);\n"
            "    ns::gamma();\n"
            "    alpha();\n"
            "}\n"
        };
        const ParsedTree pt{ parseCpp(src) };
        EXPECT_TRUE(extractDirectCalleeNames("", pt.root()).empty());

        const TSNode firstFn{ ts_node_named_child(pt.root(), 0U) };
        EXPECT_TRUE(extractDirectCalleeNames(src, firstFn).empty());

        const TSNode secondFn{ ts_node_named_child(pt.root(), 1U) };
        const std::vector<std::string> callees{ extractDirectCalleeNames(src, secondFn) };
        EXPECT_EQ(callees, (std::vector<std::string>{ "alpha", "beta", "gamma" }));
    }

    // =========================================================================
    // 3. Formatting & Token Budget Helpers
    // =========================================================================

    TEST_F(GraphRagTest, FormatContextScopeLabel_AllBranches)
    {
        EXPECT_EQ(formatContextScopeLabel(ContextScope::None), "none");
        EXPECT_EQ(formatContextScopeLabel(ContextScope::File), "file");
        EXPECT_EQ(formatContextScopeLabel(ContextScope::Class), "class");
        EXPECT_EQ(formatContextScopeLabel(ContextScope::Function), "function");
        EXPECT_EQ(formatContextScopeLabel(static_cast<ContextScope>(255)), "none");
    }

    TEST_F(GraphRagTest, FormatViolationKindLabel_AllBranches)
    {
        EXPECT_EQ(formatViolationKindLabel(ViolationKind::DirectedDiamond), "directed_diamond");
        EXPECT_EQ(formatViolationKindLabel(ViolationKind::DuplicateCall), "duplicate_call");
        EXPECT_EQ(formatViolationKindLabel(ViolationKind::PureLinearChain), "pure_linear_chain");
        EXPECT_EQ(formatViolationKindLabel(ViolationKind::ShortFunction), "short_function");
        EXPECT_EQ(formatViolationKindLabel(static_cast<ViolationKind>(255)), "unknown");
    }

    TEST_F(GraphRagTest, FormatCallDepthTrace_EmptyFiniteAndInfinite)
    {
        EXPECT_EQ(formatCallDepthTrace({}, 0U, false), "max_call_depth=0");
        EXPECT_EQ(
            formatCallDepthTrace({ "foo", "bar", "baz" }, 2U, false),
            "max_call_depth=2 trace=foo -> bar -> baz");
        EXPECT_EQ(
            formatCallDepthTrace({ "recA", "recB", "recA" }, 99U, true),
            "max_call_depth=infinite trace=recA -> recB -> recA");
    }

    TEST_F(GraphRagTest, TruncateContextToTokenBudget_MinMaxUtf8AndMarkerBranches)
    {
        bool truncated{ true };

        // Empty text -> never truncated
        EXPECT_EQ(truncateContextToTokenBudget("", 10U, truncated), "");
        EXPECT_FALSE(truncated);

        // Zero budget on non-empty text -> truncated to empty
        EXPECT_EQ(truncateContextToTokenBudget("hello", 0U, truncated), "");
        EXPECT_TRUE(truncated);

        // Within budget -> unchanged
        EXPECT_EQ(truncateContextToTokenBudget("short text", 100U, truncated), "short text");
        EXPECT_FALSE(truncated);

        // Tiny budget (maxBytes <= marker size) -> hard slice without marker
        const std::string longText(200ULL, 'A');
        const std::string tinyCut{ truncateContextToTokenBudget(longText, 2U, truncated) };
        EXPECT_TRUE(truncated);
        EXPECT_EQ(tinyCut.size(), 8ULL);
        EXPECT_EQ(tinyCut.find("truncated"), std::string::npos);

        // Medium budget -> appends truncation marker
        const std::string medCut{ truncateContextToTokenBudget(longText, 20U, truncated) };
        EXPECT_TRUE(truncated);
        EXPECT_NE(medCut.find("[context truncated to token budget]"), std::string::npos);
        EXPECT_LE(medCut.size(), 80ULL);

        // Multi-byte UTF-8 boundary: never splits inside a 4-byte emoji
        std::string utf8Text(42ULL, 'x');
        utf8Text += "🚀";
        utf8Text.append(80ULL, 'y');
        const std::string utf8Cut{ truncateContextToTokenBudget(utf8Text, 21U, truncated) };
        EXPECT_TRUE(truncated);
        const size_t markerPos{ utf8Cut.find("\n... [context truncated") };
        ASSERT_NE(markerPos, std::string::npos);
        if (markerPos > 0ULL)
        {
            const unsigned char lastBeforeMarker{ static_cast<unsigned char>(utf8Cut[markerPos - 1ULL]) };
            EXPECT_NE(lastBeforeMarker & 0xC0U, 0xC0U);
        }
    }

    // =========================================================================
    // 4. End-to-End buildGraphRagContext: Scopes, Opt-Outs, Budgets & Edge Cases
    // =========================================================================

    TEST_F(GraphRagTest, BuildGraphRagContext_DisabledAndNullLanguageBranches)
    {
        // Master switch disabled -> empty packet
        {
            GraphRagRequest req{};
            req.m_source = "void f() {}";
            req.m_filePath = "a.cpp";
            req.m_tsLanguage = tree_sitter_cpp();
            req.m_contextConfig.m_enabled = false;

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::None);
            EXPECT_TRUE(pkt.m_promptBlock.empty());
            EXPECT_EQ(pkt.m_estimatedTokens, 0U);
        }

        // Null language + empty source + null metrics -> ContextScope::None
        {
            GraphRagRequest req{};
            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::None);
            EXPECT_TRUE(pkt.m_promptBlock.empty());
        }

        // Null language + non-empty source + metrics -> fallback File scope
        {
            GraphRagFileMetrics fm{};
            fm.m_totalComplexity = 7U;
            fm.m_duplicationPercent = 12.5f;

            GraphRagRequest req{};
            req.m_source = "plain text";
            req.m_filePath = "notes.txt";
            req.m_fileMetrics = &fm;

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::File);
            EXPECT_EQ(pkt.m_scopeName, "notes.txt");
            EXPECT_TRUE(pkt.m_astContext.empty());
            EXPECT_NE(pkt.m_metricsContext.find("file_total_complexity=7"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("file_duplication_percent=12.5%"), std::string::npos);
        }
    }

    TEST_F(GraphRagTest, BuildGraphRagContext_FunctionClassAndFileScopes)
    {
        const std::string src{
            "int g_flag = 1;\n"
            "class Worker {\n"
            "public:\n"
            "    int m_id{ 0 };\n"
            "    int execute(int x) {\n"
            "        int y = helper(x);\n"
            "        return y + 1;\n"
            "    }\n"
            "};\n"
            "int standalone() { return 0; }\n"
        };

        GraphRagFileMetrics fm{};
        fm.m_totalComplexity = 15U;
        fm.m_duplicationPercent = 8.0f;
        fm.m_functions = {
            GraphRagFunctionMetrics{ "execute", 5U, 8U, 4U, 2U, false, { "execute", "helper", "leaf" }, 2U },
            GraphRagFunctionMetrics{ "standalone", 10U, 10U, 1U, 0U, false, {}, 0U }
        };
        fm.m_violations = {
            GraphRagViolation{ ViolationKind::DirectedDiamond, "execute", 6U, "Diamond call" },
            GraphRagViolation{ ViolationKind::ShortFunction, "standalone", 10U, "Too short" }
        };

        const std::vector<GraphRagSymbol> symbols{
            GraphRagSymbol{ "helper", "int helper(int v)", "util.h", 12U },
            GraphRagSymbol{ "helper", "int helper(int v)", "util.h", 12U }, // duplicate entry deduplicated
            GraphRagSymbol{ "leaf", "void leaf()", "leaf.h", 4U },
            GraphRagSymbol{ "unrelated", "void unrelated()", "other.h", 1U }
        };

        // 1. Cursor inside Worker::execute -> Function scope
        {
            GraphRagRequest req{};
            req.m_source = src;
            req.m_filePath = "worker.cpp";
            req.m_cursorOffset = src.find("helper(x)");
            req.m_tsLanguage = tree_sitter_cpp();
            req.m_fileMetrics = &fm;
            req.m_symbols = &symbols;

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::Function);
            EXPECT_EQ(pkt.m_scopeName, "execute");
            EXPECT_EQ(pkt.m_cursorLine, 6U);
            EXPECT_NE(pkt.m_astContext.find("int y = helper(x);"), std::string::npos);
            EXPECT_NE(pkt.m_calleeContext.find("int helper(int v) (util.h:12)"), std::string::npos);
            EXPECT_NE(pkt.m_calleeContext.find("void leaf() (leaf.h:4)"), std::string::npos);
            EXPECT_EQ(pkt.m_calleeContext.find("unrelated"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("cyclomatic_complexity=4"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("max_call_depth=2 trace=execute -> helper -> leaf"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("duplicate_lines=2"), std::string::npos);
            EXPECT_NE(pkt.m_violationsContext.find("[directed_diamond]"), std::string::npos);
            EXPECT_EQ(pkt.m_violationsContext.find("[short_function]"), std::string::npos);
            EXPECT_FALSE(pkt.m_truncated);
            EXPECT_GT(pkt.m_estimatedTokens, 0U);
        }

        // 2. Cursor on Worker::m_id -> Class scope (no method body)
        {
            GraphRagRequest req{};
            req.m_source = src;
            req.m_filePath = "worker.cpp";
            req.m_cursorOffset = src.find("m_id");
            req.m_tsLanguage = tree_sitter_cpp();
            req.m_fileMetrics = &fm;
            req.m_symbols = &symbols;

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::Class);
            EXPECT_EQ(pkt.m_scopeName, "Worker");
            EXPECT_NE(pkt.m_astContext.find("int m_id{ 0 };"), std::string::npos);
            EXPECT_NE(pkt.m_astContext.find("int execute(int x);"), std::string::npos);
            EXPECT_EQ(pkt.m_astContext.find("helper(x)"), std::string::npos);
            EXPECT_TRUE(pkt.m_calleeContext.empty());
            EXPECT_NE(pkt.m_metricsContext.find("class_total_complexity=4"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("class_duplicate_lines=2"), std::string::npos);
            EXPECT_NE(pkt.m_violationsContext.find("[directed_diamond]"), std::string::npos);
            EXPECT_EQ(pkt.m_violationsContext.find("[short_function]"), std::string::npos);
        }

        // 3. Cursor at top-level g_flag -> File scope (all declarations, no bodies, all violations)
        {
            GraphRagRequest req{};
            req.m_source = src;
            req.m_filePath = "worker.cpp";
            req.m_cursorOffset = src.find("g_flag");
            req.m_tsLanguage = tree_sitter_cpp();
            req.m_fileMetrics = &fm;

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::File);
            EXPECT_EQ(pkt.m_scopeName, "worker.cpp");
            EXPECT_NE(pkt.m_astContext.find("int g_flag = 1;"), std::string::npos);
            EXPECT_NE(pkt.m_astContext.find("int standalone();"), std::string::npos);
            EXPECT_EQ(pkt.m_astContext.find("helper(x)"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("file_total_complexity=15"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("file_duplication_percent=8.0%"), std::string::npos);
            EXPECT_NE(pkt.m_violationsContext.find("[directed_diamond]"), std::string::npos);
            EXPECT_NE(pkt.m_violationsContext.find("[short_function]"), std::string::npos);
        }
    }

    TEST_F(GraphRagTest, BuildGraphRagContext_OptOutsInfiniteDepthAndTokenBudgets)
    {
        const std::string src{
            "class Loop {\n"
            "    int x;\n"
            "    void rec() { rec(); }\n"
            "};\n"
        };

        GraphRagFileMetrics fm{};
        fm.m_totalComplexity = 5U;
        fm.m_duplicationPercent = 20.0f;
        fm.m_functions = {
            GraphRagFunctionMetrics{ "rec", 3U, 3U, 2U, 0U, true, { "rec", "rec" }, 1U }
        };
        fm.m_violations = {
            GraphRagViolation{ ViolationKind::DuplicateCall, "rec", 3U, "Recursive duplicate" }
        };

        // Infinite call depth branch at Class scope + individual opt-outs
        {
            GraphRagRequest req{};
            req.m_source = src;
            req.m_filePath = "loop.cpp";
            req.m_cursorOffset = src.find("int x");
            req.m_tsLanguage = tree_sitter_cpp();
            req.m_fileMetrics = &fm;
            req.m_contextConfig.m_includeAst = false;
            req.m_contextConfig.m_includeCodeComplexity = false;
            req.m_contextConfig.m_includeDuplicateCode = false;
            req.m_contextConfig.m_violationDuplicateCall = false;
            req.m_maxTokens = 0U; // unbounded branch

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_EQ(pkt.m_scope, ContextScope::Class);
            EXPECT_TRUE(pkt.m_astContext.empty());
            EXPECT_TRUE(pkt.m_violationsContext.empty());
            EXPECT_EQ(pkt.m_metricsContext.find("class_total_complexity"), std::string::npos);
            EXPECT_EQ(pkt.m_metricsContext.find("class_duplicate_lines"), std::string::npos);
            EXPECT_NE(pkt.m_metricsContext.find("max_call_depth=infinite trace=rec -> rec"), std::string::npos);
            EXPECT_FALSE(pkt.m_truncated);
        }

        // Tight token budget forces truncation + out-of-bounds cursor offset clamps safely
        {
            GraphRagRequest req{};
            req.m_source = src;
            req.m_filePath = "loop.cpp";
            req.m_cursorOffset = std::numeric_limits<size_t>::max();
            req.m_tsLanguage = tree_sitter_cpp();
            req.m_fileMetrics = &fm;
            req.m_maxTokens = 15U;

            const GraphRagPacket pkt{ buildGraphRagContext(req) };
            EXPECT_TRUE(pkt.m_truncated);
            EXPECT_NE(pkt.m_promptBlock.find("[context truncated to token budget]"), std::string::npos);
        }
    }
}