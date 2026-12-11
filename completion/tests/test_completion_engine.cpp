#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "ast/ast.h"
#include "completion/completion_engine.h"

namespace rogue
{
    // =========================================================================
    // 1. Pure Leaf Helpers
    // =========================================================================

    TEST(CompletionEngineTest, IsCallableCompletionKind)
    {
        EXPECT_TRUE(isCallableCompletionKind(SymbolKind::Function));
        EXPECT_TRUE(isCallableCompletionKind(SymbolKind::MemberFunction));

        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::Unknown));
        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::MemberVariable));
        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::LocalVariable));
        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::Parameter));

        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::ClassOrStruct));
        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::Namespace));
        EXPECT_FALSE(isCallableCompletionKind(SymbolKind::EnumConstant));
        EXPECT_FALSE(isCallableCompletionKind(static_cast<SymbolKind>(255U)));
    }

    TEST(CompletionEngineTest, ExtractFunctionParameterGhostText)
    {
        // Empty / no parentheses / empty parameter list
        EXPECT_EQ(extractFunctionParameterGhostText(""), "...");
        EXPECT_EQ(extractFunctionParameterGhostText("void foo"), "...");
        EXPECT_EQ(extractFunctionParameterGhostText("void foo()"), "...");
        EXPECT_EQ(extractFunctionParameterGhostText("void foo( \t\n )"), "...");

        // Standard multi-line and irregular whitespace normalization
        EXPECT_EQ(extractFunctionParameterGhostText("int calc( int a ,\n\t double b , const char* c )"), "int a, double b, const char* c");

        // Nested parentheses (function pointers / default calls)
        EXPECT_EQ(extractFunctionParameterGhostText("void run(std::function<void(int, int)> cb, int x = get(1))"), "std::function<void(int, int)> cb, int x = get(1)");

        // Unclosed paren (truncated signature)
        EXPECT_EQ(extractFunctionParameterGhostText("void partial(int a, int b"), "int a, int b");
    }

    TEST(CompletionEngineTest, FormatCompletionKindBadge)
    {
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::MemberVariable), "[Field]");
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::MemberFunction), "[Method]");
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::LocalVariable), "[Local]");
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::Parameter), "[Param]");

        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::Function), "[Fn]");
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::ClassOrStruct), "[Type]");
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::Namespace), "[NS]");
        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::EnumConstant), "[Enum]");

        EXPECT_EQ(formatCompletionKindBadge(SymbolKind::Unknown), "[Sym]");
        EXPECT_EQ(formatCompletionKindBadge(static_cast<SymbolKind>(99U)), "[Sym]");
    }

    TEST(CompletionEngineTest, ClassifyMemberCompletionTier)
    {
        // Untyped enclosing class members (isPrimaryType & depth ignored)
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberVariable,
            false,
            true,
            0U), CompletionTier::UntypedEnclosingMemberVar);
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberFunction,
            false,
            false,
            3U), CompletionTier::UntypedEnclosingMemberFunc);

        // Typed primary direct (depth == 0)
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberVariable,
            true,
            true,
            0U), CompletionTier::TypedDirectMemberVar);
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberFunction,
            true,
            true,
            0U), CompletionTier::TypedDirectMemberFunc);

        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::EnumConstant,
            true,
            true,
            0U), CompletionTier::TypedDirectOther);

        // Typed primary inherited (depth > 0, including max uint32_t)
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberVariable,
            true,
            true,
            1U), CompletionTier::TypedInheritedMemberVar);
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberFunction,
            true,
            true,
            std::numeric_limits<uint32_t>::max()), CompletionTier::TypedInheritedMemberFunc);

        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::ClassOrStruct,
            true,
            true,
            2U), CompletionTier::TypedSecondaryOther);

        // Typed secondary (non-primary candidate type)
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberVariable,
            true,
            false,
            0U), CompletionTier::TypedSecondaryMemberVar);
        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::MemberFunction,
            true,
            false,
            0U), CompletionTier::TypedSecondaryMemberFunc);

        EXPECT_EQ(classifyMemberCompletionTier(
            SymbolKind::Unknown,
            true,
            false,
            0U), CompletionTier::TypedSecondaryOther);
    }

    TEST(CompletionEngineTest, ScoreCompletionPrefix)
    {
        int32_t score{ -1 };

        // Empty candidate always rejected
        EXPECT_FALSE(scoreCompletionPrefix("a", "", score));
        EXPECT_EQ(score, 0);
        EXPECT_FALSE(scoreCompletionPrefix("", "", score));
        EXPECT_EQ(score, 0);

        // Empty prefix matches any non-empty candidate with 0
        EXPECT_TRUE(scoreCompletionPrefix("", "renderFrame", score));
        EXPECT_EQ(score, 0);

        // Exact substring beats fuzzy subsequence
        int32_t subScore{ 0 };
        int32_t fuzzyScore{ 0 };
        EXPECT_TRUE(scoreCompletionPrefix("render", "renderFrame", subScore));
        EXPECT_TRUE(scoreCompletionPrefix("rF", "renderFrame", fuzzyScore));

        EXPECT_GT(subScore, fuzzyScore);

        // Non-matching prefix
        EXPECT_FALSE(scoreCompletionPrefix("zzz", "renderFrame", score));
        EXPECT_EQ(score, 0);
    }

    TEST(CompletionEngineTest, IsImportedFilePath)
    {
        EXPECT_FALSE(isImportedFilePath("", { "a.h" }));
        EXPECT_FALSE(isImportedFilePath("a.h", {}));
        EXPECT_FALSE(isImportedFilePath("a.h", { "" }));

        // Exact & suffix boundary matches (including ./ and ../ and backslashes)
        EXPECT_TRUE(isImportedFilePath("include/document/buffer.h", { "document/buffer.h" }));
        EXPECT_TRUE(isImportedFilePath("./src\\document\\buffer.h", { "../document/buffer.h" }));
        EXPECT_FALSE(isImportedFilePath("src/my_buffer.h", { "buffer.h" })); // must respect '/' boundary

        // Dotted module imports (Python / Java) matched against stem
        EXPECT_TRUE(isImportedFilePath("src/utils/math.py", { "utils.math" }));
        EXPECT_TRUE(isImportedFilePath("com/rogue/Editor.java", { "com.rogue.Editor" }));
        EXPECT_FALSE(isImportedFilePath("src/utils/matrix.py", { "utils.math" }));
    }

    TEST(CompletionEngineTest, CollectLiveTypeHierarchy)
    {
        EXPECT_TRUE(collectLiveTypeHierarchy("", {}).empty());

        // Linear chain + diamond + cycle (must terminate without duplicates)
        const std::vector<InheritanceEdge> edges{
            { "Leaf", "MidA" },
            { "Leaf", "MidB" },
            { "MidA", "Base" },
            { "MidB", "Base" },
            { "Base", "Leaf" }, // cycle back to root
            { "Base", "" }      // empty base ignored
        };

        const auto hier{ collectLiveTypeHierarchy("Leaf", edges) };
        ASSERT_EQ(hier.size(), 4ULL);
        EXPECT_EQ(hier[0].first, "Leaf");
        EXPECT_EQ(hier[0].second, 0U);

        EXPECT_EQ(hier[1].first, "MidA");
        EXPECT_EQ(hier[1].second, 1U);
        EXPECT_EQ(hier[2].first, "MidB");
        EXPECT_EQ(hier[2].second, 1U);

        EXPECT_EQ(hier[3].first, "Base");
        EXPECT_EQ(hier[3].second, 2U);
    }

    TEST(CompletionEngineTest, CompareCompletionItemBetter)
    {
        CompletionItem a{};
        CompletionItem b{};

        // 1. Higher score wins
        a.m_score = 200;
        b.m_score = 100;
        EXPECT_TRUE(compareCompletionItemBetter(a, b));
        EXPECT_FALSE(compareCompletionItemBetter(b, a));

        // 2. Shallower inheritance depth wins on equal score
        b.m_score = 200;
        a.m_inheritanceDepth = 0U;
        b.m_inheritanceDepth = 1U;
        EXPECT_TRUE(compareCompletionItemBetter(a, b));

        EXPECT_FALSE(compareCompletionItemBetter(b, a));

        // 3. Live buffer beats stale index on equal score & depth
        b.m_inheritanceDepth = 0U;
        a.m_fromLiveBuffer = true;
        b.m_fromLiveBuffer = false;
        EXPECT_TRUE(compareCompletionItemBetter(a, b));

        EXPECT_FALSE(compareCompletionItemBetter(b, a));

        // 4. Alphabetical label tie-breaker
        b.m_fromLiveBuffer = true;
        a.m_label = "alpha";
        b.m_label = "beta";
        EXPECT_TRUE(compareCompletionItemBetter(a, b));

        EXPECT_FALSE(compareCompletionItemBetter(b, a));

        // 5. Alphabetical ownerType tie-breaker
        b.m_label = "alpha";
        a.m_ownerType = "Base";
        b.m_ownerType = "Derived";
        EXPECT_TRUE(compareCompletionItemBetter(a, b));

        EXPECT_FALSE(compareCompletionItemBetter(b, a));

        // Identical items -> strict weak ordering returns false
        b.m_ownerType = "Base";
        EXPECT_FALSE(compareCompletionItemBetter(a, b));
    }

    // =========================================================================
    // 2. Completion Generation (Typed, Untyped, Deduplication, Limits & Tree)
    // =========================================================================

    TEST(CompletionEngineTest, GenerateCompletionsTypedAndInheritedAndDedup)
    {
        RepoSymbolIndex index{};
        FileSymbols baseFile{};
        baseFile.m_relativePath = "base.h";
        baseFile.m_symbols.push_back(IndexedSymbol{ .m_name = "m_baseField", .m_kind = SymbolKind::MemberVariable, .m_ownerType = "Base", .m_returnType = "int", .m_filePath = "base.h" });

        baseFile.m_symbols.push_back(IndexedSymbol{ .m_name = "compute", .m_kind = SymbolKind::MemberFunction, .m_ownerType = "Base", .m_filePath = "base.h", .m_signature = "int compute(int x, int y)" });
        index.replaceFileSymbols(std::move(baseFile));

        AstContext ctx{};
        ctx.m_trigger = CompletionTrigger::MemberDot;
        ctx.m_replaceStart = 10ULL;
        ctx.m_replaceEnd = 10ULL;

        ctx.m_candidateTypes.push_back(CandidateType{ "Derived", true });
        ctx.m_fileSymbols.m_relativePath = "derived.h";
        ctx.m_fileSymbols.m_inheritance.push_back(InheritanceEdge{ "Derived", "Base" });
        ctx.m_fileSymbols.m_symbols.push_back(IndexedSymbol{ .m_name = "m_directField", .m_kind = SymbolKind::MemberVariable, .m_ownerType = "Derived", .m_returnType = "float", .m_filePath = "derived.h" });

        ctx.m_fileSymbols.m_symbols.push_back(IndexedSymbol{ .m_name = "compute", .m_kind = SymbolKind::MemberFunction, .m_ownerType = "Base", .m_filePath = "derived.h", .m_signature = "int compute(int liveArg)" });

        const CompletionResult res{ generateCompletions(ctx, &index) };
        EXPECT_EQ(res.m_trigger, CompletionTrigger::MemberDot);
        EXPECT_EQ(res.m_replaceStart, 10ULL);
        EXPECT_EQ(res.m_replaceEnd, 10ULL);

        ASSERT_GE(res.m_items.size(), 2ULL);

        // Direct member variable ranks above inherited method
        EXPECT_EQ(res.m_items[0].m_label, "m_directField");
        EXPECT_EQ(res.m_items[0].m_insertText, "m_directField");
        EXPECT_EQ(res.m_items[0].m_tier, CompletionTier::TypedDirectMemberVar);

        // Live buffer "compute" beats stale index "compute" and gets "()" + ghost text
        bool foundCompute{ false };
        for (const CompletionItem& item : res.m_items)
        {
            if(item.m_label == "compute")
            {
                foundCompute = true;
                EXPECT_TRUE(item.m_fromLiveBuffer);
                EXPECT_EQ(item.m_insertText, "compute()");
                EXPECT_EQ(item.m_ghostText, "int liveArg");
            }
        }
        EXPECT_TRUE(foundCompute);
    }

    TEST(CompletionEngineTest, GenerateCompletionsUntypedOptionsAndMaxResults)
    {
        RepoSymbolIndex index{};
        FileSymbols repoFile{};
        repoFile.m_relativePath = "other/util.h";
        repoFile.m_symbols.push_back(IndexedSymbol{ .m_name = "repoHelper", .m_kind = SymbolKind::Function, .m_filePath = "other/util.h", .m_signature = "void repoHelper()" });

        index.replaceFileSymbols(std::move(repoFile));

        AstContext ctx{};
        ctx.m_trigger = CompletionTrigger::Untyped;
        ctx.m_fileSymbols.m_relativePath = "main.cpp";
        ctx.m_locals.push_back(LocalBinding{ "localCount", "int", "", SymbolKind::LocalVariable, 5U });

        ctx.m_fileSymbols.m_symbols.push_back(IndexedSymbol{ .m_name = "fileFunc", .m_kind = SymbolKind::Function, .m_filePath = "main.cpp", .m_signature = "void fileFunc()" });

        // Repo fallback disabled -> repoHelper excluded
        CompletionOptions noRepo{};
        noRepo.m_includeRepoFallback = false;
        const CompletionResult r1{ generateCompletions(ctx, &index, noRepo) };
        ASSERT_EQ(r1.m_items.size(), 2ULL);

        EXPECT_EQ(r1.m_items[0].m_label, "localCount");
        EXPECT_EQ(r1.m_items[1].m_label, "fileFunc");

        // MaxResults = 1 truncates to top candidate
        CompletionOptions capped{};
        capped.m_maxResults = 1ULL;
        const CompletionResult r2{ generateCompletions(ctx, &index, capped) };
        ASSERT_EQ(r2.m_items.size(), 1ULL);

        EXPECT_EQ(r2.m_items[0].m_label, "localCount");

        // MaxResults = 0 (unlimited) + repo fallback enabled -> includes all 3
        CompletionOptions unlimited{};
        unlimited.m_maxResults = 0ULL;
        unlimited.m_includeRepoFallback = true;
        const CompletionResult r3{ generateCompletions(ctx, &index, unlimited) };

        EXPECT_EQ(r3.m_items.size(), 3ULL);
    }

    TEST(CompletionEngineTest, GenerateCompletionsFromTreeNullAndValid)
    {
        // Null tree / empty source returns empty items safely
        const CompletionResult emptyRes{
            generateCompletionsFromTree(nullptr, "", Language::Cpp, 0ULL, nullptr, "a.cpp")
        };
        EXPECT_TRUE(emptyRes.m_items.empty());

        constexpr std::string_view kSrc{
            "struct Engine {\n"
            "    int m_speed;\n"
            "    void start(int rpm) {}\n"
            "};\n"
            "void run(Engine e) {\n"
            "    e.st\n"
            "}\n"
        };

        TSParserPtr parser{ ts_parser_new() };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        ASSERT_NE(tree, nullptr);

        const size_t cursorPos{ kSrc.find("e.st") + 4ULL };
        const CompletionResult res{
            generateCompletionsFromTree(tree.get(), kSrc, Language::Cpp, cursorPos, nullptr, "engine.cpp")
        };

        EXPECT_EQ(res.m_trigger, CompletionTrigger::MemberDot);
        EXPECT_EQ(res.m_prefix, "st");
        ASSERT_EQ(res.m_items.size(), 1ULL);
        EXPECT_EQ(res.m_items[0].m_label, "start");

        EXPECT_EQ(res.m_items[0].m_insertText, "start()");
        EXPECT_EQ(res.m_items[0].m_ghostText, "int rpm");
    }
}