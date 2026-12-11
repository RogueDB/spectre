#include "formatting/formatter.h"

#include <algorithm>
#include <utility>

namespace rogue
{
    // Go enforces automatic semicolon insertion before newline '{'; other brace-delimited
    // blocks are detected structurally from the AST node starting with '{'.
    bool allowsNewlineBeforeOpenBrace(const Language lang) noexcept
    {
        return lang != Language::Go && lang != Language::Markdown && lang != Language::None;
    }

    bool isFormatLogicalOp(const std::string_view op) noexcept
    {
        return op == "&&" || op == "||" || op == "and" || op == "or";
    }

    bool isFormatBinarySpacingOp(const std::string_view op) noexcept
    {
        return op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
               op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=" ||
               op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>" ||
               op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=";
    }

    bool isFormatBlockKind(const std::string_view kind) noexcept
    {
        return kind == "compound_statement" || kind == "block" ||
               kind == "statement_block" || kind == "declaration_list" ||
               kind == "field_declaration_list" || kind == "enumerator_list" ||
               kind == "switch_body" || kind == "class_body" || kind == "interface_body";
    }

    bool isFormatArgOrParamListKind(const std::string_view kind) noexcept
    {
        return kind == "argument_list" || kind == "arguments" ||
               kind == "parameter_list" || kind == "formal_parameters" ||
               kind == "parameters";
    }

    bool isFormatControlStatementKind(const std::string_view kind) noexcept
    {
        return kind == "if_statement" || kind == "while_statement" ||
               kind == "for_statement" || kind == "for_range_loop" ||
               kind == "for_in_statement" || kind == "for_of_statement" ||
               kind == "foreach_statement" || kind == "switch_statement";
    }

    bool isFormatConditionalGroupKind(const std::string_view kind) noexcept
    {
        return kind == "if_statement" || kind == "switch_statement" ||
               kind == "match_expression" || kind == "try_statement";
    }

    bool compareFormatTextEditLess(const FormatTextEdit& a, const FormatTextEdit& b) noexcept
    {
        if(a.m_start != b.m_start) return a.m_start < b.m_start;

        return a.m_end > b.m_end;
    }

    std::string makeIndentUnit(const FormatConfig& cfg)
    {
        return cfg.m_useTabs
            ? std::string(1ULL, '\t')
            : std::string(static_cast<size_t>(cfg.m_indentWidth), ' ');
    }

    std::string lineIndentPrefixAtByte(const std::string_view src, const uint32_t byteOffset)
    {
        size_t lineStart{ std::min<size_t>(byteOffset, src.size()) };
        while(lineStart > 0ULL && src[lineStart - 1ULL] != '\n') --lineStart;

        size_t end{ lineStart };
        while(end < src.size() && (src[end] == ' ' || src[end] == '\t')) ++end;
        return std::string{ src.substr(lineStart, end - lineStart) };
    }

