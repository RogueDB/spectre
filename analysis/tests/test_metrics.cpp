#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "analysis/metrics.h"
#include "ast/ast.h"

namespace rogue
{
    TSNode findFirstNodeByKind(const TSNode root, const std::string_view targetKind) noexcept
    {
        if(ts_node_is_null(root)) return TSNode{};

        if(std::string_view{ ts_node_type(root) } == targetKind) return root;

        const uint32_t count{ ts_node_child_count(root) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode found{ findFirstNodeByKind(ts_node_child(root, i), targetKind) };
            if(!ts_node_is_null(found)) return found;
        }
        return TSNode{};
    }

    // =========================================================================
    // 1. Struct Methods & State Helpers
    // =========================================================================

    TEST(MetricsTest, FunctionMetricsHasInfiniteCallDepth)
    {
        FunctionMetrics fn{};
        EXPECT_FALSE(fn.hasInfiniteCallDepth());

        fn.m_maxCallDepth = 0U;
        EXPECT_FALSE(fn.hasInfiniteCallDepth());

        fn.m_maxCallDepth = kInfiniteCallDepth - 1U;
        EXPECT_FALSE(fn.hasInfiniteCallDepth());

        fn.m_maxCallDepth = kInfiniteCallDepth;
        EXPECT_TRUE(fn.hasInfiniteCallDepth());
    }

    TEST(MetricsTest, FileAndRepoDuplicationRatio)
    {
        FileAnalysisResult file{};
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 0.0);

