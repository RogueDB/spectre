#include "ai/graph_rag.h"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <utility>

#include "ai/llm_client.h"

namespace rogue
{
    bool isAstFunctionNodeKind(const std::string_view kind) noexcept
    {
        return kind == "function_definition" ||
               kind == "method_definition" ||
               kind == "method_declaration" ||
               kind == "function_declaration" ||
               kind == "function_item" ||
               kind == "constructor_declaration" ||
               kind == "destructor_declaration";
    }

    bool isAstClassNodeKind(const std::string_view kind) noexcept
    {
        return kind == "class_specifier" ||
               kind == "struct_specifier" ||
               kind == "class_declaration" ||
               kind == "struct_declaration" ||
               kind == "interface_declaration" ||
               kind == "struct_item" ||
               kind == "trait_item" ||
               kind == "impl_item" ||
               kind == "class_definition" ||
               kind == "type_spec";
    }

    bool isAstBodyNodeKind(const std::string_view kind) noexcept
    {
        return kind == "compound_statement" ||
               kind == "block" ||
               kind == "statement_block" ||
               kind == "function_body" ||
               kind == "field_declaration_list" ||
               kind == "declaration_list" ||
               kind == "class_body" ||
               kind == "body";
    }

    bool isAstMemberOrTopLevelDeclKind(const std::string_view kind) noexcept
    {
        return kind == "field_declaration" ||
               kind == "declaration" ||
               kind == "variable_declaration" ||
               kind == "lexical_declaration" ||
               kind == "const_item" ||
               kind == "static_item" ||
               kind == "field_definition" ||
               kind == "property_declaration" ||
               kind == "type_definition" ||
               kind == "alias_declaration" ||
               kind == "using_declaration" ||
               kind == "enum_specifier" ||
               kind == "enum_declaration" ||
               kind == "enum_item" ||
               kind == "var_declaration" ||
               kind == "const_declaration";
    }

    bool isAstCallNodeKind(const std::string_view kind) noexcept
    {
        return kind == "call_expression" ||
               kind == "call" ||
               kind == "method_invocation" ||
               kind == "invocation_expression";
    }

    bool isAstScopeWrapperKind(const std::string_view kind) noexcept
    {
        return kind == "namespace_definition" ||
               kind == "declaration_list" ||
               kind == "export_statement" ||
               kind == "linkage_specification" ||
               kind == "template_declaration";
    }

    uint32_t computeLineNumberAtOffset(const std::string_view source, const size_t byteOffset) noexcept
    {
        const size_t limit{ std::min(byteOffset, source.size()) };
        uint32_t line{ 1U };
        for (size_t i{ 0ULL }; i < limit; ++i)
        {
            if (source[i] == '\n') ++line;
        }
        return line;
    }

    std::string_view sliceNodeText(const std::string_view source, const TSNode node) noexcept
    {
        if (ts_node_is_null(node)) return {};
        const uint32_t start{ ts_node_start_byte(node) };
        const uint32_t end{ ts_node_end_byte(node) };
        if (start >= source.size() || end <= start) return {};
        return source.substr(start, std::min<size_t>(end, source.size()) - start);
    }

    std::string_view trimContextWhitespace(std::string_view sv) noexcept
    {
        while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        {
            sv.remove_prefix(1ULL);
        }
        while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        {
            sv.remove_suffix(1ULL);
        }
        return sv;
    }

