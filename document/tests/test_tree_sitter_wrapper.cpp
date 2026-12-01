#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>

#include "document/appearance.h"
#include "document/buffer.h"
#include "document/tree_sitter_wrapper.h"

class TreeSitterWrapperTest : public ::testing::Test
{
protected:
    rogue::TreeSitterAdapter m_adapter{};
    rogue::Buffer m_buffer{};

    void loadAndHighlight(const TSLanguage* lang, const std::string_view query, const std::string_view code)
    {
        m_buffer.clear();
        ASSERT_TRUE(m_adapter.initializeLanguage(lang, query));
        m_buffer.m_data.insert(code);
        m_adapter.parse(m_buffer);
        m_adapter.applyHighlighting(m_buffer);
    }

    [[nodiscard]] static uint32_t offsetOf(
        const std::string_view code,
        const std::string_view needle,
        const size_t from = 0ULL)
    {
        const size_t pos{ code.find(needle, from) };
        EXPECT_NE(pos, std::string_view::npos) << "Missing token in test snippet: " << needle;
        return static_cast<uint32_t>(pos);
    }

    void expectStyle(
        const uint32_t byteOffset,
        const uint32_t expectedFg,
        const bool expectedBold = false,
        const bool expectedItalic = false) const
    {
        EXPECT_EQ(m_buffer.getForeground(byteOffset), expectedFg);
        EXPECT_EQ(m_buffer.isBold(byteOffset), expectedBold);
        EXPECT_EQ(m_buffer.isItalic(byteOffset), expectedItalic);
    }
};

TEST_F(TreeSitterWrapperTest, UninitializedInvalidQueriesEmptyBufferAndResetTree)
{
    // Uninitialized adapter is a safe no-op
    m_buffer.m_data.insert("int main() { return 0; }");
    EXPECT_NO_THROW(m_adapter.parse(m_buffer));
    EXPECT_NO_THROW(m_adapter.applyHighlighting(m_buffer));
    EXPECT_EQ(m_adapter.findMatchingNodeBoundary(0ULL), 0ULL);
    EXPECT_EQ(m_adapter.findNextSiblingBoundary(0ULL), 0ULL);
    EXPECT_EQ(m_adapter.findPrevSiblingBoundary(0ULL), 0ULL);
    EXPECT_EQ(m_adapter.findParentNodeStart(0ULL), 0ULL);

    // Null language and malformed query fail cleanly
    EXPECT_FALSE(m_adapter.initializeLanguage(nullptr, rogue::kCppHighlightQuery));
    EXPECT_FALSE(m_adapter.initializeLanguage(tree_sitter_cpp(), "(nonexistent_node_xyz) @keyword"));

    // Empty query succeeds and leaves default foreground
    ASSERT_TRUE(m_adapter.initializeLanguage(tree_sitter_cpp(), ""));
    m_adapter.parse(m_buffer);
    m_adapter.applyHighlighting(m_buffer);
    EXPECT_EQ(m_buffer.getForeground(0U), rogue::FOREGROUND);

    // Empty buffer parse/highlight is safe
    m_buffer.clear();
    ASSERT_TRUE(m_adapter.initializeLanguage(tree_sitter_cpp(), rogue::kCppHighlightQuery));
    EXPECT_NO_THROW(m_adapter.parse(m_buffer));
    EXPECT_NO_THROW(m_adapter.applyHighlighting(m_buffer));

    // resetTree clears parsed AST safely
    m_buffer.m_data.insert("int x = 1;");
    m_adapter.parse(m_buffer);
    m_adapter.resetTree();
    EXPECT_EQ(m_adapter.findNextSiblingBoundary(0ULL), 0ULL);
    EXPECT_NO_THROW(m_adapter.applyHighlighting(m_buffer));
}

