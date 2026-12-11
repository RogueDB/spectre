#ifndef METRICS_H
#define METRICS_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <tree_sitter/api.h>

namespace rogue
{
    inline constexpr uint32_t kInfiniteCallDepth{ std::numeric_limits<uint32_t>::max() };

    [[nodiscard]] std::string normalizeRelativePath(const std::string_view rawPath, const std::string_view rootDir = {});

    struct AnalysisConfig
    {
        size_t m_cloneWindowTokens{ 40ULL };       // Sliding AST token window (~3-5 statements)
        size_t m_minDistinctWindowTokens{ 4ULL };  // Minimum unique token hashes required per window
        bool m_preserveCalleeNames{ true };        // true: match identical call patterns; false: pure structural clones
        bool m_ignoreImports{ true };              // Skip #include / import blocks from clone detection
        uint32_t m_complexityWarning{ 15U };       // Per-function cyclomatic complexity threshold
        uint32_t m_shortFuncMinLines{ 3U };        // Minimum line span for short-function violation
        uint32_t m_shortFuncMaxLines{ 4U };        // Maximum line span for short-function violation
    };

    enum class ViolationKind : uint8_t
    {
        DirectedDiamond = 0, // A -> B -> C and A -> C (blurring access)
        DuplicateCall,       // A -> B -> D & A -> C -> D, or repeated A -> D
        PureLinearChain,     // A -> B -> C (prefer flat A -> B then A -> C)
        ShortFunction        // 3-4 line function (jump cognitive load outweighs deduplication)
    };

    struct AnalysisViolation
    {
        ViolationKind m_kind{ ViolationKind::DirectedDiamond };
        std::string m_filePath{};
        std::string m_functionName{};
        uint32_t m_line{ 0U }; // 1-based
        std::string m_summary{};
        std::string m_detail{};
    };

    struct CallSite
    {
        std::string m_callee{};
        std::string m_receiverType{}; // e.g., "Buffer", "std::vector", or "" if unresolved
        uint16_t m_argCount{ 0U };
        bool m_isExternalMemberCall{ false }; // true for obj.foo() / ptr->foo() where obj != this/self
    };

    struct FunctionMetrics
    {
        std::string m_name{};
        uint32_t m_startLine{ 0U };            // 1-based
        uint32_t m_endLine{ 0U };              // 1-based
        uint16_t m_paramCount{ 0U };
        uint32_t m_cyclomaticComplexity{ 0U }; // Decision points only (no base +1)
        uint32_t m_logicalStatements{ 0U };
        uint32_t m_maxCallDepth{ 0U };         // Absolute max call depth (kInfiniteCallDepth on cycles/self-loops)
        std::vector<std::string> m_callees{};  // Unique direct callees invoked by this function
        std::vector<CallSite> m_callSites{};   // Structured call metadata for call-graph resolution
        std::vector<std::string> m_callDepthTrace{}; // e.g. ["main", "foo", "bar", "app", "result"]

        [[nodiscard]] bool hasInfiniteCallDepth() const noexcept
        {
            return m_maxCallDepth == kInfiniteCallDepth;
        }
    };

    struct AstToken
    {
        uint64_t m_hash{ 0ULL };
        uint32_t m_line{ 0U }; // 1-based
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
        uint32_t m_line{ 0U }; // 1-based
    };

    struct FileAnalysisResult
    {
        std::string m_filePath{};
        uint32_t m_totalLines{ 0U };
        uint32_t m_codeLines{ 0U };            // Lines containing meaningful AST tokens
        uint32_t m_commentLines{ 0U };
        uint32_t m_blankLines{ 0U };
        uint32_t m_styleOnlyLines{ 0U };       // Lines containing only punctuation/braces
        uint32_t m_logicalStatements{ 0U };    // Actionable statements (decls, calls, returns, branches)
        uint32_t m_totalComplexity{ 0U };      // Total decision points in file

        size_t m_totalAstTokens{ 0ULL };
        size_t m_duplicatedAstTokens{ 0ULL };  // Populated at repo level by aggregateRepoAnalysis()

        std::vector<FunctionMetrics> m_functions{};
        std::vector<AstToken> m_normalizedTokens{};

        std::vector<MetricSpan> m_complexitySpans{}; // Exact keyword/operator spans for cyclomatic sources
        std::vector<uint32_t> m_duplicatedLines{};   // Sorted unique 1-based lines containing duplicated tokens

        [[nodiscard]] double duplicationRatio() const noexcept
        {
            return (m_totalAstTokens == 0ULL)
                ? 0.0
                : static_cast<double>(m_duplicatedAstTokens) / static_cast<double>(m_totalAstTokens);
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
        uint32_t m_maxCallDepth{ 0U };         // Max call depth across repo (kInfiniteCallDepth if any cycle)
        size_t m_totalAstTokens{ 0ULL };
        size_t m_duplicatedAstTokens{ 0ULL };

        [[nodiscard]] double duplicationRatio() const noexcept
        {
            return (m_totalAstTokens == 0ULL)
                ? 0.0
                : static_cast<double>(m_duplicatedAstTokens) / static_cast<double>(m_totalAstTokens);
        }
    };

    [[nodiscard]] std::string formatCallDepth(uint32_t depth);

    // Analyze an already-parsed Tree-Sitter tree (fast path for open Buffers)
    [[nodiscard]] FileAnalysisResult analyzeSyntaxTree(
        std::string_view filePath,
        std::string_view source,
        const TSTree* tree,
        const AnalysisConfig& config = {});

    // Parse & analyze raw source with a supplied TSLanguage*
    [[nodiscard]] FileAnalysisResult analyzeSource(
        std::string_view filePath,
        std::string_view source,
        const TSLanguage* language,
        const AnalysisConfig& config = {});

    // Aggregate per-file results, detect repo-wide structural clones, compute call depths, and detect violations
    [[nodiscard]] RepoAnalysisResult aggregateRepoAnalysis(
        std::vector<FileAnalysisResult> fileResults,
        const AnalysisConfig& config = {});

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
    };
}

#endif // METRICS_H