        file.m_totalAstTokens = 100ULL;
        file.m_duplicatedAstTokens = 0ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 0.0);

        file.m_duplicatedAstTokens = 25ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 0.25);

        file.m_duplicatedAstTokens = 100ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 1.0);

        RepoAnalysisResult repo{};
        EXPECT_DOUBLE_EQ(repo.duplicationRatio(), 0.0);

        repo.m_totalAstTokens = 200ULL;
        repo.m_duplicatedAstTokens = 50ULL;
        EXPECT_DOUBLE_EQ(repo.duplicationRatio(), 0.25);
    }

    TEST(MetricsTest, RepoAnalysisStateLifecycleAndLookups)
    {
        RepoAnalysisState state{};
        EXPECT_FALSE(state.m_valid);
        EXPECT_TRUE(state.m_dirty);
        EXPECT_EQ(state.findFile("a.cpp"), nullptr);

        EXPECT_EQ(state.findEnclosingFunction("a.cpp", 1U), nullptr);

        const WindowMetricsSnapshot emptySnap{ state.snapshotForCursor("a.cpp", 1U) };
        EXPECT_FALSE(emptySnap.m_inFunction);
        EXPECT_EQ(emptySnap.m_fileComplexity, 0U);

        FileAnalysisResult file{};
        file.m_filePath = "src/engine.cpp";
        file.m_totalComplexity = 7U;
        file.m_totalAstTokens = 100ULL;

        file.m_duplicatedAstTokens = 10ULL;

        FunctionMetrics outer{};
        outer.m_name = "outer";
        outer.m_startLine = 10U;
        outer.m_endLine = 40U;

        outer.m_cyclomaticComplexity = 5U;
        outer.m_maxCallDepth = 2U;

        FunctionMetrics inner{};
        inner.m_name = "inner";
        inner.m_startLine = 15U;
        inner.m_endLine = 25U;

        inner.m_cyclomaticComplexity = 2U;
        inner.m_maxCallDepth = kInfiniteCallDepth;

        file.m_functions.push_back(outer);
        file.m_functions.push_back(inner);

        RepoAnalysisResult res{};
        res.m_files.push_back(file);

        state.setResult("/repo", std::move(res));
        EXPECT_TRUE(state.m_valid);
        EXPECT_FALSE(state.m_dirty);
        EXPECT_EQ(state.m_generation, 1ULL);

        // Invalid / empty path lookups
        EXPECT_EQ(state.findFile(""), nullptr);
        EXPECT_EQ(state.findFile("missing.cpp"), nullptr);
        EXPECT_EQ(state.findEnclosingFunction("src/engine.cpp", 0U), nullptr);
        EXPECT_EQ(state.findEnclosingFunction("src/engine.cpp", 9U), nullptr);

        EXPECT_EQ(state.findEnclosingFunction("src/engine.cpp", 41U), nullptr);

        // Valid relative & absolute path lookups
        EXPECT_NE(state.findFile("src/engine.cpp"), nullptr);
        EXPECT_NE(state.findFile("./src/engine.cpp"), nullptr);
        EXPECT_NE(state.findFile("/repo/src/engine.cpp"), nullptr);

        // Nested span picks tightest enclosing function
        const FunctionMetrics* atOuter{ state.findEnclosingFunction("src/engine.cpp", 12U) };
        ASSERT_NE(atOuter, nullptr);
        EXPECT_EQ(atOuter->m_name, "outer");

        const FunctionMetrics* atInner{ state.findEnclosingFunction("src/engine.cpp", 20U) };
        ASSERT_NE(atInner, nullptr);
        EXPECT_EQ(atInner->m_name, "inner");

        // Snapshot at cursor
        const WindowMetricsSnapshot snap{ state.snapshotForCursor("src/engine.cpp", 20U) };
        EXPECT_TRUE(snap.m_inFunction);
        EXPECT_EQ(snap.m_functionName, "inner");
        EXPECT_EQ(snap.m_functionComplexity, 2U);

        EXPECT_TRUE(snap.m_functionCallDepthInfinite);
        EXPECT_EQ(snap.m_fileComplexity, 7U);
        EXPECT_FLOAT_EQ(snap.m_duplicatePercent, 10.0f);

        state.clear();
        EXPECT_FALSE(state.m_valid);
        EXPECT_TRUE(state.m_dirty);
        EXPECT_EQ(state.m_generation, 2ULL);

        EXPECT_EQ(state.findFile("src/engine.cpp"), nullptr);
    }

    // =========================================================================
    // 2. Path, Formatting & Hashing Leaves
    // =========================================================================

    TEST(MetricsTest, NormalizeAnalysisPath)
    {
        EXPECT_EQ(normalizeAnalysisPath(""), "");
        EXPECT_EQ(normalizeAnalysisPath("."), "");
        EXPECT_EQ(normalizeAnalysisPath("./"), "");
        EXPECT_EQ(normalizeAnalysisPath("./a/b/../c.cpp"), "a/c.cpp");

        EXPECT_EQ(normalizeAnalysisPath("src\\sub\\file.cpp"), "src/sub/file.cpp");
        EXPECT_EQ(normalizeAnalysisPath("/work/repo/src/a.cpp", "/work/repo"), "src/a.cpp");
        EXPECT_EQ(normalizeAnalysisPath("/other/dir/a.cpp", "/work/repo"), "/other/dir/a.cpp");
    }

    TEST(MetricsTest, FormatCallDepth)
    {
        EXPECT_EQ(formatCallDepth(0U), "0");
        EXPECT_EQ(formatCallDepth(1U), "1");
        EXPECT_EQ(formatCallDepth(42U), "42");
        EXPECT_EQ(formatCallDepth(kInfiniteCallDepth - 1U), std::to_string(kInfiniteCallDepth - 1U));

        EXPECT_EQ(formatCallDepth(kInfiniteCallDepth), "inf");
    }

    TEST(MetricsTest, HashAstTokenFnv1a)
    {
        constexpr uint64_t kBasis{ 14695981039346656037ULL };
        EXPECT_EQ(hashAstTokenFnv1a(""), kBasis);
        EXPECT_NE(hashAstTokenFnv1a("foo"), hashAstTokenFnv1a("bar"));
        EXPECT_EQ(hashAstTokenFnv1a("foo"), hashAstTokenFnv1a("foo"));

        EXPECT_NE(hashAstTokenFnv1a("foo", 1ULL), hashAstTokenFnv1a("foo", 2ULL));
    }

    TEST(MetricsTest, PowRollingCloneBase)
    {
        EXPECT_EQ(powRollingCloneBase(0ULL), 1ULL);
        const uint64_t base1{ powRollingCloneBase(1ULL) };
        EXPECT_EQ(base1, 0x9E3779B185EBCA87ULL);
        EXPECT_EQ(powRollingCloneBase(2ULL), base1 * base1);

        EXPECT_EQ(powRollingCloneBase(3ULL), base1 * base1 * base1);
    }

    // =========================================================================
    // 3. Language-Agnostic Kind & Lexical Predicates
    // =========================================================================

    TEST(MetricsTest, KindClassificationPredicates)
    {
        // Comments
        EXPECT_TRUE(isMetricCommentKind("comment"));
        EXPECT_TRUE(isMetricCommentKind("line_comment"));
        EXPECT_TRUE(isMetricCommentKind("block_comment"));
        EXPECT_FALSE(isMetricCommentKind(""));

        EXPECT_FALSE(isMetricCommentKind("identifier"));

        // Imports
        EXPECT_TRUE(isMetricImportKind("preproc_include"));
        EXPECT_TRUE(isMetricImportKind("import_statement"));
        EXPECT_TRUE(isMetricImportKind("use_declaration"));
        EXPECT_TRUE(isMetricImportKind("using_directive"));

        EXPECT_FALSE(isMetricImportKind(""));
        EXPECT_FALSE(isMetricImportKind("declaration"));

        // Functions
        EXPECT_TRUE(isMetricFunctionKind("function_definition"));
        EXPECT_TRUE(isMetricFunctionKind("method_declaration"));
        EXPECT_TRUE(isMetricFunctionKind("function_item"));
        EXPECT_TRUE(isMetricFunctionKind("lambda_expression"));

        EXPECT_TRUE(isMetricFunctionKind("arrow_function"));
        EXPECT_FALSE(isMetricFunctionKind(""));
        EXPECT_FALSE(isMetricFunctionKind("call_expression"));

        // Type scopes
        EXPECT_TRUE(isMetricTypeScopeKind("class_specifier"));
        EXPECT_TRUE(isMetricTypeScopeKind("struct_specifier"));
        EXPECT_TRUE(isMetricTypeScopeKind("class_declaration"));
        EXPECT_TRUE(isMetricTypeScopeKind("impl_item"));

        EXPECT_TRUE(isMetricTypeScopeKind("trait_item"));
        EXPECT_FALSE(isMetricTypeScopeKind(""));
        EXPECT_FALSE(isMetricTypeScopeKind("function_definition"));

        // Branches
        EXPECT_TRUE(isMetricBranchKind("if_statement"));
        EXPECT_TRUE(isMetricBranchKind("elif_clause"));
        EXPECT_TRUE(isMetricBranchKind("for_range_loop"));
        EXPECT_TRUE(isMetricBranchKind("match_arm"));

        EXPECT_TRUE(isMetricBranchKind("ternary_expression"));
        EXPECT_FALSE(isMetricBranchKind(""));
        EXPECT_FALSE(isMetricBranchKind("else_clause"));

        // Statements
        EXPECT_TRUE(isMetricStatementKind("declaration"));
        EXPECT_TRUE(isMetricStatementKind("let_declaration"));
        EXPECT_TRUE(isMetricStatementKind("return_statement"));
        EXPECT_TRUE(isMetricStatementKind("short_var_declaration"));

        EXPECT_FALSE(isMetricStatementKind(""));
        EXPECT_FALSE(isMetricStatementKind("comment"));

        // Calls & Member Access
        EXPECT_TRUE(isMetricCallKind("call_expression"));
        EXPECT_TRUE(isMetricCallKind("call"));
        EXPECT_TRUE(isMetricCallKind("method_invocation"));
        EXPECT_TRUE(isMetricCallKind("invocation_expression"));

        EXPECT_FALSE(isMetricCallKind(""));

        EXPECT_TRUE(isMetricMemberAccessKind("field_expression"));
        EXPECT_TRUE(isMetricMemberAccessKind("member_expression"));
        EXPECT_TRUE(isMetricMemberAccessKind("selector_expression"));
        EXPECT_TRUE(isMetricMemberAccessKind("attribute"));

        EXPECT_FALSE(isMetricMemberAccessKind(""));

        // Literals
        EXPECT_TRUE(isMetricStringKind("string_literal"));
        EXPECT_TRUE(isMetricStringKind("template_string"));
        EXPECT_FALSE(isMetricStringKind("identifier"));

        EXPECT_TRUE(isMetricNumberKind("number_literal"));
        EXPECT_TRUE(isMetricNumberKind("integer_literal"));
        EXPECT_FALSE(isMetricNumberKind("string"));

        EXPECT_TRUE(isMetricBoolOrNullKind("true"));
        EXPECT_TRUE(isMetricBoolOrNullKind("nullptr"));
        EXPECT_TRUE(isMetricBoolOrNullKind("none"));
        EXPECT_FALSE(isMetricBoolOrNullKind("identifier"));
    }

    TEST(MetricsTest, IsPureStylePunctuation)
    {
        EXPECT_TRUE(isPureStylePunctuation(""));
        EXPECT_TRUE(isPureStylePunctuation("{}"));
        EXPECT_TRUE(isPureStylePunctuation("()[];,:"));
        EXPECT_FALSE(isPureStylePunctuation("a"));

        EXPECT_FALSE(isPureStylePunctuation("{ a }"));
        EXPECT_FALSE(isPureStylePunctuation("+"));
    }

    TEST(MetricsTest, UnqualifiedSymbolTailAndScopeHead)
    {
        EXPECT_EQ(unqualifiedSymbolTail(""), "");
        EXPECT_EQ(unqualifiedSymbolTail("foo"), "foo");
        EXPECT_EQ(unqualifiedSymbolTail("A::B::foo"), "foo");
        EXPECT_EQ(unqualifiedSymbolTail("mod.Cls.bar"), "bar");

        EXPECT_EQ(unqualifiedSymbolTail("trailing::"), "trailing::");

        EXPECT_EQ(symbolScopeHead(""), "");
        EXPECT_EQ(symbolScopeHead("foo"), "");
        EXPECT_EQ(symbolScopeHead("A::B::foo"), "A::B");
        EXPECT_EQ(symbolScopeHead("mod.bar"), "mod");
    }

    // =========================================================================
    // 4. AST Extraction Leaves (Null Safety + Multi-Language Valid Cases)
    // =========================================================================

    TEST(MetricsTest, IsMetricPlainElse)
    {
    	TSNode nullNode{};
        EXPECT_FALSE(isMetricPlainElse(nullNode, "if_statement"));
        EXPECT_FALSE(isMetricPlainElse(nullNode, "else_clause"));

        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kElseIf{ "void f(int x) { if (x == 1) {} else if (x == 2) {} }" };
        const TSTreePtr tree1{ parseSourceOnce(parser.get(), Language::Cpp, kElseIf) };
        const TSNode elseIfNode{ findFirstNodeByKind(ts_tree_root_node(tree1.get()), "else_clause") };

        ASSERT_FALSE(ts_node_is_null(elseIfNode));
        EXPECT_FALSE(isMetricPlainElse(elseIfNode, "else_clause"));

        constexpr std::string_view kPlainElse{ "void f(int x) { if (x == 1) {} else {} }" };
        const TSTreePtr tree2{ parseSourceOnce(parser.get(), Language::Cpp, kPlainElse) };
        const TSNode plainElseNode{ findFirstNodeByKind(ts_tree_root_node(tree2.get()), "else_clause") };
        ASSERT_FALSE(ts_node_is_null(plainElseNode));

        EXPECT_TRUE(isMetricPlainElse(plainElseNode, "else_clause"));
    }

    TEST(MetricsTest, IsMetricSelfReceiverNode)
    {
        TSNode nullNode{};
        EXPECT_FALSE(isMetricSelfReceiverNode(nullNode, "this"));

        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{ "struct S { void f() { this->g(); other.g(); } void g(); };" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        const TSNode thisNode{ findFirstNodeByKind(ts_tree_root_node(tree.get()), "this") };

        const TSNode identNode{ findFirstNodeByKind(ts_tree_root_node(tree.get()), "identifier") };
        ASSERT_FALSE(ts_node_is_null(thisNode));
        ASSERT_FALSE(ts_node_is_null(identNode));

        EXPECT_TRUE(isMetricSelfReceiverNode(thisNode, kSrc));
        EXPECT_FALSE(isMetricSelfReceiverNode(identNode, kSrc));
    }

    TEST(MetricsTest, ExtractLeafTypeAndBindingAndRecordVariable)
    {
        TSNode nullNode{};
        EXPECT_EQ(extractLeafTypeIdentifierFromAst(nullNode, ""), "");
        EXPECT_EQ(extractBindingIdentifierFromAst(nullNode, ""), "");

        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{
            "void f(ns::Engine& eng, int x, std::vector<int> v) { CustomType localObj; }"
        };

        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        const TSNode root{ ts_tree_root_node(tree.get()) };

        std::unordered_map<std::string, std::string> bindings{};
        TSTreeCursor cursor{ ts_tree_cursor_new(root) };
        bool desc{ true };
        for(;;)
        {
            const TSNode n{ ts_tree_cursor_current_node(&cursor) };
            if(desc)
            {
                recordAstVariableBinding(n, kSrc, bindings);
                if(ts_tree_cursor_goto_first_child(&cursor)) continue;

                desc = false;
            }
            else
            {
                if(ts_tree_cursor_goto_next_sibling(&cursor))
                { desc = true; continue; }

                if(!ts_tree_cursor_goto_parent(&cursor)) break;
            }
        }
        ts_tree_cursor_delete(&cursor);

        EXPECT_EQ(bindings["eng"], "Engine");
        EXPECT_EQ(bindings["localObj"], "CustomType");
        EXPECT_FALSE(bindings.contains("x")); // primitive_type skipped
        EXPECT_FALSE(bindings.contains("v")); // template_type skipped
    }

    TEST(MetricsTest, ExtractAstFunctionIdentityAndParamCount)
    {
        TSParserPtr parser{ ts_parser_new() };

        // C++ out-of-line method with comments in parameter list
        constexpr std::string_view kCpp{ "void ns::Widget::draw(/*c*/ int a, int b) {}" };
        const TSTreePtr cppTree{ parseSourceOnce(parser.get(), Language::Cpp, kCpp) };
        const TSNode cppFn{ findFirstNodeByKind(ts_tree_root_node(cppTree.get()), "function_definition") };
        ASSERT_FALSE(ts_node_is_null(cppFn));

        std::string owner{};
        EXPECT_EQ(extractAstFunctionIdentity(cppFn, kCpp, "", owner), "Widget::draw");
        EXPECT_EQ(owner, "Widget");
        EXPECT_EQ(extractAstParamCount(cppFn, kCpp), 2U);

        // Python method excludes implicit `self`
        constexpr std::string_view kPy{ "class Box:\n    def resize(self, w, h):\n        return w + h\n" };
        const TSTreePtr pyTree{ parseSourceOnce(parser.get(), Language::Python, kPy) };
        const TSNode pyFn{ findFirstNodeByKind(ts_tree_root_node(pyTree.get()), "function_definition") };
        ASSERT_FALSE(ts_node_is_null(pyFn));

        std::string pyOwner{};
        EXPECT_EQ(extractAstFunctionIdentity(pyFn, kPy, "Box", pyOwner), "Box::resize");
        EXPECT_EQ(pyOwner, "Box");
        EXPECT_EQ(extractAstParamCount(pyFn, kPy), 2U);

        // Null list safety
        EXPECT_EQ(countAstNonCommentChildren(TSNode{}), 0U);
        EXPECT_EQ(extractAstParamCount(TSNode{}, ""), 0U);
    }

    TEST(MetricsTest, ExtractAstBranchTokenNodeAndCallSite)
    {
        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{
            "void f(Engine& e) { int y = (e.run(1, 2) > 0) ? 1 : 0; }"
        };

        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        const TSNode root{ ts_tree_root_node(tree.get()) };

        const TSNode condNode{ findFirstNodeByKind(root, "conditional_expression") };
        ASSERT_FALSE(ts_node_is_null(condNode));
        const TSNode qTok{ extractAstBranchTokenNode(condNode, "conditional_expression") };
        EXPECT_EQ(astNodeText(qTok, kSrc), "?");

        const TSNode callNode{ findFirstNodeByKind(root, "call_expression") };
        ASSERT_FALSE(ts_node_is_null(callNode));
        const std::vector<std::unordered_map<std::string, std::string>> varStack{
            { { "e", "Engine" } }
        };

        const CallSite site{ extractAstCallSite(callNode, kSrc, varStack) };
        EXPECT_EQ(site.m_callee, "run");
        EXPECT_EQ(site.m_receiverType, "Engine");
        EXPECT_EQ(site.m_argCount, 2U);

        EXPECT_TRUE(site.m_isExternalMemberCall);
    }

    // =========================================================================
    // 5. Call-Graph & Clone Aggregation Leaves
    // =========================================================================

    TEST(MetricsTest, HasNonOverlappingClonePair)
    {
        EXPECT_FALSE(hasNonOverlappingClonePair({}));
        EXPECT_FALSE(hasNonOverlappingClonePair({ CloneOccurrence{ "a.cpp", 1U, 5U, 0ULL, 10ULL } }));

        // Overlapping in same file -> false
        EXPECT_FALSE(hasNonOverlappingClonePair({ CloneOccurrence{ "a.cpp", 1U, 5U, 0ULL, 10ULL }, CloneOccurrence{ "a.cpp", 2U, 6U, 5ULL, 10ULL } }));

        // Adjacent non-overlapping in same file -> true
        EXPECT_TRUE(hasNonOverlappingClonePair({ CloneOccurrence{ "a.cpp", 1U, 5U, 0ULL, 10ULL }, CloneOccurrence{ "a.cpp", 6U, 10U, 10ULL, 10ULL } }));

        // Different files -> true even at same token offset
        EXPECT_TRUE(hasNonOverlappingClonePair({ CloneOccurrence{ "a.cpp", 1U, 5U, 0ULL, 10ULL }, CloneOccurrence{ "b.cpp", 1U, 5U, 0ULL, 10ULL } }));
    }

    TEST(MetricsTest, CollectReachableCallees)
    {
        // Cycle: 0 -> 1 -> 2 -> 0, isolated node 3
        const std::vector<std::vector<size_t>> adj{
            { 1ULL },
            { 2ULL },
            { 0ULL },
            {}
        };
        const auto r0{ collectReachableCallees(0ULL, adj) };

        EXPECT_EQ(r0.size(), 3ULL);
        EXPECT_TRUE(r0.contains(0ULL));
        EXPECT_TRUE(r0.contains(1ULL));
        EXPECT_TRUE(r0.contains(2ULL));

        EXPECT_FALSE(r0.contains(3ULL));

        const auto r3{ collectReachableCallees(3ULL, adj) };
        EXPECT_EQ(r3.size(), 1ULL);
        EXPECT_TRUE(r3.contains(3ULL));
    }

    TEST(MetricsTest, FormatViolationDiamondDiagram)
    {
        const std::string directBypass{ formatViolationDiamondDiagram("A", "B", "", "C") };
        EXPECT_NE(directBypass.find("A()"), std::string::npos);
        EXPECT_NE(directBypass.find("B()"), std::string::npos);
        EXPECT_NE(directBypass.find("C()"), std::string::npos);

        EXPECT_NE(directBypass.find("╰─"), std::string::npos);

        const std::string twoBranch{ formatViolationDiamondDiagram("A", "B", "C", "D") };
        EXPECT_NE(twoBranch.find("B()"), std::string::npos);
        EXPECT_NE(twoBranch.find("C()"), std::string::npos);
        EXPECT_NE(twoBranch.find("D()"), std::string::npos);
    }

    TEST(MetricsTest, LinkMatchingCallTargets)
    {
        FunctionMetrics f0{}; f0.m_name = "caller"; f0.m_paramCount = 0U;
        FunctionMetrics f1{}; f1.m_name = "target"; f1.m_paramCount = 2U;
        FunctionMetrics f2{}; f2.m_name = "target"; f2.m_paramCount = 1U;
        const std::vector<const FunctionMetrics*> fnPtrs{ &f0, &f1, &f2 };

        std::vector<std::vector<size_t>> adj(3ULL);
        std::vector<std::unordered_map<size_t, size_t>> counts(3ULL);
        std::vector<size_t> inDeg(3ULL, 0ULL);

        // Exact arity match picks f1 (2 params)
        EXPECT_TRUE(linkMatchingCallTargets(0ULL, { 1ULL, 2ULL }, fnPtrs, 2U, false, adj, counts, inDeg));
        ASSERT_EQ(adj[0].size(), 1ULL);
        EXPECT_EQ(adj[0][0], 1ULL);
        EXPECT_EQ(inDeg[1], 1ULL);

        EXPECT_EQ(counts[0][1], 1ULL);

        // Second call increments multiplicity without duplicating adjacency edge
        EXPECT_TRUE(linkMatchingCallTargets(0ULL, { 1ULL, 2ULL }, fnPtrs, 2U, false, adj, counts, inDeg));
        EXPECT_EQ(adj[0].size(), 1ULL);
        EXPECT_EQ(counts[0][1], 2ULL);

        // External member call with mismatched arity does NOT fallback
        EXPECT_FALSE(linkMatchingCallTargets(0ULL, { 1ULL }, fnPtrs, 5U, true, adj, counts, inDeg));
    }

    // =========================================================================
    // 6. End-to-End Entry Points: analyzeSyntaxTree, analyzeSourceWithParser,
    //    aggregateRepoAnalysis & computeRepoCallGraphAndViolations
    // =========================================================================

    TEST(MetricsTest, AnalyzeSyntaxTreeEmptyAndNullSafety)
    {
        const FileAnalysisResult emptySrc{ analyzeSyntaxTree("empty.cpp", "", nullptr) };
        EXPECT_EQ(emptySrc.m_totalLines, 0U);
        EXPECT_TRUE(emptySrc.m_functions.empty());

        const FileAnalysisResult nullTree{ analyzeSyntaxTree("null.cpp", "int x = 1;\n\n", nullptr) };
        EXPECT_EQ(nullTree.m_totalLines, 2U);
        EXPECT_TRUE(nullTree.m_functions.empty());

        TSParserPtr parser{ ts_parser_new() };
        const FileAnalysisResult noLang{ analyzeSourceWithParser(parser.get(), Language::None, "x.txt", "abc") };
        EXPECT_EQ(noLang.m_totalLines, 1U);
        EXPECT_TRUE(noLang.m_functions.empty());
    }

    TEST(MetricsTest, AnalyzeSourceComplexityAndLineAccounting)
    {
        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{
            "// header comment\n"
            "\n"
            "int compute(int a, int b) {\n"
            "    if (a > 0 && b > 0) {\n"
            "        return a + b;\n"
            "    } else if (a < 0) {\n"
            "        return -a;\n"
            "    } else {\n"
            "        return 0;\n"
            "    }\n"
            "}\n"
        };

        const FileAnalysisResult fa{ analyzeSourceWithParser(parser.get(), Language::Cpp, "calc.cpp", kSrc) };
        EXPECT_EQ(fa.m_totalLines, 11U);
        EXPECT_EQ(fa.m_commentLines, 1U);
        EXPECT_EQ(fa.m_blankLines, 1U);

        ASSERT_EQ(fa.m_functions.size(), 1ULL);
        EXPECT_EQ(fa.m_functions[0].m_name, "compute");
        // if (+1), && (+1), else if (+1), plain else (+1) = 4
        EXPECT_EQ(fa.m_functions[0].m_cyclomaticComplexity, 4U);
        EXPECT_EQ(fa.m_totalComplexity, 4U);
    }

    TEST(MetricsTest, AggregateRepoDetectsAllFourViolationsAndCycles)
    {
        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{
            "void leaf() {\n"
            "    int x = 1;\n"
            "}\n"
            "void midB() {\n"
            "    leaf();\n"
            "    int a = 1;\n"
            "    int b = 2;\n"
            "    int c = 3;\n"
            "}\n"
            "void topA() {\n"
            "    midB();\n"
            "    leaf();\n"
            "    leaf();\n"
            "    int z = 0;\n"
            "}\n"
            "void chain3() {\n"
            "    int x = 1;\n"
            "    int y = 2;\n"
            "    int z = 3;\n"
            "    int w = 4;\n"
            "}\n"
            "void chain2() {\n"
            "    chain3();\n"
            "    int a = 1;\n"
            "    int b = 2;\n"
            "    int c = 3;\n"
            "}\n"
            "void chain1() {\n"
            "    chain2();\n"
            "    int a = 1;\n"
            "    int b = 2;\n"
            "    int c = 3;\n"
            "}\n"
            "void cyc1();\n"
            "void cyc2() { cyc1(); int a = 1; int b = 2; int c = 3; int d = 4; }\n"
            "void cyc1() { cyc2(); int a = 1; int b = 2; int c = 3; int d = 4; }\n"
        };

        FileAnalysisResult fa{ analyzeSourceWithParser(parser.get(), Language::Cpp, "viol.cpp", kSrc) };
        const RepoAnalysisResult repo{ aggregateRepoAnalysis({ std::move(fa) }) };

        bool sawDiamond{ false };
        bool sawDuplicate{ false };
        bool sawLinearChain{ false };
        bool sawShortFn{ false };

        for (const AnalysisViolation& v : repo.m_violations)
        {
            if(v.m_kind == ViolationKind::DirectedDiamond) sawDiamond = true;

            if(v.m_kind == ViolationKind::DuplicateCall) sawDuplicate = true;

            if(v.m_kind == ViolationKind::PureLinearChain) sawLinearChain = true;

            if(v.m_kind == ViolationKind::ShortFunction) sawShortFn = true;
        }

        EXPECT_TRUE(sawDiamond);     // topA -> midB -> leaf and topA -> leaf
        EXPECT_TRUE(sawDuplicate);   // topA -> leaf (x2)
        EXPECT_TRUE(sawLinearChain); // chain1 -> chain2 -> chain3
        EXPECT_TRUE(sawShortFn);     // leaf() is 3 lines

        EXPECT_EQ(repo.m_maxCallDepth, kInfiniteCallDepth); // cyc1 <-> cyc2
    }

    TEST(MetricsTest, AggregateRepoDetectsStructuralClones)
    {
        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kCloneBody{
            "int alpha(int a, int b) {\n"
            "    int s = a + b;\n"
            "    if (s > 10) { s = s * 2; }\n"
            "    return s - 1;\n"
            "}\n"
            "int beta(int x, int y) {\n"
            "    int t = x + y;\n"
            "    if (t > 10) { t = t * 2; }\n"
            "    return t - 1;\n"
            "}\n"
        };

        AnalysisConfig cfg{};
        cfg.m_cloneWindowTokens = 8ULL;
        cfg.m_minDistinctWindowTokens = 3ULL;

        FileAnalysisResult fa{ analyzeSourceWithParser(parser.get(), Language::Cpp, "clones.cpp", kCloneBody, cfg) };
        const RepoAnalysisResult repo{ aggregateRepoAnalysis({ std::move(fa) }, cfg) };

        EXPECT_FALSE(repo.m_cloneGroups.empty());
        EXPECT_GT(repo.m_duplicatedAstTokens, 0ULL);
        EXPECT_GT(repo.duplicationRatio(), 0.0);
    }
}