    std::string collapseInlineSpaces(const std::string_view text)
    {
        std::string out{};
        out.reserve(text.size());
        bool inSpace{ false };
        for (const char ch : text)
        {
            if(isAsciiSpaceByte(ch))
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

    size_t projectedLineLengthWithSpan(
        const std::string_view src,
        const uint32_t spanStart,
        const uint32_t spanEnd,
        const size_t replacementLen) noexcept
    {
        const size_t cStart{ std::min<size_t>(spanStart, src.size()) };
        const size_t cEnd{ std::min<size_t>(std::max(spanStart, spanEnd), src.size()) };

        size_t lineStart{ cStart };
        while(lineStart > 0ULL && src[lineStart - 1ULL] != '\n') --lineStart;

        size_t lineEnd{ cEnd };
        while(lineEnd < src.size() && src[lineEnd] != '\n') ++lineEnd;

        return (cStart - lineStart) + replacementLen + (lineEnd - cEnd);
    }

    bool spanContainsBlankLine(const std::string_view src, const uint32_t fromByte, const uint32_t toByte) noexcept
    {
        const size_t start{ std::min<size_t>(fromByte, src.size()) };
        const size_t end{ std::min<size_t>(std::max(fromByte, toByte), src.size()) };
        bool sawNewline{ false };

        for(size_t i{ start }; i < end; ++i)
        {
            const char ch{ src[i] };
            if(ch == '\n')
            {
                if(sawNewline) return true;

                sawNewline = true;
            }
            else if(ch != ' ' && ch != '\t' && ch != '\r')
            {
                sawNewline = false;
            }
        }
        return false;
    }

    // Iterative stack-based logical operand flattener (preserves mixed && / || precedence parens)
    void flattenLogicalOperands(
        const std::string_view src,
        const TSNode rootExpr,
        std::vector<LogicalOperand>& outOperands)
    {
        struct PendingLogicalItem
        {
            TSNode m_node;
            std::string m_leadingOp;
            std::string m_enclosingOp;
        };

        outOperands.clear();
        std::vector<PendingLogicalItem> stack{};
        stack.push_back(PendingLogicalItem{ rootExpr, {}, {} });

        while(!stack.empty())
        {
            PendingLogicalItem cur{ std::move(stack.back()) };
            stack.pop_back();

            const std::string_view kind{ ts_node_type(cur.m_node) };
            if(kind == "parenthesized_expression" && ts_node_named_child_count(cur.m_node) == 1U)
            {
                const TSNode inner{ ts_node_named_child(cur.m_node, 0U) };
                const std::string_view innerKind{ ts_node_type(inner) };
                if(innerKind == "parenthesized_expression")
                {
                    stack.push_back(PendingLogicalItem{ inner, std::move(cur.m_leadingOp), std::move(cur.m_enclosingOp) });
                    continue;
                }

                if(innerKind == "binary_expression" || innerKind == "boolean_operator")
                {
                    const TSNode opNode{ ts_node_child_by_field_name(inner, "operator", 8U) };
                    const std::string_view innerOp{ astNodeText(opNode, src) };
                    if(isFormatLogicalOp(innerOp) && (cur.m_enclosingOp.empty() || innerOp == cur.m_enclosingOp))
                    {
                        stack.push_back(PendingLogicalItem{ inner, std::move(cur.m_leadingOp), std::move(cur.m_enclosingOp) });
                        continue;
                    }
                }

                outOperands.push_back(LogicalOperand{ std::move(cur.m_leadingOp), cur.m_node });
                continue;
            }

            if(kind == "binary_expression" || kind == "boolean_operator")
            {
                const TSNode opNode{ ts_node_child_by_field_name(cur.m_node, "operator", 8U) };
                const std::string_view opText{ astNodeText(opNode, src) };
                if(isFormatLogicalOp(opText))
                {
                    const TSNode left{ ts_node_child_by_field_name(cur.m_node, "left", 4U) };
                    const TSNode right{ ts_node_child_by_field_name(cur.m_node, "right", 5U) };
                    if(!ts_node_is_null(left) && !ts_node_is_null(right))
                    {
                        const std::string opStr{ opText };
                        stack.push_back(PendingLogicalItem{ right, opStr, opStr });
                        stack.push_back(PendingLogicalItem{ left, std::move(cur.m_leadingOp), opStr });
                        continue;
                    }
                }
            }

            outOperands.push_back(LogicalOperand{ std::move(cur.m_leadingOp), cur.m_node });
        }
    }

    void collectFormatPassEdits(
        const std::string_view src,
        const TSNode root,
        const Language lang,
        const FormatConfig& cfg,
        std::vector<FormatTextEdit>& outEdits)
    {
        outEdits.clear();
        const std::string indentStep{ makeIndentUnit(cfg) };
        const bool allmanBraces{ allowsNewlineBeforeOpenBrace(lang) };

        TSTreeCursor cursor{ ts_tree_cursor_new(root) };
        bool descending{ true };

        for(;;)
        {
            const TSNode node{ ts_tree_cursor_current_node(&cursor) };
            const std::string_view kind{ ts_node_type(node) };

            if(descending)
            {
                bool skipSubtree{ false };

                // 1. Binary & assignment operator spacing
                if(kind == "binary_expression" || kind == "assignment_expression" || kind == "assignment")
                {
                    const TSNode left{ ts_node_child_by_field_name(node, "left", 4U) };
                    const TSNode op{ ts_node_child_by_field_name(node, "operator", 8U) };
                    const TSNode right{ ts_node_child_by_field_name(node, "right", 5U) };
                    if(!ts_node_is_null(left) && !ts_node_is_null(op) && !ts_node_is_null(right))
                    {
                        const std::string_view opText{ astNodeText(op, src) };
                        if(isFormatBinarySpacingOp(opText))
                        {
                            const uint32_t lEnd{ ts_node_end_byte(left) };
                            const uint32_t opStart{ ts_node_start_byte(op) };
                            const uint32_t opEnd{ ts_node_end_byte(op) };
                            const uint32_t rStart{ ts_node_start_byte(right) };

                            if(opStart >= lEnd)
                            {
                                const std::string_view gapL{ src.substr(lEnd, opStart - lEnd) };
                                if(gapL.find('\n') == std::string_view::npos && gapL != " ")
                                {
                                    outEdits.push_back(FormatTextEdit{ lEnd, opStart, " " });
                                }
                            }

                            if(rStart >= opEnd)
                            {
                                const std::string_view gapR{ src.substr(opEnd, rStart - opEnd) };
                                if(gapR.find('\n') == std::string_view::npos && gapR != " ")
                                {
                                    outEdits.push_back(FormatTextEdit{ opEnd, rStart, " " });
                                }
                            }
                        }
                    }
                }

                // 2. Argument & parameter list wrapping (> 2 items & >= 120 cols)
                if(isFormatArgOrParamListKind(kind))
                {
                    const uint32_t listStart{ ts_node_start_byte(node) };
                    const uint32_t listEnd{ ts_node_end_byte(node) };
                    if(listEnd > (listStart + 1U)
                        && listEnd <= src.size()
                        && src[listStart] == '('
                        && src[listEnd - 1U] == ')')
                    {
                        std::vector<TSNode> items{};
                        const uint32_t nc{ ts_node_named_child_count(node) };
                        for(uint32_t i{ 0U }; i < nc; ++i)
                        {
                            const TSNode ch{ ts_node_named_child(node, i) };
                            const std::string_view ck{ ts_node_type(ch) };
                            if(ck != "comment" && ck != "line_comment" && ck != "block_comment")
                            {
                                items.push_back(ch);
                            }
                        }

                        if(!items.empty())
                        {
                            std::string singleLine{ "(" };
                            for(size_t i{ 0ULL }; i < items.size(); ++i)
                            {
                                if(i > 0ULL) singleLine += ", ";

                                singleLine += collapseInlineSpaces(astNodeText(items[i], src));
                            }
                            singleLine += ")";

                            const std::string_view currentSpan{ src.substr(listStart, listEnd - listStart) };
                            const size_t projLen{ projectedLineLengthWithSpan(
                                src,
                                listStart,
                                listEnd,
                                singleLine.size()) };
                            if(items.size() > 2ULL && projLen >= cfg.m_minSplitLineLength)
                            {
                                const std::string itemIndent{ lineIndentPrefixAtByte(src, listStart) + indentStep };
                                std::string rebuilt{ "(\n" };
                                for(size_t i{ 0ULL }; i < items.size(); ++i)
                                {
                                    rebuilt += itemIndent;
                                    rebuilt += trimAsciiView(astNodeText(items[i], src));
                                    if((i + 1ULL) < items.size()) rebuilt += ",\n";
                                }
                                rebuilt += ")";

                                if(rebuilt != currentSpan)
                                {
                                    outEdits.push_back(FormatTextEdit{ listStart, listEnd, std::move(rebuilt) });
                                    skipSubtree = true;
                                }
                            }
                            else if(singleLine != currentSpan)
                            {
                                outEdits.push_back(FormatTextEdit{ listStart, listEnd, std::move(singleLine) });
                                skipSubtree = true;
                            }
                        }
                    }
                }

                // 3. Control-statement keyword-paren spacing & multi-condition wrapping
                if(isFormatControlStatementKind(kind))
                {
                    const uint32_t cc{ ts_node_child_count(node) };
                    if(cc >= 2U)
                    {
                        const TSNode kw{ ts_node_child(node, 0U) };
                        const TSNode afterKw{ ts_node_child(node, 1U) };
                        if(!ts_node_is_named(kw))
                        {
                            const uint32_t kwEnd{ ts_node_end_byte(kw) };
                            const uint32_t nextStart{ ts_node_start_byte(afterKw) };
                            if(nextStart > kwEnd && nextStart < src.size() && src[nextStart] == '(')
                            {
                                outEdits.push_back(FormatTextEdit{ kwEnd, nextStart, "" });
                            }
                        }
                    }

                    const TSNode condNode{ ts_node_child_by_field_name(node, "condition", 9U) };
                    if(!ts_node_is_null(condNode))
                    {
                        const uint32_t cStart{ ts_node_start_byte(condNode) };
                        const uint32_t cEnd{ ts_node_end_byte(condNode) };
                        if(cEnd > (cStart + 1U)
                            && cEnd <= src.size()
                            && src[cStart] == '('
                            && src[cEnd - 1U] == ')'
                            && ts_node_named_child_count(condNode) == 1U)
                        {
                            std::vector<LogicalOperand> operands{};
                            flattenLogicalOperands(src, ts_node_named_child(condNode, 0U), operands);
                            if(!operands.empty())
                            {
                                std::string singleLine{ "(" + collapseInlineSpaces(astNodeText(operands[0].m_node, src)) };
                                for(size_t i{ 1ULL }; i < operands.size(); ++i)
                                {
                                    singleLine += " " + operands[i].m_leadingOp + " " +
                                                  collapseInlineSpaces(astNodeText(operands[i].m_node, src));
                                }
                                singleLine += ")";

                                const std::string_view curCond{ src.substr(cStart, cEnd - cStart) };
                                const size_t projLen{ projectedLineLengthWithSpan(
                                    src,
                                    cStart,
                                    cEnd,
                                    singleLine.size()) };
                                if(operands.size() > 2ULL && projLen >= cfg.m_minSplitLineLength)
                                {
                                    const std::string opIndent{ lineIndentPrefixAtByte(src, ts_node_start_byte(node)) + indentStep };
                                    std::string rebuilt{ "(" };
                                    rebuilt.append(trimAsciiView(astNodeText(operands[0].m_node, src)));
                                    for(size_t i{ 1ULL }; i < operands.size(); ++i)
                                    {
                                        rebuilt += "\n" + opIndent + operands[i].m_leadingOp + " ";
                                        rebuilt.append(trimAsciiView(astNodeText(operands[i].m_node, src)));
                                    }
                                    rebuilt += ")";

                                    if(rebuilt != curCond)
                                    {
                                        outEdits.push_back(FormatTextEdit{ cStart, cEnd, std::move(rebuilt) });
                                    }
                                }
                                else if(singleLine != curCond)
                                {
                                    outEdits.push_back(FormatTextEdit{ cStart, cEnd, std::move(singleLine) });
                                }
                            }
                        }
                    }
                }

                // 4. Case alignment, Allman `{` placement, & 4-statement paragraph spacing
                if(kind == "case_statement" || kind == "switch_section")
                {
                    TSNode anc{ ts_node_parent(node) };
                    while(!ts_node_is_null(anc) && std::string_view{ ts_node_type(anc) } != "switch_statement")
                    {
                        anc = ts_node_parent(anc);
                    }

                    if(!ts_node_is_null(anc))
                    {
                        const std::string switchIndent{ lineIndentPrefixAtByte(src, ts_node_start_byte(anc)) };
                        const uint32_t caseStart{ ts_node_start_byte(node) };
                        size_t lineStart{ caseStart };
                        while(lineStart > 0ULL && src[lineStart - 1ULL] != '\n') --lineStart;

                        if(src.substr(lineStart, caseStart - lineStart) != switchIndent)
                        {
                            outEdits.push_back(FormatTextEdit{ static_cast<uint32_t>(lineStart), caseStart, switchIndent });
                        }
                    }
                }

                if(isFormatBlockKind(kind))
                {
                    const uint32_t braceStart{ ts_node_start_byte(node) };
                    if(allmanBraces && braceStart > 0U && braceStart < src.size() && src[braceStart] == '{')
                    {
                        size_t scan{ braceStart };
                        while(scan > 0ULL && (src[scan - 1ULL] == ' ' || src[scan - 1ULL] == '\t')) --scan;
                        if(scan > 0ULL && src[scan - 1ULL] != '\n')
                        {
                            const TSNode parent{ ts_node_parent(node) };
                            const uint32_t anchorByte{ ts_node_is_null(parent) ? braceStart : ts_node_start_byte(parent) };
                            outEdits.push_back(FormatTextEdit{ static_cast<uint32_t>(scan), braceStart, "\n" + lineIndentPrefixAtByte(src, anchorByte) });
                        }
                    }

                    std::vector<TSNode> stmts{};
                    const uint32_t nc{ ts_node_named_child_count(node) };
                    stmts.reserve(nc);
                    for(uint32_t i{ 0U }; i < nc; ++i)
                    {
                        const TSNode ch{ ts_node_named_child(node, i) };
                        const std::string_view ck{ ts_node_type(ch) };
                        if(ck != "comment" && ck != "line_comment" && ck != "block_comment")
                        {
                            stmts.push_back(ch);
                        }
                    }

                    uint32_t consecutiveLines{ 0U };
                    for(size_t i{ 0ULL }; (i + 1ULL) < stmts.size(); ++i)
                    {
                        const TSNode stmt{ stmts[i] };
                        const TSNode nextStmt{ stmts[i + 1ULL] };
                        const uint32_t sStartRow{ ts_node_start_point(stmt).row };
                        const uint32_t sEndRow{ ts_node_end_point(stmt).row };

                        const uint32_t nStartRow{ ts_node_start_point(nextStmt).row };
                        const uint32_t sEndByte{ ts_node_end_byte(stmt) };
                        const uint32_t nStartByte{ ts_node_start_byte(nextStmt) };

                        if(nStartRow <= sEndRow || nStartByte <= sEndByte) continue;

                        if(nStartRow > (sEndRow + 1U) && spanContainsBlankLine(src, sEndByte, nStartByte))
                        {
                            consecutiveLines = 0U;
                            continue;
                        }

                        const uint32_t spanRows{ (sEndRow >= sStartRow) ? ((sEndRow - sStartRow) + 1U) : 1U };
                        consecutiveLines += spanRows;

                        const bool condGroup{ isFormatConditionalGroupKind(ts_node_type(stmt)) };
                        const bool hitGroupCap{
                            cfg.m_maxConsecutiveLines > 0U &&
                            consecutiveLines >= cfg.m_maxConsecutiveLines &&
                            spanRows <= cfg.m_maxConsecutiveLines
                        };

                        if(condGroup || hitGroupCap)
                        {
                            size_t nlPos{ sEndByte };
                            while(nlPos < nStartByte && nlPos < src.size() && src[nlPos] != '\n') ++nlPos;
                            if(nlPos < nStartByte && nlPos < src.size())
                            {
                                size_t repEnd{ nlPos + 1ULL };
                                while(repEnd < nStartByte && repEnd < src.size() && src[repEnd] == '\n') ++repEnd;
                                if(repEnd == (nlPos + 1ULL))
                                {
                                    outEdits.push_back(FormatTextEdit{ static_cast<uint32_t>(nlPos), static_cast<uint32_t>(repEnd), "\n\n" });
                                }

                                consecutiveLines = 0U;
                            }
                        }
                    }
                }

                if(!skipSubtree && ts_tree_cursor_goto_first_child(&cursor))
                {
                    continue;
                }

                descending = false;
            }
            else
            {
                if(ts_tree_cursor_goto_next_sibling(&cursor))
                {
                    descending = true;
                    continue;
                }

                if(!ts_tree_cursor_goto_parent(&cursor)) break;
            }
        }
        ts_tree_cursor_delete(&cursor);
    }

    std::string applyNonOverlappingFormatEdits(const std::string_view src, std::vector<FormatTextEdit>& edits)
    {
        if(edits.empty()) return std::string{ src };

        std::sort(edits.begin(), edits.end(), &compareFormatTextEditLess);

        std::string out{};
        out.reserve(src.size() + 128ULL);
        uint32_t cursor{ 0U };

        for (const FormatTextEdit& e : edits)
        {
            if(e.m_start < cursor || e.m_end > src.size() || e.m_start > e.m_end) continue;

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

    size_t countNonWhitespaceBeforeOffset(const std::string_view text, const size_t offset) noexcept
    {
        const size_t limit{ std::min(offset, text.size()) };
        size_t count{ 0ULL };
        for(size_t i{ 0ULL }; i < limit; ++i)
        {
            if(!isAsciiSpaceByte(text[i])) ++count;
        }

        return count;
    }

    size_t byteOffsetForNonWhitespaceCount(const std::string_view text, const size_t targetCount) noexcept
    {
        if(targetCount == 0ULL) return 0ULL;

        size_t count{ 0ULL };
        for(size_t i{ 0ULL }; i < text.size(); ++i)
        {
            if(!isAsciiSpaceByte(text[i]) && ++count == targetCount)
            {
                return i + 1ULL;
            }
        }
        return text.size();
    }

    FormatResult formatSourceText(
        TSParser* parser,
        const std::string_view source,
        const Language lang,
        const std::span<const size_t> cursorOffsets,
        const FormatConfig& config)
    {
        FormatResult result{};
        result.m_formattedText.assign(source.data(), source.size());
        result.m_mappedCursors.assign(cursorOffsets.begin(), cursorOffsets.end());

        if(!parser || source.empty() || lang == Language::None || lang == Language::Markdown)
        {
            return result;
        }

        std::string current{ source };
        std::vector<FormatTextEdit> edits{};

        for(int pass{ 0 }; pass < 8; ++pass)
        {
            const TSTreePtr tree{ parseSourceOnce(parser, lang, current) };
            if(!tree) break;

            const TSNode root{ ts_tree_root_node(tree.get()) };
            if(ts_node_has_error(root))
            {
                if(pass == 0) result.m_skippedDueToSyntaxError = true;

                break;
            }

            collectFormatPassEdits(current, root, lang, config, edits);
            if(edits.empty()) break;

            std::string next{ applyNonOverlappingFormatEdits(current, edits) };
            if(next == current) break;

            current = std::move(next);
        }

        if(current == source) return result;

        result.m_changed = true;
        result.m_mappedCursors.clear();
        result.m_mappedCursors.reserve(cursorOffsets.size());
        for (const size_t origOffset : cursorOffsets)
        {
            const size_t nonWsCount{ countNonWhitespaceBeforeOffset(source, origOffset) };
            result.m_mappedCursors.push_back(byteOffsetForNonWhitespaceCount(current, nonWsCount));
        }
        result.m_formattedText = std::move(current);

        return result;
    }
}