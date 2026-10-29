#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>

#include "document/buffer.h"
#include "intelligence/symbol_extractor.h"
#include "intelligence/symbol_index.h"

namespace
{
    struct ScopedTempDir
    {
        std::filesystem::path m_dir{};

        explicit ScopedTempDir(const std::string& name)
        {
            m_dir = std::filesystem::temp_directory_path() / name;
            std::error_code ec;
            std::filesystem::remove_all(m_dir, ec);
            std::filesystem::create_directories(m_dir, ec);
        }

        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_dir, ec);
        }
    };

    rogue::TSTreePtr parseTree(const TSLanguage* lang, const std::string_view code)
    {
        rogue::TSParserPtr parser{ ts_parser_new() };
        if (!parser || !lang || !ts_parser_set_language(parser.get(), lang)) return nullptr;
        return rogue::TSTreePtr{
            ts_parser_parse_string(parser.get(), nullptr, code.data(), static_cast<uint32_t>(code.size()))
        };
    }

    const rogue::IndexedSymbol* findSym(
        const rogue::FileSymbols& fs,
        const std::string_view name,
        const rogue::SymbolKind kind,
        const std::string_view owner = "",
        const int isImplFilter = -1)
    {
        for (const rogue::IndexedSymbol& s : fs.m_symbols)
        {
            if (s.m_name == name && s.m_kind == kind && s.m_ownerType == owner)
            {
                if (isImplFilter == -1 || s.m_isImplementation == (isImplFilter == 1))
                {
                    return &s;
                }
            }
        }
        return nullptr;
    }

    bool hasImport(const rogue::FileSymbols& fs, const std::string_view imp)
    {
        return std::find(fs.m_imports.begin(), fs.m_imports.end(), imp) != fs.m_imports.end();
    }

    bool hasInheritance(
        const rogue::FileSymbols& fs,
        const std::string_view derived,
        const std::string_view base)
    {
        for (const rogue::InheritanceEdge& e : fs.m_inheritance)
        {
            if (e.m_derivedType == derived && e.m_baseType == base) return true;
        }
        return false;
    }
}

// =============================================================================
// 1. Text, AST & Snapshot Helper Functions (Min, Max, Valid, Invalid, Branches)
// =============================================================================

TEST(SymbolExtractorTest, TrimSvAndStripDelimitersBoundariesAndBranches)
{
    EXPECT_EQ(rogue::trimSv(""), "");
    EXPECT_EQ(rogue::trimSv(" \t\r\n "), "");
    EXPECT_EQ(rogue::trimSv("a"), "a");
    EXPECT_EQ(rogue::trimSv("  \t hello world \r\n "), "hello world");

    EXPECT_EQ(rogue::stripDelimiters(""), "");
    EXPECT_EQ(rogue::stripDelimiters("x"), "x");
    EXPECT_EQ(rogue::stripDelimiters("\"\""), "");
    EXPECT_EQ(rogue::stripDelimiters("  \"local.h\"  "), "local.h");
    EXPECT_EQ(rogue::stripDelimiters("'fs'"), "fs");
    EXPECT_EQ(rogue::stripDelimiters("<stdio.h>"), "stdio.h");
    EXPECT_EQ(rogue::stripDelimiters("`raw/pkg`"), "raw/pkg");
    EXPECT_EQ(rogue::stripDelimiters("\"mismatched'"), "\"mismatched'");
    EXPECT_EQ(rogue::stripDelimiters("plain"), "plain");
}

TEST(SymbolExtractorTest, ExtractShortTypeNameBoundariesAndAllBranches)
{
    EXPECT_EQ(rogue::extractShortTypeName(""), "");
    EXPECT_EQ(rogue::extractShortTypeName("   \t  "), "");
    EXPECT_EQ(rogue::extractShortTypeName("a"), "a");
    EXPECT_EQ(rogue::extractShortTypeName("Window"), "Window");
    EXPECT_EQ(rogue::extractShortTypeName("public virtual rogue::MenuSource<int>*"), "MenuSource");
    EXPECT_EQ(rogue::extractShortTypeName("const std::vector<Buffer>&"), "vector");
    EXPECT_EQ(rogue::extractShortTypeName("Map[string]int"), "Map");
    EXPECT_EQ(rogue::extractShortTypeName("NullableType?"), "NullableType");
    EXPECT_EQ(rogue::extractShortTypeName("*Box"), "Box");
    EXPECT_EQ(rogue::extractShortTypeName("&RefType"), "RefType");
    EXPECT_EQ(rogue::extractShortTypeName("com.rogue.ui.Panel"), "Panel");
    EXPECT_EQ(rogue::extractShortTypeName("***&&&???"), "");
    EXPECT_EQ(rogue::extractShortTypeName("<T>"), "");
}

