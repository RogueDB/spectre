#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "intelligence/ast_context.h"
#include "intelligence/symbol_extractor.h"
#include "intelligence/symbol_index.h"

namespace
{
    rogue::TSTreePtr parseWithLang(const TSLanguage* lang, const std::string_view code)
    {
        rogue::TSParserPtr parser{ ts_parser_new() };
        if (!parser || !lang || !ts_parser_set_language(parser.get(), lang)) return nullptr;
        return rogue::TSTreePtr{
            ts_parser_parse_string(parser.get(), nullptr, code.data(), static_cast<uint32_t>(code.size()))
        };
    }

    const rogue::CandidateType* findCandidate(
        const std::vector<rogue::CandidateType>& list,
        const std::string_view name)
    {
        for (const rogue::CandidateType& ct : list)
        {
            if (ct.m_typeName == name) return &ct;
        }
        return nullptr;
    }

    const rogue::LocalBinding* findLocal(
        const std::vector<rogue::LocalBinding>& locals,
        const std::string_view name)
    {
        for (const rogue::LocalBinding& l : locals)
        {
            if (l.m_name == name) return &l;
        }
        return nullptr;
    }
}

// =============================================================================
// 1. extractReceiverExpression, detectCompletionTrigger & splitReceiverChain
// =============================================================================

TEST(AstContextTest, ExtractReceiverExpressionMinMaxInvalidValidAndBranches)
{
    // Empty, min (0), max (SIZE_MAX), whitespace-only
    EXPECT_EQ(rogue::extractReceiverExpression("", 0ULL), "");
    EXPECT_EQ(rogue::extractReceiverExpression("", std::numeric_limits<size_t>::max()), "");
    EXPECT_EQ(rogue::extractReceiverExpression("a.b", 0ULL), "");
    EXPECT_EQ(rogue::extractReceiverExpression("   \t  ", 6ULL), "");
    EXPECT_EQ(rogue::extractReceiverExpression("obj", std::numeric_limits<size_t>::max()), "obj");

    // Valid chains: calls, indexing, ->, ::, ~, trailing spaces before operator
    EXPECT_EQ(rogue::extractReceiverExpression("items[0].", 8ULL), "items[0]");
    EXPECT_EQ(rogue::extractReceiverExpression("foo(bar)  .", 10ULL), "foo(bar)");
    EXPECT_EQ(rogue::extractReceiverExpression("a::b->c(1, 2).", 13ULL), "a::b->c(1, 2)");
    EXPECT_EQ(rogue::extractReceiverExpression("~Window.", 7ULL), "~Window");

    // Invalid / boundary: unbalanced parens or brackets, newline inside parens, unmatched opener before receiver
    EXPECT_EQ(rogue::extractReceiverExpression("foo(bar).", 8ULL), "foo(bar)");
    EXPECT_EQ(rogue::extractReceiverExpression("foo(bar.", 7ULL), "bar");      // stops at unmatched '('
    EXPECT_EQ(rogue::extractReceiverExpression("arr[idx.", 7ULL), "idx");      // stops at unmatched '['
    EXPECT_EQ(rogue::extractReceiverExpression("bad).", 4ULL), "");            // unmatched ')' -> parenDepth != 0
    EXPECT_EQ(rogue::extractReceiverExpression("bad].", 4ULL), "");            // unmatched ']' -> bracketDepth != 0
    EXPECT_EQ(rogue::extractReceiverExpression("foo(a,\nb).", 10ULL), "");     // newline breaks inside parens
}