    static std::string extractIdentifierRecursive(const std::string_view source, const TSNode node)
    {
        if (ts_node_is_null(node)) return {};

        const std::string_view kind{ ts_node_type(node) };
        if (kind == "identifier" ||
            kind == "type_identifier" ||
            kind == "field_identifier" ||
            kind == "namespace_identifier" ||
            kind == "destructor_name" ||
            kind == "operator_name")
        {
            return std::string{ sliceNodeText(source, node) };
        }

        if (kind == "qualified_identifier" || kind == "scoped_identifier")
        {
            const TSNode nameField{ ts_node_child_by_field_name(node, "name", 4U) };
            if (!ts_node_is_null(nameField))
            {
                return extractIdentifierRecursive(source, nameField);
            }
        }

        if (kind == "field_expression" || kind == "member_expression" || kind == "attribute")
        {
            const TSNode fieldNode{ ts_node_child_by_field_name(node, "field", 5U) };
            if (!ts_node_is_null(fieldNode))
            {
                return extractIdentifierRecursive(source, fieldNode);
            }
            const TSNode propNode{ ts_node_child_by_field_name(node, "property", 8U) };
            if (!ts_node_is_null(propNode))
            {
                return extractIdentifierRecursive(source, propNode);
            }
            const TSNode attrNode{ ts_node_child_by_field_name(node, "attribute", 9U) };
            if (!ts_node_is_null(attrNode))
            {
                return extractIdentifierRecursive(source, attrNode);
            }
        }

        const TSNode declField{ ts_node_child_by_field_name(node, "declarator", 10U) };
        if (!ts_node_is_null(declField))
        {
            std::string found{ extractIdentifierRecursive(source, declField) };
            if (!found.empty()) return found;
        }

        const TSNode nameField{ ts_node_child_by_field_name(node, "name", 4U) };
        if (!ts_node_is_null(nameField))
        {
            std::string found{ extractIdentifierRecursive(source, nameField) };
            if (!found.empty()) return found;
        }

        const uint32_t count{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            std::string found{ extractIdentifierRecursive(source, ts_node_named_child(node, i)) };
            if (!found.empty()) return found;
        }
        return {};
    }

    std::string extractAstNodeName(const std::string_view source, const TSNode node)
    {
        return extractIdentifierRecursive(source, node);
    }

    std::string extractFunctionSignature(const std::string_view source, const TSNode funcNode)
    {
        if (ts_node_is_null(funcNode)) return {};

        const uint32_t start{ ts_node_start_byte(funcNode) };
        uint32_t end{ ts_node_end_byte(funcNode) };
        if (start >= source.size() || end <= start) return {};
        end = static_cast<uint32_t>(std::min<size_t>(end, source.size()));

        const TSNode bodyField{ ts_node_child_by_field_name(funcNode, "body", 4U) };
        if (!ts_node_is_null(bodyField))
        {
            end = std::min(end, ts_node_start_byte(bodyField));
        }
        else
        {
            const uint32_t count{ ts_node_named_child_count(funcNode) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode child{ ts_node_named_child(funcNode, i) };
                if (isAstBodyNodeKind(ts_node_type(child)))
                {
                    end = std::min(end, ts_node_start_byte(child));
                    break;
                }
            }
        }

        if (end <= start) return {};
        std::string sig{ trimContextWhitespace(source.substr(start, end - start)) };
        while (!sig.empty() && (sig.back() == '{' || sig.back() == ':'))
        {
            sig.pop_back();
            sig = std::string{ trimContextWhitespace(sig) };
        }
        return sig;
    }

    static std::string extractClassHeader(const std::string_view source, const TSNode classNode)
    {
        const uint32_t start{ ts_node_start_byte(classNode) };
        uint32_t end{ ts_node_end_byte(classNode) };
        if (start >= source.size() || end <= start) return {};
        end = static_cast<uint32_t>(std::min<size_t>(end, source.size()));

        const TSNode bodyField{ ts_node_child_by_field_name(classNode, "body", 4U) };
        if (!ts_node_is_null(bodyField))
        {
            end = std::min(end, ts_node_start_byte(bodyField));
        }
        else
        {
            const uint32_t count{ ts_node_named_child_count(classNode) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode child{ ts_node_named_child(classNode, i) };
                if (isAstBodyNodeKind(ts_node_type(child)))
                {
                    end = std::min(end, ts_node_start_byte(child));
                    break;
                }
            }
        }

        if (end <= start) return {};
        return std::string{ trimContextWhitespace(source.substr(start, end - start)) };
    }

