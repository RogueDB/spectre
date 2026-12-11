#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "ast/ast.h"
#include "indexing/symbol_extractor.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        class ScopedTsParser
        {
        public:
            ScopedTsParser() noexcept
                : m_parser{ ts_parser_new() }
            {
            }

            ~ScopedTsParser() noexcept
            {
                if(m_parser != nullptr)
                {
                    ts_parser_delete(m_parser);
                }
            }

            ScopedTsParser(const ScopedTsParser&) = delete;
            ScopedTsParser& operator=(const ScopedTsParser&) = delete;

            [[nodiscard]] TSParser* get() const noexcept
            {
                return m_parser;
            }

        private:
            TSParser* m_parser{ nullptr };
        };

        class TempTestDir
        {
        public:
            TempTestDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_symbol_extractor_tests" };
                std::filesystem::create_directories(base);
                m_dir = base / "case_dir";
                std::filesystem::create_directories(m_dir);
            }

            ~TempTestDir()
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_dir, ec);
            }

            [[nodiscard]] const std::filesystem::path& path() const noexcept
            {
                return m_dir;
            }

            [[nodiscard]] std::filesystem::path writeFile(const std::string_view relName, const std::string_view content) const
            {
                const std::filesystem::path full{ m_dir / relName };
                if(full.has_parent_path())
                {
                    std::filesystem::create_directories(full.parent_path());
                }

                std::ofstream out{ full, std::ios::binary };
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
                return full;
            }

        private:
            std::filesystem::path m_dir{};
        };

        TSNode findFirstOfType(const TSNode root, const std::string_view typeName) noexcept
        {
            if(ts_node_is_null(root)) return TSNode{};

            if(std::string_view{ ts_node_type(root) } == typeName) return root;

            const uint32_t count{ ts_node_child_count(root) };
            for(uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode found{ findFirstOfType(ts_node_child(root, i), typeName) };
                if(!ts_node_is_null(found)) return found;
            }
            return TSNode{};
        }
    }

    // =========================================================================
    // 1. Constants & String / Signature / Type Helpers
    // =========================================================================

    TEST(SymbolExtractorTest, ConstantsAndDelimiters)
    {
        EXPECT_GT(kMaxSignatureLength, 0ULL);
        EXPECT_GT(kSymbolExtractorVersion, 0U);

        // Min / empty / whitespace
        EXPECT_EQ(stripQuoteOrAngleDelimiters(""), "");
        EXPECT_EQ(stripQuoteOrAngleDelimiters(" "), "");
        EXPECT_EQ(stripQuoteOrAngleDelimiters("\"\""), "");
        EXPECT_EQ(stripQuoteOrAngleDelimiters("<>"), "");

        // Paired quotes & angle brackets
        EXPECT_EQ(stripQuoteOrAngleDelimiters("\"path/to/file.h\""), "path/to/file.h");
        EXPECT_EQ(stripQuoteOrAngleDelimiters("<vector>"), "vector");
        EXPECT_EQ(stripQuoteOrAngleDelimiters(" \" foo.h \" "), " foo.h ");

        // Mismatched or non-delimited tokens stay as-is
        EXPECT_EQ(stripQuoteOrAngleDelimiters("\"mismatched>"), "\"mismatched>");
        EXPECT_EQ(stripQuoteOrAngleDelimiters("plain_ident"), "plain_ident");
    }

    TEST(SymbolExtractorTest, CompactAstSignatureAndShortTypeName)
    {
        // Null node & empty source
        EXPECT_EQ(compactAstSignature(TSNode{}, ""), "");
        EXPECT_EQ(extractShortTypeName(""), "");
        EXPECT_EQ(extractShortTypeName(" "), "");

        // Qualified / pointer / reference / template type names
        EXPECT_EQ(extractShortTypeName("rogue::indexing::SymbolIndex"), "SymbolIndex");
        EXPECT_EQ(extractShortTypeName("const std::string&"), "string");
        EXPECT_EQ(extractShortTypeName("Widget*"), "Widget");
        EXPECT_EQ(extractShortTypeName("std::vector<Item>"), "vector");

        // Compact signature on real AST node and max-length truncation
        ScopedTsParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        const std::string longParams(kMaxSignatureLength + 80ULL, 'x');
        const std::string src{ "int compute(" + longParams + ") { return 1; }\n" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };
        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree.get()) };
        const TSNode fnDef{ findFirstOfType(root, "function_definition") };
        ASSERT_FALSE(ts_node_is_null(fnDef));

        const std::string compact{ compactAstSignature(fnDef, src) };
        EXPECT_FALSE(compact.empty());
        EXPECT_LE(compact.size(), kMaxSignatureLength + 8ULL);
    }

    TEST(SymbolExtractorTest, ExtractTsTypeAnnotation)
    {
        // Null node returns empty string
        EXPECT_EQ(extractTsTypeAnnotation(TSNode{}, ""), "");

        ScopedTsParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        const std::string tsSrc{ "function greet(name: string, count?: number): boolean { return true; }\n" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::TypeScript, tsSrc) };
        ASSERT_NE(tree, nullptr);

        const TSNode root{ ts_tree_root_node(tree.get()) };
        const TSNode typeAnn{ findFirstOfType(root, "type_annotation") };
        if(!ts_node_is_null(typeAnn))
        {
            const std::string extracted{ extractTsTypeAnnotation(typeAnn, tsSrc) };
            EXPECT_FALSE(extracted.empty());
        }
    }

    // =========================================================================
    // 2. Symbol, Import & Inheritance Collectors
    // =========================================================================

    TEST(SymbolExtractorTest, PushSymbolImportAndInheritance)
    {
        FileSymbols out{};
        EXPECT_TRUE(out.m_symbols.empty());
        EXPECT_TRUE(out.m_imports.empty());
        EXPECT_TRUE(out.m_inheritance.empty());

        // Empty symbol name is skipped
        pushExtractedSymbol(out, TSNode{}, TSNode{}, "", "", SymbolKind::Function, "", "", false);
        EXPECT_TRUE(out.m_symbols.empty());

        // Valid symbol with null nodes (line/col default to 0, signature empty)
        pushExtractedSymbol(out, TSNode{}, TSNode{}, "", "doWork", SymbolKind::MemberFunction, "Worker", "bool", true);
        ASSERT_EQ(out.m_symbols.size(), 1ULL);

        EXPECT_EQ(out.m_symbols[0].m_name, "doWork");
        EXPECT_EQ(out.m_symbols[0].m_ownerType, "Worker");
        EXPECT_EQ(out.m_symbols[0].m_returnType, "bool");
        EXPECT_TRUE(out.m_symbols[0].m_isImplementation);

        // Imports: empty skipped, duplicate or distinct recorded
        pushExtractedImport(out, "");
        pushExtractedImport(out, "vector");
        EXPECT_EQ(out.m_imports.size(), 1ULL);

        // Inheritance: empty derived or base skipped, valid recorded
        pushExtractedInheritance(out, "", "Base");
        pushExtractedInheritance(out, "Derived", "");
        pushExtractedInheritance(out, "Derived", "Base");
        ASSERT_EQ(out.m_inheritance.size(), 1ULL);

        EXPECT_EQ(out.m_inheritance[0].m_derivedType, "Derived");
        EXPECT_EQ(out.m_inheritance[0].m_baseType, "Base");

        // appendTypeListInheritance with null node is a safe no-op
        appendTypeListInheritance(out, "Derived", TSNode{}, "");
        EXPECT_EQ(out.m_inheritance.size(), 1ULL);
    }

    // =========================================================================
    // 3. Declarator Helpers & Language AST Walkers
    // =========================================================================

    TEST(SymbolExtractorTest, DeclaratorHelpersAndWalkersOnNullNodes)
    {
        // Null-node safety across declarator & walker entry points
        EXPECT_TRUE(ts_node_is_null(findFunctionDeclarator(TSNode{})));
        EXPECT_TRUE(ts_node_is_null(unwrapVariableDeclaratorName(TSNode{})));
        EXPECT_EQ(extractCCppReturnType(TSNode{}, ""), "");
        EXPECT_EQ(extractGoReceiverType(TSNode{}, ""), "");

        TSNode outName{};
        std::string outFn{};
        std::string outOwner{};
        extractCCppFunctionName(TSNode{}, "", "", outName, outFn, outOwner);

        EXPECT_TRUE(ts_node_is_null(outName));
        EXPECT_TRUE(outFn.empty());
        EXPECT_TRUE(outOwner.empty());

        FileSymbols syms{};
        extractCCppCallableSymbol(TSNode{}, TSNode{}, "", "", SymbolKind::Function, false, syms);
        extractPythonInitSelfAttrs(TSNode{}, "", "Cls", syms);
        walkCCppNode(TSNode{}, "", "", syms);

        walkGoNode(TSNode{}, "", syms);
        walkJsTsNode(TSNode{}, "", "", false, syms);
        walkJsTsNode(TSNode{}, "", "", true, syms);
        walkRustNode(TSNode{}, "", "", syms);

        walkJavaNode(TSNode{}, "", "", syms);
        walkCSharpNode(TSNode{}, "", "", syms);
        walkPythonNode(TSNode{}, "", "", syms);
        walkProtoNode(TSNode{}, "", "", syms);

        walkMarkdownNode(TSNode{}, "", "", syms);
        EXPECT_TRUE(syms.m_symbols.empty());
    }

    TEST(SymbolExtractorTest, ExtractSymbolsAcrossLanguages)
    {
        ScopedTsParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        // Null tree / empty source / Language::None
        {
            const FileSymbols emptyRes{ extractSymbolsFromTree(nullptr, "int x = 1;", Language::Cpp, "a.cpp") };
            EXPECT_TRUE(emptyRes.m_symbols.empty());
        }

        {
            const FileSymbols noLangRes{ extractSymbolsFromTree(nullptr, "", Language::None, "") };
            EXPECT_TRUE(noLangRes.m_symbols.empty());
        }

        // C++: class, inheritance, method, free function
        {
            const std::string cppSrc{
                "#include <string>\n"
                "struct Base { virtual void run() = 0; };\n"
                "struct Derived : public Base {\n"
                "    void run() override {}\n"
                "};\n"
                "int helper(int a) { return a + 1; }\n"
            };
            const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, cppSrc) };

            ASSERT_NE(tree, nullptr);
            const FileSymbols res{ extractSymbolsFromTree(tree.get(), cppSrc, Language::Cpp, "mod.cpp", 12345LL) };
            EXPECT_EQ(res.m_relativePath, "mod.cpp");
            EXPECT_EQ(res.m_mtimeNs, 12345LL);

            EXPECT_FALSE(res.m_symbols.empty());
        }

        // Go: struct & receiver method
        {
            const std::string goSrc{
                "package main\n"
                "type Counter struct { val int }\n"
                "func (c *Counter) inc() int { c.val++; return c.val }\n"
            };
            const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Go, goSrc) };

            ASSERT_NE(tree, nullptr);
            const FileSymbols res{ extractSymbolsFromTree(tree.get(), goSrc, Language::Go, "main.go") };
            EXPECT_FALSE(res.m_symbols.empty());
        }

        // Rust: struct, impl, fn
        {
            const std::string rsSrc{
                "pub struct Item { pub id: u32 }\n"
                "impl Item { pub fn new(id: u32) -> Self { Self { id } } }\n"
            };

            const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Rust, rsSrc) };
            ASSERT_NE(tree, nullptr);
            const FileSymbols res{ extractSymbolsFromTree(tree.get(), rsSrc, Language::Rust, "lib.rs") };
            EXPECT_FALSE(res.m_symbols.empty());
        }

        // Python: class & __init__ self attributes
        {
            const std::string pySrc{
                "class Session:\n"
                "    def __init__(self, token):\n"
                "        self.token = token\n"
            };
            const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Python, pySrc) };

            ASSERT_NE(tree, nullptr);
            const FileSymbols res{ extractSymbolsFromTree(tree.get(), pySrc, Language::Python, "session.py") };
            EXPECT_FALSE(res.m_symbols.empty());
        }
    }

    // =========================================================================
    // 4. Disk Extraction: extractSymbolsFromDiskFile
    // =========================================================================

    TEST(SymbolExtractorTest, ExtractSymbolsFromDiskFile)
    {
        ScopedTsParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        FileSymbols out{};
        // Null parser or nonexistent file returns false
        EXPECT_FALSE(extractSymbolsFromDiskFile(
            nullptr,
            "/nonexistent/path/file.cpp",
            "file.cpp",
            Language::Cpp,
            out));

        TempTestDir tmp{};
        EXPECT_FALSE(extractSymbolsFromDiskFile(
            parser.get(),
            tmp.path() / "missing.cpp",
            "missing.cpp",
            Language::Cpp,
            out));

        // Valid file on disk succeeds and populates symbols
        const std::filesystem::path validFile{
            tmp.writeFile("sample.cpp", "int add(int x, int y) { return x + y; }\n")
        };
        EXPECT_TRUE(extractSymbolsFromDiskFile(parser.get(), validFile, "sample.cpp", Language::Cpp, out));

        EXPECT_FALSE(out.m_symbols.empty());
    }
}