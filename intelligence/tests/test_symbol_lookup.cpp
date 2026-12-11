#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "intelligence/symbol_extractor.h"
#include "intelligence/symbol_index.h"
#include "intelligence/symbol_lookup.h"

namespace
{
    rogue::TSTreePtr parseCpp(const std::string_view code)
    {
        rogue::TSParserPtr parser{ ts_parser_new() };
        if (!parser || !ts_parser_set_language(parser.get(), tree_sitter_cpp())) return nullptr;
        return rogue::TSTreePtr{
            ts_parser_parse_string(parser.get(), nullptr, code.data(), static_cast<uint32_t>(code.size()))
        };
    }
}

TEST(SymbolLookupTest, CharacterAndNodeTypePredicates)
{
    EXPECT_TRUE(rogue::isIdentifierChar('a'));
    EXPECT_TRUE(rogue::isIdentifierChar('Z'));
    EXPECT_TRUE(rogue::isIdentifierChar('0'));
    EXPECT_TRUE(rogue::isIdentifierChar('_'));
    EXPECT_FALSE(rogue::isIdentifierChar(' '));
    EXPECT_FALSE(rogue::isIdentifierChar('.'));
    EXPECT_FALSE(rogue::isIdentifierChar('\0'));

    EXPECT_TRUE(rogue::isIdentifierNodeType("identifier"));
    EXPECT_TRUE(rogue::isIdentifierNodeType("field_identifier"));
    EXPECT_TRUE(rogue::isIdentifierNodeType("type_identifier"));
    EXPECT_TRUE(rogue::isIdentifierNodeType("rpc_name"));
    EXPECT_TRUE(rogue::isIdentifierNodeType("destructor_name"));
    EXPECT_FALSE(rogue::isIdentifierNodeType(""));
    EXPECT_FALSE(rogue::isIdentifierNodeType("number_literal"));
}

TEST(SymbolLookupTest, LexicalIdentifierExtractionMinMaxInvalidAndValid)
{
    EXPECT_EQ(rogue::extractIdentifierLexical("", 0ULL), "");
    EXPECT_EQ(rogue::extractIdentifierLexical("", std::numeric_limits<size_t>::max()), "");
    EXPECT_EQ(rogue::extractIdentifierLexical("   ", 1ULL), "");
    EXPECT_EQ(rogue::extractIdentifierLexical("12345", 2ULL), "");

    constexpr std::string_view src{ "foo_1(bar)" };
    EXPECT_EQ(rogue::extractIdentifierLexical(src, 0ULL), "foo_1");
    EXPECT_EQ(rogue::extractIdentifierLexical(src, 5ULL), "foo_1"); // On '(' immediately after foo_1
    EXPECT_EQ(rogue::extractIdentifierLexical(src, 6ULL), "bar");
    EXPECT_EQ(rogue::extractIdentifierLexical(src, 9ULL), "bar");   // On ')' immediately after bar
    EXPECT_EQ(rogue::extractIdentifierLexical("solo", 4ULL), "solo"); // At EOF
    EXPECT_EQ(rogue::extractIdentifierLexical("solo", std::numeric_limits<size_t>::max()), "solo");
    EXPECT_EQ(rogue::extractIdentifierLexical("a   b", 2ULL), "");  // Middle of whitespace
}

TEST(SymbolLookupTest, TreeSitterIdentifierExtractionAcrossLanguagesAndBoundaries)
{
    EXPECT_EQ(rogue::extractIdentifierFromTree(nullptr, "int x;", 0ULL), "");
    EXPECT_EQ(rogue::extractIdentifierAtCursor("", rogue::Language::Cpp, 0ULL), "");

    constexpr std::string_view cpp{ "Window* win = ws.getActiveWindow();\n" };
    const auto tree{ parseCpp(cpp) };
    ASSERT_NE(tree, nullptr);

    EXPECT_EQ(rogue::extractIdentifierFromTree(tree.get(), "", 0ULL), "");
    EXPECT_EQ(rogue::extractIdentifierFromTree(tree.get(), cpp, 0ULL), "Window");
    EXPECT_EQ(rogue::extractIdentifierFromTree(tree.get(), cpp, cpp.find("win")), "win");
    EXPECT_EQ(rogue::extractIdentifierFromTree(tree.get(), cpp, cpp.find("getActiveWindow")), "getActiveWindow");
    // Cursor sitting right on '(' after getActiveWindow
    EXPECT_EQ(rogue::extractIdentifierFromTree(tree.get(), cpp, cpp.find("();")), "getActiveWindow");

    // Language::None uses lexical fallback cleanly
    EXPECT_EQ(rogue::extractIdentifierAtCursor("hello_world()", rogue::Language::None, 3ULL), "hello_world");

    // Protobuf RPC & message names
    constexpr std::string_view proto{ "syntax = \"proto3\";\nservice Idx { rpc Lookup(Req) returns (Resp); }\n" };
    EXPECT_EQ(rogue::extractIdentifierAtCursor(proto, rogue::Language::Proto, proto.find("Lookup")), "Lookup");

    // Buffer extraction with split GapBuffer
    rogue::Buffer buf;
    buf.m_filePath = "demo.cpp";
    buf.m_language = rogue::Language::Cpp;
    buf.m_data.insert("void renderAll() {}\n");
    buf.m_data.moveCursor(8ULL);
    EXPECT_EQ(rogue::extractIdentifierFromBuffer(buf, 6ULL), "renderAll");
}