    std::string extractClassOutline(const std::string_view source, const TSNode classNode)
    {
        if (ts_node_is_null(classNode)) return {};

        const std::string header{ extractClassHeader(source, classNode) };
        if (header.empty()) return {};

        TSNode bodyNode{};
        const TSNode bodyField{ ts_node_child_by_field_name(classNode, "body", 4U) };
        if (!ts_node_is_null(bodyField))
        {
            bodyNode = bodyField;
        }
        else
        {
            const uint32_t count{ ts_node_named_child_count(classNode) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode child{ ts_node_named_child(classNode, i) };
                if (isAstBodyNodeKind(ts_node_type(child)))
                {
                    bodyNode = child;
                    break;
                }
            }
        }

        if (ts_node_is_null(bodyNode))
        {
            return header + ";";
        }

        std::ostringstream out{};
        out << header << "\n{\n";

        const uint32_t childCount{ ts_node_named_child_count(bodyNode) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            const TSNode member{ ts_node_named_child(bodyNode, i) };
            const std::string_view kind{ ts_node_type(member) };

            if (kind == "access_specifier")
            {
                std::string spec{ trimContextWhitespace(sliceNodeText(source, member)) };
                if (!spec.empty())
                {
                    if (spec.back() != ':') spec.push_back(':');
                    out << spec << "\n";
                }
            }
            else if (isAstFunctionNodeKind(kind))
            {
                const std::string sig{ extractFunctionSignature(source, member) };
                if (!sig.empty())
                {
                    out << "    " << sig << (sig.back() == ';' ? "\n" : ";\n");
                }
            }
            else if (kind == "template_declaration")
            {
                const uint32_t subCount{ ts_node_named_child_count(member) };
                for (uint32_t j{ 0U }; j < subCount; ++j)
                {
                    const TSNode sub{ ts_node_named_child(member, j) };
                    if (isAstFunctionNodeKind(ts_node_type(sub)))
                    {
                        const std::string sig{ extractFunctionSignature(source, sub) };
                        if (!sig.empty())
                        {
                            out << "    " << sig << (sig.back() == ';' ? "\n" : ";\n");
                        }
                    }
                    else if (isAstClassNodeKind(ts_node_type(sub)))
                    {
                        const std::string nestedHeader{ extractClassHeader(source, sub) };
                        if (!nestedHeader.empty()) out << "    " << nestedHeader << ";\n";
                    }
                }
            }
            else if (isAstClassNodeKind(kind))
            {
                const std::string nestedHeader{ extractClassHeader(source, member) };
                if (!nestedHeader.empty()) out << "    " << nestedHeader << ";\n";
            }
            else if (isAstMemberOrTopLevelDeclKind(kind))
            {
                const TSNode typeChild{ ts_node_child_by_field_name(member, "type", 4U) };
                const TSNode declChild{ ts_node_child_by_field_name(member, "declarator", 10U) };
                if (!ts_node_is_null(typeChild) &&
                    ts_node_is_null(declChild) &&
                    isAstClassNodeKind(ts_node_type(typeChild)))
                {
                    const std::string nestedHeader{ extractClassHeader(source, typeChild) };
                    if (!nestedHeader.empty()) out << "    " << nestedHeader << ";\n";
                    continue;
                }

                const std::string_view declText{ trimContextWhitespace(sliceNodeText(source, member)) };
                if (!declText.empty()) out << "    " << declText << "\n";
            }
        }

        out << "};";
        return out.str();
    }