TEST(AstContextTest, DetectCompletionTriggerMinMaxInvalidValidAndBranches)
{
    rogue::AstContext ctx;

    // Empty & max cursor offset
    rogue::detectCompletionTrigger("", 0ULL, ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::Untyped);
    EXPECT_EQ(ctx.m_replaceStart, 0ULL);
    EXPECT_EQ(ctx.m_replaceEnd, 0ULL);
    EXPECT_TRUE(ctx.m_prefix.empty());

    rogue::detectCompletionTrigger("foo", std::numeric_limits<size_t>::max(), ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::Untyped);
    EXPECT_EQ(ctx.m_prefix, "foo");
    EXPECT_EQ(ctx.m_replaceStart, 0ULL);
    EXPECT_EQ(ctx.m_replaceEnd, 3ULL);

    // Leading operators at start of buffer (empty receiver)
    rogue::detectCompletionTrigger(".abc", 4ULL, ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::MemberDot);
    EXPECT_TRUE(ctx.m_receiverExpr.empty());
    EXPECT_EQ(ctx.m_prefix, "abc");

    rogue::detectCompletionTrigger("->x", 3ULL, ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::MemberArrow);
    EXPECT_TRUE(ctx.m_receiverExpr.empty());
    EXPECT_EQ(ctx.m_prefix, "x");

    rogue::detectCompletionTrigger("::std", 5ULL, ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::ScopeResolution);
    EXPECT_TRUE(ctx.m_receiverExpr.empty());
    EXPECT_EQ(ctx.m_prefix, "std");

    // Horizontal whitespace between operator and prefix
    constexpr std::string_view spacedDot{ "ws . \t getAc" };
    rogue::detectCompletionTrigger(spacedDot, spacedDot.size(), ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::MemberDot);
    EXPECT_EQ(ctx.m_receiverExpr, "ws");
    EXPECT_EQ(ctx.m_prefix, "getAc");

    constexpr std::string_view arrowCode{ "auto x = ws.getActiveWindow() -> " };
    rogue::detectCompletionTrigger(arrowCode, arrowCode.size(), ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::MemberArrow);
    EXPECT_EQ(ctx.m_receiverExpr, "ws.getActiveWindow()");
    EXPECT_TRUE(ctx.m_prefix.empty());

    constexpr std::string_view scopeCode{ "rogue::Window::ren" };
    rogue::detectCompletionTrigger(scopeCode, scopeCode.size(), ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::ScopeResolution);
    EXPECT_EQ(ctx.m_receiverExpr, "rogue::Window");
    EXPECT_EQ(ctx.m_prefix, "ren");

    // Range ".." and ellipsis "..." are NOT MemberDot
    rogue::detectCompletionTrigger("0..10", 3ULL, ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::Untyped);
    rogue::detectCompletionTrigger("args...", 7ULL, ctx);
    EXPECT_EQ(ctx.m_trigger, rogue::CompletionTrigger::Untyped);
}

TEST(AstContextTest, SplitReceiverChainMinMaxInvalidValidAndBranches)
{
    EXPECT_TRUE(rogue::splitReceiverChain("").empty());
    EXPECT_TRUE(rogue::splitReceiverChain("   \t ").empty());
    EXPECT_TRUE(rogue::splitReceiverChain(".").empty());

    const auto single{ rogue::splitReceiverChain("win") };
    ASSERT_EQ(single.size(), 1ULL);
    EXPECT_EQ(single[0].m_name, "win");
    EXPECT_FALSE(single[0].m_isCall);
    EXPECT_EQ(single[0].m_opBefore, rogue::CompletionTrigger::Untyped);

    // Operators inside nested parens/brackets are ignored when splitting
    const auto nested{ rogue::splitReceiverChain("ws . getWin(a.b, c->d[1::2]) -> items[0] :: value.") };
    ASSERT_EQ(nested.size(), 4ULL);
    EXPECT_EQ(nested[0].m_name, "ws");
    EXPECT_EQ(nested[1].m_name, "getWin");
    EXPECT_TRUE(nested[1].m_isCall);
    EXPECT_EQ(nested[1].m_opBefore, rogue::CompletionTrigger::MemberDot);
    EXPECT_EQ(nested[2].m_name, "items");
    EXPECT_FALSE(nested[2].m_isCall);
    EXPECT_EQ(nested[2].m_opBefore, rogue::CompletionTrigger::MemberArrow);
    EXPECT_EQ(nested[3].m_name, "value");
    EXPECT_EQ(nested[3].m_opBefore, rogue::CompletionTrigger::ScopeResolution);

    // Unmatched closing delimiters do not underflow depth
    const auto malformed{ rogue::splitReceiverChain("a)b].c") };
    ASSERT_EQ(malformed.size(), 2ULL);
    EXPECT_EQ(malformed[1].m_name, "c");
}