TEST(SymbolLookupTest, LookupSymbolDefinitionsMergesDirtyBuffersOverridesStaleAndSorts)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;

    // Indexed header (Def) and source (Impl)
    index.replaceFileSymbols(extractor.extractFromSource(
        "class Window {\npublic:\n    void render();\n};\n",
        rogue::Language::Cpp,
        "view/window.h"
    ));
    index.replaceFileSymbols(extractor.extractFromSource(
        "void Window::render() {}\n",
        rogue::Language::Cpp,
        "view/window.cpp"
    ));

    // Empty query returns nothing
    EXPECT_TRUE(rogue::lookupSymbolDefinitions(index, "").empty());
    EXPECT_TRUE(rogue::lookupSymbolDefinitions(index, "nonexistent").empty());

    // Without dirty buffers: returns [Def] then [Impl]
    const auto cleanMatches{ rogue::lookupSymbolDefinitions(index, "render") };
    ASSERT_EQ(cleanMatches.size(), 2ULL);
    EXPECT_FALSE(cleanMatches[0].m_symbol.m_isImplementation);
    EXPECT_FALSE(cleanMatches[0].m_fromDirtyBuffer);
    EXPECT_EQ(cleanMatches[0].m_symbol.m_filePath, "view/window.h");
    EXPECT_TRUE(cleanMatches[1].m_symbol.m_isImplementation);
    EXPECT_EQ(cleanMatches[1].m_symbol.m_filePath, "view/window.cpp");

    // Dirty open buffer overrides stale indexed view/window.cpp (line moved from 1 to 4)
    rogue::Buffer dirtyCpp;
    dirtyCpp.m_filePath = "view/window.cpp";
    dirtyCpp.m_language = rogue::Language::Cpp;
    dirtyCpp.m_modified = true;
    dirtyCpp.m_data.insert("\n\n\nvoid Window::render() {}\n");

    // Unmodified buffer, virtual buffer, unsupported buffer, and nullptr are safely skipped
    rogue::Buffer cleanBuf;
    cleanBuf.m_filePath = "view/window.h";
    cleanBuf.m_language = rogue::Language::Cpp;
    cleanBuf.m_modified = false;

    rogue::Buffer virtualBuf;
    virtualBuf.m_filePath = "[No Name]";
    virtualBuf.m_language = rogue::Language::Cpp;
    virtualBuf.m_modified = true;

    rogue::Buffer txtBuf;
    txtBuf.m_filePath = "notes.txt";
    txtBuf.m_language = rogue::Language::None;
    txtBuf.m_modified = true;

    const std::vector<rogue::Buffer*> openBuffers{
        nullptr,
        &dirtyCpp,
        &dirtyCpp, // duplicate pointer deduplicated
        &cleanBuf,
        &virtualBuf,
        &txtBuf
    };

    const auto merged{ rogue::lookupSymbolDefinitions(index, "render", openBuffers) };
    ASSERT_EQ(merged.size(), 2ULL);
    EXPECT_FALSE(merged[0].m_symbol.m_isImplementation);
    EXPECT_FALSE(merged[0].m_fromDirtyBuffer);
    EXPECT_EQ(merged[0].m_symbol.m_lineNumber, 3U);

    EXPECT_TRUE(merged[1].m_symbol.m_isImplementation);
    EXPECT_TRUE(merged[1].m_fromDirtyBuffer);
    EXPECT_EQ(merged[1].m_symbol.m_lineNumber, 4U);
}

TEST(SymbolLookupTest, FormatLabelAndPreviewCoverAllBranches)
{
    rogue::IndexedSymbol emptySym;
    EXPECT_EQ(rogue::formatSymbolLookupLabel(emptySym), "[Def] ");
    EXPECT_EQ(rogue::formatSymbolLookupPreview(emptySym), "");

    rogue::IndexedSymbol defSym;
    defSym.m_name = "render";
    defSym.m_ownerType = "Window";
    defSym.m_filePath = "view/window.h";
    defSym.m_lineNumber = 42U;
    defSym.m_signature = "void render()";
    defSym.m_isImplementation = false;
    EXPECT_EQ(rogue::formatSymbolLookupLabel(defSym), "[Def] Window::render  view/window.h:42");
    EXPECT_EQ(rogue::formatSymbolLookupPreview(defSym), "void render()");

    rogue::IndexedSymbol implNoSig;
    implNoSig.m_name = "render";
    implNoSig.m_ownerType = "Window";
    implNoSig.m_filePath = "view/window.cpp";
    implNoSig.m_lineNumber = 0U;
    implNoSig.m_isImplementation = true;
    EXPECT_EQ(rogue::formatSymbolLookupLabel(implNoSig), "[Impl] Window::render  view/window.cpp");
    EXPECT_EQ(rogue::formatSymbolLookupPreview(implNoSig), "Window::render");

    rogue::IndexedSymbol freeFnNoSig;
    freeFnNoSig.m_name = "helper";
    EXPECT_EQ(rogue::formatSymbolLookupPreview(freeFnNoSig), "helper");
}