    static void collectFileOutlineRecursive(
        const std::string_view source,
        const TSNode node,
        std::ostringstream& out)
    {
        const uint32_t count{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode child{ ts_node_named_child(node, i) };
            const std::string_view kind{ ts_node_type(child) };

            if (isAstScopeWrapperKind(kind))
            {
                collectFileOutlineRecursive(source, child, out);
            }
            else if (isAstClassNodeKind(kind))
            {
                const std::string outline{ extractClassOutline(source, child) };
                if (!outline.empty()) out << outline << "\n";
            }
            else if (isAstFunctionNodeKind(kind))
            {
                const std::string sig{ extractFunctionSignature(source, child) };
                if (!sig.empty())
                {
                    out << sig << (sig.back() == ';' ? "\n" : ";\n");
                }
            }
            else if (isAstMemberOrTopLevelDeclKind(kind))
            {
                const std::string_view decl{ trimContextWhitespace(sliceNodeText(source, child)) };
                if (!decl.empty()) out << decl << "\n";
            }
        }
    }

    std::string extractFileOutline(const std::string_view source, const TSNode rootNode)
    {
        if (ts_node_is_null(rootNode) || source.empty()) return {};
        std::ostringstream out{};
        collectFileOutlineRecursive(source, rootNode, out);
        return std::string{ trimContextWhitespace(out.str()) };
    }

    static void collectCallsRecursive(
        const std::string_view source,
        const TSNode node,
        std::unordered_set<std::string>& seen,
        std::vector<std::string>& out)
    {
        if (ts_node_is_null(node)) return;

        if (isAstCallNodeKind(ts_node_type(node)))
        {
            TSNode calleeNode{ ts_node_child_by_field_name(node, "function", 8U) };
            if (ts_node_is_null(calleeNode))
            {
                calleeNode = ts_node_child_by_field_name(node, "name", 4U);
            }
            if (ts_node_is_null(calleeNode) && ts_node_named_child_count(node) > 0U)
            {
                calleeNode = ts_node_named_child(node, 0U);
            }

            const std::string calleeName{ extractIdentifierRecursive(source, calleeNode) };
            if (!calleeName.empty() && seen.insert(calleeName).second)
            {
                out.push_back(calleeName);
            }
        }

        const uint32_t count{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            collectCallsRecursive(source, ts_node_named_child(node, i), seen, out);
        }
    }

    std::vector<std::string> extractDirectCalleeNames(const std::string_view source, const TSNode funcNode)
    {
        std::vector<std::string> out{};
        if (ts_node_is_null(funcNode) || source.empty()) return out;

        std::unordered_set<std::string> seen{};
        collectCallsRecursive(source, funcNode, seen, out);
        return out;
    }

    std::string_view formatContextScopeLabel(const ContextScope scope) noexcept
    {
        switch (scope)
        {
            case ContextScope::Function: return "function";
            case ContextScope::Class:    return "class";
            case ContextScope::File:     return "file";
            default:                     return "none";
        }
    }

    std::string_view formatViolationKindLabel(const ViolationKind kind) noexcept
    {
        switch (kind)
        {
            case ViolationKind::DirectedDiamond: return "directed_diamond";
            case ViolationKind::DuplicateCall:   return "duplicate_call";
            case ViolationKind::PureLinearChain: return "pure_linear_chain";
            case ViolationKind::ShortFunction:   return "short_function";
            default:                             return "unknown";
        }
    }

    std::string formatCallDepthTrace(
        const std::vector<std::string>& trace,
        const uint32_t maxDepth,
        const bool infiniteDepth)
    {
        std::ostringstream out{};
        out << "max_call_depth=" << (infiniteDepth ? std::string{ "infinite" } : std::to_string(maxDepth));
        if (!trace.empty())
        {
            out << " trace=";
            for (size_t i{ 0ULL }; i < trace.size(); ++i)
            {
                if (i > 0ULL) out << " -> ";
                out << trace[i];
            }
        }
        return out.str();
    }

