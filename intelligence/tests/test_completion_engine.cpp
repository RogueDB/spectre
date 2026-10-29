#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "intelligence/completion_engine.h"
#include "intelligence/symbol_extractor.h"
#include "intelligence/symbol_index.h"

namespace
{
    int indexOfLabel(const rogue::CompletionResult& res, const std::string_view label)
    {
        for (size_t i{ 0ULL }; i < res.m_items.size(); ++i)
        {
            if (res.m_items[i].m_label == label) return static_cast<int>(i);
        }
        return -1;
    }

    const rogue::CompletionItem* findItem(const rogue::CompletionResult& res, const std::string_view label)
    {
        const int idx{ indexOfLabel(res, label) };
        return (idx >= 0) ? &res.m_items[static_cast<size_t>(idx)] : nullptr;
    }
}

// =============================================================================
// 1. Scoring, Badges & Import Path Matching (Min, Max, Valid, Invalid, Branches)
// =============================================================================

TEST(CompletionEngineTest, ScorePrefixAndComputeCompletionScoreMinMaxInvalidValid)
{
    int32_t score{ 999 };

    // Invalid: empty candidate always rejected
    EXPECT_FALSE(rogue::scoreCompletionPrefix("", "", score));
    EXPECT_EQ(score, 0);
    EXPECT_FALSE(rogue::scoreCompletionPrefix("abc", "", score));
    EXPECT_EQ(score, 0);

    // Valid: empty prefix matches any non-empty candidate with score 0
    EXPECT_TRUE(rogue::scoreCompletionPrefix("", "render", score));
    EXPECT_EQ(score, 0);

    // Exact / substring beats fuzzy subsequence, and non-matching fails
    int32_t exactScore{ 0 };
    int32_t subScore{ 0 };
    int32_t fuzzyScore{ 0 };
    ASSERT_TRUE(rogue::scoreCompletionPrefix("render", "render", exactScore));
    ASSERT_TRUE(rogue::scoreCompletionPrefix("ren", "renderWindow", subScore));
    ASSERT_TRUE(rogue::scoreCompletionPrefix("gAW", "getActiveWindow", fuzzyScore));
    EXPECT_GT(exactScore, subScore);
    EXPECT_GT(subScore, fuzzyScore);
    EXPECT_GT(fuzzyScore, 0);

    EXPECT_FALSE(rogue::scoreCompletionPrefix("zzz", "render", score));
    EXPECT_EQ(score, 0);

    // computeCompletionScore: wide tier stride guarantees tiers never invert even with max matchScore & depth
    const int32_t lowTierHighMatch{
        rogue::computeCompletionScore(rogue::CompletionTier::TypedDirectMemberFunc, 15000, 0U)
    };
    const int32_t highTierLowMatch{
        rogue::computeCompletionScore(rogue::CompletionTier::TypedDirectMemberVar, 0, std::numeric_limits<uint32_t>::max())
    };
    EXPECT_GT(highTierLowMatch, lowTierHighMatch);

    // Shallow inheritance depth outranks deeper depth within same tier
    const int32_t depth1{ rogue::computeCompletionScore(rogue::CompletionTier::TypedInheritedMemberVar, 5000, 1U) };
    const int32_t depth3{ rogue::computeCompletionScore(rogue::CompletionTier::TypedInheritedMemberVar, 5000, 3U) };
    EXPECT_GT(depth1, depth3);
}

TEST(CompletionEngineTest, FormatKindBadgeAndIsImportedFilePathAllBranches)
{
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::MemberVariable), "[Field]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::MemberFunction), "[Method]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::LocalVariable), "[Local]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::Parameter), "[Param]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::Function), "[Fn]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::ClassOrStruct), "[Type]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::Namespace), "[NS]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::EnumConstant), "[Enum]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(rogue::SymbolKind::Unknown), "[Sym]");
    EXPECT_EQ(rogue::formatCompletionKindBadge(static_cast<rogue::SymbolKind>(255U)), "[Sym]");

    // Invalid / empty
    EXPECT_FALSE(rogue::isImportedFilePath("", { "a.h" }));
    EXPECT_FALSE(rogue::isImportedFilePath("a.h", {}));
    EXPECT_FALSE(rogue::isImportedFilePath("a.h", { "" }));
    EXPECT_FALSE(rogue::isImportedFilePath("./", { "a.h" }));

    // Exact, suffix-on-slash-boundary, relative ../, and negative non-boundary match
    EXPECT_TRUE(rogue::isImportedFilePath("menus/menu_common.h", { "menus/menu_common.h" }));
    EXPECT_TRUE(rogue::isImportedFilePath("view/window.h", { "window.h" }));
    EXPECT_TRUE(rogue::isImportedFilePath("view/window.h", { "../view/window.h" }));
    EXPECT_FALSE(rogue::isImportedFilePath("view/my_window.h", { "window.h" })); // No '/' boundary

    // Extensionless & dotted module imports (Python/Java/C#)
    EXPECT_TRUE(rogue::isImportedFilePath("pkg/utils/math.py", { "utils.math" }));
    EXPECT_TRUE(rogue::isImportedFilePath("src/util.js", { "./util" }));
    EXPECT_FALSE(rogue::isImportedFilePath("src/other.cpp", { "menus/menu_common.h" }));
}