TEST_F(TreeSitterWrapperTest, CppSemanticNavigationAndGapSplitParsing)
{
    ASSERT_TRUE(m_adapter.initializeLanguage(tree_sitter_cpp(), rogue::kCppHighlightQuery));

    // "int x = 1;\n" is 11 bytes (0..10); "int y = 2;\n" starts at byte 11
    m_buffer.m_data.insert("int x = 1;\nint y = 2;\n");
    m_buffer.m_data.moveCursor(2ULL); // Split GapBuffer right inside "int"
    m_adapter.parse(m_buffer);
    m_adapter.applyHighlighting(m_buffer);

    expectStyle(0U, rogue::SYNTAX_TYPE_BUILTIN, false, true);      // "int" -> @type.builtin
    expectStyle(8U, rogue::SYNTAX_CONSTANT, false, false);         // "1"   -> @number
    EXPECT_EQ(m_adapter.findNextSiblingBoundary(0ULL), 4ULL);      // primitive_type -> init_declarator
    EXPECT_EQ(m_adapter.findNextSiblingBoundary(5ULL), 9ULL);      // '=' -> number_literal '1'
    EXPECT_EQ(m_adapter.findNextSiblingBoundary(9ULL), 11ULL);     // first declaration -> second declaration
    EXPECT_EQ(m_adapter.findPrevSiblingBoundary(11ULL), 0ULL);     // second declaration -> first declaration
    EXPECT_EQ(m_adapter.findParentNodeStart(4ULL), 4ULL);          // identifier -> init_declarator start
    EXPECT_EQ(m_adapter.findMatchingNodeBoundary(0ULL), 2ULL);     // start -> end of "int"
    EXPECT_EQ(m_adapter.findMatchingNodeBoundary(2ULL), 0ULL);     // end -> start of "int"
    EXPECT_EQ(m_adapter.findMatchingNodeBoundary(999ULL), 999ULL); // Out-of-bounds safe
}

