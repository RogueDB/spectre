#include "algorithms/metrics.h"

#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

extern "C"
{
    const TSLanguage* tree_sitter_cpp();
    const TSLanguage* tree_sitter_python();
}

namespace rogue
{
    namespace
    {
        [[nodiscard]] const FunctionMetrics* findFunction(
            const FileAnalysisResult& file,
            const std::string_view name) noexcept
        {
            for (const FunctionMetrics& fn : file.m_functions)
            {
                if (fn.m_name == name) return &fn;
            }
            return nullptr;
        }

        [[nodiscard]] const FunctionMetrics* findFunctionInRepo(
            const RepoAnalysisResult& repo,
            const std::string_view name) noexcept
        {
            for (const FileAnalysisResult& file : repo.m_files)
            {
                if (const FunctionMetrics* fn{ findFunction(file, name) }) return fn;
            }
            return nullptr;
        }

        class RepoAnalysisStateTest : public ::testing::Test
        {
        protected:
            RepoAnalysisState m_state{};

            void populateSampleState()
            {
                FileAnalysisResult fileA{};
                fileA.m_filePath = "src/alpha.cpp";
                fileA.m_totalLines = 40U;
                fileA.m_codeLines = 30U;
                fileA.m_totalComplexity = 5U;

                FunctionMetrics outerFn{};
                outerFn.m_name = "outer";
                outerFn.m_startLine = 5U;
                outerFn.m_endLine = 30U;
                outerFn.m_cyclomaticComplexity = 3U;

                FunctionMetrics innerLambda{};
                innerLambda.m_name = "<anonymous>";
                innerLambda.m_startLine = 12U;
                innerLambda.m_endLine = 18U;
                innerLambda.m_cyclomaticComplexity = 1U;

                FunctionMetrics tailFn{};
                tailFn.m_name = "tail";
                tailFn.m_startLine = 35U;
                tailFn.m_endLine = 38U;
                tailFn.m_cyclomaticComplexity = 1U;

                fileA.m_functions = { outerFn, innerLambda, tailFn };

                FileAnalysisResult emptyPathFile{};
                emptyPathFile.m_filePath = "";

                RepoAnalysisResult repo{};
                repo.m_files = { fileA, emptyPathFile };
                repo.m_totalComplexity = 5U;

                m_state.setResult("/repo/root", std::move(repo));
            }
        };
        
        [[nodiscard]] size_t countViolations(
            const RepoAnalysisResult& repo,
            const ViolationKind kind) noexcept
        {
            size_t count{ 0ULL };
            for (const AnalysisViolation& v : repo.m_violations)
            {
                if (v.m_kind == kind) ++count;
            }
            return count;
        }

        [[nodiscard]] bool hasViolation(
            const RepoAnalysisResult& repo,
            const ViolationKind kind,
            const std::string_view fnName,
            const std::string_view summaryNeedle = {}) noexcept
        {
            for (const AnalysisViolation& v : repo.m_violations)
            {
                if (v.m_kind != kind || v.m_functionName != fnName) continue;
                if (summaryNeedle.empty() || v.m_summary.find(summaryNeedle) != std::string::npos)
                {
                    return true;
                }
            }
            return false;
        }
    } // namespace

    // -------------------------------------------------------------------------
    // 1. FunctionMetrics::hasInfiniteCallDepth
    // -------------------------------------------------------------------------
    TEST(MetricsTest, FunctionMetricsHasInfiniteCallDepth)
    {
        FunctionMetrics fn{};

        // Min (0)
        fn.m_maxCallDepth = 0U;
        EXPECT_FALSE(fn.hasInfiniteCallDepth());

        // Typical finite value
        fn.m_maxCallDepth = 7U;
        EXPECT_FALSE(fn.hasInfiniteCallDepth());

        // Max finite boundary (UINT32_MAX - 1)
        fn.m_maxCallDepth = kInfiniteCallDepth - 1U;
        EXPECT_FALSE(fn.hasInfiniteCallDepth());

        // Infinite sentinel (UINT32_MAX)
        fn.m_maxCallDepth = kInfiniteCallDepth;
        EXPECT_TRUE(fn.hasInfiniteCallDepth());
    }

    // -------------------------------------------------------------------------
    // 2. FileAnalysisResult::duplicationRatio
    // -------------------------------------------------------------------------
    TEST(MetricsTest, FileAnalysisResultDuplicationRatio)
    {
        FileAnalysisResult file{};

        // Invalid / zero denominator (0 / 0)
        file.m_totalAstTokens = 0ULL;
        file.m_duplicatedAstTokens = 0ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 0.0);

