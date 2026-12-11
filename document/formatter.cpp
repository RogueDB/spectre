#include "document/formatter.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rogue
{
    bool supportsAllmanBraces(const Language lang) noexcept
    {
        return lang != Language::Go &&
               lang != Language::Python &&
               lang != Language::Markdown &&
               lang != Language::None;
    }

    bool isFormatterWhitespace(const char ch) noexcept
    {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
    }

    bool isFormatterHorizSpace(const char ch) noexcept
    {
        return ch == ' ' || ch == '\t';
    }

    std::string_view extractNodeText(const std::string_view src, const TSNode node) noexcept
    {
        const uint32_t start{ ts_node_start_byte(node) };
        const uint32_t end{ ts_node_end_byte(node) };
        if(start >= src.size() || end <= start) return {};

        return src.substr(start, std::min<size_t>(end, src.size()) - start);
    }

    std::string makeIndent(const uint32_t level, const FormatConfig& cfg)
    {
        if(cfg.m_useTabs) return std::string(level, '\t');

        return std::string(static_cast<size_t>(level) * cfg.m_indentWidth, ' ');
    }

    std::string lineIndentAtByte(const std::string_view src, const uint32_t byteOffset)
    {
        size_t lineStart{ std::min<size_t>(byteOffset, src.size()) };
        while(lineStart > 0ULL && src[lineStart - 1ULL] != '\n') --lineStart;

        size_t end{ lineStart };
        while(end < src.size() && isFormatterHorizSpace(src[end])) ++end;
        return std::string{ src.substr(lineStart, end - lineStart) };
    }

    std::string oneMoreIndent(const std::string& baseIndent, const FormatConfig& cfg)
    {
        return baseIndent + makeIndent(1U, cfg);
    }

    std::string collapseInlineWhitespace(const std::string_view text)
    {
        std::string out{};
        out.reserve(text.size());
        bool inSpace{ false };
        for (const char ch : text)
        {
            if(isFormatterWhitespace(ch))
            {
                if(!out.empty() && !inSpace)
                {
                    out.push_back(' ');
                    inSpace = true;
                }
            }
            else
            {
                out.push_back(ch);
                inSpace = false;
            }
        }
        if(!out.empty() && out.back() == ' ') out.pop_back();

        return out;
    }

    std::string_view trimFormatterWhitespace(std::string_view text) noexcept
    {
        while(!text.empty() && isFormatterWhitespace(text.front())) text.remove_prefix(1ULL);
        while(!text.empty() && isFormatterWhitespace(text.back())) text.remove_suffix(1ULL);
        return text;
    }

    size_t singleLineLengthAtSpan(
        const std::string_view src,
        const uint32_t spanStart,
        const uint32_t spanEnd,
        const std::string_view singleLineReplacement) noexcept
    {
        const size_t clampedStart{ std::min<size_t>(spanStart, src.size()) };
        const size_t clampedEnd{ std::min<size_t>(std::max(spanStart, spanEnd), src.size()) };

        size_t lineStart{ clampedStart };
        while(lineStart > 0ULL && src[lineStart - 1ULL] != '\n') --lineStart;

        size_t lineEnd{ clampedEnd };
        while(lineEnd < src.size() && src[lineEnd] != '\n') ++lineEnd;

        const size_t prefixLen{ clampedStart - lineStart };
        const size_t suffixLen{ lineEnd - clampedEnd };
        return prefixLen + singleLineReplacement.size() + suffixLen;
    }

    bool isLogicalOp(const std::string_view op) noexcept
    {
        return op == "&&" || op == "||";
    }

    bool isMathOrComparisonOp(const std::string_view op) noexcept
    {
        return op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
               op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=" ||
               op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>" ||
               op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=";
    }

    bool isConditionalKeyword(const std::string_view kind) noexcept
    {
        return kind == "if" || kind == "while" || kind == "for" || kind == "switch";
    }

    bool isConditionalStatementKind(const std::string_view kind) noexcept
    {
        return kind == "if_statement" || kind == "switch_statement" || kind == "match_expression";
    }

    bool isBlockKind(const std::string_view kind) noexcept
    {
        return kind == "compound_statement" ||
               kind == "block" ||
               kind == "statement_block" ||
               kind == "declaration_list" ||
               kind == "field_declaration_list" ||
               kind == "enumerator_list" ||
               kind == "switch_body";
    }

    bool isArgOrParamListKind(const std::string_view kind) noexcept
    {
        return kind == "argument_list" ||
               kind == "arguments" ||
               kind == "parameter_list" ||
               kind == "formal_parameters" ||
               kind == "parameters";
    }

    namespace
    {
        void collectLogicalOperandsImpl(
            const std::string_view src,
            const TSNode node,
            std::vector<LogicalOperand>& out,
            const std::string& leadingOp,
            const std::string_view enclosingLogicalOp)
        {
            const std::string_view kind{ ts_node_type(node) };
            if(kind == "parenthesized_expression" && ts_node_named_child_count(node) == 1U)
            {
                const TSNode inner{ ts_node_named_child(node, 0U) };
                const std::string_view innerKind{ ts_node_type(inner) };

                // Unwrap double-parentheses like ((a || b))
                if(innerKind == "parenthesized_expression")
                {
                    collectLogicalOperandsImpl(src, inner, out, leadingOp, enclosingLogicalOp);
                    return;
                }

                // Only unwrap a parenthesized logical expression if there is no outer logical operator
                // (e.g. `if((a || b))`) or if the inner logical operator is identical to the outer one
                // (e.g. `a && (b && c)`). Never unwrap `(b || c)` inside `&&` or `(a && b)` inside `||`.
                if(innerKind == "binary_expression")
                {
                    const TSNode opNode{ ts_node_child_by_field_name(inner, "operator", 8U) };
                    const std::string_view innerOp{
                        ts_node_is_null(opNode) ? std::string_view{} : extractNodeText(src, opNode)
                    };

                    if(isLogicalOp(innerOp) && (enclosingLogicalOp.empty() || innerOp == enclosingLogicalOp))
                    {
                        collectLogicalOperandsImpl(src, inner, out, leadingOp, enclosingLogicalOp);
                        return;
                    }
                }

                // Preserve parenthesized_expression intact to protect operator precedence
                out.push_back(LogicalOperand{ leadingOp, node });
                return;
            }

            if(kind == "binary_expression")
            {
                const TSNode opNode{ ts_node_child_by_field_name(node, "operator", 8U) };
                const std::string_view opText{ ts_node_is_null(opNode) ? std::string_view{} : extractNodeText(src, opNode) };
                if(isLogicalOp(opText))
                {
                    const TSNode left{ ts_node_child_by_field_name(node, "left", 4U) };
                    const TSNode right{ ts_node_child_by_field_name(node, "right", 5U) };
                    if(!ts_node_is_null(left) && !ts_node_is_null(right))
                    {
                        collectLogicalOperandsImpl(src, left, out, leadingOp, opText);
                        collectLogicalOperandsImpl(src, right, out, std::string{ opText }, opText);
                        return;
                    }
                }
            }

            out.push_back(LogicalOperand{ leadingOp, node });
        }

        // Checks whether [fromByte, toByte) already contains at least one blank line
        // (two newlines separated only by horizontal whitespace / '\r').
        [[nodiscard]] bool hasBlankLineInSpan(
            const std::string_view src,
            const uint32_t fromByte,
            const uint32_t toByte) noexcept
        {
            const size_t start{ std::min<size_t>(fromByte, src.size()) };
            const size_t end{ std::min<size_t>(std::max(fromByte, toByte), src.size()) };

            bool afterNewline{ false };
            for(size_t i{ start }; i < end; ++i)
            {
                const char ch{ src[i] };
                if(ch == '\n')
                {
                    if(afterNewline) return true;

                    afterNewline = true;
                }
                else if(ch != ' ' && ch != '\t' && ch != '\r')
                {
                    afterNewline = false;
                }
            }
            return false;
        }
    } // namespace

    void collectLogicalOperands(
        const std::string_view src,
        const TSNode node,
        std::vector<LogicalOperand>& out,
        const std::string& leadingOp)
    {
        collectLogicalOperandsImpl(src, node, out, leadingOp, {});
    }

    void collectMathSpacingEdits(const std::string_view src, const TSNode node, std::vector<FormatTextEdit>& edits)
    {
        const std::string_view kind{ ts_node_type(node) };
        if(kind == "binary_expression" || kind == "assignment_expression")
        {
            const TSNode left{ ts_node_child_by_field_name(node, "left", 4U) };
            const TSNode op{ ts_node_child_by_field_name(node, "operator", 8U) };
            const TSNode right{ ts_node_child_by_field_name(node, "right", 5U) };
            if(!ts_node_is_null(left) && !ts_node_is_null(op) && !ts_node_is_null(right))
            {
                const std::string_view opText{ extractNodeText(src, op) };
                if(isMathOrComparisonOp(opText))
                {
                    const uint32_t leftEnd{ ts_node_end_byte(left) };
                    const uint32_t opStart{ ts_node_start_byte(op) };
                    const uint32_t opEnd{ ts_node_end_byte(op) };
                    const uint32_t rightStart{ ts_node_start_byte(right) };

                    if(opStart >= leftEnd && src.substr(leftEnd, opStart - leftEnd).find('\n') == std::string_view::npos)
                    {
                        if(src.substr(leftEnd, opStart - leftEnd) != " ")
                        {
                            edits.push_back(FormatTextEdit{ leftEnd, opStart, " " });
                        }
                    }

                    if(rightStart >= opEnd && src.substr(opEnd, rightStart - opEnd).find('\n') == std::string_view::npos)
                    {
                        if(src.substr(opEnd, rightStart - opEnd) != " ")
                        {
                            edits.push_back(FormatTextEdit{ opEnd, rightStart, " " });
                        }
                    }
                }
            }
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < childCount; ++i)
        {
            collectMathSpacingEdits(src, ts_node_named_child(node, i), edits);
        }
    }

    void collectArgListEdits(
        const std::string_view src,
        const TSNode node,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& edits)
    {
        const std::string_view kind{ ts_node_type(node) };
        if(isArgOrParamListKind(kind))
        {
            std::vector<TSNode> items{};
            const uint32_t namedCount{ ts_node_named_child_count(node) };
            for(uint32_t i{ 0U }; i < namedCount; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if(std::string_view{ ts_node_type(child) } == "comment") continue;

                items.push_back(child);
            }

            if(!items.empty())
            {
                const uint32_t listStart{ ts_node_start_byte(node) };
                const uint32_t listEnd{ ts_node_end_byte(node) };

                if(listEnd > listStart + 1U && src[listStart] == '(' && src[listEnd - 1U] == ')')
                {
                    std::string singleLine{ "(" };
                    for(size_t i{ 0ULL }; i < items.size(); ++i)
                    {
                        if(i > 0ULL) singleLine += ", ";

                        singleLine += collapseInlineWhitespace(extractNodeText(src, items[i]));
                    }
                    singleLine += ")";

                    const size_t projectedLineLen{ singleLineLengthAtSpan(src, listStart, listEnd, singleLine) };
                    const bool mustSplit{
                        (items.size() > 2ULL) &&
                        (projectedLineLen >= cfg.m_minSplitLineLength)
                    };

                    if(mustSplit)
                    {
                        const std::string baseIndent{ lineIndentAtByte(src, listStart) };
                        const std::string itemIndent{ oneMoreIndent(baseIndent, cfg) };

                        std::string rebuilt{ "(\n" };
                        for(size_t i{ 0ULL }; i < items.size(); ++i)
                        {
                            rebuilt += itemIndent;
                            rebuilt += trimFormatterWhitespace(extractNodeText(src, items[i]));
                            if(i + 1ULL < items.size())
                            {
                                rebuilt += ",\n";
                            }
                        }
                        rebuilt += ")";

                        if(rebuilt != extractNodeText(src, node))
                        {
                            edits.push_back(FormatTextEdit{ listStart, listEnd, std::move(rebuilt) });
                            return;
                        }
                    }
                    else if(singleLine != extractNodeText(src, node))
                    {
                        edits.push_back(FormatTextEdit{ listStart, listEnd, std::move(singleLine) });
                        return;
                    }
                }
            }
        }

        const uint32_t count{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            collectArgListEdits(src, ts_node_named_child(node, i), cfg, edits);
        }
    }

    void collectConditionalEdits(
        const std::string_view src,
        const TSNode node,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& edits)
    {
        const std::string_view kind{ ts_node_type(node) };

        if(kind == "if_statement"
            || kind == "while_statement"
            || kind == "for_statement"
            || kind == "switch_statement")
        {
            const uint32_t childCount{ ts_node_child_count(node) };
            for(uint32_t i{ 0U }; i + 1U < childCount; ++i)
            {
                const TSNode kw{ ts_node_child(node, i) };
                const TSNode next{ ts_node_child(node, i + 1U) };
                if(isConditionalKeyword(ts_node_type(kw)))
                {
                    const uint32_t kwEnd{ ts_node_end_byte(kw) };
                    const uint32_t nextStart{ ts_node_start_byte(next) };
                    if(nextStart > kwEnd && nextStart < src.size() && src[nextStart] == '(')
                    {
                        edits.push_back(FormatTextEdit{ kwEnd, nextStart, "" });
                    }

                    break;
                }
            }

            const TSNode condNode{ ts_node_child_by_field_name(node, "condition", 9U) };
            if(!ts_node_is_null(condNode))
            {
                const uint32_t condStart{ ts_node_start_byte(condNode) };
                const uint32_t condEnd{ ts_node_end_byte(condNode) };
                if(condEnd > condStart + 1U && src[condStart] == '(' && src[condEnd - 1U] == ')')
                {
                    std::vector<LogicalOperand> operands{};
                    if(ts_node_named_child_count(condNode) == 1U)
                    {
                        collectLogicalOperands(src, ts_node_named_child(condNode, 0U), operands, "");
                    }

                    if(!operands.empty())
                    {
                        std::string singleLine{ "(" + collapseInlineWhitespace(extractNodeText(src, operands[0].m_node)) };
                        for(size_t i{ 1ULL }; i < operands.size(); ++i)
                        {
                            singleLine += " " + operands[i].m_leadingOp + " " +
                                          collapseInlineWhitespace(extractNodeText(src, operands[i].m_node));
                        }
                        singleLine += ")";

                        const size_t projectedLineLen{ singleLineLengthAtSpan(src, condStart, condEnd, singleLine) };
                        const bool mustSplit{
                            (operands.size() > 2ULL) &&
                            (projectedLineLen >= cfg.m_minSplitLineLength)
                        };

                        if(mustSplit)
                        {
                            const std::string baseIndent{ lineIndentAtByte(src, ts_node_start_byte(node)) };
                            const std::string opIndent{ oneMoreIndent(baseIndent, cfg) };

                            std::string rebuilt{ "(" };
                            rebuilt.append(trimFormatterWhitespace(extractNodeText(src, operands[0].m_node)));
                            for(size_t i{ 1ULL }; i < operands.size(); ++i)
                            {
                                rebuilt += "\n" + opIndent + operands[i].m_leadingOp + " ";
                                rebuilt.append(trimFormatterWhitespace(extractNodeText(src, operands[i].m_node)));
                            }
                            rebuilt += ")";

                            if(rebuilt != extractNodeText(src, condNode))
                            {
                                edits.push_back(FormatTextEdit{ condStart, condEnd, std::move(rebuilt) });
                            }
                        }
                        else if(singleLine != extractNodeText(src, condNode))
                        {
                            edits.push_back(FormatTextEdit{ condStart, condEnd, std::move(singleLine) });
                        }
                    }
                }
            }
        }

        const uint32_t count{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            collectConditionalEdits(src, ts_node_named_child(node, i), cfg, edits);
        }
    }

    void collectStructuralEdits(
        const std::string_view src,
        const TSNode node,
        const Language lang,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& edits)
    {
        const std::string_view kind{ ts_node_type(node) };

        if(supportsAllmanBraces(lang) && isBlockKind(kind))
        {
            const uint32_t braceStart{ ts_node_start_byte(node) };
            if(braceStart > 0U && braceStart < src.size() && src[braceStart] == '{')
            {
                size_t scan{ braceStart };
                while(scan > 0ULL && isFormatterHorizSpace(src[scan - 1ULL])) --scan;
                if(scan > 0ULL && src[scan - 1ULL] != '\n')
                {
                    const TSNode parent{ ts_node_parent(node) };
                    const uint32_t anchorByte{ ts_node_is_null(parent) ? braceStart : ts_node_start_byte(parent) };
                    const std::string indent{ lineIndentAtByte(src, anchorByte) };
                    edits.push_back(FormatTextEdit{ static_cast<uint32_t>(scan), braceStart, "\n" + indent });
                }
            }
        }

        if(kind == "case_statement" || kind == "switch_section")
        {
            TSNode anc{ ts_node_parent(node) };
            while(!ts_node_is_null(anc) && std::string_view{ ts_node_type(anc) } != "switch_statement")
            {
                anc = ts_node_parent(anc);
            }

            if(!ts_node_is_null(anc))
            {
                const std::string switchIndent{ lineIndentAtByte(src, ts_node_start_byte(anc)) };
                const uint32_t caseStart{ ts_node_start_byte(node) };
                size_t lineStart{ caseStart };
                while(lineStart > 0ULL && src[lineStart - 1ULL] != '\n') --lineStart;

                if(src.substr(lineStart, caseStart - lineStart) != switchIndent)
                {
                    edits.push_back(FormatTextEdit{ static_cast<uint32_t>(lineStart), caseStart, switchIndent });
                }
            }
        }

        if(isBlockKind(kind))
        {
            std::vector<TSNode> stmts{};
            const uint32_t namedCount{ ts_node_named_child_count(node) };
            stmts.reserve(namedCount);
            for(uint32_t i{ 0U }; i < namedCount; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if(std::string_view{ ts_node_type(child) } == "comment") continue;

                stmts.push_back(child);
            }

            uint32_t consecutiveLines{ 0U };
            for(size_t i{ 0ULL }; i + 1ULL < stmts.size(); ++i)
            {
                const TSNode stmt{ stmts[i] };
                const TSNode nextStmt{ stmts[i + 1ULL] };

                const uint32_t stmtStartRow{ ts_node_start_point(stmt).row };
                const uint32_t stmtEndRow{ ts_node_end_point(stmt).row };
                const uint32_t nextStartRow{ ts_node_start_point(nextStmt).row };
                const uint32_t stmtEndByte{ ts_node_end_byte(stmt) };

                const uint32_t nextStartByte{ ts_node_start_byte(nextStmt) };

                // If two statements share a line (e.g. `++i; continue;`) or overlap in preprocessor trees,
                // do not inject a blank line after the shared line; let the last statement on that line account for it.
                if(nextStartRow <= stmtEndRow || nextStartByte <= stmtEndByte)
                {
                    continue;
                }

                // Check both AST row delta and actual byte gap (which may contain comments + blank lines)
                if(nextStartRow > stmtEndRow + 1U && hasBlankLineInSpan(src, stmtEndByte, nextStartByte))
                {
                    consecutiveLines = 0U;
                    continue;
                }

                const uint32_t stmtLineSpan{ (stmtEndRow >= stmtStartRow) ? (stmtEndRow - stmtStartRow + 1U) : 1U };
                consecutiveLines += stmtLineSpan;

                const bool isCondGroup{ isConditionalStatementKind(ts_node_type(stmt)) };
                const bool exceedsFourLines{
                    cfg.m_maxConsecutiveLines > 0U &&
                    consecutiveLines >= cfg.m_maxConsecutiveLines &&
                    stmtLineSpan <= cfg.m_maxConsecutiveLines
                };

                if(isCondGroup || exceedsFourLines)
                {
                    size_t newlinePos{ stmtEndByte };
                    while(newlinePos < nextStartByte && newlinePos < src.size() && src[newlinePos] != '\n')
                    {
                        ++newlinePos;
                    }

                    if(newlinePos < nextStartByte && newlinePos < src.size())
                    {
                        // Consume any trailing '\n's on immediate blank lines so replacement is strictly idempotent (1 blank line)
                        size_t replaceEnd{ newlinePos + 1ULL };
                        while(replaceEnd < nextStartByte && replaceEnd < src.size() && src[replaceEnd] == '\n')
                        {
                            ++replaceEnd;
                        }

                        if(replaceEnd == newlinePos + 1ULL)
                        {
                            edits.push_back(FormatTextEdit{ static_cast<uint32_t>(newlinePos), static_cast<uint32_t>(replaceEnd), "\n\n" });
                        }

                        consecutiveLines = 0U;
                    }
                }
            }
        }

        const uint32_t count{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            collectStructuralEdits(src, ts_node_named_child(node, i), lang, cfg, edits);
        }
    }

    std::string applyNonOverlappingEdits(const std::string_view src, std::vector<FormatTextEdit>& edits)
    {
        if(edits.empty()) return std::string{ src };

        std::sort(
            edits.begin(),
            edits.end(),
            [](const FormatTextEdit& a, const FormatTextEdit& b) noexcept
        {
            if(a.m_start != b.m_start) return a.m_start < b.m_start;

            return a.m_end > b.m_end;
        });

        std::vector<FormatTextEdit> filtered{};
        filtered.reserve(edits.size());
        uint32_t lastEnd{ 0U };
        for (FormatTextEdit& e : edits)
        {
            if(e.m_start < lastEnd || e.m_end > src.size() || e.m_start > e.m_end) continue;

            lastEnd = e.m_end;
            filtered.push_back(std::move(e));
        }

        std::string out{};
        out.reserve(src.size() + 128ULL);
        size_t cursor{ 0ULL };
        for (const FormatTextEdit& e : filtered)
        {
            if(e.m_start > cursor)
            {
                out.append(src.substr(cursor, e.m_start - cursor));
            }

            out.append(e.m_replacement);
            cursor = e.m_end;
        }
        if(cursor < src.size()) out.append(src.substr(cursor));

        return out;
    }

    size_t countNonWhitespaceBefore(const std::string_view text, const size_t offset) noexcept
    {
        const size_t limit{ std::min(offset, text.size()) };
        size_t count{ 0ULL };
        for(size_t i{ 0ULL }; i < limit; ++i)
        {
            if(!isFormatterWhitespace(text[i])) ++count;
        }

        return count;
    }

    size_t offsetForNonWhitespaceCount(const std::string_view text, const size_t targetCount) noexcept
    {
        if(targetCount == 0ULL) return 0ULL;

        size_t count{ 0ULL };
        for(size_t i{ 0ULL }; i < text.size(); ++i)
        {
            if(!isFormatterWhitespace(text[i]))
            {
                ++count;
                if(count == targetCount) return i + 1ULL;
            }
        }
        return text.size();
    }

    FormatResult formatSource(
        const std::string_view source,
        const Language lang,
        const TSLanguage* tsLanguage,
        const std::vector<size_t>& cursorOffsets,
        const FormatConfig& config)
    {
        FormatResult result{};
        result.m_formattedText = std::string{ source };
        result.m_mappedCursors = cursorOffsets;

        if(!tsLanguage || source.empty() || lang == Language::None || lang == Language::Markdown)
        {
            return result;
        }

        TSParser* parser{ ts_parser_new() };
        if(!parser) return result;

        ts_parser_set_language(parser, tsLanguage);

        std::string current{ source };
        for(int pass{ 0 }; pass < 8; ++pass)
        {
            TSTree* tree{ ts_parser_parse_string(
                parser,
                nullptr,
                current.data(),
                static_cast<uint32_t>(current.size())) };
            if(!tree) break;

            const TSNode root{ ts_tree_root_node(tree) };
            if(ts_node_has_error(root))
            {
                ts_tree_delete(tree);
                if(pass == 0)
                {
                    ts_parser_delete(parser);
                    result.m_skippedDueToSyntaxError = true;
                    return result;
                }

                break;
            }

            std::vector<FormatTextEdit> edits{};
            collectMathSpacingEdits(current, root, edits);
            collectArgListEdits(current, root, config, edits);
            collectConditionalEdits(current, root, config, edits);

            collectStructuralEdits(current, root, lang, config, edits);
            ts_tree_delete(tree);

            if(edits.empty()) break;

            std::string next{ applyNonOverlappingEdits(current, edits) };
            if(next == current) break;

            current = std::move(next);
        }

        ts_parser_delete(parser);

        if(current == source)
        {
            return result;
        }

        result.m_changed = true;
        result.m_mappedCursors.clear();
        result.m_mappedCursors.reserve(cursorOffsets.size());
        for (const size_t origOffset : cursorOffsets)
        {
            const size_t nonWsCount{ countNonWhitespaceBefore(source, origOffset) };
            result.m_mappedCursors.push_back(offsetForNonWhitespaceCount(current, nonWsCount));
        }
        result.m_formattedText = std::move(current);

        return result;
    }

    FormatResult formatBuffer(
        const Buffer& buffer,
        const TSLanguage* tsLanguage,
        const std::vector<size_t>& cursorOffsets,
        const FormatConfig& config)
    {
        const std::string text{ buffer.m_data.toString() };
        return formatSource(text, buffer.m_language, tsLanguage, cursorOffsets, config);
    }
}