// =============================================================================
// 2. Typed Completion Tier Ordering, Smart Pointers & Live Override
// =============================================================================

TEST(CompletionEngineTest, TypedCompletionOrdersDirectVarsFuncsInheritedAndSecondary)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;

    index.replaceFileSymbols(extractor.extractFromSource(
        "class unique_ptr {\n"
        "public:\n"
        "    void reset();\n"
        "};\n"
        "class BaseWin {\n"
        "public:\n"
        "    int m_baseId;\n"
        "    void baseMethod();\n"
        "};\n"
        "class Window : public BaseWin {\n"
        "public:\n"
        "    int m_width;\n"
        "    void render();\n"
        "};\n",
        rogue::Language::Cpp,
        "view/window.h"
    ));

    // Also add .cpp implementation for Window::render to verify deduplication
    index.replaceFileSymbols(extractor.extractFromSource(
        "void Window::render() {}\n",
        rogue::Language::Cpp,
        "view/window.cpp"
    ));

    // Arrow on std::unique_ptr<Window>: Window is primary, unique_ptr is secondary
    constexpr std::string_view code{
        "void f() {\n"
        "    std::unique_ptr<Window> win;\n"
        "    win->\n"
        "}\n"
    };
    const auto res{
        rogue::generateCompletionsForSource(code, rogue::Language::Cpp, code.find("win->") + 5ULL, &index, "app.cpp")
    };

    EXPECT_EQ(res.m_trigger, rogue::CompletionTrigger::MemberArrow);
    EXPECT_TRUE(res.m_prefix.empty());

    const int idxDirectVar{ indexOfLabel(res, "m_width") };
    const int idxDirectFn{ indexOfLabel(res, "render") };
    const int idxInhVar{ indexOfLabel(res, "m_baseId") };
    const int idxInhFn{ indexOfLabel(res, "baseMethod") };
    const int idxSecondary{ indexOfLabel(res, "reset") };

    ASSERT_GE(idxDirectVar, 0);
    ASSERT_GE(idxDirectFn, 0);
    ASSERT_GE(idxInhVar, 0);
    ASSERT_GE(idxInhFn, 0);
    ASSERT_GE(idxSecondary, 0);

    // Strict tier ordering: direct var > direct fn > inherited var > inherited fn > secondary
    EXPECT_LT(idxDirectVar, idxDirectFn);
    EXPECT_LT(idxDirectFn, idxInhVar);
    EXPECT_LT(idxInhVar, idxInhFn);
    EXPECT_LT(idxInhFn, idxSecondary);

    // Window::render declared in .h and defined in .cpp appears only once
    int renderCount{ 0 };
    for (const auto& item : res.m_items)
    {
        if (item.m_label == "render") ++renderCount;
    }
    EXPECT_EQ(renderCount, 1);

    // Unknown receiver produces 0 completions (no unrelated pollution)
    constexpr std::string_view unknownCode{ "void f() { ghostObj. }\n" };
    const auto unknownRes{
        rogue::generateCompletionsForSource(unknownCode, rogue::Language::Cpp, unknownCode.find(".") + 1ULL, &index)
    };
    EXPECT_TRUE(unknownRes.m_items.empty());
}

TEST(CompletionEngineTest, TypedCompletionLiveBufferOverridesStaleIndexEntries)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;

    // Stale indexed version of box.h has `m_oldField` and `m_shared`
    index.replaceFileSymbols(extractor.extractFromSource(
        "class Box { public: int m_oldField; int m_shared; };\n",
        rogue::Language::Cpp,
        "box.h"
    ));

    // Unsaved live buffer of box.h removed `m_oldField`, changed `m_shared`, and added `m_newField`
    constexpr std::string_view liveBox{
        "class Box {\n"
        "public:\n"
        "    double m_shared;\n"
        "    int m_newField;\n"
        "    void test() { this->m_ }\n"
        "};\n"
    };
    const auto res{
        rogue::generateCompletionsForSource(liveBox, rogue::Language::Cpp, liveBox.find("this->m_") + 8ULL, &index, "box.h")
    };

    EXPECT_EQ(findItem(res, "m_oldField"), nullptr); // Stale index entry suppressed for active file
    ASSERT_NE(findItem(res, "m_newField"), nullptr);
    EXPECT_TRUE(findItem(res, "m_newField")->m_fromLiveBuffer);
    ASSERT_NE(findItem(res, "m_shared"), nullptr);
    EXPECT_TRUE(findItem(res, "m_shared")->m_fromLiveBuffer);
    EXPECT_NE(findItem(res, "m_shared")->m_detail.find("double"), std::string::npos);
}

// =============================================================================
// 3. Untyped Completion Tier Ordering, Options & Buffer Entry Point
// =============================================================================

