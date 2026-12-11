#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include "ast/ast.h"

namespace rogue
{
    // =========================================================================
    // 1. Handle Deleter & Grammar Registry
    // =========================================================================

    TEST(AstTest, TsHandleDeleterHandlesNullAndValidObjects)
    {
        TsHandleDeleter del{};
        del(static_cast<TSParser*>(nullptr));
        del(static_cast<TSTree*>(nullptr));
        del(static_cast<TSQuery*>(nullptr));

        del(static_cast<TSQueryCursor*>(nullptr));

        TSParserPtr parser{ ts_parser_new() };
        ASSERT_NE(parser, nullptr);

        TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, "int x = 1;") };
        ASSERT_NE(tree, nullptr);

        uint32_t errOff{ 0U };
        TSQueryError errType{ TSQueryErrorNone };
        TSQueryPtr query{
            ts_query_new(resolveTsLanguage(Language::Cpp), "(identifier) @id", 16U, &errOff, &errType)
        };

        ASSERT_NE(query, nullptr);

        TSQueryCursorPtr cursor{ ts_query_cursor_new() };
        ASSERT_NE(cursor, nullptr);
    }

    TEST(AstTest, ResolveTsLanguageAndSupportAndNames)
    {
        constexpr Language kSupported[] = {
            Language::C,
            Language::Cpp,
            Language::Go,
            Language::JavaScript,
            Language::Rust,
            Language::Java,
            Language::CSharp,
            Language::Python,
            Language::Proto,
            Language::TypeScript,
            Language::Markdown
        };

        for (const Language lang : kSupported)
        {
            EXPECT_NE(resolveTsLanguage(lang), nullptr);
            EXPECT_TRUE(isTsLanguageSupported(lang));
            EXPECT_NE(resolveTsLanguageName(lang), "none");
            EXPECT_FALSE(resolveTsLanguageName(lang).empty());
        }

        EXPECT_EQ(resolveTsLanguage(Language::None), nullptr);
        EXPECT_FALSE(isTsLanguageSupported(Language::None));
        EXPECT_EQ(resolveTsLanguageName(Language::None), "none");

        const auto invalidLang{ static_cast<Language>(255U) };
        EXPECT_EQ(resolveTsLanguage(invalidLang), nullptr);
        EXPECT_FALSE(isTsLanguageSupported(invalidLang));
        EXPECT_EQ(resolveTsLanguageName(invalidLang), "none");

        EXPECT_EQ(resolveTsLanguageName(Language::Cpp), "cpp");
        EXPECT_EQ(resolveTsLanguageName(Language::CSharp), "c_sharp");
        EXPECT_EQ(resolveTsLanguageName(Language::TypeScript), "typescript");
    }

    TEST(AstTest, NormalizeRepoRelativePath)
    {
        EXPECT_EQ(normalizeRepoRelativePath(""), "");
        EXPECT_EQ(normalizeRepoRelativePath(" \t\n "), "");
        EXPECT_EQ(normalizeRepoRelativePath("."), "");
        EXPECT_EQ(normalizeRepoRelativePath("./"), "");

        EXPECT_EQ(normalizeRepoRelativePath("././src/main.cpp"), "src/main.cpp");
        EXPECT_EQ(normalizeRepoRelativePath("src\\sub\\file.h"), "src/sub/file.h");
        EXPECT_EQ(normalizeRepoRelativePath("src/dir///"), "src/dir");
        EXPECT_EQ(normalizeRepoRelativePath(" ./a\\b/c.cpp/ "), "a/b/c.cpp");

        EXPECT_EQ(normalizeRepoRelativePath("/"), "/");
    }

    // =========================================================================
    // 2. Pure Lexical & TSNode Slice Helpers
    // =========================================================================

    TEST(AstTest, IsAsciiSpaceAndIdentByte)
    {
        // Whitespace
        EXPECT_TRUE(isAsciiSpaceByte(' '));
        EXPECT_TRUE(isAsciiSpaceByte('\t'));
        EXPECT_TRUE(isAsciiSpaceByte('\n'));
        EXPECT_TRUE(isAsciiSpaceByte('\r'));

        EXPECT_TRUE(isAsciiSpaceByte('\v'));
        EXPECT_TRUE(isAsciiSpaceByte('\f'));
        EXPECT_FALSE(isAsciiSpaceByte('\0'));
        EXPECT_FALSE(isAsciiSpaceByte('a'));

        EXPECT_FALSE(isAsciiSpaceByte(static_cast<char>(0xA0)));

        // Identifier boundaries
        EXPECT_TRUE(isAsciiIdentByte('a'));
        EXPECT_TRUE(isAsciiIdentByte('z'));
        EXPECT_TRUE(isAsciiIdentByte('A'));
        EXPECT_TRUE(isAsciiIdentByte('Z'));

        EXPECT_TRUE(isAsciiIdentByte('0'));
        EXPECT_TRUE(isAsciiIdentByte('9'));
        EXPECT_TRUE(isAsciiIdentByte('_'));

        EXPECT_FALSE(isAsciiIdentByte('/')); // '0' - 1
        EXPECT_FALSE(isAsciiIdentByte(':')); // '9' + 1
        EXPECT_FALSE(isAsciiIdentByte('@')); // 'A' - 1
        EXPECT_FALSE(isAsciiIdentByte('[')); // 'Z' + 1

        EXPECT_FALSE(isAsciiIdentByte('`')); // 'a' - 1
        EXPECT_FALSE(isAsciiIdentByte('{')); // 'z' + 1
        EXPECT_FALSE(isAsciiIdentByte('-'));
        EXPECT_FALSE(isAsciiIdentByte('\0'));

        EXPECT_FALSE(isAsciiIdentByte(static_cast<char>(0xFF)));
    }

    TEST(AstTest, TrimAsciiView)
    {
        EXPECT_EQ(trimAsciiView(""), "");
        EXPECT_EQ(trimAsciiView(" \t\r\n\v\f "), "");
        EXPECT_EQ(trimAsciiView("hello"), "hello");
        EXPECT_EQ(trimAsciiView(" hello"), "hello");

        EXPECT_EQ(trimAsciiView("hello "), "hello");
        EXPECT_EQ(trimAsciiView("\t hello world \n"), "hello world");
    }

    TEST(AstTest, AstNodeTextAndTypeAndFirstNamedChild)
    {
        TSNode nullNode{};
        EXPECT_EQ(astNodeText(nullNode, "int x;"), "");
        EXPECT_FALSE(astNodeHasType(nullNode, "declaration"));
        EXPECT_TRUE(ts_node_is_null(astFirstNamedChildOfType(nullNode, "declaration")));

        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{ "int alpha = 1;" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree.get()) };
        EXPECT_TRUE(astNodeHasType(root, "translation_unit"));
        EXPECT_FALSE(astNodeHasType(root, "program"));
        EXPECT_FALSE(astNodeHasType(root, ""));

        EXPECT_EQ(astNodeText(root, kSrc), kSrc);

        // Source shorter than node end byte returns empty safely
        EXPECT_EQ(astNodeText(root, "int"), "");
        EXPECT_EQ(astNodeText(root, ""), "");

        const TSNode decl{ astFirstNamedChildOfType(root, "declaration") };
        ASSERT_FALSE(ts_node_is_null(decl));
        EXPECT_EQ(astNodeText(decl, kSrc), kSrc);

        EXPECT_TRUE(ts_node_is_null(astFirstNamedChildOfType(root, "function_definition")));
    }

    TEST(AstTest, ComputeTsPointAtByte)
    {
        const TSPoint emptyPt{ computeTsPointAtByte("", 0ULL) };
        EXPECT_EQ(emptyPt.row, 0U);
        EXPECT_EQ(emptyPt.column, 0U);

        constexpr std::string_view kLines{ "abc\ndefg\nhi" };

        const TSPoint p0{ computeTsPointAtByte(kLines, 0ULL) };
        EXPECT_EQ(p0.row, 0U);
        EXPECT_EQ(p0.column, 0U);

        // At '\n' (byte 3)
        const TSPoint pNl{ computeTsPointAtByte(kLines, 3ULL) };
        EXPECT_EQ(pNl.row, 0U);
        EXPECT_EQ(pNl.column, 3U);

        // First char of line 2 (byte 4 = 'd')
        const TSPoint pLine2{ computeTsPointAtByte(kLines, 4ULL) };
        EXPECT_EQ(pLine2.row, 1U);
        EXPECT_EQ(pLine2.column, 0U);

        // Mid line 3 (byte 10 = 'i')
        const TSPoint pLine3{ computeTsPointAtByte(kLines, 10ULL) };
        EXPECT_EQ(pLine3.row, 2U);
        EXPECT_EQ(pLine3.column, 1U);

        // Clamped past end of text
        const TSPoint pMax{ computeTsPointAtByte(kLines, std::numeric_limits<size_t>::max()) };
        EXPECT_EQ(pMax.row, 2U);
        EXPECT_EQ(pMax.column, 2U);
    }

    // =========================================================================
    // 3. Semantic AST Kind Predicates & Cursor Anchor Queries
    // =========================================================================

    TEST(AstTest, SemanticKindPredicates)
    {
        EXPECT_TRUE(isAstParenScopeKind("parenthesized_expression"));
        EXPECT_TRUE(isAstParenScopeKind("argument_list"));
        EXPECT_TRUE(isAstParenScopeKind("parameter_list"));
        EXPECT_TRUE(isAstParenScopeKind("if_statement"));

        EXPECT_FALSE(isAstParenScopeKind(""));
        EXPECT_FALSE(isAstParenScopeKind("compound_statement"));

        EXPECT_TRUE(isAstBraceBlockKind("compound_statement"));
        EXPECT_TRUE(isAstBraceBlockKind("block"));
        EXPECT_TRUE(isAstBraceBlockKind("declaration_list"));
        EXPECT_TRUE(isAstBraceBlockKind("field_declaration_list"));

        EXPECT_FALSE(isAstBraceBlockKind(""));
        EXPECT_FALSE(isAstBraceBlockKind("argument_list"));

        EXPECT_TRUE(isAstIdentifierKind("identifier"));
        EXPECT_TRUE(isAstIdentifierKind("field_identifier"));
        EXPECT_TRUE(isAstIdentifierKind("type_identifier"));
        EXPECT_TRUE(isAstIdentifierKind("destructor_name"));

        EXPECT_FALSE(isAstIdentifierKind(""));
        EXPECT_FALSE(isAstIdentifierKind("number_literal"));
    }

    TEST(AstTest, ProbeNonErrorDescendantAndFindAstAnchorAtCursor)
    {
        EXPECT_TRUE(ts_node_is_null(findAstAnchorAtCursor(TSNode{}, 0ULL)));

        TSParserPtr parser{ ts_parser_new() };

        // Empty source -> root end_byte == 0 -> returns root
        const TSTreePtr emptyTree{ parseSourceOnce(parser.get(), Language::Cpp, "") };
        ASSERT_NE(emptyTree, nullptr);
        const TSNode emptyRoot{ ts_tree_root_node(emptyTree.get()) };
        EXPECT_TRUE(ts_node_eq(findAstAnchorAtCursor(emptyRoot, 0ULL), emptyRoot));

        // Trailing newline steps back into active scope
        constexpr std::string_view kPy{ "def f():\n    x = 1\n" };
        const TSTreePtr pyTree{ parseSourceOnce(parser.get(), Language::Python, kPy) };
        ASSERT_NE(pyTree, nullptr);
        const TSNode pyRoot{ ts_tree_root_node(pyTree.get()) };

        const TSNode anchorAtEnd{ findAstAnchorAtCursor(pyRoot, kPy.size()) };
        EXPECT_FALSE(ts_node_is_null(anchorAtEnd));
        EXPECT_FALSE(ts_node_eq(anchorAtEnd, pyRoot));

        // Syntax error node walks up to non-error ancestor
        constexpr std::string_view kBroken{ "void f() { int x = ; }" };
        const TSTreePtr errTree{ parseSourceOnce(parser.get(), Language::Cpp, kBroken) };
        ASSERT_NE(errTree, nullptr);
        const TSNode errRoot{ ts_tree_root_node(errTree.get()) };

        const size_t semiPos{ kBroken.find(';') };
        const TSNode probed{ probeNonErrorDescendant(errRoot, static_cast<uint32_t>(semiPos)) };
        EXPECT_FALSE(ts_node_is_null(probed));
        EXPECT_FALSE(ts_node_is_error(probed));
    }

    TEST(AstTest, NavigationBoundariesSiblingsAndParent)
    {
        // Nullptr tree safety
        EXPECT_EQ(findAstMatchingBoundary(nullptr, 5ULL), 5ULL);
        EXPECT_EQ(findAstNextSiblingStart(nullptr, 5ULL), 5ULL);
        EXPECT_EQ(findAstPrevSiblingStart(nullptr, 5ULL), 5ULL);
        EXPECT_EQ(findAstParentStart(nullptr, 5ULL), 5ULL);

        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{ "int alpha = 1;\nint beta = 2;\n" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        ASSERT_NE(tree, nullptr);

        // Out-of-bounds offset returns unchanged
        const size_t oob{ kSrc.size() + 10ULL };
        EXPECT_EQ(findAstMatchingBoundary(tree.get(), oob), oob);
        EXPECT_EQ(findAstNextSiblingStart(tree.get(), oob), oob);
        EXPECT_EQ(findAstPrevSiblingStart(tree.get(), oob), oob);

        EXPECT_EQ(findAstParentStart(tree.get(), oob), oob);

        // Matching boundary toggles between start and end-1 of leaf token "alpha"
        const size_t alphaStart{ kSrc.find("alpha") };
        const size_t alphaEndInc{ alphaStart + 4ULL };
        EXPECT_EQ(findAstMatchingBoundary(tree.get(), alphaStart), alphaEndInc);
        EXPECT_EQ(findAstMatchingBoundary(tree.get(), alphaEndInc), alphaStart);

        // Sibling & parent navigation
        const size_t nextSib{ findAstNextSiblingStart(tree.get(), alphaStart) };
        EXPECT_GT(nextSib, alphaStart);

        const size_t betaStart{ kSrc.find("beta") };
        const size_t prevSib{ findAstPrevSiblingStart(tree.get(), betaStart) };
        EXPECT_LT(prevSib, betaStart);

        const size_t parentStart{ findAstParentStart(tree.get(), alphaStart) };
        EXPECT_LE(parentStart, alphaStart);
    }

    TEST(AstTest, FindAstInnerSpan)
    {
        EXPECT_FALSE(findAstInnerSpan(nullptr, "foo(a, b)", 4ULL).m_found);

        TSParserPtr parser{ ts_parser_new() };
        constexpr std::string_view kSrc{ "void f(int a, int b) { int x = 1; }" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        ASSERT_NE(tree, nullptr);

        EXPECT_FALSE(findAstInnerSpan(tree.get(), "", 0ULL).m_found);

        // Inside parameter_list (...)
        const size_t insideParens{ kSrc.find("int a") };
        const AstInnerSpan parenSpan{ findAstInnerSpan(tree.get(), kSrc, insideParens) };
        EXPECT_TRUE(parenSpan.m_found);
        EXPECT_EQ(kSrc.substr(parenSpan.m_begin, parenSpan.m_end - parenSpan.m_begin), "int a, int b");

        // Inside compound_statement {...}
        const size_t insideBraces{ kSrc.find("int x") };
        const AstInnerSpan braceSpan{ findAstInnerSpan(tree.get(), kSrc, insideBraces) };
        EXPECT_TRUE(braceSpan.m_found);
        EXPECT_EQ(kSrc.substr(braceSpan.m_begin, braceSpan.m_end - braceSpan.m_begin), " int x = 1; ");

        // Outside parens/braces (on "void")
        const AstInnerSpan outsideSpan{ findAstInnerSpan(tree.get(), kSrc, 0ULL) };
        EXPECT_FALSE(outsideSpan.m_found);
    }

    TEST(AstTest, ProbeAndExtractIdentifierAtCursor)
    {
        // Empty source
        EXPECT_EQ(extractIdentifierAtCursorFromTree(nullptr, "", 0ULL), "");

        // Lexical fallback (nullptr tree)
        constexpr std::string_view kSrc{ "int myVar = 12345; foo(myVar);" };
        EXPECT_EQ(extractIdentifierAtCursorFromTree(nullptr, kSrc, kSrc.find("myVar")), "myVar");
        EXPECT_EQ(extractIdentifierAtCursorFromTree(nullptr, kSrc, kSrc.find("myVar") + 5ULL), "myVar");
        EXPECT_EQ(extractIdentifierAtCursorFromTree(nullptr, kSrc, kSrc.find("12345")), ""); // rejects number

        EXPECT_EQ(extractIdentifierAtCursorFromTree(nullptr, kSrc, kSrc.size()), "");        // ';' after ')'

        // AST path
        TSParserPtr parser{ ts_parser_new() };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, kSrc) };
        ASSERT_NE(tree, nullptr);
        const TSNode root{ ts_tree_root_node(tree.get()) };

        EXPECT_EQ(probeAstIdentifierAtByte(root, kSrc, kSrc.size()), "");
        EXPECT_EQ(probeAstIdentifierAtByte(root, kSrc, kSrc.find("foo")), "foo");
        EXPECT_EQ(extractIdentifierAtCursorFromTree(tree.get(), kSrc, kSrc.find("foo") + 3ULL), "foo");
    }

    // =========================================================================
    // 4. AstDocument Incremental Editing & parseSourceOnce
    // =========================================================================

    TEST(AstTest, ParseSourceOnceInvalidAndValid)
    {
        EXPECT_EQ(parseSourceOnce(nullptr, Language::Cpp, "int x;"), nullptr);

        TSParserPtr parser{ ts_parser_new() };
        EXPECT_EQ(parseSourceOnce(parser.get(), Language::None, "int x;"), nullptr);

        const TSTreePtr emptyTree{ parseSourceOnce(parser.get(), Language::Cpp, "") };
        EXPECT_NE(emptyTree, nullptr);

        const TSTreePtr validTree{ parseSourceOnce(parser.get(), Language::Python, "def f():\n pass\n") };
        ASSERT_NE(validTree, nullptr);
        EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(validTree.get())));
    }

    TEST(AstTest, AstDocumentSnapshotAndIncrementalEdits)
    {
        AstDocument doc{};
        EXPECT_EQ(doc.language(), Language::None);
        EXPECT_EQ(doc.revision(), 0ULL);
        EXPECT_EQ(doc.tree(), nullptr);

        // Incremental edit before initialization fails cleanly
        EXPECT_FALSE(doc.applyIncrementalEdit(Language::Cpp, 1ULL, 0ULL, 0ULL, "x"));

        // Unsupported language resets state and returns false
        EXPECT_FALSE(doc.resetFullSnapshot(Language::None, 1ULL, "plain text"));
        EXPECT_EQ(doc.language(), Language::None);
        EXPECT_EQ(doc.tree(), nullptr);

        // Valid snapshot
        EXPECT_TRUE(doc.resetFullSnapshot(Language::Cpp, 2ULL, "int a = 1;"));
        EXPECT_EQ(doc.language(), Language::Cpp);
        EXPECT_EQ(doc.revision(), 2ULL);
        EXPECT_EQ(doc.source(), "int a = 1;");

        ASSERT_NE(doc.tree(), nullptr);
        EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(doc.tree())));

        // Invalid incremental edits: wrong language or startByte > size
        EXPECT_FALSE(doc.applyIncrementalEdit(Language::Python, 3ULL, 0ULL, 0ULL, "x"));
        EXPECT_FALSE(doc.applyIncrementalEdit(Language::Cpp, 3ULL, 999ULL, 0ULL, "x"));

        // Valid incremental replacement: "1" -> "42;\nint b = 7"
        const size_t onePos{ doc.source().find('1') };
        EXPECT_TRUE(doc.applyIncrementalEdit(Language::Cpp, 3ULL, onePos, 1ULL, "42;\nint b = 7"));
        EXPECT_EQ(doc.revision(), 3ULL);
        EXPECT_EQ(doc.source(), "int a = 42;\nint b = 7;");

        ASSERT_NE(doc.tree(), nullptr);
        EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(doc.tree())));

        // Move semantics preserve tree & revision
        AstDocument moved{ std::move(doc) };
        EXPECT_EQ(moved.language(), Language::Cpp);
        EXPECT_EQ(moved.revision(), 3ULL);
        EXPECT_NE(moved.tree(), nullptr);
    }
}