TEST(SymbolExtractorTest, NodeTextCompactSignatureIsNodeTypeAndFindFirstNamedChild)
{
    const TSNode nullNode{};
    EXPECT_EQ(rogue::nodeText(nullNode, "abc"), "");
    EXPECT_EQ(rogue::compactSignature(nullNode, "abc"), "");
    EXPECT_FALSE(rogue::isNodeType(nullNode, "identifier"));
    EXPECT_TRUE(ts_node_is_null(rogue::findFirstNamedChildOfType(nullNode, "identifier")));

    constexpr std::string_view code{ "void   foo(int x) {\n    return;\n}\n" };
    const auto tree{ parseTree(tree_sitter_cpp(), code) };
    ASSERT_NE(tree, nullptr);
    const TSNode root{ ts_tree_root_node(tree.get()) };

    EXPECT_TRUE(rogue::isNodeType(root, "translation_unit"));
    EXPECT_FALSE(rogue::isNodeType(root, "class_specifier"));
    EXPECT_EQ(rogue::nodeText(root, "short"), "");

    const TSNode fnDef{ rogue::findFirstNamedChildOfType(root, "function_definition") };
    ASSERT_FALSE(ts_node_is_null(fnDef));
    EXPECT_TRUE(ts_node_is_null(rogue::findFirstNamedChildOfType(root, "nonexistent_node")));

    EXPECT_EQ(rogue::compactSignature(fnDef, code), "void foo(int x)");

    const std::string longDecl{ "int " + std::string(150ULL, 'a') + "();\n" };
    const auto longTree{ parseTree(tree_sitter_cpp(), longDecl) };
    ASSERT_NE(longTree, nullptr);
    const TSNode declNode{ rogue::findFirstNamedChildOfType(ts_tree_root_node(longTree.get()), "declaration") };
    ASSERT_FALSE(ts_node_is_null(declNode));
    EXPECT_EQ(rogue::compactSignature(declNode, longDecl).size(), rogue::kMaxSignatureLength);

    constexpr std::string_view semiCode{ "int bar(); \r\n" };
    const auto semiTree{ parseTree(tree_sitter_cpp(), semiCode) };
    ASSERT_NE(semiTree, nullptr);
    const TSNode semiDecl{ rogue::findFirstNamedChildOfType(ts_tree_root_node(semiTree.get()), "declaration") };
    EXPECT_EQ(rogue::compactSignature(semiDecl, semiCode), "int bar()");
}

TEST(SymbolExtractorTest, PushSymbolImportAndInheritanceValidInvalidAndBranches)
{
    rogue::FileSymbols fs;
    fs.m_relativePath = "demo.h";

    const TSNode nullNode{};
    rogue::pushSymbol(fs, nullNode, nullNode, "", "", rogue::SymbolKind::Function, "", "", false);
    EXPECT_TRUE(fs.m_symbols.empty());

    rogue::pushSymbol(fs, nullNode, nullNode, "", "fallbackSym", rogue::SymbolKind::Function, "Owner", "  int  ", true);
    ASSERT_EQ(fs.m_symbols.size(), 1ULL);
    EXPECT_EQ(fs.m_symbols[0].m_name, "fallbackSym");
    EXPECT_EQ(fs.m_symbols[0].m_returnType, "int");
    EXPECT_EQ(fs.m_symbols[0].m_lineNumber, 1U);
    EXPECT_EQ(fs.m_symbols[0].m_column, 0U);
    EXPECT_TRUE(fs.m_symbols[0].m_isImplementation);

    rogue::pushImport(fs, "");
    rogue::pushImport(fs, "a.h");
    rogue::pushImport(fs, "a.h");
    rogue::pushImport(fs, "b.h");
    ASSERT_EQ(fs.m_imports.size(), 2ULL);
    EXPECT_EQ(fs.m_imports[0], "a.h");
    EXPECT_EQ(fs.m_imports[1], "b.h");

    rogue::pushInheritance(fs, "", "Base");
    rogue::pushInheritance(fs, "Derived", "");
    rogue::pushInheritance(fs, "Same", "Same");
    rogue::pushInheritance(fs, "Derived", "Base");
    ASSERT_EQ(fs.m_inheritance.size(), 1ULL);
    EXPECT_EQ(fs.m_inheritance[0].m_derivedType, "Derived");
    EXPECT_EQ(fs.m_inheritance[0].m_baseType, "Base");
}

