#ifndef AI_GRAPH_RAG_H
#define AI_GRAPH_RAG_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ai/ai_config.h"
#include "analysis/metrics.h"
#include "ast/ast.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    enum class ContextScope : uint8_t
    {
        File = 0,
        ClassOrType,
        Function
    };

    struct GraphRagViolation
    {
        ViolationKind m_kind{ ViolationKind::DirectedDiamond };
        uint32_t m_line{ 0U };
        std::string m_functionName{};
        std::string m_message{};
    };

    struct GraphRagFileMetrics
    {
        uint32_t m_totalComplexity{ 0U };
        float m_duplicationPercent{ 0.0f };
        std::vector<FunctionMetrics> m_functions{};
        std::vector<GraphRagViolation> m_violations{};
    };

    struct ResolvedCursorScope
    {
        ContextScope m_scope{ ContextScope::File };
        std::string m_functionName{};
        std::string m_enclosingTypeName{};
        size_t m_fnStartByte{ 0ULL };

        size_t m_fnEndByte{ 0ULL };
        uint32_t m_fnStartLine{ 0U };
        uint32_t m_fnEndLine{ 0U };
        uint32_t m_cursorLine{ 1U };
    };

    struct GraphRagRequest
    {
        std::string_view m_source{};
        std::string_view m_filePath{};
        Language m_language{ Language::None };
        size_t m_cursorOffset{ 0ULL };

        const TSTree* m_tree{ nullptr };
        const FileSymbols* m_liveFileSymbols{ nullptr };
        const RepoSymbolIndex* m_symbolIndex{ nullptr };
        const GraphRagFileMetrics* m_fileMetrics{ nullptr };

        AiContextConfig m_contextConfig{};
        uint32_t m_maxTokens{ 4096U };
    };

    struct GraphRagPacket
    {
        ContextScope m_scope{ ContextScope::File };
        std::string m_scopeName{};
        std::string m_promptBlock{};
        uint32_t m_estimatedTokens{ 0U };

        bool m_truncated{ false };
    };

    // Pure formatting & AST scope resolution leaves (zero anonymous functions)
    [[nodiscard]] std::string_view formatContextScopeLabel(ContextScope scope) noexcept;
    [[nodiscard]] std::string_view formatViolationKindLabel(ViolationKind kind) noexcept;
    [[nodiscard]] uint32_t estimatePromptTokens(std::string_view text) noexcept;

    [[nodiscard]] GraphRagFileMetrics buildGraphRagFileMetrics(
        const FileAnalysisResult& fileResult,
        std::span<const AnalysisViolation> repoViolations,
        std::string_view workspaceRoot = ".");

    [[nodiscard]] ResolvedCursorScope resolveCursorScopeFromTree(
        const TSTree* tree,
        std::string_view source,
        size_t cursorByteOffset);

    [[nodiscard]] const FunctionMetrics* matchExactFunctionMetrics(const ResolvedCursorScope& scope, std::span<const FunctionMetrics> functions) noexcept;

    [[nodiscard]] std::string formatClassDefinitionsOutline(std::string_view className, const FileSymbols& fileSyms);

    [[nodiscard]] std::string formatFileDefinitionsOutline(const FileSymbols& fileSyms);

    [[nodiscard]] std::string formatDirectCalleeSignatures(
        std::span<const std::string> callees,
        const FileSymbols* liveSyms,
        const RepoSymbolIndex* index,
        size_t maxCallees = 8ULL);

    // Primary GraphRAG packet builder (zero reparsing when m_tree is supplied)
    [[nodiscard]] GraphRagPacket buildGraphRagContext(const GraphRagRequest& req);
}

#endif // AI_GRAPH_RAG_H