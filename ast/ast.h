#ifndef AST_AST_H
#define AST_AST_H

#include <tree_sitter/api.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "protocol/types.h"

extern "C"
{
    const TSLanguage* tree_sitter_c();
    const TSLanguage* tree_sitter_cpp();
    const TSLanguage* tree_sitter_go();
    const TSLanguage* tree_sitter_javascript();

    const TSLanguage* tree_sitter_rust();
    const TSLanguage* tree_sitter_java();
    const TSLanguage* tree_sitter_c_sharp();
    const TSLanguage* tree_sitter_python();

    const TSLanguage* tree_sitter_proto();
    const TSLanguage* tree_sitter_typescript();
    const TSLanguage* tree_sitter_markdown();
}

namespace rogue
{
    struct TsHandleDeleter
    {
        void operator()(TSParser* p) const noexcept;
        void operator()(TSTree* t) const noexcept;
        void operator()(TSQuery* q) const noexcept;
        void operator()(TSQueryCursor* c) const noexcept;
    };

    using TSParserPtr      = std::unique_ptr<TSParser, TsHandleDeleter>;
    using TSTreePtr        = std::unique_ptr<TSTree, TsHandleDeleter>;
    using TSQueryPtr       = std::unique_ptr<TSQuery, TsHandleDeleter>;
    using TSQueryCursorPtr = std::unique_ptr<TSQueryCursor, TsHandleDeleter>;

    struct AstInnerSpan
    {
        size_t m_begin{ 0ULL };
        size_t m_end{ 0ULL };
        bool m_linewise{ false };
        bool m_found{ false };
    };

    // Canonical grammar & path utilities (shared by highlight, indexing, and analysis)
    [[nodiscard]] const TSLanguage* resolveTsLanguage(Language lang) noexcept;
    [[nodiscard]] bool isTsLanguageSupported(Language lang) noexcept;
    [[nodiscard]] std::string_view resolveTsLanguageName(Language lang) noexcept;
    [[nodiscard]] std::string normalizeRepoRelativePath(std::string_view rawPath);

    // Pure lexical & TSNode slice helpers
    [[nodiscard]] constexpr bool isAsciiSpaceByte(const char ch) noexcept
    {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
    }

    [[nodiscard]] constexpr bool isAsciiIdentByte(const char ch) noexcept
    {
        const unsigned char u{ static_cast<unsigned char>(ch) };
        return (u >= 'a' && u <= 'z') ||
               (u >= 'A' && u <= 'Z') ||
               (u >= '0' && u <= '9') ||
               u == '_';
    }
    [[nodiscard]] std::string_view trimAsciiView(std::string_view sv) noexcept;

    [[nodiscard]] std::string_view astNodeText(TSNode node, std::string_view source) noexcept;

    [[nodiscard]] bool astNodeHasType(TSNode node, std::string_view expected) noexcept;
    [[nodiscard]] TSNode astFirstNamedChildOfType(TSNode parent, std::string_view expected) noexcept;
    [[nodiscard]] TSPoint computeTsPointAtByte(std::string_view text, size_t targetByte) noexcept;

    // Semantic AST queries on an existing immutable TSTree (zero reparsing)
    [[nodiscard]] bool isAstParenScopeKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstBraceBlockKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstIdentifierKind(std::string_view kind) noexcept;
    [[nodiscard]] TSNode probeNonErrorDescendant(TSNode root, uint32_t bytePos) noexcept;

    [[nodiscard]] TSNode findAstAnchorAtCursor(TSNode root, size_t cursorByteOffset) noexcept;

    [[nodiscard]] size_t findAstMatchingBoundary(const TSTree* tree, size_t byteOffset) noexcept;
    [[nodiscard]] size_t findAstNextSiblingStart(const TSTree* tree, size_t byteOffset) noexcept;
    [[nodiscard]] size_t findAstPrevSiblingStart(const TSTree* tree, size_t byteOffset) noexcept;
    [[nodiscard]] size_t findAstParentStart(const TSTree* tree, size_t byteOffset) noexcept;

    [[nodiscard]] AstInnerSpan findAstInnerSpan(
        const TSTree* tree,
        std::string_view source,
        size_t byteOffset) noexcept;

    [[nodiscard]] std::string probeAstIdentifierAtByte(TSNode root, std::string_view source, size_t byteIdx);
    [[nodiscard]] std::string extractIdentifierAtCursorFromTree(
        const TSTree* tree,
        std::string_view source,
        size_t cursorByteOffset);

    // Per-buffer incremental AST cache owned strictly by the async AST worker
    class AstDocument
    {
    public:
        AstDocument();
        ~AstDocument() = default;

        AstDocument(AstDocument&&) noexcept = default;
        AstDocument& operator=(AstDocument&&) noexcept = default;
        AstDocument(const AstDocument&) = delete;
        AstDocument& operator=(const AstDocument&) = delete;

        bool resetFullSnapshot(Language lang, uint64_t revision, std::string sourceSnapshot);
        bool applyIncrementalEdit(
            Language lang,
            uint64_t revision,
            size_t startByte,
            size_t oldByteLen,
            std::string_view insertedText);

        [[nodiscard]] Language language() const noexcept
        { return m_language; }
        [[nodiscard]] uint64_t revision() const noexcept
        { return m_revision; }

        [[nodiscard]] std::string_view source() const noexcept
        { return m_source; }
        [[nodiscard]] const TSTree* tree() const noexcept
        { return m_tree.get(); }

    private:
        Language m_language{ Language::None };
        uint64_t m_revision{ 0ULL };
        std::string m_source{};

        TSParserPtr m_parser{ nullptr };
        TSTreePtr m_tree{ nullptr };
    };

    // Standalone one-shot parse helper for cold disk files during background indexing
    [[nodiscard]] TSTreePtr parseSourceOnce(TSParser* parser, Language lang, std::string_view source) noexcept;
}

#endif // AST_AST_H