TEST(CompletionEngineTest, UntypedCompletionOrdersAllTiersCorrectly)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;

    // Imported dependency file
    index.replaceFileSymbols(extractor.extractFromSource(
        "void importedFn() {}\n"
        "class ImportedType { public: int m_ignoredOtherClassField; };\n",
        rogue::Language::Cpp,
        "deps/imported.h"
    ));

    // Non-imported repo fallback file
    index.replaceFileSymbols(extractor.extractFromSource(
        "void repoFn() {}\n"
        "class RepoType {};\n",
        rogue::Language::Cpp,
        "other/repo.h"
    ));

    // Active file inside class Panel
    constexpr std::string_view activeCode{
        "#include \"deps/imported.h\"\n"
        "class FileType {};\n"
        "static void fileFn() {}\n"
        "class Panel {\n"
        "public:\n"
        "    int m_panelVar;\n"
        "    void panelMethod() {\n"
        "        int localVar = 0;\n"
        "        \n"
        "    }\n"
        "};\n"
    };

    const size_t cursor{ activeCode.find("localVar = 0;\n") + 14ULL };
    const auto res{
        rogue::generateCompletionsForSource(activeCode, rogue::Language::Cpp, cursor, &index, "ui/panel.cpp")
    };

    EXPECT_EQ(res.m_trigger, rogue::CompletionTrigger::Untyped);

    // Unrelated class member from imported file must NOT appear in untyped completion
    EXPECT_EQ(findItem(res, "m_ignoredOtherClassField"), nullptr);

    const int idxEncVar{ indexOfLabel(res, "m_panelVar") };
    const int idxEncFn{ indexOfLabel(res, "panelMethod") };
    const int idxLocal{ indexOfLabel(res, "localVar") };
    const int idxFileFn{ indexOfLabel(res, "fileFn") };
    const int idxFileType{ indexOfLabel(res, "FileType") };
    const int idxImpFn{ indexOfLabel(res, "importedFn") };
    const int idxImpType{ indexOfLabel(res, "ImportedType") };
    const int idxRepoFn{ indexOfLabel(res, "repoFn") };
    const int idxRepoType{ indexOfLabel(res, "RepoType") };

    ASSERT_GE(idxEncVar, 0);
    ASSERT_GE(idxEncFn, 0);
    ASSERT_GE(idxLocal, 0);
    ASSERT_GE(idxFileFn, 0);
    ASSERT_GE(idxFileType, 0);
    ASSERT_GE(idxImpFn, 0);
    ASSERT_GE(idxImpType, 0);
    ASSERT_GE(idxRepoFn, 0);
    ASSERT_GE(idxRepoType, 0);

    // Exact untyped tier hierarchy
    EXPECT_LT(idxEncVar, idxEncFn);
    EXPECT_LT(idxEncFn, idxLocal);
    EXPECT_LT(idxLocal, idxFileFn);
    EXPECT_LT(idxFileFn, idxFileType);
    EXPECT_LT(idxFileType, idxImpFn);
    EXPECT_LT(idxImpFn, idxImpType);
    EXPECT_LT(idxImpType, idxRepoFn);
    EXPECT_LT(idxRepoFn, idxRepoType);

    // Disabling repo fallback excludes repoFn and RepoType while keeping imported symbols
    rogue::CompletionOptions noFallback;
    noFallback.m_includeRepoFallback = false;
    const auto resNoFallback{
        rogue::generateCompletionsForSource(activeCode, rogue::Language::Cpp, cursor, &index, "ui/panel.cpp", noFallback)
    };
    EXPECT_NE(findItem(resNoFallback, "importedFn"), nullptr);
    EXPECT_EQ(findItem(resNoFallback, "repoFn"), nullptr);
    EXPECT_EQ(findItem(resNoFallback, "RepoType"), nullptr);
}

TEST(CompletionEngineTest, OptionsMaxResultsNullIndexAndBufferEntryPoint)
{
    rogue::Buffer buf;
    buf.m_filePath = "src/demo.cpp";
    buf.m_language = rogue::Language::Cpp;
    buf.m_data.insert(
        "void alphaOne() {}\n"
        "void alphaTwo() {}\n"
        "void alphaThree() {}\n"
        "void test() { alpha }\n"
    );
    buf.m_data.moveCursor(20ULL);

    const size_t cursor{ buf.m_data.toString().find("alpha }") + 5ULL };

    // maxResults == 2 truncates results
    rogue::CompletionOptions capTwo;
    capTwo.m_maxResults = 2ULL;
    const auto capped{ rogue::generateCompletionsForBuffer(buf, cursor, nullptr, "", capTwo) };
    EXPECT_EQ(capped.m_prefix, "alpha");
    EXPECT_EQ(capped.m_items.size(), 2ULL);

    // maxResults == 0 (unlimited) returns all 3
    rogue::CompletionOptions unlimited;
    unlimited.m_maxResults = 0ULL;
    const auto all{ rogue::generateCompletionsForBuffer(buf, cursor, nullptr, "override.cpp", unlimited) };
    EXPECT_EQ(all.m_items.size(), 3ULL);

    // Empty buffer / Language::None returns empty items safely
    rogue::Buffer emptyBuf;
    const auto emptyRes{ rogue::generateCompletionsForBuffer(emptyBuf, 0ULL, nullptr) };
    EXPECT_TRUE(emptyRes.m_items.empty());
}
