#ifndef AST_CONTEXT_H
#define AST_CONTEXT_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "document/tree_sitter_wrapper.h"
#include "intelligence/symbol_index.h"

namespace rogue
{
    enum class CompletionTrigger : uint8_t
    {
        Untyped = 0,
        MemberDot = 1,
        MemberArrow = 2,
        ScopeResolution = 3
    };

    struct LocalBinding
    {
        std::string m_name{};
        std::string m_rawType{};
        std::string m_initializerExpr{};
        SymbolKind m_kind{ SymbolKind::LocalVariable };
        uint32_t m_lineNumber{ 0U };
    };

    struct CandidateType
    {
        std::string m_typeName{};
        bool m_isPrimary{ true };
    };

    struct ReceiverSegment
    {
        std::string m_name{};
        bool m_isCall{ false };
        CompletionTrigger m_opBefore{ CompletionTrigger::Untyped };
    };

    struct AstContext
    {
        CompletionTrigger m_trigger{ CompletionTrigger::Untyped };
        size_t m_replaceStart{ 0ULL };
        size_t m_replaceEnd{ 0ULL };
        std::string m_prefix{};
        std::string m_receiverExpr{};
        std::string m_enclosingType{};
        std::vector<LocalBinding> m_locals{};
        FileSymbols m_fileSymbols{};
        std::vector<CandidateType> m_candidateTypes{};
    };

    // Lexical trigger, prefix, and receiver helpers (immune to Tree-sitter ERROR nodes)
    [[nodiscard]] std::string extractReceiverExpression(
        std::string_view source,
        size_t operatorStart);
    void detectCompletionTrigger(
        std::string_view source,
        size_t cursorByteOffset,
        AstContext& outContext);
    [[nodiscard]] std::vector<ReceiverSegment> splitReceiverChain(
        std::string_view receiverExpr);

    // Candidate type parsing helpers
    [[nodiscard]] bool isIgnoredTypeKeyword(std::string_view token) noexcept;
    void appendCandidateType(
        std::vector<CandidateType>& outCandidates,
        std::string_view typeName,
        bool isPrimary);
    void extractCandidateTypeNames(
        std::string_view rawType,
        CompletionTrigger trigger,
        std::vector<CandidateType>& outCandidates);

    // Error-tolerant Tree-sitter scope walk helpers
    [[nodiscard]] TSNode findAnchorNodeAtCursor(
        TSNode root,
        size_t cursorByteOffset) noexcept;
    [[nodiscard]] std::string findEnclosingTypeName(
        TSNode anchor,
        std::string_view source,
        Language lang);
    void collectEnclosingLocals(
        TSNode anchor,
        std::string_view source,
        Language lang,
        size_t cursorByteOffset,
        std::vector<LocalBinding>& outLocals);

    // Receiver candidate type resolution
    void resolveReceiverCandidateTypes(
        const AstContext& context,
        const RepoSymbolIndex* index,
        std::vector<CandidateType>& outCandidates,
        uint32_t maxDepth = 4U);

    // Top-level entry points
    [[nodiscard]] AstContext extractAstContext(
        std::string_view source,
        Language lang,
        size_t cursorByteOffset,
        const RepoSymbolIndex* index = nullptr,
        std::string_view relativePath = "");
    [[nodiscard]] AstContext extractAstContextFromBuffer(
        const Buffer& buffer,
        size_t cursorByteOffset,
        const RepoSymbolIndex* index = nullptr,
        std::string_view relativePath = "");
}

#endif // AST_CONTEXT_H