        // Min (0% duplicated)
        file.m_totalAstTokens = 100ULL;
        file.m_duplicatedAstTokens = 0ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 0.0);

        // Valid partial duplication
        file.m_totalAstTokens = 80ULL;
        file.m_duplicatedAstTokens = 20ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 0.25);

        // Max (100% duplicated)
        file.m_totalAstTokens = 64ULL;
        file.m_duplicatedAstTokens = 64ULL;
        EXPECT_DOUBLE_EQ(file.duplicationRatio(), 1.0);
    }

    // -------------------------------------------------------------------------
    // 3. RepoAnalysisResult::duplicationRatio
    // -------------------------------------------------------------------------
    TEST(MetricsTest, RepoAnalysisResultDuplicationRatio)
    {
        RepoAnalysisResult repo{};

        // Invalid / zero denominator (0 / 0)
        EXPECT_DOUBLE_EQ(repo.duplicationRatio(), 0.0);

        // Min (0% duplicated)
        repo.m_totalAstTokens = 250ULL;
        repo.m_duplicatedAstTokens = 0ULL;
        EXPECT_DOUBLE_EQ(repo.duplicationRatio(), 0.0);

        // Valid partial duplication
        repo.m_totalAstTokens = 200ULL;
        repo.m_duplicatedAstTokens = 50ULL;
        EXPECT_DOUBLE_EQ(repo.duplicationRatio(), 0.25);

        // Max (100% duplicated)
        repo.m_totalAstTokens = 500ULL;
        repo.m_duplicatedAstTokens = 500ULL;
        EXPECT_DOUBLE_EQ(repo.duplicationRatio(), 1.0);
    }

    // -------------------------------------------------------------------------
    // 4. formatCallDepth
    // -------------------------------------------------------------------------
    TEST(MetricsTest, FormatCallDepth)
    {
        // Min
        EXPECT_EQ(formatCallDepth(0U), "0");

        // Typical finite values
        EXPECT_EQ(formatCallDepth(1U), "1");
        EXPECT_EQ(formatCallDepth(42U), "42");

        // Max finite boundary
        EXPECT_EQ(formatCallDepth(kInfiniteCallDepth - 1U), std::to_string(kInfiniteCallDepth - 1U));

        // Infinite sentinel
        EXPECT_EQ(formatCallDepth(kInfiniteCallDepth), "inf");
    }

    // -------------------------------------------------------------------------
    // 5. analyzeSyntaxTree
    // -------------------------------------------------------------------------
    TEST(MetricsTest, AnalyzeSyntaxTree)
    {
        // Invalid: empty source + null tree
        {
            const FileAnalysisResult res{ analyzeSyntaxTree("empty.cpp", "", nullptr) };
            EXPECT_EQ(res.m_filePath, "empty.cpp");
            EXPECT_EQ(res.m_totalLines, 0U);
            EXPECT_EQ(res.m_codeLines, 0U);
            EXPECT_EQ(res.m_commentLines, 0U);
            EXPECT_EQ(res.m_blankLines, 0U);
            EXPECT_EQ(res.m_styleOnlyLines, 0U);
            EXPECT_EQ(res.m_totalComplexity, 0U);
            EXPECT_TRUE(res.m_functions.empty());
            EXPECT_TRUE(res.m_normalizedTokens.empty());
        }

        // Invalid: non-empty source + null tree (counts physical lines, skips AST walk)
        {
            const FileAnalysisResult res{ analyzeSyntaxTree("null_tree.cpp", "int x = 1;\n\nint y = 2;", nullptr) };
            EXPECT_EQ(res.m_totalLines, 3U);
            EXPECT_EQ(res.m_codeLines, 0U);
            EXPECT_TRUE(res.m_functions.empty());
        }

        // Valid pre-parsed TSTree: line categories, imports toggle, callee preservation, literals, lambda
        constexpr std::string_view kSource{
R"(#include <vector>

// Single-line comment
/* Multi-line
   comment */
void demo()
{
    int a = 42; // inline comment
    const char* s = "hello";
    bool b = true;
    auto fn = []() { return 1; };
    helper(a, s, b);
}
)" };

        TSParser* parser{ ts_parser_new() };
        ASSERT_NE(parser, nullptr);
        ASSERT_TRUE(ts_parser_set_language(parser, tree_sitter_cpp()));
        TSTree* tree{ ts_parser_parse_string(parser, nullptr, kSource.data(), static_cast<uint32_t>(kSource.size())) };
        ASSERT_NE(tree, nullptr);

        AnalysisConfig cfgIgnoreImports{};
        cfgIgnoreImports.m_ignoreImports = true;
        cfgIgnoreImports.m_preserveCalleeNames = true;
        const FileAnalysisResult resIgnore{ analyzeSyntaxTree("demo.cpp", kSource, tree, cfgIgnoreImports) };

        EXPECT_EQ(resIgnore.m_filePath, "demo.cpp");
        EXPECT_EQ(resIgnore.m_totalLines, 13U);
        EXPECT_EQ(resIgnore.m_blankLines, 1U);
        EXPECT_EQ(resIgnore.m_commentLines, 4U);    // //, /*, */, inline //
        EXPECT_EQ(resIgnore.m_styleOnlyLines, 2U);  // '{' and '}'
        EXPECT_EQ(resIgnore.m_codeLines, 7U);       // #include, void demo(), 5 body statements
        EXPECT_GT(resIgnore.m_logicalStatements, 0U);
        EXPECT_EQ(resIgnore.m_totalAstTokens, resIgnore.m_normalizedTokens.size());

        // Both demo() and the inner lambda should be captured
        ASSERT_GE(resIgnore.m_functions.size(), 2ULL);
        const FunctionMetrics* demoFn{ findFunction(resIgnore, "demo") };
        ASSERT_NE(demoFn, nullptr);
        EXPECT_EQ(demoFn->m_cyclomaticComplexity, 0U);
        EXPECT_NE(findFunction(resIgnore, "<anonymous>"), nullptr);

        // m_ignoreImports = false should emit additional tokens for #include
        constexpr std::string_view kImportInFn{ "void f()\n{\n#include \"x.inc\"\n    int x = 1;\n}\n" };
        TSTree* importTree{ ts_parser_parse_string(
            parser, nullptr, kImportInFn.data(), static_cast<uint32_t>(kImportInFn.size())) };
        ASSERT_NE(importTree, nullptr);

        AnalysisConfig cfgKeepImports{};
        cfgKeepImports.m_ignoreImports = false;
        cfgKeepImports.m_preserveCalleeNames = true;

        const FileAnalysisResult resIgn{ analyzeSyntaxTree("inc.cpp", kImportInFn, importTree, cfgIgnoreImports) };
        const FileAnalysisResult resKeep{ analyzeSyntaxTree("inc.cpp", kImportInFn, importTree, cfgKeepImports) };
        EXPECT_GT(resKeep.m_totalAstTokens, resIgn.m_totalAstTokens);

        ts_tree_delete(importTree);

        // m_preserveCalleeNames = false emits fewer tokens for call_expression (omits callee hash)
        AnalysisConfig cfgNoCallee{};
        cfgNoCallee.m_ignoreImports = true;
        cfgNoCallee.m_preserveCalleeNames = false;
        const FileAnalysisResult resNoCallee{ analyzeSyntaxTree("demo.cpp", kSource, tree, cfgNoCallee) };
        EXPECT_LT(resNoCallee.m_totalAstTokens, resIgnore.m_totalAstTokens);

        ts_tree_delete(tree);
        ts_parser_delete(parser);
    }

    // -------------------------------------------------------------------------
    // 6. analyzeSource
    // -------------------------------------------------------------------------
    TEST(MetricsTest, AnalyzeSource)
    {
        // Invalid: null language
        {
            const FileAnalysisResult res{ analyzeSource("bad.cpp", "int main() {}", nullptr) };
            EXPECT_EQ(res.m_filePath, "bad.cpp");
            EXPECT_EQ(res.m_totalLines, 0U);
            EXPECT_TRUE(res.m_functions.empty());
        }

        // Min: empty source with valid language
        {
            const FileAnalysisResult res{ analyzeSource("empty.cpp", "", tree_sitter_cpp()) };
            EXPECT_EQ(res.m_totalLines, 0U);
            EXPECT_EQ(res.m_totalComplexity, 0U);
            EXPECT_TRUE(res.m_functions.empty());
        }

        // Invalid syntax: malformed C++ does not crash
        {
            const FileAnalysisResult res{ analyzeSource("broken.cpp", "if (((( && || ??? {{{", tree_sitter_cpp()) };
            EXPECT_EQ(res.m_totalLines, 1U);
        }

        // C++ complexity branches: 0-base functions, if/else/else-if, loops, switch/case/default,
        // catch, ternary, short-circuit inside & outside control flow, top-level complexity, callees
        constexpr std::string_view kCppSource{
R"(bool g_topLevel = a && b;

void zeroComplexity()
{
    int x = 1;
}

int ifElseChain(bool a, bool b, bool c)
{
    if (a && b)
    {
        foo();
        foo(); // duplicate call should be deduplicated
        return 1;
    }
    else if (c)
    {
        bar();
        return 2;
    }
    else
    {
        return 3;
    }
}

void loopsAndSwitches(int n, bool a, bool b, bool c)
{
    while (a || (b && c)) { break; }
    for (int i = 0; i < n && a; ++i) {}
    for (auto v : items) {}
    do { --n; } while (n > 0);
    switch (n)
    {
        case 1: break;
        case 2: break;
        default: break;
    }
    try { risky(); } catch (...) {}
    int t = a ? 1 : 2;
    bool outside = (a && b) || c;
}

void MyClass::method()
{
    obj.memberCall();
}
)" };

        const FileAnalysisResult cppRes{ analyzeSource("complex.cpp", kCppSource, tree_sitter_cpp()) };

        const FunctionMetrics* zeroFn{ findFunction(cppRes, "zeroComplexity") };
        ASSERT_NE(zeroFn, nullptr);
        EXPECT_EQ(zeroFn->m_cyclomaticComplexity, 0U);

        // if (1) + && (1) + else if -> if (1) + plain else (1) = 4
        const FunctionMetrics* ifElseFn{ findFunction(cppRes, "ifElseChain") };
        ASSERT_NE(ifElseFn, nullptr);
        EXPECT_EQ(ifElseFn->m_cyclomaticComplexity, 4U);
        EXPECT_EQ(ifElseFn->m_callees, (std::vector<std::string>{ "bar", "foo" }));

        // while(1) + ||(1) + &&(1) + for(1) + &&(1) + for_range(1) + do(1)
        // + 2 cases(2) + default(0) + catch(1) + ternary(1) + outside &&(1) + ||(1) = 13
        const FunctionMetrics* loopsFn{ findFunction(cppRes, "loopsAndSwitches") };
        ASSERT_NE(loopsFn, nullptr);
        EXPECT_EQ(loopsFn->m_cyclomaticComplexity, 13U);

        // Qualified C++ method + field_expression callee extraction
        const FunctionMetrics* methodFn{ findFunction(cppRes, "MyClass::method") };
        ASSERT_NE(methodFn, nullptr);
        EXPECT_EQ(methodFn->m_callees, (std::vector<std::string>{ "memberCall" }));

        // Total file complexity = topLevel(1) + zero(0) + ifElse(4) + loops(13) + method(0) = 18
        EXPECT_EQ(cppRes.m_totalComplexity, 18U);

        // Python complexity branches: if/elif/else, and/or, except, list_comprehension, attribute call
        constexpr std::string_view kPySource{
R"(import os

def py_check(a, b, xs):
    if a and b:
        obj.run()
    elif a or b:
        pass
    else:
        pass
    try:
        ys = [x for x in xs]
    except Exception:
        pass
)" };

        const FileAnalysisResult pyRes{ analyzeSource("check.py", kPySource, tree_sitter_python()) };
        const FunctionMetrics* pyFn{ findFunction(pyRes, "py_check") };
        ASSERT_NE(pyFn, nullptr);
        // if(1) + and(1) + elif(1) + or(1) + else(1) + list_comprehension(1) + except(1) = 7
        EXPECT_EQ(pyFn->m_cyclomaticComplexity, 7U);
        EXPECT_EQ(pyFn->m_callees, (std::vector<std::string>{ "run" }));
    }

    // -------------------------------------------------------------------------
    // 7. aggregateRepoAnalysis
    // -------------------------------------------------------------------------
    TEST(MetricsTest, AggregateRepoAnalysis)
    {
        // Min / empty repo
        {
            const RepoAnalysisResult emptyRepo{ aggregateRepoAnalysis({}) };
            EXPECT_TRUE(emptyRepo.m_files.empty());
            EXPECT_TRUE(emptyRepo.m_cloneGroups.empty());
            EXPECT_EQ(emptyRepo.m_totalCodeLines, 0ULL);
            EXPECT_EQ(emptyRepo.m_totalComplexity, 0ULL);
            EXPECT_EQ(emptyRepo.m_maxCallDepth, 0U);
            EXPECT_EQ(emptyRepo.m_duplicatedAstTokens, 0ULL);
        }

        // Cross-file clone detection & config branches (window = 0, window > tokens, callee sensitivity)
        constexpr std::string_view kCloneA{
R"(void alpha(int x)
{
    int total = compute(x, "first", 10);
    if (total > 0)
    {
        emit(total, 1);
    }
}
)" };
        constexpr std::string_view kCloneB{
R"(void beta(int y)
{
    int sum = compute(y, "second", 99);
    if (sum > 0)
    {
        emit(sum, 2);
    }
}
)" };
        constexpr std::string_view kCloneDiffCallee{
R"(void gamma(int z)
{
    int acc = otherCompute(z, "third", 55);
    if (acc > 0)
    {
        otherEmit(acc, 3);
    }
}
)" };

        // Invalid/zero window disables clone detection
        {
            AnalysisConfig zeroWin{};
            zeroWin.m_cloneWindowTokens = 0ULL;
            std::vector<FileAnalysisResult> files{
                analyzeSource("a.cpp", kCloneA, tree_sitter_cpp(), zeroWin),
                analyzeSource("b.cpp", kCloneB, tree_sitter_cpp(), zeroWin)
            };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis(std::move(files), zeroWin) };
            EXPECT_TRUE(repo.m_cloneGroups.empty());
            EXPECT_EQ(repo.m_duplicatedAstTokens, 0ULL);
        }

        // Window larger than file token count yields no clones
        {
            AnalysisConfig hugeWin{};
            hugeWin.m_cloneWindowTokens = 10000ULL;
            std::vector<FileAnalysisResult> files{
                analyzeSource("a.cpp", kCloneA, tree_sitter_cpp(), hugeWin),
                analyzeSource("b.cpp", kCloneB, tree_sitter_cpp(), hugeWin)
            };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis(std::move(files), hugeWin) };
            EXPECT_TRUE(repo.m_cloneGroups.empty());
            EXPECT_EQ(repo.m_duplicatedAstTokens, 0ULL);
        }

        // Structural clone across files (same callees, different var names / literals)
        {
            AnalysisConfig cfg{};
            cfg.m_cloneWindowTokens = 10ULL;
            cfg.m_preserveCalleeNames = true;
            std::vector<FileAnalysisResult> files{
                analyzeSource("a.cpp", kCloneA, tree_sitter_cpp(), cfg),
                analyzeSource("b.cpp", kCloneB, tree_sitter_cpp(), cfg)
            };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis(std::move(files), cfg) };
            EXPECT_FALSE(repo.m_cloneGroups.empty());
            EXPECT_GT(repo.m_duplicatedAstTokens, 0ULL);
            EXPECT_GT(repo.m_files[0].m_duplicatedAstTokens, 0ULL);
            EXPECT_GT(repo.m_files[1].m_duplicatedAstTokens, 0ULL);
            EXPECT_GT(repo.duplicationRatio(), 0.0);
        }

        // preserveCalleeNames = false matches identical structure with different callees
        {
            AnalysisConfig cfgStrict{};
            cfgStrict.m_cloneWindowTokens = 12ULL;
            cfgStrict.m_preserveCalleeNames = true;
            const RepoAnalysisResult strictRepo{ aggregateRepoAnalysis({
                analyzeSource("a.cpp", kCloneA, tree_sitter_cpp(), cfgStrict),
                analyzeSource("c.cpp", kCloneDiffCallee, tree_sitter_cpp(), cfgStrict)
            }, cfgStrict) };

            AnalysisConfig cfgRelaxed{};
            cfgRelaxed.m_cloneWindowTokens = 12ULL;
            cfgRelaxed.m_preserveCalleeNames = false;
            const RepoAnalysisResult relaxedRepo{ aggregateRepoAnalysis({
                analyzeSource("a.cpp", kCloneA, tree_sitter_cpp(), cfgRelaxed),
                analyzeSource("c.cpp", kCloneDiffCallee, tree_sitter_cpp(), cfgRelaxed)
            }, cfgRelaxed) };

            EXPECT_GT(relaxedRepo.m_duplicatedAstTokens, strictRepo.m_duplicatedAstTokens);
        }

        // Absolute max call depth (diamond/shortcut DAG across two files)
        // main -> foo -> bar -> app -> result AND main -> result
        {
            constexpr std::string_view kFile1{
R"(void main() { foo(); result(); }
void foo() { bar(); }
void isolated() {}
)" };
            constexpr std::string_view kFile2{
R"(void bar() { app(); }
void app() { result(); }
void result() {}
)" };

            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("f1.cpp", kFile1, tree_sitter_cpp()),
                analyzeSource("f2.cpp", kFile2, tree_sitter_cpp())
            }) };

            const FunctionMetrics* fnMain{ findFunctionInRepo(repo, "main") };
            const FunctionMetrics* fnFoo{ findFunctionInRepo(repo, "foo") };
            const FunctionMetrics* fnBar{ findFunctionInRepo(repo, "bar") };
            const FunctionMetrics* fnApp{ findFunctionInRepo(repo, "app") };
            const FunctionMetrics* fnResult{ findFunctionInRepo(repo, "result") };
            const FunctionMetrics* fnIsolated{ findFunctionInRepo(repo, "isolated") };

            ASSERT_NE(fnMain, nullptr);
            ASSERT_NE(fnFoo, nullptr);
            ASSERT_NE(fnBar, nullptr);
            ASSERT_NE(fnApp, nullptr);
            ASSERT_NE(fnResult, nullptr);
            ASSERT_NE(fnIsolated, nullptr);

            EXPECT_EQ(fnMain->m_maxCallDepth, 0U);
            EXPECT_EQ(fnFoo->m_maxCallDepth, 1U);
            EXPECT_EQ(fnBar->m_maxCallDepth, 2U);
            EXPECT_EQ(fnApp->m_maxCallDepth, 3U);
            EXPECT_EQ(fnResult->m_maxCallDepth, 4U);
            EXPECT_EQ(fnIsolated->m_maxCallDepth, 0U);
            EXPECT_EQ(repo.m_maxCallDepth, 4U);

            EXPECT_EQ(fnResult->m_callDepthTrace,
                (std::vector<std::string>{ "main", "foo", "bar", "app", "result" }));
        }

        // Cycles: direct self-loop, mutual recursion, and downstream propagation keep highest non-loop depth
        {
            constexpr std::string_view kCyclicSource{
R"(void selfRec() { selfRec(); }
void ping() { pong(); }
void pong() { ping(); afterCycle(); }
void afterCycle() {}
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("cycles.cpp", kCyclicSource, tree_sitter_cpp())
            }) };

            const FunctionMetrics* fnSelf{ findFunctionInRepo(repo, "selfRec") };
            const FunctionMetrics* fnPing{ findFunctionInRepo(repo, "ping") };
            const FunctionMetrics* fnPong{ findFunctionInRepo(repo, "pong") };
            const FunctionMetrics* fnAfter{ findFunctionInRepo(repo, "afterCycle") };

            ASSERT_NE(fnSelf, nullptr);
            ASSERT_NE(fnPing, nullptr);
            ASSERT_NE(fnPong, nullptr);
            ASSERT_NE(fnAfter, nullptr);

            EXPECT_FALSE(fnSelf->hasInfiniteCallDepth());
            EXPECT_EQ(fnSelf->m_maxCallDepth, 0U);
            EXPECT_EQ(fnSelf->m_callDepthTrace, (std::vector<std::string>{ "selfRec" }));

            EXPECT_FALSE(fnPing->hasInfiniteCallDepth());
            EXPECT_EQ(fnPing->m_maxCallDepth, 1U);
            EXPECT_EQ(fnPing->m_callDepthTrace, (std::vector<std::string>{ "pong", "ping" }));

            EXPECT_FALSE(fnPong->hasInfiniteCallDepth());
            EXPECT_EQ(fnPong->m_maxCallDepth, 1U);
            EXPECT_EQ(fnPong->m_callDepthTrace, (std::vector<std::string>{ "ping", "pong" }));

            EXPECT_FALSE(fnAfter->hasInfiniteCallDepth());
            EXPECT_EQ(fnAfter->m_maxCallDepth, 2U);
            EXPECT_EQ(fnAfter->m_callDepthTrace, (std::vector<std::string>{ "ping", "pong", "afterCycle" }));

            EXPECT_EQ(repo.m_maxCallDepth, 2U);
        }
    }

    // -------------------------------------------------------------------------
    // 8. RepoAnalysisState::clear
    // -------------------------------------------------------------------------
    TEST_F(RepoAnalysisStateTest, Clear)
    {
        // Clearing an already-empty state increments generation safely
        EXPECT_EQ(m_state.m_generation, 0ULL);
        m_state.clear();
        EXPECT_EQ(m_state.m_generation, 1ULL);
        EXPECT_FALSE(m_state.m_valid);
        EXPECT_TRUE(m_state.m_dirty);

        // Populate then clear
        populateSampleState();
        ASSERT_TRUE(m_state.m_valid);
        ASSERT_FALSE(m_state.m_dirty);
        const uint64_t genBeforeClear{ m_state.m_generation };

        m_state.clear();
        EXPECT_EQ(m_state.m_generation, genBeforeClear + 1ULL);
        EXPECT_FALSE(m_state.m_valid);
        EXPECT_TRUE(m_state.m_dirty);
        EXPECT_TRUE(m_state.m_rootDirectory.empty());
        EXPECT_TRUE(m_state.m_fileIndexByPath.empty());
        EXPECT_TRUE(m_state.m_result.m_files.empty());
    }

    // -------------------------------------------------------------------------
    // 9. RepoAnalysisState::setResult
    // -------------------------------------------------------------------------
    TEST_F(RepoAnalysisStateTest, SetResult)
    {
        EXPECT_FALSE(m_state.m_valid);
        EXPECT_TRUE(m_state.m_dirty);
        EXPECT_EQ(m_state.m_generation, 0ULL);

        populateSampleState();
        EXPECT_TRUE(m_state.m_valid);
        EXPECT_FALSE(m_state.m_dirty);
        EXPECT_EQ(m_state.m_generation, 1ULL);
        EXPECT_EQ(m_state.m_rootDirectory, "/repo/root");
        // Empty-path entry should not be inserted into m_fileIndexByPath
        EXPECT_EQ(m_state.m_fileIndexByPath.size(), 1ULL);

        // Overwriting with a new result replaces index and increments generation
        RepoAnalysisResult replacement{};
        FileAnalysisResult f{};
        f.m_filePath = "include/beta.h";
        replacement.m_files.push_back(f);
        m_state.setResult("/other/root", std::move(replacement));

        EXPECT_EQ(m_state.m_generation, 2ULL);
        EXPECT_EQ(m_state.m_rootDirectory, "/other/root");
        EXPECT_EQ(m_state.findFile("src/alpha.cpp"), nullptr);
        EXPECT_NE(m_state.findFile("include/beta.h"), nullptr);
    }

    // -------------------------------------------------------------------------
    // 10. RepoAnalysisState::findFile
    // -------------------------------------------------------------------------
    TEST_F(RepoAnalysisStateTest, FindFile)
    {
        // Invalid: state not valid yet
        EXPECT_EQ(m_state.findFile("src/alpha.cpp"), nullptr);

        populateSampleState();

        // Invalid: empty path & missing path
        EXPECT_EQ(m_state.findFile(""), nullptr);
        EXPECT_EQ(m_state.findFile("src/missing.cpp"), nullptr);

        // Valid: exact relative path
        const FileAnalysisResult* exact{ m_state.findFile("src/alpha.cpp") };
        ASSERT_NE(exact, nullptr);
        EXPECT_EQ(exact->m_filePath, "src/alpha.cpp");

        // Valid: leading "./" normalization
        EXPECT_EQ(m_state.findFile("./src/alpha.cpp"), exact);

        // Valid: redundant path segments
        EXPECT_EQ(m_state.findFile("src/sub/../alpha.cpp"), exact);
    }

    // -------------------------------------------------------------------------
    // 11. RepoAnalysisState::findEnclosingFunction
    // -------------------------------------------------------------------------
    TEST_F(RepoAnalysisStateTest, FindEnclosingFunction)
    {
        // Invalid: state not valid yet
        EXPECT_EQ(m_state.findEnclosingFunction("src/alpha.cpp", 10U), nullptr);

        populateSampleState();

        // Invalid: line 0, missing file, outside any function
        EXPECT_EQ(m_state.findEnclosingFunction("src/alpha.cpp", 0U), nullptr);
        EXPECT_EQ(m_state.findEnclosingFunction("missing.cpp", 10U), nullptr);
        EXPECT_EQ(m_state.findEnclosingFunction("src/alpha.cpp", 1U), nullptr);
        EXPECT_EQ(m_state.findEnclosingFunction("src/alpha.cpp", 32U), nullptr);
        EXPECT_EQ(m_state.findEnclosingFunction("src/alpha.cpp", std::numeric_limits<uint32_t>::max()), nullptr);

        // Exact start/end boundaries of outer function [5, 30]
        const FunctionMetrics* atStart{ m_state.findEnclosingFunction("src/alpha.cpp", 5U) };
        ASSERT_NE(atStart, nullptr);
        EXPECT_EQ(atStart->m_name, "outer");

        const FunctionMetrics* atEnd{ m_state.findEnclosingFunction("src/alpha.cpp", 30U) };
        ASSERT_NE(atEnd, nullptr);
        EXPECT_EQ(atEnd->m_name, "outer");

        // Nested span [12, 18] inside [5, 30] resolves to narrowest enclosing function
        const FunctionMetrics* innerAtStart{ m_state.findEnclosingFunction("src/alpha.cpp", 12U) };
        ASSERT_NE(innerAtStart, nullptr);
        EXPECT_EQ(innerAtStart->m_name, "<anonymous>");

        const FunctionMetrics* innerMid{ m_state.findEnclosingFunction("src/alpha.cpp", 15U) };
        ASSERT_NE(innerMid, nullptr);
        EXPECT_EQ(innerMid->m_name, "<anonymous>");

        const FunctionMetrics* innerAtEnd{ m_state.findEnclosingFunction("src/alpha.cpp", 18U) };
        ASSERT_NE(innerAtEnd, nullptr);
        EXPECT_EQ(innerAtEnd->m_name, "<anonymous>");

        // Line just outside inner span falls back to outer
        const FunctionMetrics* outsideInner{ m_state.findEnclosingFunction("src/alpha.cpp", 19U) };
        ASSERT_NE(outsideInner, nullptr);
        EXPECT_EQ(outsideInner->m_name, "outer");

        // Separate non-overlapping function [35, 38]
        const FunctionMetrics* tailFn{ m_state.findEnclosingFunction("src/alpha.cpp", 36U) };
        ASSERT_NE(tailFn, nullptr);
        EXPECT_EQ(tailFn->m_name, "tail");
    }
    
    // -------------------------------------------------------------------------
    // 12. normalizeRelativePath
    // -------------------------------------------------------------------------
    TEST(MetricsTest, NormalizeRelativePath)
    {
        // Invalid / empty
        EXPECT_EQ(normalizeRelativePath(""), "");
        EXPECT_EQ(normalizeRelativePath("", "/repo/root"), "");

        // Current-dir dot collapses to empty
        EXPECT_EQ(normalizeRelativePath("."), "");
        EXPECT_EQ(normalizeRelativePath("./"), "");
        EXPECT_EQ(normalizeRelativePath("././"), "");

        // Leading "./" and redundant segments
        EXPECT_EQ(normalizeRelativePath("./src/alpha.cpp"), "src/alpha.cpp");
        EXPECT_EQ(normalizeRelativePath("src/sub/../alpha.cpp"), "src/alpha.cpp");

        // Backslash normalization
        EXPECT_EQ(normalizeRelativePath("src\\sub\\alpha.cpp"), "src/sub/alpha.cpp");

        // Absolute path inside rootDir becomes relative
        EXPECT_EQ(normalizeRelativePath("/repo/root/src/alpha.cpp", "/repo/root"), "src/alpha.cpp");

        // Absolute path outside rootDir stays normalized (does not return "..")
        EXPECT_EQ(normalizeRelativePath("/other/place/file.cpp", "/repo/root"), "/other/place/file.cpp");

        // Relative path with rootDir supplied stays relative
        EXPECT_EQ(normalizeRelativePath("src/alpha.cpp", "/repo/root"), "src/alpha.cpp");
    }

    // -------------------------------------------------------------------------
    // 13. Violations: ShortFunction (min/max boundaries, anonymous, custom config)
    // -------------------------------------------------------------------------
    TEST(MetricsTest, ViolationsShortFunction)
    {
        constexpr std::string_view kSrc{
R"(void oneLine() { int a = 1; }
void twoLines() {
    int a = 1; }
void threeLines() {
    int a = 1;
}
void fourLines() {
    int a = 1;
    int b = 2;
}
void fiveLines() {
    int a = 1;
    int b = 2;
    int c = 3;
}
void withAnon() {
    auto lam = []() {
        int x = 1;
    };
    int a = 1;
    int b = 2;
}
)" };

        // Default config: [3, 4] lines
        {
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("short.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_FALSE(hasViolation(repo, ViolationKind::ShortFunction, "oneLine"));
            EXPECT_FALSE(hasViolation(repo, ViolationKind::ShortFunction, "twoLines"));
            EXPECT_TRUE(hasViolation(repo, ViolationKind::ShortFunction, "threeLines", "(3L)"));
            EXPECT_TRUE(hasViolation(repo, ViolationKind::ShortFunction, "fourLines", "(4L)"));
            EXPECT_FALSE(hasViolation(repo, ViolationKind::ShortFunction, "fiveLines"));
            // Anonymous lambdas are excluded even if 3 lines
            EXPECT_FALSE(hasViolation(repo, ViolationKind::ShortFunction, "<anonymous>"));
            EXPECT_EQ(countViolations(repo, ViolationKind::ShortFunction), 2ULL);
        }

        // Custom config: exact single-value window [1, 1]
        {
            AnalysisConfig cfg{};
            cfg.m_shortFuncMinLines = 1U;
            cfg.m_shortFuncMaxLines = 1U;
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("short.cpp", kSrc, tree_sitter_cpp(), cfg)
            }, cfg) };

            EXPECT_TRUE(hasViolation(repo, ViolationKind::ShortFunction, "oneLine", "(1L)"));
            EXPECT_EQ(countViolations(repo, ViolationKind::ShortFunction), 1ULL);
        }

        // Invalid/inverted bounds (min > max) disables short-function detection
        {
            AnalysisConfig cfg{};
            cfg.m_shortFuncMinLines = 10U;
            cfg.m_shortFuncMaxLines = 2U;
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("short.cpp", kSrc, tree_sitter_cpp(), cfg)
            }, cfg) };

            EXPECT_EQ(countViolations(repo, ViolationKind::ShortFunction), 0ULL);
        }
    }

    // -------------------------------------------------------------------------
    // 14. Violations: DirectedDiamond (A -> B -> C and A -> C)
    // -------------------------------------------------------------------------
    TEST(MetricsTest, ViolationsDirectedDiamond)
    {
        // Direct diamond: A -> B -> C and A -> C
        {
            constexpr std::string_view kSrc{
R"(void fnC() { int x = 1; int y = 2; int z = 3; int w = 4; }
void fnB() { fnC(); int x = 1; int y = 2; int z = 3; }
void fnA() { fnB(); fnC(); int x = 1; int y = 2; }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("diamond.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_TRUE(hasViolation(repo, ViolationKind::DirectedDiamond, "fnA", "fnA -> fnB -> fnC"));
            EXPECT_EQ(countViolations(repo, ViolationKind::DirectedDiamond), 1ULL);
        }

        // Multi-hop diamond: A -> B -> X -> C and A -> C
        {
            constexpr std::string_view kSrc{
R"(void fnC() { int a = 1; }
void fnX() { fnC(); }
void fnB() { fnX(); }
void fnA() { fnB(); fnC(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("deep_diamond.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_TRUE(hasViolation(repo, ViolationKind::DirectedDiamond, "fnA", "fnA -> fnB -> fnC"));
        }

        // Clean hierarchy (A -> B -> C, no A -> C) yields 0 diamonds
        {
            constexpr std::string_view kSrc{
R"(void fnC() { int a = 1; }
void fnB() { fnC(); }
void fnA() { fnB(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("clean.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_EQ(countViolations(repo, ViolationKind::DirectedDiamond), 0ULL);
        }
    }

    // -------------------------------------------------------------------------
    // 15. Violations: DuplicateCall (direct repeated A -> D and reconvergent A -> {B, C} -> D)
    // -------------------------------------------------------------------------
    TEST(MetricsTest, ViolationsDuplicateCall)
    {
        // Direct repeated call: A -> D, A -> D
        {
            constexpr std::string_view kSrc{
R"(void work() { int x = 1; }
void caller() { work(); work(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("dup_direct.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_TRUE(hasViolation(repo, ViolationKind::DuplicateCall, "caller", "caller -> work (x2)"));
            EXPECT_EQ(countViolations(repo, ViolationKind::DuplicateCall), 1ULL);
        }

        // Reconvergent branches: A -> B -> D and A -> C -> D
        {
            constexpr std::string_view kSrc{
R"(void sharedSink() { int x = 1; }
void branchB() { sharedSink(); }
void branchC() { sharedSink(); }
void rootA() { branchB(); branchC(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("dup_reconverge.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_TRUE(hasViolation(repo, ViolationKind::DuplicateCall, "rootA", "-> sharedSink"));
            EXPECT_EQ(countViolations(repo, ViolationKind::DuplicateCall), 1ULL);
            EXPECT_EQ(countViolations(repo, ViolationKind::DirectedDiamond), 0ULL);
        }

        // Single call produces no duplicate violation
        {
            constexpr std::string_view kSrc{
R"(void work() { int x = 1; }
void caller() { work(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("single.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_EQ(countViolations(repo, ViolationKind::DuplicateCall), 0ULL);
        }
    }

    // -------------------------------------------------------------------------
    // 16. Violations: PureLinearChain (A -> B -> C, branching breaks chain, cycle safety)
    // -------------------------------------------------------------------------
    TEST(MetricsTest, ViolationsPureLinearChain)
    {
        // Pure 3-node chain: A -> B -> C
        {
            constexpr std::string_view kSrc{
R"(void stepC() { int x = 1; }
void stepB() { stepC(); }
void stepA() { stepB(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("linear.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_TRUE(hasViolation(repo, ViolationKind::PureLinearChain, "stepA", "stepA -> stepB -> stepC"));
            EXPECT_EQ(countViolations(repo, ViolationKind::PureLinearChain), 1ULL);
        }

        // Non-linear: B has in-degree 2 (called by A1 and A2) -> not a pure linear pass-through
        {
            constexpr std::string_view kSrc{
R"(void stepC() { int x = 1; }
void stepB() { stepC(); }
void caller1() { stepB(); }
void caller2() { stepB(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("shared_mid.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_EQ(countViolations(repo, ViolationKind::PureLinearChain), 0ULL);
        }

        // Non-linear: B has out-degree 2 (calls C1 and C2) -> not a pure linear chain
        {
            constexpr std::string_view kSrc{
R"(void c1() {}
void c2() {}
void mid() { c1(); c2(); }
void top() { mid(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("fanout.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_EQ(countViolations(repo, ViolationKind::PureLinearChain), 0ULL);
        }

        // Mutual cycle (A -> B -> A) terminates safely without hanging
        {
            constexpr std::string_view kSrc{
R"(void a() { b(); }
void b() { a(); }
)" };
            const RepoAnalysisResult repo{ aggregateRepoAnalysis({
                analyzeSource("cycle_linear.cpp", kSrc, tree_sitter_cpp())
            }) };

            EXPECT_EQ(countViolations(repo, ViolationKind::PureLinearChain), 0ULL);
        }
    }

    // -------------------------------------------------------------------------
    // 17. Internal Method Tracking (clear/append tracked; std:: / external ignored)
    // -------------------------------------------------------------------------
    TEST(MetricsTest, InternalMethodsTrackedExternalIgnored)
    {
        constexpr std::string_view kSrc{
R"(void MyBuf::clear() { int a = 1; }
void MyBuf::append(int v) { int b = v; }
void MyBuf::reset() {
    clear();
    append(1);
    std::sort(x, y);
    externalUnknown();
    externalUnknown();
}
void driver(MyBuf& buf) {
    buf.clear();
    buf.clear();
}
)" };

        const RepoAnalysisResult repo{ aggregateRepoAnalysis({
            analyzeSource("internal_methods.cpp", kSrc, tree_sitter_cpp())
        }) };

        // Internal clear() and append() are resolved in the call graph
        const FunctionMetrics* fnClear{ findFunctionInRepo(repo, "MyBuf::clear") };
        const FunctionMetrics* fnAppend{ findFunctionInRepo(repo, "MyBuf::append") };
        ASSERT_NE(fnClear, nullptr);
        ASSERT_NE(fnAppend, nullptr);
        EXPECT_GE(fnClear->m_maxCallDepth, 1U);
        EXPECT_GE(fnAppend->m_maxCallDepth, 1U);

        // Repeated internal buf.clear() IS flagged as a DuplicateCall
        EXPECT_TRUE(hasViolation(repo, ViolationKind::DuplicateCall, "driver", "MyBuf::clear (x2)"));

        // Repeated external calls (externalUnknown) and std:: calls are ignored
        EXPECT_FALSE(hasViolation(repo, ViolationKind::DuplicateCall, "MyBuf::reset", "externalUnknown"));
    }
}