// =============================================================================
// 2. C/C++ Low-Level Declarator & Function Name Helpers
// =============================================================================

TEST(SymbolExtractorTest, CCppDeclaratorReturnTypeAndFunctionNameHelpers)
{
    const TSNode nullNode{};
    EXPECT_TRUE(ts_node_is_null(rogue::findFunctionDeclarator(nullNode)));
    EXPECT_TRUE(ts_node_is_null(rogue::unwrapVariableDeclaratorName(nullNode)));
    EXPECT_EQ(rogue::extractCCppReturnType(nullNode, ""), "");

    TSNode outName{};
    std::string outFn{ "dirty" };
    std::string outOwner{ "dirty" };
    rogue::extractCCppFunctionName(nullNode, "", "CurOwner", outName, outFn, outOwner);
    EXPECT_TRUE(ts_node_is_null(outName));
    EXPECT_TRUE(outFn.empty());
    EXPECT_EQ(outOwner, "CurOwner");

    constexpr std::string_view code{
        "int* ptrFn();\n"
        "int& lrefFn();\n"
        "int&& rrefFn();\n"
        "void a::b::Cls::method() {}\n"
        "int (*parenFn)(int);\n"
        "int plainVar = 1;\n"
    };
    const auto tree{ parseTree(tree_sitter_cpp(), code) };
    ASSERT_NE(tree, nullptr);
    const TSNode root{ ts_tree_root_node(tree.get()) };
    ASSERT_GE(ts_node_named_child_count(root), 6U);

    const TSNode d0{ ts_node_named_child(root, 0U) };
    EXPECT_EQ(rogue::extractCCppReturnType(d0, code), "int*");
    const TSNode fd0{ rogue::findFunctionDeclarator(ts_node_child_by_field_name(d0, "declarator", 10U)) };
    ASSERT_FALSE(ts_node_is_null(fd0));
    EXPECT_TRUE(ts_node_is_null(rogue::unwrapVariableDeclaratorName(fd0)));

    const TSNode d1{ ts_node_named_child(root, 1U) };
    EXPECT_EQ(rogue::extractCCppReturnType(d1, code), "int&");

    const TSNode d2{ ts_node_named_child(root, 2U) };
    EXPECT_EQ(rogue::extractCCppReturnType(d2, code), "int&&");

    const TSNode d3{ ts_node_named_child(root, 3U) };
    const TSNode fd3{ rogue::findFunctionDeclarator(ts_node_child_by_field_name(d3, "declarator", 10U)) };
    rogue::extractCCppFunctionName(fd3, code, "", outName, outFn, outOwner);
    EXPECT_EQ(outFn, "method");
    EXPECT_EQ(outOwner, "Cls");

    const TSNode d4{ ts_node_named_child(root, 4U) };
    const TSNode fd4{ rogue::findFunctionDeclarator(ts_node_child_by_field_name(d4, "declarator", 10U)) };
    ASSERT_FALSE(ts_node_is_null(fd4));
    rogue::extractCCppFunctionName(fd4, code, "Scope", outName, outFn, outOwner);
    EXPECT_EQ(outFn, "parenFn");
    EXPECT_EQ(outOwner, "Scope");

    const TSNode d5{ ts_node_named_child(root, 5U) };
    const TSNode decl5{ ts_node_child_by_field_name(d5, "declarator", 10U) };
    EXPECT_TRUE(ts_node_is_null(rogue::findFunctionDeclarator(decl5)));
    const TSNode varName{ rogue::unwrapVariableDeclaratorName(decl5) };
    EXPECT_EQ(rogue::nodeText(varName, code), "plainVar");
}

// =============================================================================
// 3. Language Support, Null Walkers, Buffer & File Extraction
// =============================================================================

