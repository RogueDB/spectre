#ifndef AI_GRAPH_RAG_H
#define AI_GRAPH_RAG_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "ai/ai_config.h"
#include "algorithms/metrics.h"

namespace rogue
{
    enum class ContextScope : uint8_t
    {
        None = 0,
        File,
        Class,
        Function
    };

    struct GraphRagViolation
    {
        ViolationKind m_kind{ ViolationKind::DirectedDiamond };
        std::string m_functionName{};
        uint32_t m_line{ 0U };
        std::string m_message{};
    };

    struct GraphRagFunctionMetrics
    {
        std::string m_name{};
        uint32_t m_startLine{ 0U };
        uint32_t m_endLine{ 0U };
        uint32_t m_cyclomaticComplexity{ 0U };
        uint32_t m_maxCallDepth{ 0U };
        bool m_infiniteCallDepth{ false };
        std::vector<std::string> m_callDepthTrace{};
        uint32_t m_duplicateLineCount{ 0U };
    };

    struct GraphRagFileMetrics
    {
        uint32_t m_totalComplexity{ 0U };
        float m_duplicationPercent{ 0.0f };
        std::vector<GraphRagFunctionMetrics> m_functions{};
        std::vector<GraphRagViolation> m_violations{};
    };

    struct GraphRagSymbol
    {
        std::string m_name{};
        std::string m_signature{};
        std::string m_filePath{};
        uint32_t m_line{ 0U };
    };

    struct GraphRagRequest
    {
        std::string_view m_source{};
        std::string_view m_filePath{};
        size_t m_cursorOffset{ 0ULL };
        const TSLanguage* m_tsLanguage{ nullptr };
        AiContextConfig m_contextConfig{};
        const GraphRagFileMetrics* m_fileMetrics{ nullptr };
        const std::vector<GraphRagSymbol>* m_symbols{ nullptr };
        uint32_t m_maxTokens{ 4096U };
    };

    struct GraphRagPacket
    {
        ContextScope m_scope{ ContextScope::None };
        std::string m_scopeName{};
        uint32_t m_cursorLine{ 1U };
        std::string m_astContext{};
        std::string m_calleeContext{};
        std::string m_metricsContext{};
        std::string m_violationsContext{};
        std::string m_promptBlock{};
        uint32_t m_estimatedTokens{ 0U };
        bool m_truncated{ false };
    };

    // --- AST Node Classification Helpers ---
    [[nodiscard]] bool isAstFunctionNodeKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstClassNodeKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstBodyNodeKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstMemberOrTopLevelDeclKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstCallNodeKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isAstScopeWrapperKind(std::string_view kind) noexcept;

    // --- Text & AST Extraction Helpers ---
    [[nodiscard]] uint32_t computeLineNumberAtOffset(std::string_view source, size_t byteOffset) noexcept;
    [[nodiscard]] std::string_view sliceNodeText(std::string_view source, TSNode node) noexcept;
    [[nodiscard]] std::string_view trimContextWhitespace(std::string_view sv) noexcept;
    [[nodiscard]] std::string extractAstNodeName(std::string_view source, TSNode node);
    [[nodiscard]] std::string extractFunctionSignature(std::string_view source, TSNode funcNode);
    [[nodiscard]] std::string extractClassOutline(std::string_view source, TSNode classNode);
    [[nodiscard]] std::string extractFileOutline(std::string_view source, TSNode rootNode);
    [[nodiscard]] std::vector<std::string> extractDirectCalleeNames(std::string_view source, TSNode funcNode);

    // --- Formatting & Budget Helpers ---
    [[nodiscard]] std::string_view formatContextScopeLabel(ContextScope scope) noexcept;
    [[nodiscard]] std::string_view formatViolationKindLabel(ViolationKind kind) noexcept;
    [[nodiscard]] std::string formatCallDepthTrace(
        const std::vector<std::string>& trace,
        uint32_t maxDepth,
        bool infiniteDepth);
    [[nodiscard]] std::string truncateContextToTokenBudget(
        std::string_view text,
        uint32_t maxTokens,
        bool& outTruncated);

    // Converts Spectre static analysis output into GraphRagFileMetrics for a specific file.
    [[nodiscard]] GraphRagFileMetrics buildGraphRagFileMetrics(
        const FileAnalysisResult& fileAnalysis,
        const std::vector<AnalysisViolation>& repoViolations,
        std::string_view rootDir = {});

	// --- Entry Point ---
    [[nodiscard]] GraphRagPacket buildGraphRagContext(const GraphRagRequest& request);
}

#endif // AI_GRAPH_RAG_H