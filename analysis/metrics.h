#ifndef ANALYSIS_METRICS_H
#define ANALYSIS_METRICS_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast/ast.h"
#include "protocol/types.h"

namespace rogue
{
    inline constexpr uint32_t kInfiniteCallDepth{ std::numeric_limits<uint32_t>::max() };

    struct AnalysisConfig
    {
        size_t m_cloneWindowTokens{ 40ULL };
        size_t m_minDistinctWindowTokens{ 4ULL };
        bool m_preserveCalleeNames{ true };
        bool m_ignoreImports{ true };
        uint32_t m_complexityWarning{ 15U };
        uint32_t m_shortFuncMinLines{ 3U };
        uint32_t m_shortFuncMaxLines{ 4U };
    };

    enum class ViolationKind : uint8_t
    {
        DirectedDiamond = 0,
        DuplicateCall,
        PureLinearChain,
        ShortFunction
    };

    struct AnalysisViolation
    {
        ViolationKind m_kind{ ViolationKind::DirectedDiamond };
        std::string m_filePath{};
        std::string m_functionName{};
        uint32_t m_line{ 0U };
        std::string m_summary{};
        std::string m_detail{};
    };

    struct CallSite
    {
        std::string m_callee{};
        std::string m_receiverType{};
        uint16_t m_argCount{ 0U };
        bool m_isExternalMemberCall{ false };
    };

    struct FunctionMetrics
    {
        std::string m_name{};
        std::string m_ownerScope{};
        uint32_t m_startLine{ 0U };
        uint32_t m_endLine{ 0U };
        uint16_t m_paramCount{ 0U };
        uint32_t m_cyclomaticComplexity{ 0U };
        uint32_t m_logicalStatements{ 0U };
        uint32_t m_maxCallDepth{ 0U };
        std::vector<std::string> m_callees{};
        std::vector<CallSite> m_callSites{};
        std::vector<std::string> m_callDepthTrace{};

        [[nodiscard]] bool hasInfiniteCallDepth() const noexcept
        {
            return m_maxCallDepth == kInfiniteCallDepth;
        }
    };

    struct AstToken
    {
        uint64_t m_hash{ 0ULL };
        uint32_t m_line{ 0U };
    };

    struct CloneOccurrence
    {
        std::string m_filePath{};
        uint32_t m_startLine{ 0U };
        uint32_t m_endLine{ 0U };
        size_t m_tokenStart{ 0ULL };
        size_t m_tokenCount{ 0ULL };
    };

    struct CloneGroup
    {
        uint64_t m_windowHash{ 0ULL };
        std::vector<CloneOccurrence> m_occurrences{};
    };

    struct MetricSpan
    {
        size_t m_startByte{ 0ULL };
        size_t m_endByte{ 0ULL };
        uint32_t m_line{ 0U };
    };

    struct FileAnalysisResult
    {
        std::string m_filePath{};
        uint32_t m_totalLines{ 0U };
        uint32_t m_codeLines{ 0U };
        uint32_t m_commentLines{ 0U };
        uint32_t m_blankLines{ 0U };
        uint32_t m_styleOnlyLines{ 0U };
        uint32_t m_logicalStatements{ 0U };
        uint32_t m_totalComplexity{ 0U };

        size_t m_totalAstTokens{ 0ULL };
        size_t m_duplicatedAstTokens{ 0ULL };

        std::vector<FunctionMetrics> m_functions{};
        std::vector<AstToken> m_normalizedTokens{};
        std::vector<MetricSpan> m_complexitySpans{};
        std::vector<uint32_t> m_duplicatedLines{};

        [[nodiscard]] double duplicationRatio() const noexcept
        {
            return (m_totalAstTokens == 0ULL)
                ? 0.0
                : (static_cast<double>(m_duplicatedAstTokens) / static_cast<double>(m_totalAstTokens));
        }
    };

    struct RepoAnalysisResult
    {
        std::vector<FileAnalysisResult> m_files{};
        std::vector<CloneGroup> m_cloneGroups{};
        std::vector<AnalysisViolation> m_violations{};
        uint64_t m_totalCodeLines{ 0ULL };
        uint64_t m_totalCommentLines{ 0ULL };
        uint64_t m_totalBlankLines{ 0ULL };
        uint64_t m_totalStyleLines{ 0ULL };
        uint64_t m_totalStatements{ 0ULL };
        uint64_t m_totalComplexity{ 0ULL };
        uint32_t m_maxCallDepth{ 0U };
        size_t m_totalAstTokens{ 0ULL };
        size_t m_duplicatedAstTokens{ 0ULL };

        [[nodiscard]] double duplicationRatio() const noexcept
        {
            return (m_totalAstTokens == 0ULL)
                ? 0.0
                : (static_cast<double>(m_duplicatedAstTokens) / static_cast<double>(m_totalAstTokens));
        }
    };