// =============================================================================
// 2. isIgnoredTypeKeyword, appendCandidateType & extractCandidateTypeNames
// =============================================================================

TEST(AstContextTest, IgnoredKeywordsAppendAndExtractCandidateTypesAllBranches)
{
    // Empty, numeric, first/last in sorted table, extra trailing checks, valid types
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword(""));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("0"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("99abc"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("auto"));      // first in kIgnored
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("void"));      // last in kIgnored
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("uint8_t"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("uint16_t"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("uint32_t"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("uint64_t"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("unsigned"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("usize"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("var"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("virtual"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("volatile"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("ptrdiff_t"));
    EXPECT_TRUE(rogue::isIgnoredTypeKeyword("union"));
    EXPECT_FALSE(rogue::isIgnoredTypeKeyword("Window"));
    EXPECT_FALSE(rogue::isIgnoredTypeKeyword("string"));

    // appendCandidateType: empty, whitespace, keyword, secondary->primary upgrade, primary NOT downgraded
    std::vector<rogue::CandidateType> cands;
    rogue::appendCandidateType(cands, "", true);
    rogue::appendCandidateType(cands, "   ", true);
    rogue::appendCandidateType(cands, "int", true);
    EXPECT_TRUE(cands.empty());

    rogue::appendCandidateType(cands, "  Buffer  ", false);
    ASSERT_EQ(cands.size(), 1ULL);
    EXPECT_EQ(cands[0].m_typeName, "Buffer");
    EXPECT_FALSE(cands[0].m_isPrimary);

    rogue::appendCandidateType(cands, "Buffer", true);  // upgrade
    EXPECT_TRUE(cands[0].m_isPrimary);

    rogue::appendCandidateType(cands, "Buffer", false); // must NOT downgrade
    ASSERT_EQ(cands.size(), 1ULL);
    EXPECT_TRUE(cands[0].m_isPrimary);

    // extractCandidateTypeNames: empty, plain type, unclosed <, empty <>, nested templates, arrow vs dot
    cands.clear();
    rogue::extractCandidateTypeNames("", rogue::CompletionTrigger::MemberDot, cands);
    rogue::extractCandidateTypeNames("   ", rogue::CompletionTrigger::MemberDot, cands);
    EXPECT_TRUE(cands.empty());

    rogue::extractCandidateTypeNames("const Window*", rogue::CompletionTrigger::MemberArrow, cands);
    ASSERT_EQ(cands.size(), 1ULL);
    EXPECT_EQ(cands[0].m_typeName, "Window");
    EXPECT_TRUE(cands[0].m_isPrimary);

    // Unclosed template & empty template brackets
    cands.clear();
    rogue::extractCandidateTypeNames("std::vector<Window", rogue::CompletionTrigger::MemberDot, cands);
    ASSERT_EQ(cands.size(), 1ULL);
    EXPECT_EQ(cands[0].m_typeName, "vector");

    cands.clear();
    rogue::extractCandidateTypeNames("Container<>", rogue::CompletionTrigger::MemberDot, cands);
    ASSERT_EQ(cands.size(), 1ULL);
    EXPECT_EQ(cands[0].m_typeName, "Container");

    // Nested templates with MemberArrow (innermost primary, wrappers secondary)
    cands.clear();
    rogue::extractCandidateTypeNames("std::unique_ptr<std::vector<rogue::Buffer>>", rogue::CompletionTrigger::MemberArrow, cands);
    ASSERT_NE(findCandidate(cands, "Buffer"), nullptr);
    ASSERT_NE(findCandidate(cands, "vector"), nullptr);
    ASSERT_NE(findCandidate(cands, "unique_ptr"), nullptr);
    EXPECT_TRUE(findCandidate(cands, "Buffer")->m_isPrimary);
    EXPECT_FALSE(findCandidate(cands, "unique_ptr")->m_isPrimary);

    // MemberDot keeps outer primary and inner secondary
    cands.clear();
    rogue::extractCandidateTypeNames("std::unique_ptr<rogue::Buffer>", rogue::CompletionTrigger::MemberDot, cands);
    ASSERT_NE(findCandidate(cands, "unique_ptr"), nullptr);
    ASSERT_NE(findCandidate(cands, "Buffer"), nullptr);
    EXPECT_TRUE(findCandidate(cands, "unique_ptr")->m_isPrimary);
    EXPECT_FALSE(findCandidate(cands, "Buffer")->m_isPrimary);

    // Multi-arg template & bracket generic
    cands.clear();
    rogue::extractCandidateTypeNames("std::unordered_map<std::string, Window*>", rogue::CompletionTrigger::MemberDot, cands);
    EXPECT_NE(findCandidate(cands, "unordered_map"), nullptr);
    EXPECT_NE(findCandidate(cands, "string"), nullptr);
    EXPECT_NE(findCandidate(cands, "Window"), nullptr);

    cands.clear();
    rogue::extractCandidateTypeNames("Optional[View]", rogue::CompletionTrigger::MemberDot, cands);
    EXPECT_NE(findCandidate(cands, "Optional"), nullptr);
    EXPECT_NE(findCandidate(cands, "View"), nullptr);
}

// =============================================================================
// 3. findAnchorNodeAtCursor & findEnclosingTypeName (All Languages & Branches)
// =============================================================================

TEST(AstContextTest, FindAnchorNodeAtCursorMinMaxEmptyAndErrorRecovery)
{
    const TSNode nullNode{};
    EXPECT_TRUE(ts_node_is_null(rogue::findAnchorNodeAtCursor(nullNode, 0ULL)));

    // Empty source tree (rootEnd == 0)
    const auto emptyTree{ parseWithLang(tree_sitter_cpp(), "") };
    ASSERT_NE(emptyTree, nullptr);
    const TSNode emptyAnchor{ rogue::findAnchorNodeAtCursor(ts_tree_root_node(emptyTree.get()), 0ULL) };
    EXPECT_FALSE(ts_node_is_null(emptyAnchor));

    // Min (0), mid, max (SIZE_MAX), and stepping past ERROR node
    constexpr std::string_view broken{ "class Foo { void f() { this-> } };\n" };
    const auto tree{ parseWithLang(tree_sitter_cpp(), broken) };
    ASSERT_NE(tree, nullptr);
    const TSNode root{ ts_tree_root_node(tree.get()) };

    EXPECT_FALSE(ts_node_is_null(rogue::findAnchorNodeAtCursor(root, 0ULL)));
    EXPECT_FALSE(ts_node_is_null(rogue::findAnchorNodeAtCursor(root, std::numeric_limits<size_t>::max())));

    const TSNode errAnchor{ rogue::findAnchorNodeAtCursor(root, broken.find("this->") + 6ULL) };
    EXPECT_FALSE(ts_node_is_null(errAnchor));
    EXPECT_FALSE(ts_node_is_error(errAnchor));
}

TEST(AstContextTest, FindEnclosingTypeNameAcrossAllLanguagesAndFreeScope)
{
    const TSNode nullNode{};
    EXPECT_EQ(rogue::findEnclosingTypeName(nullNode, "abc", rogue::Language::Cpp), "");

    // Valid anchor with empty source returns ""
    const auto cppTree{ parseWithLang(tree_sitter_cpp(), "void freeFn() { int x; }\n") };
    ASSERT_NE(cppTree, nullptr);
    const TSNode freeAnchor{ rogue::findAnchorNodeAtCursor(ts_tree_root_node(cppTree.get()), 18ULL) };
    EXPECT_EQ(rogue::findEnclosingTypeName(freeAnchor, "", rogue::Language::Cpp), "");
    EXPECT_EQ(rogue::findEnclosingTypeName(freeAnchor, "void freeFn() { int x; }\n", rogue::Language::Cpp), "");

    // C++ inline class_specifier & out-of-line method
    constexpr std::string_view cppInline{ "class InlineCls { void m() { int a; } };\n" };
    EXPECT_EQ(rogue::extractAstContext(cppInline, rogue::Language::Cpp, cppInline.find("int a")).m_enclosingType, "InlineCls");

    constexpr std::string_view cppOutOfLine{ "void Window::render() { this-> }\n" };
    EXPECT_EQ(rogue::extractAstContext(cppOutOfLine, rogue::Language::Cpp, cppOutOfLine.find("this->") + 6ULL).m_enclosingType, "Window");

    // Go method_declaration & type_spec
    constexpr std::string_view goMethod{ "package p\nfunc (b *Box) Run() { b. }\n" };
    EXPECT_EQ(rogue::extractAstContext(goMethod, rogue::Language::Go, goMethod.find("b.") + 2ULL).m_enclosingType, "Box");

    constexpr std::string_view goStruct{ "package p\ntype Node struct { val int }\n" };
    EXPECT_EQ(rogue::extractAstContext(goStruct, rogue::Language::Go, goStruct.find("val")).m_enclosingType, "Node");

    // Rust impl_item & trait_item
    constexpr std::string_view rustImpl{ "impl Pane { fn draw(&self) { self. } }\n" };
    EXPECT_EQ(rogue::extractAstContext(rustImpl, rogue::Language::Rust, rustImpl.find("self.") + 5ULL).m_enclosingType, "Pane");

    constexpr std::string_view rustTrait{ "trait Drawable { fn draw(&self); }\n" };
    EXPECT_EQ(rogue::extractAstContext(rustTrait, rogue::Language::Rust, rustTrait.find("draw")).m_enclosingType, "Drawable");

    // Java, C#, JS, Python classes
    constexpr std::string_view javaCode{ "class Editor { void run() { int x = 1; } }\n" };
    EXPECT_EQ(rogue::extractAstContext(javaCode, rogue::Language::Java, javaCode.find("int x")).m_enclosingType, "Editor");

    constexpr std::string_view csCode{ "class Panel { void Paint() { int x = 1; } }\n" };
    EXPECT_EQ(rogue::extractAstContext(csCode, rogue::Language::CSharp, csCode.find("int x")).m_enclosingType, "Panel");

    constexpr std::string_view jsCode{ "class Widget { render() { const x = 1; } }\n" };
    EXPECT_EQ(rogue::extractAstContext(jsCode, rogue::Language::JavaScript, jsCode.find("const x")).m_enclosingType, "Widget");

    constexpr std::string_view pyCode{ "class View:\n    def draw(self):\n        x = 1\n" };
    EXPECT_EQ(rogue::extractAstContext(pyCode, rogue::Language::Python, pyCode.find("x = 1")).m_enclosingType, "View");

    // Protobuf message, service, enum
    constexpr std::string_view protoCode{
        "syntax = \"proto3\";\n"
        "message Req { string q = 1; }\n"
        "enum Mode { OK = 0; }\n"
        "service Idx { rpc Run(Req) returns (Req); }\n"
    };
    EXPECT_EQ(rogue::extractAstContext(protoCode, rogue::Language::Proto, protoCode.find("string q")).m_enclosingType, "Req");
    EXPECT_EQ(rogue::extractAstContext(protoCode, rogue::Language::Proto, protoCode.find("OK")).m_enclosingType, "Mode");
    EXPECT_EQ(rogue::extractAstContext(protoCode, rogue::Language::Proto, protoCode.find("rpc Run")).m_enclosingType, "Idx");
}

// =============================================================================
// 4. collectEnclosingLocals (Shadowing, Ordering, Loops & All Languages)
// =============================================================================

TEST(AstContextTest, CollectEnclosingLocalsOrderingShadowingLoopsAndLanguages)
{
    std::vector<rogue::LocalBinding> locals;
    const TSNode nullNode{};
    rogue::collectEnclosingLocals(nullNode, "abc", rogue::Language::Cpp, 0ULL, locals);
    EXPECT_TRUE(locals.empty());

    // Protobuf returns empty locals
    constexpr std::string_view protoCode{ "syntax = \"proto3\";\nmessage M { string a = 1; }\n" };
    EXPECT_TRUE(rogue::extractAstContext(protoCode, rogue::Language::Proto, protoCode.find("string")).m_locals.empty());

    // C++: params, uninitialized decl, loop var, inner-block shadowing, and excluding declarations AFTER cursor
    constexpr std::string_view cppScope{
        "void f(Buffer* paramBuf) {\n"
        "    int shadowed = 1;\n"
        "    Window plainWin;\n"
        "    for (int i = 0; i < 10; ++i) {\n"
        "        Window* shadowed = nullptr;\n"
        "        shad\n"
        "        int afterCursor = 99;\n"
        "    }\n"
        "}\n"
    };
    const auto ctxCpp{ rogue::extractAstContext(cppScope, rogue::Language::Cpp, cppScope.find("shad\n") + 4ULL) };
    ASSERT_NE(findLocal(ctxCpp.m_locals, "paramBuf"), nullptr);
    EXPECT_EQ(findLocal(ctxCpp.m_locals, "paramBuf")->m_kind, rogue::SymbolKind::Parameter);
    ASSERT_NE(findLocal(ctxCpp.m_locals, "plainWin"), nullptr);
    EXPECT_EQ(findLocal(ctxCpp.m_locals, "plainWin")->m_rawType, "Window");
    ASSERT_NE(findLocal(ctxCpp.m_locals, "i"), nullptr);
    // Inner `Window* shadowed` shadows outer `int shadowed`
    ASSERT_NE(findLocal(ctxCpp.m_locals, "shadowed"), nullptr);
    EXPECT_EQ(findLocal(ctxCpp.m_locals, "shadowed")->m_rawType, "Window*");
    // Declaration after cursor is NOT visible
    EXPECT_EQ(findLocal(ctxCpp.m_locals, "afterCursor"), nullptr);

    // Rust let_declaration & parameter
    constexpr std::string_view rustCode{
        "fn work(cfg: Config) {\n"
        "    let pane: Pane = make_pane();\n"
        "    pane.\n"
        "}\n"
    };
    const auto ctxRust{ rogue::extractAstContext(rustCode, rogue::Language::Rust, rustCode.find("pane.") + 5ULL) };
    ASSERT_NE(findLocal(ctxRust.m_locals, "pane"), nullptr);
    EXPECT_EQ(findLocal(ctxRust.m_locals, "pane")->m_rawType, "Pane");
    ASSERT_NE(findLocal(ctxRust.m_locals, "cfg"), nullptr);

    // Go short_var_declaration & var_declaration
    constexpr std::string_view goCode{
        "package demo\n"
        "func run() {\n"
        "    var box Box\n"
        "    shortVal := box\n"
        "    box.\n"
        "}\n"
    };
    const auto ctxGo{ rogue::extractAstContext(goCode, rogue::Language::Go, goCode.find("box.") + 4ULL) };
    ASSERT_NE(findLocal(ctxGo.m_locals, "box"), nullptr);
    EXPECT_EQ(findLocal(ctxGo.m_locals, "box")->m_rawType, "Box");
    ASSERT_NE(findLocal(ctxGo.m_locals, "shortVal"), nullptr);
    EXPECT_EQ(findLocal(ctxGo.m_locals, "shortVal")->m_initializerExpr, "box");

    // Java local_variable_declaration & formal_parameter
    constexpr std::string_view javaCode{
        "class App {\n"
        "    void go(Window w) {\n"
        "        Buffer buf = null;\n"
        "        buf.\n"
        "    }\n"
        "}\n"
    };
    const auto ctxJava{ rogue::extractAstContext(javaCode, rogue::Language::Java, javaCode.find("buf.") + 4ULL) };
    ASSERT_NE(findLocal(ctxJava.m_locals, "buf"), nullptr);
    EXPECT_EQ(findLocal(ctxJava.m_locals, "buf")->m_rawType, "Buffer");
    ASSERT_NE(findLocal(ctxJava.m_locals, "w"), nullptr);

    // C# local_declaration_statement & parameter
    constexpr std::string_view csCode{
        "class App {\n"
        "    void Go(Window w) {\n"
        "        Buffer buf = null;\n"
        "        buf.\n"
        "    }\n"
        "}\n"
    };
    const auto ctxCs{ rogue::extractAstContext(csCode, rogue::Language::CSharp, csCode.find("buf.") + 4ULL) };
    ASSERT_NE(findLocal(ctxCs.m_locals, "buf"), nullptr);
    EXPECT_EQ(findLocal(ctxCs.m_locals, "buf")->m_rawType, "Buffer");
    ASSERT_NE(findLocal(ctxCs.m_locals, "w"), nullptr);

    // JavaScript lexical_declaration & identifier param
    constexpr std::string_view jsCode{
        "function go(arg1) {\n"
        "    const item = makeItem();\n"
        "    item.\n"
        "}\n"
    };
    const auto ctxJs{ rogue::extractAstContext(jsCode, rogue::Language::JavaScript, jsCode.find("item.") + 5ULL) };
    ASSERT_NE(findLocal(ctxJs.m_locals, "item"), nullptr);
    ASSERT_NE(findLocal(ctxJs.m_locals, "arg1"), nullptr);

    // Python typed_parameter, local assignment, and `self` skipped from locals
    constexpr std::string_view pyCode{
        "class View:\n"
        "    def draw(self, pane: Pane):\n"
        "        local_buf: Buffer = pane\n"
        "        local_buf.\n"
    };
    const auto ctxPy{ rogue::extractAstContext(pyCode, rogue::Language::Python, pyCode.find("local_buf.") + 10ULL) };
    EXPECT_EQ(findLocal(ctxPy.m_locals, "self"), nullptr);
    ASSERT_NE(findLocal(ctxPy.m_locals, "pane"), nullptr);
    ASSERT_NE(findLocal(ctxPy.m_locals, "local_buf"), nullptr);
    EXPECT_EQ(findLocal(ctxPy.m_locals, "local_buf")->m_rawType, "Buffer");
}

// =============================================================================
// 5. resolveReceiverCandidateTypes, extractAstContext & extractAstContextFromBuffer
// =============================================================================

TEST(AstContextTest, ResolveCandidateTypesAutoChainsInheritanceHeuristicCyclesAndBuffer)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;

    index.replaceFileSymbols(extractor.extractFromSource(
        "class Buffer { public: size_t size(); };\n"
        "class BaseWin { public: Buffer* m_doc; };\n"
        "class Window : public BaseWin { public: Buffer& getDocument(); };\n"
        "class Workspace { public: Window* getActiveWindow(); };\n",
        rogue::Language::Cpp,
        "workspace.h"
    ));

    // 1. Early returns: Untyped, empty receiver, maxDepth == 0
    std::vector<rogue::CandidateType> outCands;
    rogue::AstContext untypedCtx;
    untypedCtx.m_trigger = rogue::CompletionTrigger::Untyped;
    untypedCtx.m_receiverExpr = "ws";
    rogue::resolveReceiverCandidateTypes(untypedCtx, &index, outCands);
    EXPECT_TRUE(outCands.empty());

    rogue::AstContext emptyRecvCtx;
    emptyRecvCtx.m_trigger = rogue::CompletionTrigger::MemberDot;
    rogue::resolveReceiverCandidateTypes(emptyRecvCtx, &index, outCands);
    EXPECT_TRUE(outCands.empty());

    rogue::AstContext depthZeroCtx;
    depthZeroCtx.m_trigger = rogue::CompletionTrigger::ScopeResolution;
    depthZeroCtx.m_receiverExpr = "Workspace";
    rogue::resolveReceiverCandidateTypes(depthZeroCtx, &index, outCands, 0U);
    EXPECT_TRUE(outCands.empty());

    // 2. `auto` variable + chained call resolved through RepoSymbolIndex
    constexpr std::string_view chainCode{
        "void test(Workspace& ws) {\n"
        "    auto win = ws.getActiveWindow();\n"
        "    win->getDocument().si\n"
        "}\n"
    };
    const auto chainCtx{ rogue::extractAstContext(chainCode, rogue::Language::Cpp, chainCode.find(".si") + 3ULL, &index, "test.cpp") };
    ASSERT_NE(findCandidate(chainCtx.m_candidateTypes, "Buffer"), nullptr);
    EXPECT_TRUE(findCandidate(chainCtx.m_candidateTypes, "Buffer")->m_isPrimary);

    // 3. Inherited member variable of enclosing class resolved via RepoSymbolIndex (`m_doc->`)
    constexpr std::string_view inheritedCode{
        "void Window::refresh() {\n"
        "    m_doc->\n"
        "}\n"
    };
    const auto inhCtx{ rogue::extractAstContext(inheritedCode, rogue::Language::Cpp, inheritedCode.find("m_doc->") + 7ULL, &index) };
    EXPECT_EQ(inhCtx.m_enclosingType, "Window");
    ASSERT_NE(findCandidate(inhCtx.m_candidateTypes, "Buffer"), nullptr);

    // 4. Unknown receiver heuristic fallback: `mystery.getActiveWindow()->` yields Window as secondary
    constexpr std::string_view heuristicCode{ "void f() { mystery.getActiveWindow()-> }\n" };
    const auto heurCtx{ rogue::extractAstContext(heuristicCode, rogue::Language::Cpp, heuristicCode.find("->") + 2ULL, &index) };
    ASSERT_NE(findCandidate(heurCtx.m_candidateTypes, "Window"), nullptr);
    EXPECT_FALSE(findCandidate(heurCtx.m_candidateTypes, "Window")->m_isPrimary);

    // 5. Mutual `auto` cycle terminates cleanly via maxDepth without stack overflow
    constexpr std::string_view cycleCode{
        "void f() {\n"
        "    auto a = b;\n"
        "    auto b = a;\n"
        "    a.\n"
        "}\n"
    };
    const auto cycleCtx{ rogue::extractAstContext(cycleCode, rogue::Language::Cpp, cycleCode.find("a.") + 2ULL, &index) };
    EXPECT_TRUE(cycleCtx.m_candidateTypes.empty());

    // 6. index == nullptr still resolves local + same-file declarations
    constexpr std::string_view localOnlyCode{
        "class LocalType { public: int m_x; };\n"
        "LocalType makeLocal();\n"
        "void f() { auto v = makeLocal(); v. }\n"
    };
    const auto localOnlyCtx{ rogue::extractAstContext(localOnlyCode, rogue::Language::Cpp, localOnlyCode.find("v.") + 2ULL, nullptr) };
    ASSERT_NE(findCandidate(localOnlyCtx.m_candidateTypes, "LocalType"), nullptr);

    // 7. extractAstContextFromBuffer: default buffer path vs explicit relativePath override + Language::None
    rogue::Buffer buf;
    buf.m_filePath = "src\\demo.cpp";
    buf.m_language = rogue::Language::Cpp;
    buf.m_data.insert("void g(Window* w) { w->getDoc }\n");
    buf.m_data.moveCursor(10ULL);

    const auto bufDefault{ rogue::extractAstContextFromBuffer(buf, 29ULL, &index) };
    EXPECT_EQ(bufDefault.m_fileSymbols.m_relativePath, "src/demo.cpp");
    EXPECT_EQ(bufDefault.m_prefix, "getDoc");
    EXPECT_NE(findCandidate(bufDefault.m_candidateTypes, "Window"), nullptr);

    const auto bufOverride{ rogue::extractAstContextFromBuffer(buf, 29ULL, &index, "custom/override.cpp") };
    EXPECT_EQ(bufOverride.m_fileSymbols.m_relativePath, "custom/override.cpp");

    const auto emptyNone{ rogue::extractAstContext("", rogue::Language::None, 0ULL, nullptr) };
    EXPECT_EQ(emptyNone.m_trigger, rogue::CompletionTrigger::Untyped);
    EXPECT_TRUE(emptyNone.m_candidateTypes.empty());
}
