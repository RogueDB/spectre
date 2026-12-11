#ifndef FORMATTING_FORMATTER_H
#define FORMATTING_FORMATTER_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ast/ast.h"
#include "protocol/types.h"

namespace rogue
{
    struct FormatConfig
    {
        uint32_t m_indentWidth{ 4U };
        bool m_useTabs{ false };
        uint32_t m_maxConsecutiveLines{ 4U };
        uint32_t m_minSplitLineLength{ 120U };
    };

    struct FormatResult
    {
        bool m_changed{ false };
        bool m_skippedDueToSyntaxError{ false };
        std::string m_formattedText{};
        std::vector<size_t> m_mappedCursors{};
    };

    struct FormatTextEdit
    {
        uint32_t m_start{ 0U };
        uint32_t m_end{ 0U };
        std::string m_replacement{};
    };

    struct LogicalOperand
    {
        std::string m_leadingOp{};
        TSNode m_node{};
    };

    // Named predicates, whitespace helpers, & comparator (zero anonymous functions)
    [[nodiscard]] bool allowsNewlineBeforeOpenBrace(Language lang) noexcept;
    [[nodiscard]] bool isFormatLogicalOp(std::string_view op) noexcept;
    [[nodiscard]] bool isFormatBinarySpacingOp(std::string_view op) noexcept;
    [[nodiscard]] bool isFormatBlockKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isFormatArgOrParamListKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isFormatControlStatementKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isFormatConditionalGroupKind(std::string_view kind) noexcept;
    [[nodiscard]] bool compareFormatTextEditLess(const FormatTextEdit& a, const FormatTextEdit& b) noexcept;

    [[nodiscard]] std::string makeIndentUnit(const FormatConfig& cfg);
    [[nodiscard]] std::string lineIndentPrefixAtByte(std::string_view src, uint32_t byteOffset);
    [[nodiscard]] std::string collapseInlineSpaces(std::string_view text);
    [[nodiscard]] size_t projectedLineLengthWithSpan(
        std::string_view src,
        uint32_t spanStart,
        uint32_t spanEnd,
        size_t replacementLen) noexcept;
    [[nodiscard]] bool spanContainsBlankLine(std::string_view src, uint32_t fromByte, uint32_t toByte) noexcept;

    void flattenLogicalOperands(
        std::string_view src,
        TSNode rootExpr,
        std::vector<LogicalOperand>& outOperands);

    // Single iterative TSTreeCursor pass collecting all non-overlapping AST edits
    void collectFormatPassEdits(
        std::string_view src,
        TSNode root,
        Language lang,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& outEdits);

    [[nodiscard]] std::string applyNonOverlappingFormatEdits(
        std::string_view src,
        std::vector<FormatTextEdit>& edits);
    [[nodiscard]] size_t countNonWhitespaceBeforeOffset(std::string_view text, size_t offset) noexcept;
    [[nodiscard]] size_t byteOffsetForNonWhitespaceCount(std::string_view text, size_t targetCount) noexcept;

    // Off-thread worker entry point (reuses worker's TSParser, zero Buffer dependency)
    [[nodiscard]] FormatResult formatSourceText(
        TSParser* parser,
        std::string_view source,
        Language lang,
        std::span<const size_t> cursorOffsets = {},
        const FormatConfig& config = {});
}

#endif // FORMATTING_FORMATTER_H