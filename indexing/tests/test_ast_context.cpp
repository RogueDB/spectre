#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "ast/ast.h"
#include "indexing/ast_context.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        class TestParser
        {
        public:
            TestParser() noexcept
                : m_parser{ ts_parser_new() }
            {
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
    // 1. String & Node Utility Helpers
    // =========================================================================

    TEST(AstContextTest, StripOuterBracesOrParens)
    {
        EXPECT_EQ(stripOuterBracesOrParens(""), "");
        EXPECT_EQ(stripOuterBracesOrParens(" "), "");
        EXPECT_EQ(stripOuterBracesOrParens("x"), "x");
        EXPECT_EQ(stripOuterBracesOrParens("(x)"), "x");

        EXPECT_EQ(stripOuterBracesOrParens("{x}"), "x");
        EXPECT_EQ(stripOuterBracesOrParens(" ( { foo } ) "), "foo");
        // Mismatched delimiters stay intact
        EXPECT_EQ(stripOuterBracesOrParens("(foo}"), "(foo}");
        EXPECT_EQ(stripOuterBracesOrParens("{foo)"), "{foo)");

        EXPECT_EQ(stripOuterBracesOrParens("()"), "");
        EXPECT_EQ(stripOuterBracesOrParens("{}"), "");
    }

    TEST(AstContextTest, IsNodeBeforeByteOffset)
    {
        // Null node -> false
        EXPECT_FALSE(isNodeBeforeByteOffset(TSNode{}, 0ULL));
        EXPECT_FALSE(isNodeBeforeByteOffset(TSNode{}, SIZE_MAX));

        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        const std::string src{ "int alpha = 1;\nint beta = 2;\n" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };
        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree.get()) };
        const TSNode firstDecl{ findFirstNodeOfType(root, "declaration") };
        ASSERT_FALSE(ts_node_is_null(firstDecl));

        const uint32_t declStart{ ts_node_start_byte(firstDecl) };
        const uint32_t declEnd{ ts_node_end_byte(firstDecl) };

        EXPECT_FALSE(isNodeBeforeByteOffset(firstDecl, 0ULL));
        EXPECT_TRUE(isNodeBeforeByteOffset(firstDecl, declEnd));
        EXPECT_TRUE(isNodeBeforeByteOffset(firstDecl, SIZE_MAX));
        if(declStart > 0U)
        {
            EXPECT_FALSE(isNodeBeforeByteOffset(firstDecl, declStart - 1U));
        }
    }

    TEST(AstContextTest, DecorateCCppDeclaratorType)
    {
        // Null node returns baseType unchanged
        EXPECT_EQ(decorateCCppDeclaratorType("int", TSNode{}, ""), "int");
        EXPECT_EQ(decorateCCppDeclaratorType("", TSNode{}, ""), "");

        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        const std::string src{ "void f(int* ptr, const Widget& ref, char plain) {}\n" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };
        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree.get()) };
        const TSNode ptrDecl{ findFirstNodeOfType(root, "pointer_declarator") };
        const TSNode refDecl{ findFirstNodeOfType(root, "reference_declarator") };
        ASSERT_FALSE(ts_node_is_null(ptrDecl));

        ASSERT_FALSE(ts_node_is_null(refDecl));

        const std::string ptrType{ decorateCCppDeclaratorType("int", ptrDecl, src) };
        const std::string refType{ decorateCCppDeclaratorType("Widget", refDecl, src) };
        EXPECT_NE(ptrType.find('*'), std::string::npos);
        EXPECT_NE(refType.find('&'), std::string::npos);
    }

    TEST(AstContextTest, PushLocalBindingIfNew)
    {
        std::vector<LocalBinding> locals{};
        std::unordered_set<std::string> seen{};

        // Empty name is ignored
        pushLocalBindingIfNew(locals, seen, LocalBinding{ .m_name = "", .m_rawType = "int" });
        EXPECT_TRUE(locals.empty());

        // Valid unique binding is added
        pushLocalBindingIfNew(
            locals,
            seen,
            LocalBinding{ .m_name = "count", .m_rawType = "size_t", .m_lineNumber = 3U });

        ASSERT_EQ(locals.size(), 1ULL);
        EXPECT_EQ(locals[0].m_name, "count");

        // Duplicate name is ignored
        pushLocalBindingIfNew(locals, seen, LocalBinding{ .m_name = "count", .m_rawType = "int", .m_lineNumber = 9U });
        ASSERT_EQ(locals.size(), 1ULL);
        EXPECT_EQ(locals[0].m_rawType, "size_t");
    }

    // =========================================================================
    // 2. AST Parameter, Local Statement & Error-Node Extraction
    // =========================================================================

    TEST(AstContextTest, ExtractParametersAndLocalsAndErrorNodes)
    {
        std::vector<LocalBinding> locals{};
        std::unordered_set<std::string> seen{};

        // Null nodes are safe no-ops
        extractParametersFromAstList(TSNode{}, "", locals, seen);
        extractLocalFromAstStatement(TSNode{}, "", 0ULL, locals, seen);
        scanAstErrorNodeForLocals(TSNode{}, "", 0ULL, 0U, locals, seen);
        EXPECT_TRUE(locals.empty());

        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        // Valid C++ function with parameters and local declarations
        const std::string src{
            "void process(int alpha, const std::string& beta)\n"
            "{\n"
            "    int localVar = 42;\n"
            "    auto inferred = beta;\n"
            "}\n"
        };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };

        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree.get()) };
        const TSNode paramList{ findFirstNodeOfType(root, "parameter_list") };
        ASSERT_FALSE(ts_node_is_null(paramList));

        extractParametersFromAstList(paramList, src, locals, seen);
        EXPECT_TRUE(seen.contains("alpha"));
        EXPECT_TRUE(seen.contains("beta"));

        const TSNode declNode{ findFirstNodeOfType(root, "declaration") };
        ASSERT_FALSE(ts_node_is_null(declNode));
        extractLocalFromAstStatement(declNode, src, src.size(), locals, seen);
        EXPECT_TRUE(seen.contains("localVar"));

        // Cursor before declaration skips it
        std::vector<LocalBinding> beforeLocals{};
        std::unordered_set<std::string> beforeSeen{};
        extractLocalFromAstStatement(declNode, src, 0ULL, beforeLocals, beforeSeen);
        EXPECT_TRUE(beforeLocals.empty());

        // Broken syntax producing ERROR node: depth 0 vs positive depth
        const std::string broken{ "void f() { Widget w; w. }\n" };
        const TSTreePtr errTree{ parseSourceOnce(parser.get(), Language::Cpp, broken) };
        ASSERT_NE(errTree, nullptr);
        const TSNode errRoot{ ts_tree_root_node(errTree.get()) };

        std::vector<LocalBinding> errLocals0{};
        std::unordered_set<std::string> errSeen0{};
        scanAstErrorNodeForLocals(errRoot, broken, broken.size(), 0U, errLocals0, errSeen0);

        std::vector<LocalBinding> errLocals{};
        std::unordered_set<std::string> errSeen{};
        scanAstErrorNodeForLocals(errRoot, broken, broken.size(), 8U, errLocals, errSeen);
        EXPECT_GE(errLocals.size(), errLocals0.size());
    }

    // =========================================================================
    // 3. Trigger Detection, Receiver Extraction & Chain Splitting
    // =========================================================================

    TEST(AstContextTest, ExtractReceiverExpression)
    {
        EXPECT_EQ(extractReceiverExpression("", 0ULL), "");
        EXPECT_EQ(extractReceiverExpression("obj.field", 0ULL), "");
        EXPECT_EQ(extractReceiverExpression("obj.field", 3ULL), "obj");
        EXPECT_EQ(extractReceiverExpression(" foo->bar->baz", 9ULL), "foo->bar");

        EXPECT_EQ(extractReceiverExpression("getVec()[0].size", 11ULL), "getVec()[0]");
        EXPECT_EQ(extractReceiverExpression("ns::Type::val", 8ULL), "ns::Type");
        // Out-of-bounds clamps safely
        EXPECT_FALSE(extractReceiverExpression("abc", SIZE_MAX).empty());
    }

    TEST(AstContextTest, DetectCompletionTrigger)
    {
        // Empty source & out-of-bounds offset
        {
            AstContext ctx{};
            detectCompletionTrigger("", 0ULL, ctx);
            EXPECT_EQ(ctx.m_trigger, CompletionTrigger::Untyped);
            EXPECT_EQ(ctx.m_prefix, "");
        }
        {
            AstContext ctx{};
            detectCompletionTrigger("abc", SIZE_MAX, ctx);
            EXPECT_EQ(ctx.m_trigger, CompletionTrigger::Untyped);
            EXPECT_EQ(ctx.m_prefix, "abc");
        }

        // Untyped identifier prefix
        {
            const std::string src{ "int val = myVar" };
            AstContext ctx{};
            detectCompletionTrigger(src, src.size(), ctx);
            EXPECT_EQ(ctx.m_trigger, CompletionTrigger::Untyped);

            EXPECT_EQ(ctx.m_prefix, "myVar");
            EXPECT_EQ(ctx.m_replaceEnd, src.size());
            EXPECT_EQ(ctx.m_replaceStart, src.size() - 5ULL);
        }

        // MemberDot: obj.mem
        {
            const std::string src{ "obj.mem" };
            AstContext ctx{};
            detectCompletionTrigger(src, src.size(), ctx);
            EXPECT_EQ(ctx.m_trigger, CompletionTrigger::MemberDot);

            EXPECT_EQ(ctx.m_receiverExpr, "obj");
            EXPECT_EQ(ctx.m_prefix, "mem");
        }

        // MemberArrow: ptr->
        {
            const std::string src{ "ptr->" };
            AstContext ctx{};
            detectCompletionTrigger(src, src.size(), ctx);
            EXPECT_EQ(ctx.m_trigger, CompletionTrigger::MemberArrow);

            EXPECT_EQ(ctx.m_receiverExpr, "ptr");
            EXPECT_EQ(ctx.m_prefix, "");
        }

        // ScopeResolution: rogue::Ast
        {
            const std::string src{ "rogue::Ast" };
            AstContext ctx{};
            detectCompletionTrigger(src, src.size(), ctx);
            EXPECT_EQ(ctx.m_trigger, CompletionTrigger::ScopeResolution);

            EXPECT_EQ(ctx.m_receiverExpr, "rogue");
            EXPECT_EQ(ctx.m_prefix, "Ast");
        }
    }

    TEST(AstContextTest, SplitReceiverChain)
    {
        EXPECT_TRUE(splitReceiverChain("").empty());
        EXPECT_TRUE(splitReceiverChain(" ").empty());

        const std::vector<ReceiverSegment> single{ splitReceiverChain("obj") };
        ASSERT_EQ(single.size(), 1ULL);
        EXPECT_EQ(single[0].m_name, "obj");
        EXPECT_FALSE(single[0].m_isCall);

        EXPECT_EQ(single[0].m_opBefore, CompletionTrigger::Untyped);

        const std::vector<ReceiverSegment> chain{ splitReceiverChain("root.getChild()->ns::leaf()") };
        ASSERT_EQ(chain.size(), 4ULL);
        EXPECT_EQ(chain[0].m_name, "root");
        EXPECT_FALSE(chain[0].m_isCall);

        EXPECT_EQ(chain[1].m_name, "getChild");
        EXPECT_TRUE(chain[1].m_isCall);
        EXPECT_EQ(chain[1].m_opBefore, CompletionTrigger::MemberDot);

        EXPECT_EQ(chain[2].m_name, "ns");
        EXPECT_EQ(chain[2].m_opBefore, CompletionTrigger::MemberArrow);

        EXPECT_EQ(chain[3].m_name, "leaf");
        EXPECT_TRUE(chain[3].m_isCall);
        EXPECT_EQ(chain[3].m_opBefore, CompletionTrigger::ScopeResolution);
    }

    // =========================================================================
    // 4. Type Keywords & Candidate Type Extraction
    // =========================================================================

    TEST(AstContextTest, IgnoredTypeKeywordsAndCandidateTypes)
    {
        EXPECT_TRUE(isIgnoredTypeKeyword(""));
        EXPECT_TRUE(isIgnoredTypeKeyword("123"));
        EXPECT_TRUE(isIgnoredTypeKeyword("->"));
        EXPECT_TRUE(isIgnoredTypeKeyword("::"));

        EXPECT_TRUE(isIgnoredTypeKeyword("void"));
        EXPECT_TRUE(isIgnoredTypeKeyword("null"));
        EXPECT_TRUE(isIgnoredTypeKeyword("nullptr"));
        EXPECT_TRUE(isIgnoredTypeKeyword("None"));

        EXPECT_TRUE(isIgnoredTypeKeyword("true"));
        EXPECT_TRUE(isIgnoredTypeKeyword("false"));

        EXPECT_FALSE(isIgnoredTypeKeyword("const"));
        EXPECT_FALSE(isIgnoredTypeKeyword("static"));
        EXPECT_FALSE(isIgnoredTypeKeyword("auto"));
        EXPECT_FALSE(isIgnoredTypeKeyword("return"));

        EXPECT_FALSE(isIgnoredTypeKeyword("Buffer"));
        EXPECT_FALSE(isIgnoredTypeKeyword("EditorState"));

        // appendCandidateType deduplication & ignored filtering
        std::vector<CandidateType> cands{};
        appendCandidateType(cands, "", true);
        appendCandidateType(cands, "void", true);
        appendCandidateType(cands, "nullptr", true);

        EXPECT_TRUE(cands.empty());

        appendCandidateType(cands, "Widget", true);
        appendCandidateType(cands, "Widget", false);
        ASSERT_EQ(cands.size(), 1ULL);
        EXPECT_EQ(cands[0].m_typeName, "Widget");

        EXPECT_TRUE(cands[0].m_isPrimary);

        // extractCandidateTypeNames: empty, qualified, pointer/template
        std::vector<CandidateType> extracted{};
        extractCandidateTypeNames("", CompletionTrigger::MemberDot, extracted);
        EXPECT_TRUE(extracted.empty());

        extractCandidateTypeNames("std::unique_ptr<Widget>", CompletionTrigger::MemberArrow, extracted);
        EXPECT_FALSE(extracted.empty());
    }

    // =========================================================================
    // 5. Enclosing Type, Locals, Receiver Resolution & buildAstContextFromTree
    // =========================================================================

    TEST(AstContextTest, EnclosingTypeLocalsAndBuildAstContextFromTree)
    {
        // Null tree / empty source / Language::None guards
        const AstContext nullCtx{ buildAstContextFromTree(nullptr, "obj.x", Language::Cpp, 5ULL) };
        EXPECT_EQ(nullCtx.m_trigger, CompletionTrigger::MemberDot);
        EXPECT_EQ(nullCtx.m_receiverExpr, "obj");
        EXPECT_EQ(nullCtx.m_prefix, "x");

        EXPECT_TRUE(nullCtx.m_locals.empty());

        EXPECT_EQ(findEnclosingTypeName(TSNode{}, "", Language::Cpp), "");

        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        const std::string src{
            "struct Engine { int rpm; };\n"
            "struct Car {\n"
            "    Engine m_engine;\n"
            "    void drive(int gear) {\n"
            "        Engine localEng{};\n"
            "        localEng.rp\n"
            "    }\n"
            "};\n"
        };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };

        ASSERT_NE(tree, nullptr);

        const size_t cursor{ src.find("localEng.rp") + std::string_view{ "localEng.rp" }.size() };
        const TSNode root{ ts_tree_root_node(tree.get()) };
        const TSNode anchor{ ts_node_descendant_for_byte_range(
            root,
            static_cast<uint32_t>(cursor - 1ULL),
            static_cast<uint32_t>(cursor - 1ULL)) };

        EXPECT_EQ(findEnclosingTypeName(anchor, src, Language::Cpp), "Car");

        std::vector<LocalBinding> locals{};
        collectEnclosingLocals(anchor, src, Language::Cpp, cursor, locals);
        bool foundGear{ false };
        bool foundLocalEng{ false };

        for(const LocalBinding& b : locals)
        {
            if(b.m_name == "gear") foundGear = true;

            if(b.m_name == "localEng") foundLocalEng = true;
        }
        EXPECT_TRUE(foundGear);

        EXPECT_TRUE(foundLocalEng);

        // Full buildAstContextFromTree resolves localEng -> Engine
        const AstContext ctx{ buildAstContextFromTree(tree.get(), src, Language::Cpp, cursor, nullptr, "car.cpp") };
        EXPECT_EQ(ctx.m_trigger, CompletionTrigger::MemberDot);
        EXPECT_EQ(ctx.m_receiverExpr, "localEng");
        EXPECT_EQ(ctx.m_prefix, "rp");

        EXPECT_EQ(ctx.m_enclosingType, "Car");

        // Direct resolveReceiverExpressionChain with depth 0 (min) and positive depth
        std::vector<CandidateType> depth0Cands{};
        resolveReceiverExpressionChain("localEng", CompletionTrigger::MemberDot, ctx, nullptr, depth0Cands, 0U);
        EXPECT_TRUE(depth0Cands.empty());

        std::vector<CandidateType> resolvedCands{};
        resolveReceiverExpressionChain("localEng", CompletionTrigger::MemberDot, ctx, nullptr, resolvedCands, 4U);
        bool hasEngine{ false };
        for(const CandidateType& c : resolvedCands)
        {
            if(c.m_typeName == "Engine") hasEngine = true;
        }

        EXPECT_TRUE(hasEngine);
    }

    // =========================================================================
    // 6. Symbol Lookup Comparator, Snapshot Lookup & Label/Preview Formatting
    // =========================================================================

    TEST(AstContextTest, SymbolLookupComparatorSnapshotAndFormatting)
    {
        IndexedSymbol symA{};
        symA.m_name = "Alpha";
        symA.m_filePath = "a.cpp";
        symA.m_lineNumber = 10U;

        symA.m_kind = SymbolKind::Function;

        IndexedSymbol symB{};
        symB.m_name = "Alpha";
        symB.m_filePath = "b.cpp";
        symB.m_lineNumber = 5U;

        symB.m_kind = SymbolKind::ClassOrStruct;

        const SymbolLookupMatch mDirty{ symA, true };
        const SymbolLookupMatch mClean{ symB, false };

        // Irreflexive strict weak ordering
        EXPECT_FALSE(compareSymbolLookupMatchLess(mDirty, mDirty));
        EXPECT_FALSE(compareSymbolLookupMatchLess(mClean, mClean));
        EXPECT_NE(compareSymbolLookupMatchLess(mDirty, mClean), compareSymbolLookupMatchLess(mClean, mDirty));

        // Formatting handles both populated and empty/default IndexedSymbol
        const IndexedSymbol emptySym{};
        EXPECT_FALSE(formatSymbolLookupLabel(symA).empty());
        EXPECT_FALSE(formatSymbolLookupPreview(symA).empty());
        (void)formatSymbolLookupLabel(emptySym);

        (void)formatSymbolLookupPreview(emptySym);

        // lookupSymbolDefinitionsFromSnapshots: empty query & dirty buffer snapshot
        RepoSymbolIndex index{};
        EXPECT_TRUE(lookupSymbolDefinitionsFromSnapshots(index, "").empty());

        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);
        const std::string dirtySrc{ "struct RogueWidget { int id; };\n" };
        const TSTreePtr dirtyTree{ parseSourceOnce(parser.get(), Language::Cpp, dirtySrc) };

        ASSERT_NE(dirtyTree, nullptr);

        const std::vector<DirtyFileSnapshot> snapshots{
            DirtyFileSnapshot{ "widget.h", Language::Cpp, dirtyTree.get(), dirtySrc },
            DirtyFileSnapshot{ "null.h", Language::Cpp, nullptr, "" }
        };

        const std::vector<SymbolLookupMatch> found{
            lookupSymbolDefinitionsFromSnapshots(index, "RogueWidget", snapshots)
        };
        ASSERT_FALSE(found.empty());

        EXPECT_TRUE(found[0].m_fromDirtyBuffer);
        EXPECT_EQ(found[0].m_symbol.m_name, "RogueWidget");

        // Nonexistent symbol returns empty
        EXPECT_TRUE(lookupSymbolDefinitionsFromSnapshots(index, "DoesNotExistXYZ", snapshots).empty());
    }
}