TEST(SymbolExtractorTest, NullWalkersAndLanguageHelpersAreSafe)
{
    rogue::FileSymbols fs;
    const TSNode nullNode{};
    rogue::walkCCppNode(nullNode, "", "", fs);
    rogue::walkGoNode(nullNode, "", fs);
    rogue::walkJsNode(nullNode, "", "", fs);
    rogue::walkRustNode(nullNode, "", "", fs);
    rogue::walkJavaNode(nullNode, "", "", fs);
    rogue::walkCSharpNode(nullNode, "", "", fs);
    rogue::walkPythonNode(nullNode, "", "", fs);
    rogue::walkProtoNode(nullNode, "", "", fs);
    rogue::extractPythonInitSelfAttrs(nullNode, "", "Cls", fs);
    EXPECT_EQ(rogue::extractGoReceiverType(nullNode, ""), "");
    EXPECT_TRUE(fs.m_symbols.empty());

    EXPECT_FALSE(rogue::SymbolExtractor::supportsLanguage(rogue::Language::None));
    EXPECT_EQ(rogue::SymbolExtractor::languageFor(rogue::Language::None), nullptr);
    EXPECT_FALSE(rogue::SymbolExtractor::supportsLanguage(static_cast<rogue::Language>(255U)));
    EXPECT_EQ(rogue::SymbolExtractor::languageFor(static_cast<rogue::Language>(255U)), nullptr);

    for (const rogue::Language lang : {
             rogue::Language::C,
             rogue::Language::Cpp,
             rogue::Language::Go,
             rogue::Language::JavaScript,
             rogue::Language::Rust,
             rogue::Language::Java,
             rogue::Language::CSharp,
             rogue::Language::Python,
             rogue::Language::Proto
         })
    {
        EXPECT_TRUE(rogue::SymbolExtractor::supportsLanguage(lang));
        EXPECT_NE(rogue::SymbolExtractor::languageFor(lang), nullptr);
    }
}

