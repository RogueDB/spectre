#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "ast/ast.h"
#include "highlight/highlight_queries.h"
#include "highlight/highlighter.h"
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

        constexpr std::array<Language, 11ULL> kAllSupportedLanguages{
            Language::C,
            Language::Cpp,
            Language::Go,
            Language::JavaScript,
            Language::TypeScript,
            Language::Rust,
            Language::Java,
            Language::CSharp,
            Language::Python,
            Language::Proto,
            Language::Markdown
        };
    }

    // =========================================================================
    // 1. highlightQuerySourceForLanguage
    // =========================================================================

    TEST(HighlighterTest, HighlightQuerySourceForLanguage)
    {
        // Invalid / unsupported / out-of-range languages return empty view
        EXPECT_TRUE(highlightQuerySourceForLanguage(Language::None).empty());
        EXPECT_TRUE(highlightQuerySourceForLanguage(static_cast<Language>(SyntaxHighlighter::kLanguageSlotCount)).empty());
        EXPECT_TRUE(highlightQuerySourceForLanguage(static_cast<Language>(255U)).empty());

        // Every supported language maps to its exact query constant
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::C), kCHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Cpp), kCppHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Go), kGoHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::JavaScript), kJsHighlightQuery);

        EXPECT_EQ(highlightQuerySourceForLanguage(Language::TypeScript), kTsHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Rust), kRustHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Java), kJavaHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::CSharp), kCSharpHighlightQuery);

        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Python), kPythonHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Proto), kProtoHighlightQuery);
        EXPECT_EQ(highlightQuerySourceForLanguage(Language::Markdown), kMarkdownHighlightQuery);
    }

    // =========================================================================
    // 2. classifyHighlightCaptureTag
    // =========================================================================

    TEST(HighlighterTest, ClassifyHighlightCaptureTag)
    {
        // Empty / unknown / malformed tags fall back cleanly
        const CaptureStyleSpec emptySpec{ classifyHighlightCaptureTag("") };
        const CaptureStyleSpec unknownSpec{ classifyHighlightCaptureTag("nonexistent.capture.tag") };
        const CaptureStyleSpec atPrefixedSpec{ classifyHighlightCaptureTag("@comment") };
        EXPECT_EQ(emptySpec.m_color, unknownSpec.m_color);

        EXPECT_EQ(emptySpec.m_bold, unknownSpec.m_bold);
        EXPECT_EQ(emptySpec.m_italic, unknownSpec.m_italic);
        EXPECT_EQ(atPrefixedSpec.m_color, unknownSpec.m_color);

        // Every capture tag referenced across highlight_queries.h resolves to a non-zero color
        constexpr std::array<std::string_view, 20ULL> kKnownTags{
            "comment",
            "string",
            "string.escape",
            "number",
            "boolean",
            "constant",
            "constant.builtin",
            "preproc",
            "attribute",
            "type",
            "type.builtin",
            "namespace",
            "keyword",
            "keyword.storage",
            "variable.parameter",
            "variable.member",
            "variable.builtin",
            "function",
            "function.method",
            "function.macro"
        };

        for(const std::string_view tag : kKnownTags)
        {
            const CaptureStyleSpec spec{ classifyHighlightCaptureTag(tag) };
            EXPECT_NE(spec.m_color, 0U) << "Tag produced zero color: " << tag;
        }
    }

    // =========================================================================
    // 3. SyntaxHighlighter::getOrCompileQuery
    // =========================================================================

    TEST(HighlighterTest, GetOrCompileQueryAllLanguagesAndCaching)
    {
        SyntaxHighlighter hl{};

        // Invalid / out-of-range languages return nullptr (including repeated attempts)
        EXPECT_EQ(hl.getOrCompileQuery(Language::None), nullptr);
        EXPECT_EQ(hl.getOrCompileQuery(Language::None), nullptr);
        EXPECT_EQ(hl.getOrCompileQuery(static_cast<Language>(SyntaxHighlighter::kLanguageSlotCount)), nullptr);
        EXPECT_EQ(hl.getOrCompileQuery(static_cast<Language>(255U)), nullptr);

        // Every supported language compiles its Tree-sitter query without error and caches the pointer
        for(const Language lang : kAllSupportedLanguages)
        {
            const TSQuery* first{ hl.getOrCompileQuery(lang) };
            ASSERT_NE(first, nullptr) << "Query failed to compile for language enum: " << static_cast<int>(lang);

            const TSQuery* second{ hl.getOrCompileQuery(lang) };
            EXPECT_EQ(first, second);
        }
    }

    // =========================================================================
    // 4. SyntaxHighlighter::computeStyles (Guards, Boundaries & Multi-Language)
    // =========================================================================

    TEST(HighlighterTest, ComputeStylesInvalidAndBoundaryInputs)
    {
        SyntaxHighlighter hl{};
        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        // Null tree -> empty style layer
        const SyntaxStyleLayer nullTreeRes{ hl.computeStyles(Language::Cpp, nullptr, 100ULL) };
        EXPECT_TRUE(nullTreeRes.m_foregroundOffset.empty());
        EXPECT_TRUE(nullTreeRes.m_foreground.empty());
        EXPECT_TRUE(nullTreeRes.m_bold.empty());

        EXPECT_TRUE(nullTreeRes.m_italic.empty());

        const std::string src{ "int main() { return 42; }\n" };
        const TSTreePtr tree{ parseSourceOnce(parser.get(), Language::Cpp, src) };
        ASSERT_NE(tree, nullptr);

        // Zero sourceByteLength -> empty style layer
        const SyntaxStyleLayer zeroLenRes{ hl.computeStyles(Language::Cpp, tree.get(), 0ULL) };
        EXPECT_TRUE(zeroLenRes.m_foregroundOffset.empty());
        EXPECT_TRUE(zeroLenRes.m_foreground.empty());

        // Unsupported / out-of-range language -> empty style layer
        const SyntaxStyleLayer noneLangRes{ hl.computeStyles(Language::None, tree.get(), src.size()) };
        EXPECT_TRUE(noneLangRes.m_foregroundOffset.empty());
        const SyntaxStyleLayer oobLangRes{ hl.computeStyles(static_cast<Language>(255U), tree.get(), src.size()) };
        EXPECT_TRUE(oobLangRes.m_foregroundOffset.empty());

        // Truncated sourceByteLength clamps safely without out-of-bounds offsets
        const size_t truncatedLen{ 5ULL };
        const SyntaxStyleLayer truncRes{ hl.computeStyles(Language::Cpp, tree.get(), truncatedLen) };
        EXPECT_EQ(truncRes.m_foregroundOffset.size(), truncRes.m_foreground.size());
        for(const uint32_t off : truncRes.m_foregroundOffset)
        {
            EXPECT_LT(off, truncatedLen);
        }
    }

    TEST(HighlighterTest, ComputeStylesProducesValidRleRunsAcrossLanguages)
    {
        SyntaxHighlighter hl{};
        TestParser parser{};
        ASSERT_NE(parser.get(), nullptr);

        struct Sample
        {
            Language m_lang;
            std::string_view m_code;
        };

        constexpr std::array<Sample, 4ULL> kSamples{{
            { Language::Cpp, "// comment\n#include <vector>\nint add(int a, int b) { return a + b; }\n" },
            { Language::Python, "# note\ndef greet(name: str) -> bool:\n    return True\n" },
            { Language::Go, "package main\nfunc sum(a int, b int) int { return a + b }\n" },
            { Language::Markdown, "# Heading\n\n- [x] done\n```cpp\nint x = 1;\n```\n" }
        }};

        for(const Sample& sample : kSamples)
        {
            const TSTreePtr tree{ parseSourceOnce(parser.get(), sample.m_lang, sample.m_code) };
            ASSERT_NE(tree, nullptr);

            const SyntaxStyleLayer layer{ hl.computeStyles(sample.m_lang, tree.get(), sample.m_code.size()) };
            EXPECT_EQ(layer.m_foregroundOffset.size(), layer.m_foreground.size());
            EXPECT_FALSE(layer.m_foregroundOffset.empty());

            // RLE offsets must be strictly increasing and within sourceByteLength
            for(size_t i{ 0ULL }; i < layer.m_foregroundOffset.size(); ++i)
            {
                EXPECT_LT(layer.m_foregroundOffset[i], sample.m_code.size());
                if(i > 0ULL)
                {
                    EXPECT_GT(layer.m_foregroundOffset[i], layer.m_foregroundOffset[i - 1ULL]);
                }
            }
        }
    }
}