#ifndef DOCUMENT_FORMATTER_H
#define DOCUMENT_FORMATTER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <tree_sitter/api.h>

#include "document/buffer.h"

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
        std::string m_leadingOp{}; // empty for first operand; "&&" or "||" for subsequent
        TSNode m_node{};
    };

    // --- Classification & String Helpers ---
    [[nodiscard]] bool supportsAllmanBraces(Language lang) noexcept;
    [[nodiscard]] bool isFormatterWhitespace(char ch) noexcept;
    [[nodiscard]] bool isFormatterHorizSpace(char ch) noexcept;
    [[nodiscard]] std::string_view extractNodeText(std::string_view src, TSNode node) noexcept;
    [[nodiscard]] std::string makeIndent(uint32_t level, const FormatConfig& cfg);
    [[nodiscard]] std::string lineIndentAtByte(std::string_view src, uint32_t byteOffset);
    [[nodiscard]] std::string oneMoreIndent(const std::string& baseIndent, const FormatConfig& cfg);
    [[nodiscard]] std::string collapseInlineWhitespace(std::string_view text);
    [[nodiscard]] std::string_view trimFormatterWhitespace(std::string_view text) noexcept;
    [[nodiscard]] size_t singleLineLengthAtSpan(
        std::string_view src,
        uint32_t spanStart,
        uint32_t spanEnd,
        std::string_view singleLineReplacement) noexcept;

    // --- AST Node Predicates ---
    [[nodiscard]] bool isLogicalOp(std::string_view op) noexcept;
    [[nodiscard]] bool isMathOrComparisonOp(std::string_view op) noexcept;
    [[nodiscard]] bool isConditionalKeyword(std::string_view kind) noexcept;
    [[nodiscard]] bool isConditionalStatementKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isBlockKind(std::string_view kind) noexcept;
    [[nodiscard]] bool isArgOrParamListKind(std::string_view kind) noexcept;

    // --- AST Edit Collectors ---
    void collectLogicalOperands(
        std::string_view src,
        TSNode node,
        std::vector<LogicalOperand>& out,
        const std::string& leadingOp);

    void collectMathSpacingEdits(
        std::string_view src,
        TSNode node,
        std::vector<FormatTextEdit>& edits);

    void collectArgListEdits(
        std::string_view src,
        TSNode node,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& edits);

    void collectConditionalEdits(
        std::string_view src,
        TSNode node,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& edits);

    void collectStructuralEdits(
        std::string_view src,
        TSNode node,
        Language lang,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& edits);

    // --- Edit Application & Cursor Remapping ---
    [[nodiscard]] std::string applyNonOverlappingEdits(
        std::string_view src,
        std::vector<FormatTextEdit>& edits);

    [[nodiscard]] size_t countNonWhitespaceBefore(std::string_view text, size_t offset) noexcept;
    [[nodiscard]] size_t offsetForNonWhitespaceCount(std::string_view text, size_t targetCount) noexcept;

    // --- Entry Points ---
    [[nodiscard]] FormatResult formatSource(
        std::string_view source,
        Language lang,
        const TSLanguage* tsLanguage,
        const std::vector<size_t>& cursorOffsets = {},
        const FormatConfig& config = {});

    [[nodiscard]] FormatResult formatBuffer(
        const Buffer& buffer,
        const TSLanguage* tsLanguage,
        const std::vector<size_t>& cursorOffsets = {},
        const FormatConfig& config = {});
}

#endif // DOCUMENT_FORMATTER_H