TEST_F(TreeSitterWrapperTest, CHighlightingPalette)
{
    constexpr std::string_view code{
        "#include <stdio.h>\n"
        "#define MAX_LEN 64\n"
        "/* note */\n"
        "typedef struct Box { int count; } Box;\n"
        "int add(int val) {\n"
        "    const char* s = \"hi\\n\";\n"
        "    Box b;\n"
        "    if (val) return b.count;\n"
        "    return 0;\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_c(), rogue::kCHighlightQuery, code);

    expectStyle(offsetOf(code, "#include"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "<stdio.h>"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "#define"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "MAX_LEN"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "/* note */"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "typedef"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "struct"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "int count"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "count;"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "add("), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "val)"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "const"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "\"hi"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "\\n"), rogue::SYNTAX_ESCAPE, true, false);
    expectStyle(offsetOf(code, "if ("), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "return b"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "count;\n    return 0"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "0;"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, CppHighlightingPaletteAndCallOverMemberPrecedence)
{
    constexpr std::string_view code{
        "#include <string>\n"
        "// note\n"
        "namespace app {\n"
        "class Widget {\n"
        "public:\n"
        "    int count;\n"
        "    void draw(int px) {\n"
        "        this->count = px;\n"
        "        this->draw(1);\n"
        "        const char* s = \"ok\\n\";\n"
        "        if (true) return;\n"
        "    }\n"
        "};\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_cpp(), rogue::kCppHighlightQuery, code);

    expectStyle(offsetOf(code, "#include"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "<string>"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "namespace"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "app"), rogue::SYNTAX_NAMESPACE);
    expectStyle(offsetOf(code, "class"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Widget"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "public"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "int count"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "count;"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "draw(int"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "px)"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "this->count"), rogue::SYNTAX_BUILTIN_VAR, false, true);
    expectStyle(offsetOf(code, "count = px"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "draw(1)"), rogue::SYNTAX_FUNCTION); // Call overrides field_expression
    expectStyle(offsetOf(code, "\"ok"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "\\n"), rogue::SYNTAX_ESCAPE, true, false);
    expectStyle(offsetOf(code, "if ("), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "true"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "return;"), rogue::SYNTAX_KEYWORD, true, false);
}

TEST_F(TreeSitterWrapperTest, GoHighlightingPalette)
{
    constexpr std::string_view code{
        "package main\n"
        "// note\n"
        "type Box struct { val int }\n"
        "func (b *Box) Run(n int) int {\n"
        "    var msg = \"hi\\n\"\n"
        "    if n > 0 { return b.val }\n"
        "    return b.Run(0)\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_go(), rogue::kGoHighlightQuery, code);

    expectStyle(offsetOf(code, "package"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "main"), rogue::SYNTAX_NAMESPACE);
    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "type"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "struct"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "val int"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "func"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Run(n"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "n int"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "var"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "\"hi"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "\\n"), rogue::SYNTAX_ESCAPE, true, false);
    expectStyle(offsetOf(code, "if n"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "return b.val"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "val }"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "Run(0)"), rogue::SYNTAX_FUNCTION); // Call overrides selector_expression
    expectStyle(offsetOf(code, "0)"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, JavaScriptHighlightingPalette)
{
    constexpr std::string_view code{
        "// note\n"
        "class Box {\n"
        "    render(arg) {\n"
        "        const s = \"hi\\n\";\n"
        "        if (this.val) return this.render(1);\n"
        "        return null;\n"
        "    }\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_javascript(), rogue::kJsHighlightQuery, code);

    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "class"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "render(arg)"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "arg)"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "const"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "\"hi"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "\\n"), rogue::SYNTAX_ESCAPE, true, false);
    expectStyle(offsetOf(code, "if ("), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "this.val"), rogue::SYNTAX_BUILTIN_VAR, false, true);
    expectStyle(offsetOf(code, "val)"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "render(1)"), rogue::SYNTAX_FUNCTION); // Call overrides member_expression
    expectStyle(offsetOf(code, "1)"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "null"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, RustHighlightingPalette)
{
    constexpr std::string_view code{
        "// note\n"
        "#[derive(Debug)]\n"
        "pub struct Box { val: i32 }\n"
        "fn run(arg: i32) -> bool {\n"
        "    println!(\"hi\\n\");\n"
        "    if arg > 0 { return true; }\n"
        "    false\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_rust(), rogue::kRustHighlightQuery, code);

    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "#[derive"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "pub"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "struct"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "val:"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "i32 }"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "fn "), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "run("), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "arg: i32"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "bool"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "println"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "\"hi"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "\\n"), rogue::SYNTAX_ESCAPE, true, false);
    expectStyle(offsetOf(code, "if arg"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "return true"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "true;"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "false"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, JavaHighlightingPalette)
{
    constexpr std::string_view code{
        "package demo;\n"
        "// note\n"
        "public class Box {\n"
        "    int val;\n"
        "    @Override\n"
        "    public int run(int arg) {\n"
        "        String s = \"hi\";\n"
        "        if (this.val > 0) { return this.run(1); }\n"
        "        return 0;\n"
        "    }\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_java(), rogue::kJavaHighlightQuery, code);

    expectStyle(offsetOf(code, "package"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "demo"), rogue::SYNTAX_NAMESPACE);
    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "public class"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "int val"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "val;"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "@Override"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "run(int"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "arg)"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "\"hi\""), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "if ("), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "this.val"), rogue::SYNTAX_BUILTIN_VAR, false, true);
    expectStyle(offsetOf(code, "val > 0"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "run(1)"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "1)"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, CSharpHighlightingPalette)
{
    constexpr std::string_view code{
        "// note\n"
        "namespace Demo {\n"
        "    public class Box {\n"
        "        public int Val { get; set; }\n"
        "        public int Run(int arg) {\n"
        "            string s = \"hi\";\n"
        "            if (this.Val > 0) { return this.Run(1); }\n"
        "            return 0;\n"
        "        }\n"
        "    }\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_c_sharp(), rogue::kCSharpHighlightQuery, code);

    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "namespace"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Demo"), rogue::SYNTAX_NAMESPACE);
    expectStyle(offsetOf(code, "public class"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "int Val"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "Val {"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "get;"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Run(int"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "arg)"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "\"hi\""), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "if ("), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "this.Val"), rogue::SYNTAX_BUILTIN_VAR, false, true);
    expectStyle(offsetOf(code, "Val > 0"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "Run(1)"), rogue::SYNTAX_FUNCTION); // Invocation overrides member_access
    expectStyle(offsetOf(code, "1)"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, PythonHighlightingPalette)
{
    constexpr std::string_view code{
        "# note\n"
        "class Box:\n"
        "    @staticmethod\n"
        "    def run(arg: int):\n"
        "        msg = \"hi\\n\"\n"
        "        if arg:\n"
        "            return obj.val + obj.run(1)\n"
        "        return None\n"
    };
    loadAndHighlight(tree_sitter_python(), rogue::kPythonHighlightQuery, code);

    expectStyle(offsetOf(code, "# note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "class"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Box"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "@staticmethod"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "def"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "run(arg"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "arg: int"), rogue::SYNTAX_PARAMETER, false, true);
    expectStyle(offsetOf(code, "int):"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "\"hi"), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "\\n"), rogue::SYNTAX_ESCAPE, true, false);
    expectStyle(offsetOf(code, "if arg"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "return obj"), rogue::SYNTAX_KEYWORD, true, false);
    expectStyle(offsetOf(code, "val +"), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "run(1)"), rogue::SYNTAX_FUNCTION); // Call overrides attribute
    expectStyle(offsetOf(code, "1)\n"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "None"), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, ProtoHighlightingPalette)
{
    constexpr std::string_view code{
        "syntax = \"proto3\";\n"
        "// note\n"
        "package scip.demo;\n"
        "option optimize_for = SPEED;\n"
        "enum Kind { UNKNOWN = 0; }\n"
        "message Req {\n"
        "    repeated int32 ids = 1;\n"
        "    Kind kind = 2;\n"
        "    map<string, int64> labels = 3;\n"
        "}\n"
        "service Indexer {\n"
        "    rpc Lookup(Req) returns (Req);\n"
        "}\n"
    };
    loadAndHighlight(tree_sitter_proto(), rogue::kProtoHighlightQuery, code);

    expectStyle(offsetOf(code, "syntax"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "\"proto3\""), rogue::SYNTAX_STRING);
    expectStyle(offsetOf(code, "// note"), rogue::SYNTAX_COMMENT, false, true);
    expectStyle(offsetOf(code, "package"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "scip.demo"), rogue::SYNTAX_NAMESPACE);
    expectStyle(offsetOf(code, "option"), rogue::SYNTAX_DIRECTIVE, true, false);
    expectStyle(offsetOf(code, "enum "), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Kind {"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "UNKNOWN"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "0;"), rogue::SYNTAX_CONSTANT);
    expectStyle(offsetOf(code, "message "), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Req {"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "repeated"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "int32"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "ids ="), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "Kind kind"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "kind ="), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "map<"), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "string,"), rogue::SYNTAX_TYPE_BUILTIN, false, true);
    expectStyle(offsetOf(code, "labels ="), rogue::SYNTAX_MEMBER);
    expectStyle(offsetOf(code, "service "), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Indexer"), rogue::SYNTAX_TYPE);
    expectStyle(offsetOf(code, "rpc "), rogue::SYNTAX_STORAGE, true, false);
    expectStyle(offsetOf(code, "Lookup"), rogue::SYNTAX_FUNCTION);
    expectStyle(offsetOf(code, "returns"), rogue::SYNTAX_KEYWORD, true, false);
}

TEST_F(TreeSitterWrapperTest, TypeScriptQueryCompilesAndHighlights)
{
    rogue::TreeSitterAdapter adapter;
    ASSERT_TRUE(adapter.initializeLanguage(tree_sitter_typescript(), rogue::kTsHighlightQuery));

    rogue::Buffer buf;
    buf.setFilePath("sample.ts");
    ASSERT_EQ(buf.m_language, rogue::Language::TypeScript);

    constexpr std::string_view kTsCode{
        "// comment\n"
        "export interface Item {\n"
        "    readonly id: number;\n"
        "    label?: string;\n"
        "}\n"
        "export class Store implements Item {\n"
        "    id: number = 42;\n"
        "    run(flag: boolean): void {\n"
        "        const msg = \"hello\\n\";\n"
        "        if (flag) { this.fetch(msg); }\n"
        "    }\n"
        "    fetch(s: string): void {}\n"
        "}\n"
    };

    buf.m_data.insert(kTsCode);
    adapter.parse(buf);
    adapter.applyHighlighting(buf);

    ASSERT_FALSE(buf.m_foreground.empty());
    ASSERT_FALSE(buf.m_foregroundOffset.empty());

    // Comment at byte 0
    EXPECT_EQ(buf.getForeground(0U), rogue::SYNTAX_COMMENT);
    EXPECT_TRUE(buf.isItalic(0U));

    // "export" keyword.storage
    const size_t exportPos{ kTsCode.find("export") };
    ASSERT_NE(exportPos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(exportPos)), rogue::SYNTAX_STORAGE);
    EXPECT_TRUE(buf.isBold(static_cast<uint32_t>(exportPos)));

    // "number" predefined_type
    const size_t numberPos{ kTsCode.find("number") };
    ASSERT_NE(numberPos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(numberPos)), rogue::SYNTAX_TYPE_BUILTIN);

    // "42" number literal
    const size_t litPos{ kTsCode.find("42") };
    ASSERT_NE(litPos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(litPos)), rogue::SYNTAX_CONSTANT);
}

TEST_F(TreeSitterWrapperTest, MarkdownQueryCompilesAndHighlights)
{
    rogue::TreeSitterAdapter adapter;
    ASSERT_TRUE(adapter.initializeLanguage(tree_sitter_markdown(), rogue::kMarkdownHighlightQuery));

    rogue::Buffer buf;
    buf.setFilePath("todo.md");
    ASSERT_EQ(buf.m_language, rogue::Language::Markdown);

    constexpr std::string_view kMdCode{
        "# Todo List\n\n"
        "- [x] Fix clipboard\n"
        "- [ ] Add markdown tests\n\n"
        "> Quoted note\n\n"
        "```cpp\n"
        "int main() { return 0; }\n"
        "```\n\n"
        "[ref]: https://example.com \"Title\"\n"
    };

    buf.m_data.insert(kMdCode);
    adapter.parse(buf);
    adapter.applyHighlighting(buf);

    ASSERT_FALSE(buf.m_foreground.empty());
    ASSERT_FALSE(buf.m_foregroundOffset.empty());

    // ATX heading marker '#'
    EXPECT_EQ(buf.getForeground(0U), rogue::SYNTAX_KEYWORD);
    EXPECT_TRUE(buf.isBold(0U));

    // Heading content "Todo List"
    const size_t titlePos{ kMdCode.find("Todo List") };
    ASSERT_NE(titlePos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(titlePos)), rogue::SYNTAX_TYPE);

    // Checked task list marker "[x]"
    const size_t checkedPos{ kMdCode.find("[x]") };
    ASSERT_NE(checkedPos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(checkedPos)), rogue::SYNTAX_CONSTANT);

    // Blockquote marker '>'
    const size_t quotePos{ kMdCode.find("> Quoted") };
    ASSERT_NE(quotePos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(quotePos)), rogue::SYNTAX_COMMENT);

    // Fenced code language "cpp"
    const size_t langPos{ kMdCode.find("cpp") };
    ASSERT_NE(langPos, std::string_view::npos);
    EXPECT_EQ(buf.getForeground(static_cast<uint32_t>(langPos)), rogue::SYNTAX_NAMESPACE);
}

TEST_F(TreeSitterWrapperTest, MarkdownEmptyAndSplitGapBufferSafe)
{
    rogue::TreeSitterAdapter adapter;
    ASSERT_TRUE(adapter.initializeLanguage(tree_sitter_markdown(), rogue::kMarkdownHighlightQuery));

    rogue::Buffer buf;
    buf.setFilePath("todo.md");

    // Empty file
    adapter.parse(buf);
    adapter.applyHighlighting(buf);
    EXPECT_TRUE(buf.m_foreground.empty());

    // Non-empty file with gap moved to the middle
    buf.m_data.insert("# Heading\n- [ ] item 1\n- [x] item 2\n");
    buf.m_data.moveCursor(10ULL);
    adapter.parse(buf);
    adapter.applyHighlighting(buf);
    EXPECT_FALSE(buf.m_foreground.empty());
}
