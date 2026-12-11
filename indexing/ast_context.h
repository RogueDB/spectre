#ifndef INDEXING_AST_CONTEXT_H
#define INDEXING_AST_CONTEXT_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "ast/ast.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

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

    struct DirtyFileSnapshot
    {
        std::string m_relativePath{};
        Language m_language{ Language::None };
        const TSTree* m_tree{ nullptr };
        std::string_view m_source{};
    };

    struct SymbolLookupMatch
    {
        IndexedSymbol m_symbol{};
        bool m_fromDirtyBuffer{ false };
    };

    // Named helpers & comparators (zero anonymous functions)
    [[nodiscard]] std::string stripOuterBracesOrParens(std::string_view sv);
    [[nodiscard]] bool isNodeBeforeByteOffset(TSNode node, size_t byteOffset) noexcept;
    [[nodiscard]] std::string decorateCCppDeclaratorType(std::string_view baseType, TSNode decl, std::string_view src);
    void pushLocalBindingIfNew(
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames,
        LocalBinding binding);
    void extractParametersFromAstList(
        TSNode paramList,
        std::string_view src,
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames);
    void extractLocalFromAstStatement(
        TSNode stmt,
        std::string_view src,
        size_t cursorByteOffset,
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames);
    void scanAstErrorNodeForLocals(
        TSNode errNode,
        std::string_view src,
        size_t cursorByteOffset,
        uint32_t depthRemaining,
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames);

    // Trigger, chain, & receiver-type resolution
    [[nodiscard]] std::string extractReceiverExpression(std::string_view source, size_t operatorStart);
    void detectCompletionTrigger(std::string_view source, size_t cursorByteOffset, AstContext& outContext);
    [[nodiscard]] std::vector<ReceiverSegment> splitReceiverChain(std::string_view receiverExpr);
    [[nodiscard]] bool isIgnoredTypeKeyword(std::string_view token) noexcept;
    void appendCandidateType(std::vector<CandidateType>& outCandidates, std::string_view typeName, bool isPrimary);
    void extractCandidateTypeNames(
        std::string_view rawType,
        CompletionTrigger trigger,
        std::vector<CandidateType>& outCandidates);
    [[nodiscard]] std::string findEnclosingTypeName(TSNode anchor, std::string_view source, Language lang);
    void collectEnclosingLocals(
        TSNode anchor,
        std::string_view source,
        Language lang,
        size_t cursorByteOffset,
        std::vector<LocalBinding>& outLocals);
    void resolveReceiverExpressionChain(
        std::string_view receiverExpr,
        CompletionTrigger trigger,
        const AstContext& context,
        const RepoSymbolIndex* index,
        std::vector<CandidateType>& outCandidates,
        uint32_t depthRemaining);

    // Zero-reparse entry point: consumes the worker's already-parsed TSTree!
    [[nodiscard]] AstContext buildAstContextFromTree(
        const TSTree* tree,
        std::string_view source,
        Language lang,
        size_t cursorByteOffset,
        const RepoSymbolIndex* index = nullptr,
        std::string_view relativePath = "");

    // Symbol definition lookup & AsyncMenuRow formatter
    [[nodiscard]] bool compareSymbolLookupMatchLess(const SymbolLookupMatch& a, const SymbolLookupMatch& b) noexcept;
    [[nodiscard]] std::vector<SymbolLookupMatch> lookupSymbolDefinitionsFromSnapshots(
        const RepoSymbolIndex& index,
        std::string_view symbolName,
        std::span<const DirtyFileSnapshot> dirtySnapshots = {});
    [[nodiscard]] std::string formatSymbolLookupLabel(const IndexedSymbol& symbol);
    [[nodiscard]] std::string formatSymbolLookupPreview(const IndexedSymbol& symbol);
}

#endif // INDEXING_AST_CONTEXT_H