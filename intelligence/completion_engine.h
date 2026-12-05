#ifndef COMPLETION_ENGINE_H
#define COMPLETION_ENGINE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "intelligence/ast_context.h"
#include "intelligence/symbol_index.h"

namespace rogue
{
    inline constexpr int32_t kCompletionTierStride{ 100000 };

    // Higher numeric value = higher priority; multiplied by kCompletionTierStride so tiers never invert.
    enum class CompletionTier : uint32_t
    {
        // Repo-wide fallback (untyped)
        UntypedRepoType = 3U,
        UntypedRepoFunction = 4U,

        // Secondary / inherited typed members & imported untyped symbols
        TypedSecondaryOther = 5U,
        TypedSecondaryMemberFunc = 6U,
        TypedSecondaryMemberVar = 7U,
        TypedInheritedMemberFunc = 8U,
        TypedInheritedMemberVar = 9U,

        UntypedImportedType = 6U,
        UntypedImportedFunction = 7U,

        // Active file untyped declarations & locals
        UntypedFileType = 8U,
        UntypedFileFunction = 9U,
        UntypedLocalOrParam = 10U,

        // Direct typed members & enclosing class untyped members
        TypedDirectOther = 10U,
        TypedDirectMemberFunc = 11U,
        TypedDirectMemberVar = 12U,

        UntypedEnclosingMemberFunc = 11U,
        UntypedEnclosingMemberVar = 12U
    };

    struct CompletionOptions
    {
        size_t m_maxResults{ 64ULL }; // 0 = unlimited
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
    
    [[nodiscard]] bool isCallableCompletionKind(SymbolKind kind) noexcept;
    [[nodiscard]] std::string extractFunctionParameterGhostText(std::string_view detail);

    struct CompletionResult
    {
        CompletionTrigger m_trigger{ CompletionTrigger::Untyped };
        size_t m_replaceStart{ 0ULL };
        size_t m_replaceEnd{ 0ULL };
        std::string m_prefix{};
        std::vector<CompletionItem> m_items{};
    };

    // Scoring, formatting, and import matching helpers
    [[nodiscard]] bool scoreCompletionPrefix(
        std::string_view prefix,
        std::string_view candidateName,
        int32_t& outMatchScore) noexcept;

    [[nodiscard]] int32_t computeCompletionScore(
        CompletionTier tier,
        int32_t matchScore,
        uint32_t inheritanceDepth = 0U) noexcept;

    [[nodiscard]] std::string_view formatCompletionKindBadge(SymbolKind kind) noexcept;

    [[nodiscard]] bool isImportedFilePath(
        std::string_view candidateFilePath,
        const std::vector<std::string>& imports);

    // Tiered completion generation
    [[nodiscard]] CompletionResult generateCompletions(
        const AstContext& context,
        const RepoSymbolIndex* index,
        const CompletionOptions& options = {});

    [[nodiscard]] CompletionResult generateCompletionsForSource(
        std::string_view source,
        Language lang,
        size_t cursorByteOffset,
        const RepoSymbolIndex* index = nullptr,
        std::string_view relativePath = "",
        const CompletionOptions& options = {});

    [[nodiscard]] CompletionResult generateCompletionsForBuffer(
        const Buffer& buffer,
        size_t cursorByteOffset,
        const RepoSymbolIndex* index = nullptr,
        std::string_view relativePath = "",
        const CompletionOptions& options = {});
}

#endif // COMPLETION_ENGINE_H