    struct RepoAnalysisState
    {
        RepoAnalysisResult m_result{};
        AnalysisConfig m_config{};
        std::string m_rootDirectory{};
        std::unordered_map<std::string, size_t> m_fileIndexByPath{};
        uint64_t m_generation{ 0ULL };
        bool m_valid{ false };
        bool m_dirty{ true };

        void clear() noexcept;
        void setResult(std::string rootDirectory, RepoAnalysisResult result);
        [[nodiscard]] const FileAnalysisResult* findFile(std::string_view filePath) const noexcept;
        [[nodiscard]] const FunctionMetrics* findEnclosingFunction(
            std::string_view filePath,
            uint32_t line1Based) const noexcept;
        [[nodiscard]] WindowMetricsSnapshot snapshotForCursor(
            std::string_view filePath,
            uint32_t line1Based) const;
    };

    // Language-agnostic AST classification & hashing leaves (zero anonymous functions)
    [[nodiscard]] std::string normalizeAnalysisPath(std::string_view rawPath, std::string_view rootDir = {});
    [[nodiscard]] std::string formatCallDepth(uint32_t depth);
    [[nodiscard]] uint64_t powRollingCloneBase(size_t exp) noexcept;
    // In v2/analysis/metrics.h:
    [[nodiscard]] inline constexpr uint64_t hashAstTokenFnv1a(
        const std::string_view sv,
        uint64_t seed = 14695981039346656037ULL) noexcept
    {
        for (const char c : sv)
        {
            seed ^= static_cast<uint8_t>(c);
            seed *= 1099511628211ULL;
        }
        return seed;
    }

    [[nodiscard]] bool isMetricCommentKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricImportKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricFunctionKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricTypeScopeKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricBranchKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricPlainElse(TSNode node, std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricStatementKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricCallKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricMemberAccessKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricSelfReceiverNode(TSNode receiver, std::string_view source) noexcept;
    [[nodiscard]] bool isMetricStringKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricNumberKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isMetricBoolOrNullKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isPureStylePunctuation(std::string_view text) noexcept;

    // Language-agnostic AST extraction leaves
    [[nodiscard]] std::string_view unqualifiedSymbolTail(std::string_view name) noexcept;
    [[nodiscard]] std::string_view symbolScopeHead(std::string_view name) noexcept;
    [[nodiscard]] std::string extractLeafTypeIdentifierFromAst(TSNode typeSubtree, std::string_view source);
    [[nodiscard]] std::string_view extractBindingIdentifierFromAst(TSNode bindingNode, std::string_view source) noexcept;
    void recordAstVariableBinding(
        TSNode node,
        std::string_view source,
        std::unordered_map<std::string, std::string>& scopeBindings);
    [[nodiscard]] std::string extractAstFunctionIdentity(
        TSNode fnNode,
        std::string_view source,
        std::string_view enclosingTypeScope,
        std::string& outOwnerScope);
    [[nodiscard]] uint16_t countAstNonCommentChildren(TSNode listNode) noexcept;
    [[nodiscard]] uint16_t extractAstParamCount(TSNode fnNode, std::string_view source) noexcept;
    [[nodiscard]] TSNode extractAstBranchTokenNode(TSNode node, std::string_view kind) noexcept;
    [[nodiscard]] CallSite extractAstCallSite(
        TSNode callNode,
        std::string_view source,
        const std::vector<std::unordered_map<std::string, std::string>>& varTypeStack);

    // Call-graph & clone aggregation leaves
    [[nodiscard]] bool hasNonOverlappingClonePair(const std::vector<CloneOccurrence>& occs) noexcept;
    [[nodiscard]] std::unordered_set<size_t> collectReachableCallees(
        size_t startNode,
        const std::vector<std::vector<size_t>>& adj);
    [[nodiscard]] std::string formatViolationDiamondDiagram(
        std::string_view root,
        std::string_view topBranch,
        std::string_view bottomBranch,
        std::string_view sink);
    bool linkMatchingCallTargets(
        size_t callerId,
        const std::vector<size_t>& candidates,
        const std::vector<const FunctionMetrics*>& fnPtrs,
        uint16_t argCount,
        bool isExternalMember,
        std::vector<std::vector<size_t>>& adj,
        std::vector<std::unordered_map<size_t, size_t>>& callCounts,
        std::vector<size_t>& inDegree);
    void computeRepoCallGraphAndViolations(RepoAnalysisResult& repo, const AnalysisConfig& config);

    // Primary entry points
    [[nodiscard]] FileAnalysisResult analyzeSyntaxTree(
        std::string_view filePath,
        std::string_view source,
        const TSTree* tree,
        const AnalysisConfig& config = {});
    [[nodiscard]] FileAnalysisResult analyzeSourceWithParser(
        TSParser* parser,
        Language lang,
        std::string_view filePath,
        std::string_view source,
        const AnalysisConfig& config = {});
    [[nodiscard]] RepoAnalysisResult aggregateRepoAnalysis(
        std::vector<FileAnalysisResult> fileResults,
        const AnalysisConfig& config = {});
}

#endif // ANALYSIS_METRICS_H