TEST(SymbolExtractorTest, ExtractFromSourceBufferAndFileMinMaxInvalidAndValid)
{
    rogue::SymbolExtractor extractor;

    const auto noneRes{ extractor.extractFromSource("int x = 1;", rogue::Language::None, "notes.txt", std::numeric_limits<int64_t>::min()) };
    EXPECT_EQ(noneRes.m_relativePath, "notes.txt");
    EXPECT_EQ(noneRes.m_mtimeNs, std::numeric_limits<int64_t>::min());
    EXPECT_TRUE(noneRes.m_symbols.empty());

    const auto emptySrc{ extractor.extractFromSource("", rogue::Language::Cpp, "empty.cpp", std::numeric_limits<int64_t>::max()) };
    EXPECT_EQ(emptySrc.m_mtimeNs, std::numeric_limits<int64_t>::max());
    EXPECT_EQ(emptySrc.m_fileSize, 0ULL);
    EXPECT_TRUE(emptySrc.m_symbols.empty());

    rogue::Buffer buf;
    buf.m_filePath = "src\\demo.cpp";
    buf.m_language = rogue::Language::Cpp;
    buf.m_data.insert("int helper() { return 1; }\n");
    buf.m_data.moveCursor(5ULL);
    const auto bufDefaultPath{ extractor.extractFromBuffer(buf, "", 77LL) };
    EXPECT_EQ(bufDefaultPath.m_relativePath, "src/demo.cpp");
    EXPECT_NE(findSym(bufDefaultPath, "helper", rogue::SymbolKind::Function, "", 1), nullptr);

    const auto bufOverridePath{ extractor.extractFromBuffer(buf, "override/path.cpp", 88LL) };
    EXPECT_EQ(bufOverridePath.m_relativePath, "override/path.cpp");
    EXPECT_EQ(bufOverridePath.m_mtimeNs, 88LL);

    ScopedTempDir tmp{ "rogue_symbol_extractor_io_test" };
    rogue::FileSymbols diskOut;
    EXPECT_FALSE(extractor.extractFromFile("", "", diskOut));
    EXPECT_FALSE(extractor.extractFromFile(tmp.m_dir / "missing.cpp", "missing.cpp", diskOut));

    const std::filesystem::path txtPath{ tmp.m_dir / "readme.txt" };
    { std::ofstream ofs{ txtPath }; ofs << "plain text"; }
    EXPECT_FALSE(extractor.extractFromFile(txtPath, "readme.txt", diskOut));

    const std::filesystem::path emptyCppPath{ tmp.m_dir / "empty.cpp" };
    { std::ofstream ofs{ emptyCppPath }; }
    ASSERT_TRUE(extractor.extractFromFile(emptyCppPath, "", diskOut));
    EXPECT_EQ(diskOut.m_fileSize, 0ULL);
    EXPECT_TRUE(diskOut.m_symbols.empty());

    const std::filesystem::path cppPath{ tmp.m_dir / "sample.cpp" };
    { std::ofstream ofs{ cppPath }; ofs << "struct Box { int m_w; };\n"; }
    ASSERT_TRUE(extractor.extractFromFile(cppPath, "sub\\sample.cpp", diskOut));
    EXPECT_EQ(diskOut.m_relativePath, "sub/sample.cpp");
    EXPECT_GT(diskOut.m_fileSize, 0ULL);
    EXPECT_EQ(diskOut.m_language, static_cast<uint8_t>(rogue::Language::Cpp));
    EXPECT_NE(findSym(diskOut, "Box", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(diskOut, "m_w", rogue::SymbolKind::MemberVariable, "Box"), nullptr);
}

// =============================================================================
// 4. Per-Language AST Walkers (All 9 Languages & All Branches)
// =============================================================================

TEST(SymbolExtractorTest, CExtractionAllBranches)
{
    constexpr std::string_view code{
        "#include <stdio.h>\n"
        "#include \"local.h\"\n"
        "typedef struct { int width; char* label; } Rect;\n"
        "typedef struct NamedS { int x; } NamedAlias;\n"
        "typedef enum { MODE_A = 0, MODE_B = 1 } Mode;\n"
        "enum Color { RED = 0, BLUE = 1 };\n"
        "union Data { int i; float f; };\n"
        "int global_var = 5;\n"
        "int proto_fn(int a);\n"
        "static int impl_fn(int a) { return a; }\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::C, "geom.c") };

    EXPECT_TRUE(hasImport(fs, "stdio.h"));
    EXPECT_TRUE(hasImport(fs, "local.h"));
    EXPECT_NE(findSym(fs, "Rect", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "width", rogue::SymbolKind::MemberVariable, "Rect"), nullptr);
    EXPECT_NE(findSym(fs, "label", rogue::SymbolKind::MemberVariable, "Rect"), nullptr);
    EXPECT_NE(findSym(fs, "NamedAlias", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "NamedS", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "x", rogue::SymbolKind::MemberVariable, "NamedS"), nullptr);
    EXPECT_NE(findSym(fs, "Mode", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "MODE_A", rogue::SymbolKind::EnumConstant, "Mode"), nullptr);
    EXPECT_NE(findSym(fs, "Color", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "RED", rogue::SymbolKind::EnumConstant, "Color"), nullptr);
    EXPECT_NE(findSym(fs, "Data", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "i", rogue::SymbolKind::MemberVariable, "Data"), nullptr);
    EXPECT_NE(findSym(fs, "proto_fn", rogue::SymbolKind::Function, "", 0), nullptr);
    EXPECT_NE(findSym(fs, "impl_fn", rogue::SymbolKind::Function, "", 1), nullptr);
}

TEST(SymbolExtractorTest, CppExtractionAllBranchesAndIndexIntegration)
{
    constexpr std::string_view header{
        "#include \"menus/menu_common.h\"\n"
        "namespace rogue {\n"
        "using StrAlias = std::string;\n"
        "class ForwardOnly;\n"
        "class Base { public: int m_id; };\n"
        "template<typename T>\n"
        "class Window : public Base {\n"
        "public:\n"
        "    Buffer* m_buf;\n"
        "    void render(int x);\n"
        "    size_t inlineCount() const { return 1; }\n"
        "};\n"
        "static void helper();\n"
        "}\n"
    };
    constexpr std::string_view source{
        "#include \"window.h\"\n"
        "namespace rogue {\n"
        "void Window::render(int x) { (void)x; }\n"
        "static void helper() {}\n"
        "}\n"
    };

    rogue::SymbolExtractor extractor;
    auto hSyms{ extractor.extractFromSource(header, rogue::Language::Cpp, "window.h") };
    auto sSyms{ extractor.extractFromSource(source, rogue::Language::Cpp, "window.cpp") };

    EXPECT_TRUE(hasImport(hSyms, "menus/menu_common.h"));
    EXPECT_TRUE(hasInheritance(hSyms, "Window", "Base"));
    EXPECT_EQ(findSym(hSyms, "ForwardOnly", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(hSyms, "rogue", rogue::SymbolKind::Namespace), nullptr);
    EXPECT_NE(findSym(hSyms, "StrAlias", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(hSyms, "Window", rogue::SymbolKind::ClassOrStruct), nullptr);

    const auto* bufField{ findSym(hSyms, "m_buf", rogue::SymbolKind::MemberVariable, "Window") };
    ASSERT_NE(bufField, nullptr);
    EXPECT_EQ(bufField->m_returnType, "Buffer*");

    EXPECT_NE(findSym(hSyms, "render", rogue::SymbolKind::MemberFunction, "Window", 0), nullptr);
    EXPECT_NE(findSym(hSyms, "inlineCount", rogue::SymbolKind::MemberFunction, "Window", 1), nullptr);
    EXPECT_NE(findSym(hSyms, "helper", rogue::SymbolKind::Function, "", 0), nullptr);
    EXPECT_NE(findSym(sSyms, "render", rogue::SymbolKind::MemberFunction, "Window", 1), nullptr);
    EXPECT_NE(findSym(sSyms, "helper", rogue::SymbolKind::Function, "", 1), nullptr);

    rogue::RepoSymbolIndex index;
    index.replaceFileSymbols(std::move(hSyms));
    index.replaceFileSymbols(std::move(sSyms));
    ASSERT_TRUE(index.compact());
    EXPECT_EQ(index.getDefinitionsByName("render").size(), 2ULL);
}

TEST(SymbolExtractorTest, GoExtractionAllBranches)
{
    constexpr std::string_view code{
        "package demo\n"
        "import (\n"
        "    \"fmt\"\n"
        "    \"os\"\n"
        ")\n"
        "type Closer interface { Close() error }\n"
        "type ReadCloser interface {\n"
        "    Closer\n"
        "    Read() int\n"
        "}\n"
        "type Base struct { id int }\n"
        "type Box struct {\n"
        "    Base\n"
        "    name string\n"
        "}\n"
        "func (b *Box) Label() string { return b.name }\n"
        "func Helper() {}\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::Go, "box.go") };

    EXPECT_TRUE(hasImport(fs, "fmt"));
    EXPECT_TRUE(hasImport(fs, "os"));
    EXPECT_TRUE(hasInheritance(fs, "ReadCloser", "Closer"));
    EXPECT_TRUE(hasInheritance(fs, "Box", "Base"));
    EXPECT_NE(findSym(fs, "demo", rogue::SymbolKind::Namespace), nullptr);
    EXPECT_NE(findSym(fs, "Read", rogue::SymbolKind::MemberFunction, "ReadCloser", 0), nullptr);
    EXPECT_NE(findSym(fs, "name", rogue::SymbolKind::MemberVariable, "Box"), nullptr);
    EXPECT_NE(findSym(fs, "Label", rogue::SymbolKind::MemberFunction, "Box", 1), nullptr);
    EXPECT_NE(findSym(fs, "Helper", rogue::SymbolKind::Function, "", 1), nullptr);
}

TEST(SymbolExtractorTest, JavaScriptExtractionAllBranches)
{
    constexpr std::string_view code{
        "import { foo } from './util.js';\n"
        "const fs = require('fs');\n"
        "const dyn = require(dynamicPath);\n"
        "class PlainClass {}\n"
        "class Widget extends BaseWidget {\n"
        "    count = 0;\n"
        "    render() { return this.count; }\n"
        "}\n"
        "function standalone() {}\n"
        "const arrowFn = () => 42;\n"
        "const exprFn = function() { return 1; };\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::JavaScript, "app.js") };

    EXPECT_TRUE(hasImport(fs, "./util.js"));
    EXPECT_TRUE(hasImport(fs, "fs"));
    EXPECT_EQ(fs.m_imports.size(), 2ULL);
    EXPECT_TRUE(hasInheritance(fs, "Widget", "BaseWidget"));
    EXPECT_NE(findSym(fs, "PlainClass", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "Widget", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "count", rogue::SymbolKind::MemberVariable, "Widget"), nullptr);
    EXPECT_NE(findSym(fs, "render", rogue::SymbolKind::MemberFunction, "Widget", 1), nullptr);
    EXPECT_NE(findSym(fs, "standalone", rogue::SymbolKind::Function, "", 1), nullptr);
    EXPECT_NE(findSym(fs, "arrowFn", rogue::SymbolKind::Function, "", 1), nullptr);
    EXPECT_NE(findSym(fs, "exprFn", rogue::SymbolKind::Function, "", 1), nullptr);
}

TEST(SymbolExtractorTest, RustExtractionAllBranches)
{
    constexpr std::string_view code{
        "use std::collections::HashMap;\n"
        "mod core {\n"
        "    pub trait BaseTrait {}\n"
        "    pub trait Drawable: BaseTrait { fn draw(&self); }\n"
        "    pub enum Mode { Normal, Insert }\n"
        "    pub struct UnitStruct;\n"
        "    pub struct Pane { width: u32 }\n"
        "    impl Pane { pub fn width(&self) -> u32 { self.width } }\n"
        "    impl Drawable for Pane { fn draw(&self) {} }\n"
        "    pub fn run() -> bool { true }\n"
        "}\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::Rust, "pane.rs") };

    EXPECT_TRUE(hasImport(fs, "std::collections::HashMap"));
    EXPECT_TRUE(hasInheritance(fs, "Drawable", "BaseTrait"));
    EXPECT_TRUE(hasInheritance(fs, "Pane", "Drawable"));
    EXPECT_NE(findSym(fs, "core", rogue::SymbolKind::Namespace), nullptr);
    EXPECT_NE(findSym(fs, "UnitStruct", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "draw", rogue::SymbolKind::MemberFunction, "Drawable", 0), nullptr);
    EXPECT_NE(findSym(fs, "Normal", rogue::SymbolKind::EnumConstant, "Mode"), nullptr);
    EXPECT_NE(findSym(fs, "width", rogue::SymbolKind::MemberVariable, "Pane"), nullptr);
    EXPECT_NE(findSym(fs, "width", rogue::SymbolKind::MemberFunction, "Pane", 1), nullptr);
    EXPECT_NE(findSym(fs, "draw", rogue::SymbolKind::MemberFunction, "Pane", 1), nullptr);
    EXPECT_NE(findSym(fs, "run", rogue::SymbolKind::Function, "", 1), nullptr);
}

TEST(SymbolExtractorTest, JavaExtractionAllBranches)
{
    constexpr std::string_view code{
        "package com.rogue;\n"
        "import java.util.List;\n"
        "public enum State { OPEN, CLOSED }\n"
        "public interface SubIface extends BaseIface { void tick(); }\n"
        "public class Editor extends BaseEditor implements Runnable, SubIface {\n"
        "    private int lines;\n"
        "    public Editor() {}\n"
        "    public void run() {}\n"
        "    public void tick() {}\n"
        "}\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::Java, "Editor.java") };

    EXPECT_TRUE(hasImport(fs, "java.util.List"));
    EXPECT_TRUE(hasInheritance(fs, "SubIface", "BaseIface"));
    EXPECT_TRUE(hasInheritance(fs, "Editor", "BaseEditor"));
    EXPECT_TRUE(hasInheritance(fs, "Editor", "Runnable"));
    EXPECT_TRUE(hasInheritance(fs, "Editor", "SubIface"));
    EXPECT_NE(findSym(fs, "com.rogue", rogue::SymbolKind::Namespace), nullptr);
    EXPECT_NE(findSym(fs, "OPEN", rogue::SymbolKind::EnumConstant, "State"), nullptr);
    EXPECT_NE(findSym(fs, "tick", rogue::SymbolKind::MemberFunction, "SubIface", 0), nullptr);
    EXPECT_NE(findSym(fs, "lines", rogue::SymbolKind::MemberVariable, "Editor"), nullptr);
    EXPECT_NE(findSym(fs, "Editor", rogue::SymbolKind::MemberFunction, "Editor", 1), nullptr);
    EXPECT_NE(findSym(fs, "run", rogue::SymbolKind::MemberFunction, "Editor", 1), nullptr);
}

TEST(SymbolExtractorTest, CSharpExtractionAllBranches)
{
    constexpr std::string_view code{
        "using System;\n"
        "using System.Collections;\n"
        "namespace Rogue.Ui {\n"
        "    public enum Align { Left, Right }\n"
        "    public interface IPanel { void Draw(); }\n"
        "    public class Panel : BasePanel, IPanel {\n"
        "        private int _id;\n"
        "        public string Title { get; set; }\n"
        "        public Panel() {}\n"
        "        public void Draw() {}\n"
        "    }\n"
        "}\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::CSharp, "Panel.cs") };

    EXPECT_TRUE(hasImport(fs, "System"));
    EXPECT_TRUE(hasImport(fs, "System.Collections"));
    EXPECT_TRUE(hasInheritance(fs, "Panel", "BasePanel"));
    EXPECT_TRUE(hasInheritance(fs, "Panel", "IPanel"));
    EXPECT_NE(findSym(fs, "Rogue.Ui", rogue::SymbolKind::Namespace), nullptr);
    EXPECT_NE(findSym(fs, "Left", rogue::SymbolKind::EnumConstant, "Align"), nullptr);
    EXPECT_NE(findSym(fs, "Draw", rogue::SymbolKind::MemberFunction, "IPanel", 0), nullptr);
    EXPECT_NE(findSym(fs, "_id", rogue::SymbolKind::MemberVariable, "Panel"), nullptr);
    EXPECT_NE(findSym(fs, "Title", rogue::SymbolKind::MemberVariable, "Panel"), nullptr);
    EXPECT_NE(findSym(fs, "Panel", rogue::SymbolKind::MemberFunction, "Panel", 1), nullptr);
    EXPECT_NE(findSym(fs, "Draw", rogue::SymbolKind::MemberFunction, "Panel", 1), nullptr);
}

TEST(SymbolExtractorTest, PythonExtractionAllBranches)
{
    constexpr std::string_view code{
        "import os, sys as system_mod\n"
        "from pathlib import Path\n"
        "class Plain:\n"
        "    pass\n"
        "class View(BaseView):\n"
        "    default_zoom: int = 1\n"
        "    def __init__(self):\n"
        "        self.cursor: int = 0\n"
        "        other.ignored = 1\n"
        "        local_val = 2\n"
        "    def redraw(self) -> None:\n"
        "        pass\n"
        "def launch() -> int:\n"
        "    return 0\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::Python, "view.py") };

    EXPECT_TRUE(hasImport(fs, "os"));
    EXPECT_TRUE(hasImport(fs, "sys"));
    EXPECT_TRUE(hasImport(fs, "pathlib"));
    EXPECT_TRUE(hasInheritance(fs, "View", "BaseView"));
    EXPECT_NE(findSym(fs, "Plain", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "View", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "default_zoom", rogue::SymbolKind::MemberVariable, "View"), nullptr);
    EXPECT_NE(findSym(fs, "cursor", rogue::SymbolKind::MemberVariable, "View"), nullptr);
    EXPECT_EQ(findSym(fs, "ignored", rogue::SymbolKind::MemberVariable, "View"), nullptr);
    EXPECT_EQ(findSym(fs, "local_val", rogue::SymbolKind::MemberVariable, "View"), nullptr);
    EXPECT_NE(findSym(fs, "redraw", rogue::SymbolKind::MemberFunction, "View", 1), nullptr);
    EXPECT_NE(findSym(fs, "launch", rogue::SymbolKind::Function, "", 1), nullptr);
}

TEST(SymbolExtractorTest, ProtoExtractionAllBranches)
{
    constexpr std::string_view code{
        "syntax = \"proto3\";\n"
        "package rogue.rpc;\n"
        "import \"common.proto\";\n"
        "enum Status { OK = 0; ERR = 1; }\n"
        "message LookupReq {\n"
        "    string query = 1;\n"
        "    map<string, int32> meta = 2;\n"
        "    oneof filter {\n"
        "        string prefix = 3;\n"
        "    }\n"
        "}\n"
        "message LookupResp { Status status = 1; }\n"
        "service Indexer {\n"
        "    rpc Lookup(LookupReq) returns (LookupResp);\n"
        "}\n"
    };

    rogue::SymbolExtractor extractor;
    const auto fs{ extractor.extractFromSource(code, rogue::Language::Proto, "indexer.proto") };

    EXPECT_TRUE(hasImport(fs, "common.proto"));
    EXPECT_NE(findSym(fs, "rogue.rpc", rogue::SymbolKind::Namespace), nullptr);
    EXPECT_NE(findSym(fs, "Status", rogue::SymbolKind::ClassOrStruct), nullptr);
    EXPECT_NE(findSym(fs, "OK", rogue::SymbolKind::EnumConstant, "Status"), nullptr);
    EXPECT_NE(findSym(fs, "LookupReq", rogue::SymbolKind::ClassOrStruct), nullptr);

    const auto* queryField{ findSym(fs, "query", rogue::SymbolKind::MemberVariable, "LookupReq") };
    ASSERT_NE(queryField, nullptr);
    EXPECT_EQ(queryField->m_returnType, "string");

    const auto* metaField{ findSym(fs, "meta", rogue::SymbolKind::MemberVariable, "LookupReq") };
    ASSERT_NE(metaField, nullptr);
    EXPECT_EQ(metaField->m_returnType, "map<string, int32>");

    const auto* oneofField{ findSym(fs, "prefix", rogue::SymbolKind::MemberVariable, "LookupReq") };
    ASSERT_NE(oneofField, nullptr);
    EXPECT_EQ(oneofField->m_returnType, "string");

    const auto* rpcFn{ findSym(fs, "Lookup", rogue::SymbolKind::MemberFunction, "Indexer", 0) };
    ASSERT_NE(rpcFn, nullptr);
    EXPECT_EQ(rpcFn->m_returnType, "LookupResp");
}