    std::string truncateContextToTokenBudget(
        const std::string_view text,
        const uint32_t maxTokens,
        bool& outTruncated)
    {
        outTruncated = false;
        if (text.empty()) return {};
        if (maxTokens == 0U)
        {
            outTruncated = true;
            return {};
        }

        const uint32_t estimated{ estimateTokenCountFallback(text) };
        if (estimated <= maxTokens) return std::string{ text };

        outTruncated = true;
        constexpr std::string_view kMarker{ "\n... [context truncated to token budget]" };
        const size_t maxBytes{ static_cast<size_t>(maxTokens) * 4ULL };
        if (maxBytes <= kMarker.size())
        {
            return std::string{ text.substr(0ULL, std::min(text.size(), maxBytes)) };
        }

        size_t cutPos{ std::min(text.size(), maxBytes - kMarker.size()) };
        // Back up to avoid splitting a multi-byte UTF-8 sequence
        while (cutPos > 0ULL && (static_cast<unsigned char>(text[cutPos]) & 0xC0U) == 0x80U)
        {
            --cutPos;
        }
        return std::string{ text.substr(0ULL, cutPos) } + std::string{ kMarker };
    }

    static std::string buildCalleeSignaturesBlock(
        const std::vector<std::string>& callees,
        const std::vector<GraphRagSymbol>* symbols)
    {
        if (callees.empty() || !symbols || symbols->empty()) return {};

        std::ostringstream out{};
        std::unordered_set<std::string> emitted{};

        for (const std::string& name : callees)
        {
            for (const GraphRagSymbol& sym : *symbols)
            {
                if (sym.m_name != name) continue;
                const std::string key{ sym.m_filePath + ":" + std::to_string(sym.m_line) + ":" + sym.m_signature };
                if (!emitted.insert(key).second) continue;

                out << "- " << (sym.m_signature.empty() ? sym.m_name : sym.m_signature);
                if (!sym.m_filePath.empty())
                {
                    out << " (" << sym.m_filePath;
                    if (sym.m_line > 0U) out << ":" << sym.m_line;
                    out << ")";
                }
                out << "\n";
            }
        }
        return std::string{ trimContextWhitespace(out.str()) };
    }

    static std::string buildViolationsBlock(
        const GraphRagFileMetrics* metrics,
        const AiContextConfig& cfg,
        const ContextScope scope,
        const std::string_view scopeName,
        const uint32_t rangeStartLine,
        const uint32_t rangeEndLine)
    {
        if (!metrics || metrics->m_violations.empty()) return {};

        std::ostringstream out{};
        for (const GraphRagViolation& v : metrics->m_violations)
        {
            if (!cfg.isViolationEnabled(v.m_kind)) continue;

            bool matchesScope{ scope == ContextScope::File };
            if (scope == ContextScope::Function)
            {
                matchesScope = (!scopeName.empty() && v.m_functionName == scopeName) ||
                               (v.m_line >= rangeStartLine && v.m_line <= rangeEndLine);
            }
            else if (scope == ContextScope::Class)
            {
                matchesScope = (v.m_line >= rangeStartLine && v.m_line <= rangeEndLine);
            }

            if (!matchesScope) continue;

            out << "- [" << formatViolationKindLabel(v.m_kind) << "]";
            if (v.m_line > 0U) out << " L" << v.m_line;
            if (!v.m_functionName.empty()) out << " " << v.m_functionName;
            if (!v.m_message.empty()) out << ": " << v.m_message;
            out << "\n";
        }
        return std::string{ trimContextWhitespace(out.str()) };
    }

