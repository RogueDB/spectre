#ifndef COMPLETION_COMPLETION_ENGINE_H
#define COMPLETION_COMPLETION_ENGINE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ast/ast.h"
#include "indexing/ast_context.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    inline constexpr int32_t kCompletionTierStride{ 100000 };

    enum class CompletionTier : uint32_t
    {
        UntypedRepoType            = 3U,
        UntypedRepoFunction        = 4U,

        TypedSecondaryOther        = 5U,
        TypedSecondaryMemberFunc   = 6U,
        TypedSecondaryMemberVar    = 7U,
        TypedInheritedMemberFunc   = 8U,
        TypedInheritedMemberVar    = 9U,

        UntypedImportedType        = 6U,
        UntypedImportedFunction    = 7U,

        UntypedFileType            = 8U,
        UntypedFileFunction        = 9U,
        UntypedLocalOrParam        = 10U,

        TypedDirectOther           = 10U,
        TypedDirectMemberFunc      = 11U,
        TypedDirectMemberVar       = 12U,

        UntypedEnclosingMemberFunc = 11U,
        UntypedEnclosingMemberVar  = 12U
    };

    struct CompletionOptions
    {
        size_t m_maxResults{ 64ULL };
        bool m_includeRepoFallback{ true };
    };

    struct CompletionItem
    {
        std::string m_label{};
        std::string m_insertText{};
        std::string m_ghostText{};
        std::string m_detail{};
        std::string m_ownerType{};
        std::string m_filePath{};
        SymbolKind m_kind{ SymbolKind::Unknown };
        CompletionTier m_tier{ CompletionTier::UntypedRepoType };
        int32_t m_score{ 0 };
        uint32_t m_inheritanceDepth{ 0U };
        bool m_fromLiveBuffer{ false };
    };

    struct CompletionResult
    {
        CompletionTrigger m_trigger{ CompletionTrigger::Untyped };
        size_t m_replaceStart{ 0ULL };
        size_t m_replaceEnd{ 0ULL };
        std::string m_prefix{};
        std::vector<CompletionItem> m_items{};
    };

    struct RawCompletionCandidate
    {
        std::string m_name{};
        std::string m_ownerType{};
        std::string m_detail{};
        std::string m_filePath{};
        SymbolKind m_kind{ SymbolKind::Unknown };
        CompletionTier m_tier{ CompletionTier::UntypedRepoType };
        uint32_t m_inheritanceDepth{ 0U };
        bool m_fromLiveBuffer{ false };
    };

    // Pure scoring, badge, & hierarchy leaves (zero anonymous functions)
    [[nodiscard]] bool isCallableCompletionKind(SymbolKind kind) noexcept;
    [[nodiscard]] std::string extractFunctionParameterGhostText(std::string_view detail);
    [[nodiscard]] std::string_view formatCompletionKindBadge(SymbolKind kind) noexcept;
    [[nodiscard]] CompletionTier classifyMemberCompletionTier(
        SymbolKind kind,
        bool isTypedTrigger,
        bool isPrimaryType,
        uint32_t inheritanceDepth) noexcept;
    [[nodiscard]] bool scoreCompletionPrefix(
        std::string_view prefix,
        std::string_view candidateName,
        int32_t& outMatchScore) noexcept;
    [[nodiscard]] bool isImportedFilePath(
        std::string_view candidateFilePath,
        const std::vector<std::string>& imports);
    [[nodiscard]] std::vector<std::pair<std::string_view, uint32_t>> collectLiveTypeHierarchy(
        std::string_view rootType,
        const std::vector<InheritanceEdge>& edges);
    [[nodiscard]] bool compareCompletionItemBetter(const CompletionItem& a, const CompletionItem& b) noexcept;

    // Off-thread zero-reparse completion generators
    [[nodiscard]] CompletionResult generateCompletions(
        const AstContext& context,
        const RepoSymbolIndex* index,
        const CompletionOptions& options = {});
    [[nodiscard]] CompletionResult generateCompletionsFromTree(
        const TSTree* tree,
        std::string_view source,
        Language lang,
        size_t cursorByteOffset,
        const RepoSymbolIndex* index = nullptr,
        std::string_view relativePath = {},
        const CompletionOptions& options = {});
}

#endif // COMPLETION_COMPLETION_ENGINE_H