    GraphRagPacket buildGraphRagContext(const GraphRagRequest& request)
    {
        GraphRagPacket packet{};
        if (!request.m_contextConfig.m_enabled) return packet;

        const size_t clampedOffset{ std::min(request.m_cursorOffset, request.m_source.size()) };
        packet.m_cursorLine = computeLineNumberAtOffset(request.m_source, clampedOffset);

        uint32_t scopeStartLine{ 1U };
        uint32_t scopeEndLine{ UINT32_MAX };
        std::vector<std::string> calleeNames{};

        if (request.m_tsLanguage && !request.m_source.empty())
        {
            TSParser* parser{ ts_parser_new() };
            if (parser)
            {
                ts_parser_set_language(parser, request.m_tsLanguage);
                TSTree* tree{ ts_parser_parse_string(
                    parser,
                    nullptr,
                    request.m_source.data(),
                    static_cast<uint32_t>(request.m_source.size())) };

                if (tree)
                {
                    const TSNode root{ ts_tree_root_node(tree) };
                    const uint32_t probeByte{ static_cast<uint32_t>(clampedOffset) };
                    TSNode cur{ ts_node_descendant_for_byte_range(root, probeByte, probeByte) };

                    TSNode enclosingFunc{};
                    TSNode enclosingClass{};
                    while (!ts_node_is_null(cur))
                    {
                        const std::string_view kind{ ts_node_type(cur) };
                        if (ts_node_is_null(enclosingFunc) && isAstFunctionNodeKind(kind))
                        {
                            enclosingFunc = cur;
                        }
                        if (ts_node_is_null(enclosingClass) && isAstClassNodeKind(kind))
                        {
                            enclosingClass = cur;
                        }
                        cur = ts_node_parent(cur);
                    }

                    if (!ts_node_is_null(enclosingFunc))
                    {
                        packet.m_scope = ContextScope::Function;
                        packet.m_scopeName = extractAstNodeName(request.m_source, enclosingFunc);
                        scopeStartLine = ts_node_start_point(enclosingFunc).row + 1U;
                        scopeEndLine = ts_node_end_point(enclosingFunc).row + 1U;

                        if (request.m_contextConfig.m_includeAst)
                        {
                            packet.m_astContext = std::string{ trimContextWhitespace(sliceNodeText(request.m_source, enclosingFunc)) };
                        }
                        calleeNames = extractDirectCalleeNames(request.m_source, enclosingFunc);
                    }
                    else if (!ts_node_is_null(enclosingClass))
                    {
                        packet.m_scope = ContextScope::Class;
                        packet.m_scopeName = extractAstNodeName(request.m_source, enclosingClass);
                        scopeStartLine = ts_node_start_point(enclosingClass).row + 1U;
                        scopeEndLine = ts_node_end_point(enclosingClass).row + 1U;

                        if (request.m_contextConfig.m_includeAst)
                        {
                            packet.m_astContext = extractClassOutline(request.m_source, enclosingClass);
                        }
                    }
                    else
                    {
                        packet.m_scope = ContextScope::File;
                        packet.m_scopeName = std::string{ request.m_filePath };
                        if (request.m_contextConfig.m_includeAst)
                        {
                            packet.m_astContext = extractFileOutline(request.m_source, root);
                        }
                    }

                    ts_tree_delete(tree);
                }
                ts_parser_delete(parser);
            }
        }
        else if (!request.m_source.empty() || request.m_fileMetrics != nullptr)
        {
            packet.m_scope = ContextScope::File;
            packet.m_scopeName = std::string{ request.m_filePath };
        }

        // Static Analysis Metrics Assembly
        if (request.m_fileMetrics)
        {
            const GraphRagFileMetrics& fm{ *request.m_fileMetrics };
            std::ostringstream metricsOut{};

            if (packet.m_scope == ContextScope::Function)
            {
                const GraphRagFunctionMetrics* matchedFn{ nullptr };
                for (const GraphRagFunctionMetrics& fn : fm.m_functions)
                {
                    if ((!packet.m_scopeName.empty() && fn.m_name == packet.m_scopeName) ||
                        (fn.m_startLine > 0U && packet.m_cursorLine >= fn.m_startLine && packet.m_cursorLine <= fn.m_endLine))
                    {
                        matchedFn = &fn;
                        break;
                    }
                }

                if (matchedFn)
                {
                    if (request.m_contextConfig.m_includeCodeComplexity)
                    {
                        metricsOut << "cyclomatic_complexity=" << matchedFn->m_cyclomaticComplexity << "\n";
                    }
                    if (request.m_contextConfig.m_includeFunctionDepth)
                    {
                        metricsOut << formatCallDepthTrace(
                            matchedFn->m_callDepthTrace,
                            matchedFn->m_maxCallDepth,
                            matchedFn->m_infiniteCallDepth) << "\n";
                    }
                    if (request.m_contextConfig.m_includeDuplicateCode)
                    {
                        metricsOut << "duplicate_lines=" << matchedFn->m_duplicateLineCount << "\n";
                    }

                    // Merge trace symbols into 1-hop callee lookup if not already present
                    for (const std::string& traceSym : matchedFn->m_callDepthTrace)
                    {
                        if (traceSym != matchedFn->m_name &&
                            std::find(calleeNames.begin(), calleeNames.end(), traceSym) == calleeNames.end())
                        {
                            calleeNames.push_back(traceSym);
                        }
                    }
                }
            }
            else if (packet.m_scope == ContextScope::Class)
            {
                uint32_t classComplexity{ 0U };
                uint32_t classDupLines{ 0U };
                uint32_t maxDepth{ 0U };
                bool anyInfinite{ false };
                const std::vector<std::string>* deepestTrace{ nullptr };

                for (const GraphRagFunctionMetrics& fn : fm.m_functions)
                {
                    if (fn.m_startLine < scopeStartLine || fn.m_endLine > scopeEndLine) continue;
                    classComplexity += fn.m_cyclomaticComplexity;
                    classDupLines += fn.m_duplicateLineCount;
                    if (fn.m_infiniteCallDepth)
                    {
                        anyInfinite = true;
                        deepestTrace = &fn.m_callDepthTrace;
                    }
                    else if (!anyInfinite && fn.m_maxCallDepth >= maxDepth)
                    {
                        maxDepth = fn.m_maxCallDepth;
                        if (!fn.m_callDepthTrace.empty()) deepestTrace = &fn.m_callDepthTrace;
                    }
                }

                if (request.m_contextConfig.m_includeCodeComplexity)
                {
                    metricsOut << "class_total_complexity=" << classComplexity << "\n";
                }
                if (request.m_contextConfig.m_includeFunctionDepth)
                {
                    const std::vector<std::string> emptyTrace{};
                    metricsOut << formatCallDepthTrace(deepestTrace ? *deepestTrace : emptyTrace, maxDepth, anyInfinite) << "\n";
                }
                if (request.m_contextConfig.m_includeDuplicateCode)
                {
                    metricsOut << "class_duplicate_lines=" << classDupLines << "\n";
                }
            }
            else if (packet.m_scope == ContextScope::File)
            {
                if (request.m_contextConfig.m_includeCodeComplexity)
                {
                    metricsOut << "file_total_complexity=" << fm.m_totalComplexity << "\n";
                }
                if (request.m_contextConfig.m_includeDuplicateCode)
                {
                    metricsOut << "file_duplication_percent=" << std::fixed << std::setprecision(1) << fm.m_duplicationPercent << "%\n";
                }
                if (request.m_contextConfig.m_includeFunctionDepth && !fm.m_functions.empty())
                {
                    uint32_t maxDepth{ 0U };
                    bool anyInfinite{ false };
                    const std::vector<std::string>* deepestTrace{ nullptr };
                    for (const GraphRagFunctionMetrics& fn : fm.m_functions)
                    {
                        if (fn.m_infiniteCallDepth)
                        {
                            anyInfinite = true;
                            deepestTrace = &fn.m_callDepthTrace;
                        }
                        else if (!anyInfinite && fn.m_maxCallDepth >= maxDepth)
                        {
                            maxDepth = fn.m_maxCallDepth;
                            if (!fn.m_callDepthTrace.empty()) deepestTrace = &fn.m_callDepthTrace;
                        }
                    }
                    const std::vector<std::string> emptyTrace{};
                    metricsOut << formatCallDepthTrace(deepestTrace ? *deepestTrace : emptyTrace, maxDepth, anyInfinite) << "\n";
                }
            }

            packet.m_metricsContext = std::string{ trimContextWhitespace(metricsOut.str()) };
            packet.m_violationsContext = buildViolationsBlock(
                request.m_fileMetrics,
                request.m_contextConfig,
                packet.m_scope,
                packet.m_scopeName,
                scopeStartLine,
                scopeEndLine);
        }

        if (packet.m_scope == ContextScope::Function)
        {
            packet.m_calleeContext = buildCalleeSignaturesBlock(calleeNames, request.m_symbols);
        }

        // Assemble final prompt block
        std::ostringstream block{};
        if (packet.m_scope != ContextScope::None)
        {
            block << "[SPECTRE CONTEXT scope=" << formatContextScopeLabel(packet.m_scope);
            if (!packet.m_scopeName.empty()) block << " target=" << packet.m_scopeName;
            if (!request.m_filePath.empty()) block << " file=" << request.m_filePath;
            block << " line=" << packet.m_cursorLine << "]\n";

            if (!packet.m_metricsContext.empty())
            {
                block << "[METRICS]\n" << packet.m_metricsContext << "\n";
            }
            if (!packet.m_violationsContext.empty())
            {
                block << "[VIOLATIONS]\n" << packet.m_violationsContext << "\n";
            }
            if (!packet.m_calleeContext.empty())
            {
                block << "[CALLEE SIGNATURES]\n" << packet.m_calleeContext << "\n";
            }
            if (!packet.m_astContext.empty())
            {
                block << "[CODE]\n" << packet.m_astContext << "\n";
            }
        }

        const std::string rawBlock{ trimContextWhitespace(block.str()) };
        if (request.m_maxTokens > 0U)
        {
            packet.m_promptBlock = truncateContextToTokenBudget(rawBlock, request.m_maxTokens, packet.m_truncated);
        }
        else
        {
            packet.m_promptBlock = rawBlock;
        }
        packet.m_estimatedTokens = estimateTokenCountFallback(packet.m_promptBlock);
        return packet;
    }
    
    GraphRagFileMetrics buildGraphRagFileMetrics(
        const FileAnalysisResult& fileAnalysis,
        const std::vector<AnalysisViolation>& repoViolations,
        const std::string_view rootDir)
    {
        GraphRagFileMetrics out{};
        out.m_totalComplexity = fileAnalysis.m_totalComplexity;
        out.m_duplicationPercent = static_cast<float>(fileAnalysis.duplicationRatio() * 100.0);

        out.m_functions.reserve(fileAnalysis.m_functions.size());
        for (const FunctionMetrics& fn : fileAnalysis.m_functions)
        {
            uint32_t dupLinesInFn{ 0U };
            if (!fileAnalysis.m_duplicatedLines.empty() && fn.m_startLine > 0U && fn.m_endLine >= fn.m_startLine)
            {
                const auto lo{ std::lower_bound(
                    fileAnalysis.m_duplicatedLines.begin(),
                    fileAnalysis.m_duplicatedLines.end(),
                    fn.m_startLine) };
                const auto hi{ std::upper_bound(
                    lo,
                    fileAnalysis.m_duplicatedLines.end(),
                    fn.m_endLine) };
                dupLinesInFn = static_cast<uint32_t>(std::distance(lo, hi));
            }

            out.m_functions.push_back(GraphRagFunctionMetrics{
                fn.m_name,
                fn.m_startLine,
                fn.m_endLine,
                fn.m_cyclomaticComplexity,
                fn.hasInfiniteCallDepth() ? 0U : fn.m_maxCallDepth,
                fn.hasInfiniteCallDepth(),
                fn.m_callDepthTrace,
                dupLinesInFn
            });
        }

        const std::string targetNorm{ normalizeRelativePath(fileAnalysis.m_filePath, rootDir) };
        for (const AnalysisViolation& v : repoViolations)
        {
            if (!targetNorm.empty() && normalizeRelativePath(v.m_filePath, rootDir) != targetNorm)
            {
                continue;
            }
            out.m_violations.push_back(GraphRagViolation{
                v.m_kind,
                v.m_functionName,
                v.m_line,
                !v.m_detail.empty() ? v.m_detail : v.m_summary
            });
        }

        return out;
    }
}