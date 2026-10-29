#include "intelligence/ast_context.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_set>
#include <utility>

#include "intelligence/symbol_extractor.h"
#include "intelligence/symbol_lookup.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] bool isHorizontalSpace(const char ch) noexcept
        {
            return ch == ' ' || ch == '\t';
        }

        [[nodiscard]] std::string stripOuterBracesOrParens(std::string_view sv)
        {
            sv = trimSv(sv);
            while (sv.size() >= 2ULL &&
                   ((sv.front() == '{' && sv.back() == '}') ||
                    (sv.front() == '(' && sv.back() == ')')))
            {
                sv.remove_prefix(1ULL);
                sv.remove_suffix(1ULL);
                sv = trimSv(sv);
            }
            return std::string(sv);
        }

        void pushLocalIfNew(
            std::vector<LocalBinding>& outLocals,
            std::unordered_set<std::string>& seenNames,
            LocalBinding binding)
        {
            if (binding.m_name.empty()) return;
            if (!seenNames.insert(binding.m_name).second) return;
            binding.m_rawType = std::string(trimSv(binding.m_rawType));
            binding.m_initializerExpr = stripOuterBracesOrParens(binding.m_initializerExpr);
            outLocals.push_back(std::move(binding));
        }

        void extractParametersFromList(
            const TSNode paramList,
            const std::string_view src,
            std::vector<LocalBinding>& outLocals,
            std::unordered_set<std::string>& seenNames)
        {
            if (ts_node_is_null(paramList)) return;

            const uint32_t count{ ts_node_named_child_count(paramList) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode p{ ts_node_named_child(paramList, i) };
                const std::string_view pk{ ts_node_type(p) };
                const uint32_t lineNum{ ts_node_start_point(p).row + 1U };

                if (pk == "parameter_declaration" || pk == "optional_parameter_declaration")
                {
                    // C/C++/Go: type + declarator or name
                    const TSNode typeNode{ ts_node_child_by_field_name(p, "type", 4U) };
                    std::string rawType{ extractCCppReturnType(p, src) };
                    if (rawType.empty()) rawType = std::string(trimSv(nodeText(typeNode, src)));

                    const TSNode declNode{ ts_node_child_by_field_name(p, "declarator", 10U) };
                    TSNode nameNode{ unwrapVariableDeclaratorName(declNode) };
                    if (ts_node_is_null(nameNode))
                    {
                        nameNode = ts_node_child_by_field_name(p, "name", 4U);
                    }
                    if (ts_node_is_null(nameNode))
                    {
                        nameNode = findFirstNamedChildOfType(p, "identifier");
                    }

                    pushLocalIfNew(outLocals, seenNames, LocalBinding{
                        std::string(trimSv(nodeText(nameNode, src))),
                        std::move(rawType),
                        "",
                        SymbolKind::Parameter,
                        lineNum
                    });
                }
                else if (pk == "formal_parameter" || pk == "parameter" || pk == "spread_parameter")
                {
                    // Java, C#, Rust
                    TSNode nameNode{ ts_node_child_by_field_name(p, "name", 4U) };
                    if (ts_node_is_null(nameNode)) nameNode = ts_node_child_by_field_name(p, "pattern", 7U);
                    if (ts_node_is_null(nameNode)) nameNode = findFirstNamedChildOfType(p, "identifier");
                    const TSNode typeNode{ ts_node_child_by_field_name(p, "type", 4U) };

                    pushLocalIfNew(outLocals, seenNames, LocalBinding{
                        std::string(trimSv(nodeText(nameNode, src))),
                        std::string(trimSv(nodeText(typeNode, src))),
                        "",
                        SymbolKind::Parameter,
                        lineNum
                    });
                }
                else if (pk == "typed_parameter" || pk == "typed_default_parameter" || pk == "default_parameter")
                {
                    // Python
                    TSNode nameNode{ ts_node_child_by_field_name(p, "name", 4U) };
                    if (ts_node_is_null(nameNode)) nameNode = findFirstNamedChildOfType(p, "identifier");
                    const TSNode typeNode{ ts_node_child_by_field_name(p, "type", 4U) };

                    pushLocalIfNew(outLocals, seenNames, LocalBinding{
                        std::string(trimSv(nodeText(nameNode, src))),
                        std::string(trimSv(nodeText(typeNode, src))),
                        "",
                        SymbolKind::Parameter,
                        lineNum
                    });
                }
                else if (pk == "identifier")
                {
                    // JS / untyped Python
                    const std::string name{ trimSv(nodeText(p, src)) };
                    if (name != "self" && name != "cls")
                    {
                        pushLocalIfNew(outLocals, seenNames, LocalBinding{
                            name,
                            "",
                            "",
                            SymbolKind::Parameter,
                            lineNum
                        });
                    }
                }
            }
        }

        void extractLocalFromStatement(
            const TSNode stmt,
            const std::string_view src,
            const size_t cursorByteOffset,
            std::vector<LocalBinding>& outLocals,
            std::unordered_set<std::string>& seenNames)
        {
            if (ts_node_is_null(stmt)) return;
            const std::string_view kind{ ts_node_type(stmt) };
            const uint32_t lineNum{ ts_node_start_point(stmt).row + 1U };

            auto isBeforeCursor = [cursorByteOffset](const TSNode n) noexcept -> bool {
                return !ts_node_is_null(n) && static_cast<size_t>(ts_node_start_byte(n)) < cursorByteOffset;
            };

            // C / C++: declaration
            if (kind == "declaration")
            {
                const TSNode typeNode{ ts_node_child_by_field_name(stmt, "type", 4U) };
                const std::string baseType{ trimSv(nodeText(typeNode, src)) };

                auto decorateType = [&](const TSNode decl) -> std::string {
                    std::string result{ baseType };
                    if (isNodeType(decl, "pointer_declarator"))
                    {
                        result.push_back('*');
                    }
                    else if (isNodeType(decl, "reference_declarator"))
                    {
                        const std::string_view refText{ nodeText(decl, src) };
                        result.append(refText.starts_with("&&") ? "&&" : "&");
                    }
                    return result;
                };

                const uint32_t cc{ ts_node_named_child_count(stmt) };
                for (uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode child{ ts_node_named_child(stmt, i) };
                    if (!ts_node_is_null(findFunctionDeclarator(child))) continue;

                    if (isNodeType(child, "init_declarator"))
                    {
                        const TSNode decl{ ts_node_child_by_field_name(child, "declarator", 10U) };
                        const TSNode val{ ts_node_child_by_field_name(child, "value", 5U) };
                        const TSNode nameNode{ unwrapVariableDeclaratorName(decl) };
                        if (!isBeforeCursor(nameNode)) continue;

                        pushLocalIfNew(outLocals, seenNames, LocalBinding{
                            std::string(trimSv(nodeText(nameNode, src))),
                            decorateType(decl),
                            std::string(trimSv(nodeText(val, src))),
                            SymbolKind::LocalVariable,
                            lineNum
                        });
                    }
                    else
                    {
                        const TSNode nameNode{ unwrapVariableDeclaratorName(child) };
                        if (isBeforeCursor(nameNode) && isNodeType(nameNode, "identifier"))
                        {
                            pushLocalIfNew(outLocals, seenNames, LocalBinding{
                                std::string(trimSv(nodeText(nameNode, src))),
                                decorateType(child),
                                "",
                                SymbolKind::LocalVariable,
                                lineNum
                            });
                        }
                    }
                }
                return;
            }

            // Rust: let_declaration
            if (kind == "let_declaration")
            {
                const TSNode pat{ ts_node_child_by_field_name(stmt, "pattern", 7U) };
                if (!isBeforeCursor(pat)) return;
                const TSNode typeNode{ ts_node_child_by_field_name(stmt, "type", 4U) };
                const TSNode valNode{ ts_node_child_by_field_name(stmt, "value", 5U) };
                pushLocalIfNew(outLocals, seenNames, LocalBinding{
                    std::string(trimSv(nodeText(pat, src))),
                    std::string(trimSv(nodeText(typeNode, src))),
                    std::string(trimSv(nodeText(valNode, src))),
                    SymbolKind::LocalVariable,
                    lineNum
                });
                return;
            }

            // Go: short_var_declaration (`x := expr`) or var_declaration
            if (kind == "short_var_declaration")
            {
                const TSNode left{ ts_node_child_by_field_name(stmt, "left", 4U) };
                const TSNode right{ ts_node_child_by_field_name(stmt, "right", 5U) };
                const TSNode nameNode{ findFirstNamedChildOfType(left, "identifier") };
                if (!isBeforeCursor(nameNode)) return;
                pushLocalIfNew(outLocals, seenNames, LocalBinding{
                    std::string(trimSv(nodeText(nameNode, src))),
                    "",
                    std::string(trimSv(nodeText(right, src))),
                    SymbolKind::LocalVariable,
                    lineNum
                });
                return;
            }

            if (kind == "var_declaration")
            {
                const TSNode spec{ findFirstNamedChildOfType(stmt, "var_spec") };
                if (!ts_node_is_null(spec))
                {
                    const TSNode nameNode{ ts_node_child_by_field_name(spec, "name", 4U) };
                    if (!isBeforeCursor(nameNode)) return;
                    const TSNode typeNode{ ts_node_child_by_field_name(spec, "type", 4U) };
                    const TSNode valNode{ ts_node_child_by_field_name(spec, "value", 5U) };
                    pushLocalIfNew(outLocals, seenNames, LocalBinding{
                        std::string(trimSv(nodeText(nameNode, src))),
                        std::string(trimSv(nodeText(typeNode, src))),
                        std::string(trimSv(nodeText(valNode, src))),
                        SymbolKind::LocalVariable,
                        lineNum
                    });
                }
                return;
            }

            // Java / C# / JS local declarations
            if (kind == "local_variable_declaration" || kind == "lexical_declaration" ||
                kind == "variable_declaration" || kind == "local_declaration_statement")
            {
                TSNode container{ stmt };
                if (kind == "local_declaration_statement")
                {
                    const TSNode inner{ findFirstNamedChildOfType(stmt, "variable_declaration") };
                    if (!ts_node_is_null(inner)) container = inner;
                }

                const TSNode typeNode{ ts_node_child_by_field_name(container, "type", 4U) };
                const std::string rawType{ trimSv(nodeText(typeNode, src)) };

                const uint32_t cc{ ts_node_named_child_count(container) };
                for (uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode child{ ts_node_named_child(container, i) };
                    if (!isNodeType(child, "variable_declarator")) continue;

                    TSNode nameNode{ ts_node_child_by_field_name(child, "name", 4U) };
                    if (ts_node_is_null(nameNode)) nameNode = findFirstNamedChildOfType(child, "identifier");
                    if (!isBeforeCursor(nameNode)) continue;
                    const TSNode valNode{ ts_node_child_by_field_name(child, "value", 5U) };

                    pushLocalIfNew(outLocals, seenNames, LocalBinding{
                        std::string(trimSv(nodeText(nameNode, src))),
                        rawType,
                        std::string(trimSv(nodeText(valNode, src))),
                        SymbolKind::LocalVariable,
                        lineNum
                    });
                }
                return;
            }

            // Python: expression_statement -> assignment
            if (kind == "expression_statement")
            {
                const TSNode assign{ findFirstNamedChildOfType(stmt, "assignment") };
                if (!ts_node_is_null(assign))
                {
                    const TSNode left{ ts_node_child_by_field_name(assign, "left", 4U) };
                    if (isNodeType(left, "identifier") && isBeforeCursor(left))
                    {
                        const TSNode typeNode{ ts_node_child_by_field_name(assign, "type", 4U) };
                        const TSNode rightNode{ ts_node_child_by_field_name(assign, "right", 5U) };
                        pushLocalIfNew(outLocals, seenNames, LocalBinding{
                            std::string(trimSv(nodeText(left, src))),
                            std::string(trimSv(nodeText(typeNode, src))),
                            std::string(trimSv(nodeText(rightNode, src))),
                            SymbolKind::LocalVariable,
                            lineNum
                        });
                    }
                }
            }
        }

        void resolveReceiverExpressionImpl(
            const std::string_view receiverExpr,
            const CompletionTrigger trigger,
            const AstContext& context,
            const RepoSymbolIndex* index,
            std::vector<CandidateType>& outCandidates,
            const uint32_t depthRemaining)
        {
            const std::string_view trimmed{ trimSv(receiverExpr) };
            if (trimmed.empty() || depthRemaining == 0U) return;

            if (trigger == CompletionTrigger::ScopeResolution)
            {
                appendCandidateType(outCandidates, extractShortTypeName(trimmed), true);
                return;
            }

            const std::vector<ReceiverSegment> chain{ splitReceiverChain(trimmed) };
            if (chain.empty()) return;

            std::vector<CandidateType> currentTypes;

            // --- Segment 0 ---
            const ReceiverSegment& first{ chain.front() };
            const CompletionTrigger firstOp{
                (chain.size() > 1ULL) ? chain[1].m_opBefore : trigger
            };

            if (first.m_name == "this" || first.m_name == "self" || first.m_name == "Self")
            {
                appendCandidateType(currentTypes, context.m_enclosingType, true);
            }
            else
            {
                // 1. Local variables & parameters
                bool matchedLocal{ false };
                for (const LocalBinding& loc : context.m_locals)
                {
                    if (loc.m_name != first.m_name) continue;
                    matchedLocal = true;

                    const bool isInferred{
                        loc.m_rawType.empty() ||
                        loc.m_rawType == "auto" ||
                        loc.m_rawType == "const auto" ||
                        loc.m_rawType == "auto&" ||
                        loc.m_rawType == "const auto&" ||
                        loc.m_rawType == "auto*" ||
                        loc.m_rawType == "var"
                    };

                    if (!isInferred)
                    {
                        extractCandidateTypeNames(loc.m_rawType, firstOp, currentTypes);
                    }
                    else if (!loc.m_initializerExpr.empty())
                    {
                        resolveReceiverExpressionImpl(
                            loc.m_initializerExpr,
                            firstOp,
                            context,
                            index,
                            currentTypes,
                            depthRemaining - 1U
                        );
                    }
                    break;
                }

                // 2. Active file symbols (enclosing members, free functions, or type names)
                if (!matchedLocal)
                {
                    for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                    {
                        if (sym.m_name != first.m_name) continue;
                        if (sym.m_kind == SymbolKind::ClassOrStruct)
                        {
                            appendCandidateType(currentTypes, sym.m_name, true);
                        }
                        else if (!sym.m_returnType.empty() &&
                                 (sym.m_ownerType.empty() || sym.m_ownerType == context.m_enclosingType))
                        {
                            extractCandidateTypeNames(sym.m_returnType, firstOp, currentTypes);
                        }
                    }
                }

                // 3. RepoSymbolIndex fallback (enclosing class members + repo-wide definitions)
                if (index)
                {
                    if (!context.m_enclosingType.empty() && !matchedLocal)
                    {
                        const auto ownMembers{ index->getMembersOfType(context.m_enclosingType, true) };
                        for (const MemberMatch& mm : ownMembers)
                        {
                            if (mm.m_symbol.m_name == first.m_name && !mm.m_symbol.m_returnType.empty())
                            {
                                extractCandidateTypeNames(mm.m_symbol.m_returnType, firstOp, currentTypes);
                            }
                        }
                    }

                    if (currentTypes.empty())
                    {
                        const auto defs{ index->getDefinitionsByName(first.m_name) };
                        for (const IndexedSymbol& sym : defs)
                        {
                            if (sym.m_kind == SymbolKind::ClassOrStruct)
                            {
                                appendCandidateType(currentTypes, sym.m_name, true);
                            }
                            else if (!sym.m_returnType.empty())
                            {
                                extractCandidateTypeNames(sym.m_returnType, firstOp, currentTypes);
                            }
                        }
                    }
                }
            }

            // --- Subsequent Chained Segments ---
            for (size_t i{ 1ULL }; i < chain.size(); ++i)
            {
                const ReceiverSegment& seg{ chain[i] };
                const CompletionTrigger nextOp{
                    (i + 1ULL < chain.size()) ? chain[i + 1ULL].m_opBefore : trigger
                };

                std::vector<CandidateType> nextTypes;

                for (const CandidateType& cand : currentTypes)
                {
                    for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                    {
                        if (sym.m_ownerType == cand.m_typeName &&
                            sym.m_name == seg.m_name &&
                            !sym.m_returnType.empty())
                        {
                            extractCandidateTypeNames(sym.m_returnType, nextOp, nextTypes);
                        }
                    }

                    if (index)
                    {
                        const auto members{ index->getMembersOfType(cand.m_typeName, true) };
                        for (const MemberMatch& mm : members)
                        {
                            if (mm.m_symbol.m_name == seg.m_name && !mm.m_symbol.m_returnType.empty())
                            {
                                extractCandidateTypeNames(mm.m_symbol.m_returnType, nextOp, nextTypes);
                            }
                        }
                    }
                }

                // Ambiguous/heuristic fallback: if receiver type was unknown, match any repo member/fn with seg.m_name
                if (nextTypes.empty() && index)
                {
                    const auto defs{ index->getDefinitionsByName(seg.m_name) };
                    for (const IndexedSymbol& sym : defs)
                    {
                        if (!sym.m_returnType.empty())
                        {
                            std::vector<CandidateType> heuristic;
                            extractCandidateTypeNames(sym.m_returnType, nextOp, heuristic);
                            for (const CandidateType& h : heuristic)
                            {
                                appendCandidateType(nextTypes, h.m_typeName, false);
                            }
                        }
                    }
                }

                currentTypes = std::move(nextTypes);
                if (currentTypes.empty()) break;
            }

            for (const CandidateType& ct : currentTypes)
            {
                appendCandidateType(outCandidates, ct.m_typeName, ct.m_isPrimary);
            }
        }
    } // namespace

    // =========================================================================
    // Lexical Trigger, Prefix & Receiver Extraction
    // =========================================================================

    std::string extractReceiverExpression(
        const std::string_view source,
        const size_t operatorStart)
    {
        if (source.empty() || operatorStart == 0ULL) return {};

        size_t end{ std::min(operatorStart, source.size()) };
        while (end > 0ULL && isHorizontalSpace(source[end - 1ULL]))
        {
            --end;
        }
        if (end == 0ULL) return {};

        size_t pos{ end };
        int parenDepth{ 0 };
        int bracketDepth{ 0 };

        while (pos > 0ULL)
        {
            const char ch{ source[pos - 1ULL] };

            if (ch == ')')
            {
                ++parenDepth;
                --pos;
                continue;
            }
            if (ch == '(')
            {
                if (parenDepth == 0) break;
                --parenDepth;
                --pos;
                continue;
            }
            if (ch == ']')
            {
                ++bracketDepth;
                --pos;
                continue;
            }
            if (ch == '[')
            {
                if (bracketDepth == 0) break;
                --bracketDepth;
                --pos;
                continue;
            }

            if (parenDepth > 0 || bracketDepth > 0)
            {
                if (ch == '\n') break;
                --pos;
                continue;
            }

            if (isIdentifierChar(ch) || ch == '.' || ch == '~')
            {
                --pos;
                continue;
            }
            if (ch == '>' && pos >= 2ULL && source[pos - 2ULL] == '-')
            {
                pos -= 2ULL;
                continue;
            }
            if (ch == ':' && pos >= 2ULL && source[pos - 2ULL] == ':')
            {
                pos -= 2ULL;
                continue;
            }
            break;
        }

        if (parenDepth != 0 || bracketDepth != 0 || pos >= end) return {};
        return std::string(trimSv(source.substr(pos, end - pos)));
    }

    void detectCompletionTrigger(
        const std::string_view source,
        const size_t cursorByteOffset,
        AstContext& outContext)
    {
        const size_t clampedCursor{ std::min(cursorByteOffset, source.size()) };
        size_t start{ clampedCursor };
        while (start > 0ULL && isIdentifierChar(source[start - 1ULL]))
        {
            --start;
        }

        outContext.m_replaceStart = start;
        outContext.m_replaceEnd = clampedCursor;
        outContext.m_prefix = std::string(source.substr(start, clampedCursor - start));
        outContext.m_trigger = CompletionTrigger::Untyped;
        outContext.m_receiverExpr.clear();

        size_t opEnd{ start };
        while (opEnd > 0ULL && isHorizontalSpace(source[opEnd - 1ULL]))
        {
            --opEnd;
        }

        if (opEnd >= 2ULL && source[opEnd - 2ULL] == '-' && source[opEnd - 1ULL] == '>')
        {
            outContext.m_trigger = CompletionTrigger::MemberArrow;
            outContext.m_receiverExpr = extractReceiverExpression(source, opEnd - 2ULL);
        }
        else if (opEnd >= 2ULL && source[opEnd - 2ULL] == ':' && source[opEnd - 1ULL] == ':')
        {
            outContext.m_trigger = CompletionTrigger::ScopeResolution;
            outContext.m_receiverExpr = extractReceiverExpression(source, opEnd - 2ULL);
        }
        else if (opEnd >= 1ULL && source[opEnd - 1ULL] == '.')
        {
            // Ignore range/ellipsis operators ("..", "...")
            if (opEnd >= 2ULL && source[opEnd - 2ULL] == '.')
            {
                return;
            }
            outContext.m_trigger = CompletionTrigger::MemberDot;
            outContext.m_receiverExpr = extractReceiverExpression(source, opEnd - 1ULL);
        }
    }

    std::vector<ReceiverSegment> splitReceiverChain(const std::string_view receiverExpr)
    {
        std::vector<ReceiverSegment> segments;
        const std::string_view trimmed{ trimSv(receiverExpr) };
        if (trimmed.empty()) return segments;

        size_t pos{ 0ULL };
        CompletionTrigger pendingOp{ CompletionTrigger::Untyped };

        while (pos < trimmed.size())
        {
            while (pos < trimmed.size() && isHorizontalSpace(trimmed[pos])) ++pos;
            if (pos >= trimmed.size()) break;

            const size_t segStart{ pos };
            int parenDepth{ 0 };
            int bracketDepth{ 0 };

            while (pos < trimmed.size())
            {
                const char ch{ trimmed[pos] };
                if (ch == '(') { ++parenDepth; ++pos; continue; }
                if (ch == ')') { if (parenDepth > 0) --parenDepth; ++pos; continue; }
                if (ch == '[') { ++bracketDepth; ++pos; continue; }
                if (ch == ']') { if (bracketDepth > 0) --bracketDepth; ++pos; continue; }

                if (parenDepth == 0 && bracketDepth == 0)
                {
                    if (ch == '.') break;
                    if (ch == '-' && pos + 1ULL < trimmed.size() && trimmed[pos + 1ULL] == '>') break;
                    if (ch == ':' && pos + 1ULL < trimmed.size() && trimmed[pos + 1ULL] == ':') break;
                }
                ++pos;
            }

            std::string_view rawSeg{ trimSv(trimmed.substr(segStart, pos - segStart)) };
            bool isCall{ false };
            const size_t parenPos{ rawSeg.find('(') };
            if (parenPos != std::string_view::npos)
            {
                isCall = true;
                rawSeg = trimSv(rawSeg.substr(0ULL, parenPos));
            }
            const size_t bracketPos{ rawSeg.find('[') };
            if (bracketPos != std::string_view::npos)
            {
                rawSeg = trimSv(rawSeg.substr(0ULL, bracketPos));
            }

            if (!rawSeg.empty())
            {
                segments.push_back(ReceiverSegment{ std::string(rawSeg), isCall, pendingOp });
            }

            if (pos < trimmed.size())
            {
                if (trimmed[pos] == '.')
                {
                    pendingOp = CompletionTrigger::MemberDot;
                    ++pos;
                }
                else if (trimmed[pos] == '-' && pos + 1ULL < trimmed.size() && trimmed[pos + 1ULL] == '>')
                {
                    pendingOp = CompletionTrigger::MemberArrow;
                    pos += 2ULL;
                }
                else if (trimmed[pos] == ':' && pos + 1ULL < trimmed.size() && trimmed[pos + 1ULL] == ':')
                {
                    pendingOp = CompletionTrigger::ScopeResolution;
                    pos += 2ULL;
                }
                else
                {
                    ++pos;
                }
            }
        }

        return segments;
    }

    // =========================================================================
    // Candidate Type Parsing
    // =========================================================================

    bool isIgnoredTypeKeyword(const std::string_view token) noexcept
    {
        if (token.empty()) return true;
        if (std::isdigit(static_cast<unsigned char>(token.front())) != 0) return true;

        static constexpr std::array<std::string_view, 52> kIgnored{{
            "auto", "bool", "byte", "char", "class", "const", "constexpr", "def",
            "double", "enum", "extern", "f32", "f64", "false", "float", "fn",
            "func", "i16", "i32", "i64", "i8", "inline", "int", "int16_t",
            "int32_t", "int64_t", "int8_t", "isize", "let", "long", "mut",
            "mutable", "None", "null", "nullptr", "private", "protected", "pub",
            "public", "ref", "short", "signed", "size_t", "static", "struct",
            "true", "typename", "u16", "u32", "u64", "u8", "void"
        }};

        return std::binary_search(kIgnored.begin(), kIgnored.end(), token) ||
               token == "uint8_t" || token == "uint16_t" || token == "uint32_t" ||
               token == "uint64_t" || token == "unsigned" || token == "usize" ||
               token == "var" || token == "virtual" || token == "volatile" ||
               token == "ptrdiff_t" || token == "union";
    }

    void appendCandidateType(
        std::vector<CandidateType>& outCandidates,
        const std::string_view typeName,
        const bool isPrimary)
    {
        const std::string_view trimmed{ trimSv(typeName) };
        if (trimmed.empty() || isIgnoredTypeKeyword(trimmed)) return;

        for (CandidateType& existing : outCandidates)
        {
            if (existing.m_typeName == trimmed)
            {
                if (isPrimary) existing.m_isPrimary = true;
                return;
            }
        }

        outCandidates.push_back(CandidateType{ std::string(trimmed), isPrimary });
    }

    void extractCandidateTypeNames(
        std::string_view rawType,
        const CompletionTrigger trigger,
        std::vector<CandidateType>& outCandidates)
    {
        rawType = trimSv(rawType);
        if (rawType.empty()) return;

        // Check for template / generic delimiters `<...>` or `[...]`
        size_t openPos{ rawType.find('<') };
        char openCh{ '<' };
        char closeCh{ '>' };
        if (openPos == std::string_view::npos)
        {
            openPos = rawType.find('[');
            openCh = '[';
            closeCh = ']';
        }

        if (openPos == std::string_view::npos)
        {
            appendCandidateType(outCandidates, extractShortTypeName(rawType), true);
            return;
        }

        const std::string outerName{ extractShortTypeName(rawType.substr(0ULL, openPos)) };

        // Locate matching closing delimiter
        size_t closePos{ std::string_view::npos };
        int depth{ 0 };
        for (size_t i{ openPos }; i < rawType.size(); ++i)
        {
            if (rawType[i] == openCh) ++depth;
            else if (rawType[i] == closeCh)
            {
                --depth;
                if (depth == 0)
                {
                    closePos = i;
                    break;
                }
            }
        }

        const bool preferInner{ trigger == CompletionTrigger::MemberArrow };
        if (!preferInner)
        {
            appendCandidateType(outCandidates, outerName, true);
        }

        if (closePos != std::string_view::npos && closePos > openPos + 1ULL)
        {
            const std::string_view inner{ rawType.substr(openPos + 1ULL, closePos - openPos - 1ULL) };
            size_t argStart{ 0ULL };
            int argDepth{ 0 };

            for (size_t i{ 0ULL }; i <= inner.size(); ++i)
            {
                if (i < inner.size())
                {
                    if (inner[i] == '<' || inner[i] == '[' || inner[i] == '(') ++argDepth;
                    else if (inner[i] == '>' || inner[i] == ']' || inner[i] == ')') --argDepth;
                }

                if (i == inner.size() || (inner[i] == ',' && argDepth == 0))
                {
                    const std::string_view arg{ trimSv(inner.substr(argStart, i - argStart)) };
                    if (!arg.empty())
                    {
                        std::vector<CandidateType> argTypes;
                        extractCandidateTypeNames(arg, trigger, argTypes);
                        for (const CandidateType& ct : argTypes)
                        {
                            appendCandidateType(outCandidates, ct.m_typeName, preferInner && ct.m_isPrimary);
                        }
                    }
                    argStart = i + 1ULL;
                }
            }
        }

        if (preferInner)
        {
            appendCandidateType(outCandidates, outerName, false);
        }
    }

    // =========================================================================
    // Error-Tolerant Tree-Sitter Scope Walk
    // =========================================================================

    TSNode findAnchorNodeAtCursor(const TSNode root, const size_t cursorByteOffset) noexcept
    {
        if (ts_node_is_null(root)) return TSNode{};

        const uint32_t rootEnd{ ts_node_end_byte(root) };
        if (rootEnd == 0U) return root;

        auto probe = [root](const uint32_t bytePos) noexcept -> TSNode {
            TSNode node{ ts_node_descendant_for_byte_range(root, bytePos, bytePos) };
            if (ts_node_is_null(node)) return root;
            while (!ts_node_is_null(node) && ts_node_is_error(node))
            {
                const TSNode parent{ ts_node_parent(node) };
                if (ts_node_is_null(parent)) break;
                node = parent;
            }
            return node;
        };

        const uint32_t probeByte{
            (cursorByteOffset >= static_cast<size_t>(rootEnd))
                ? (rootEnd - 1U)
                : static_cast<uint32_t>(cursorByteOffset)
        };

        TSNode node{ probe(probeByte) };

        // When the cursor sits on a trailing newline (e.g. Python indentation blocks),
        // probeByte belongs to the root module; step back one byte into the active scope.
        if (ts_node_eq(node, root) && probeByte > 0U)
        {
            const TSNode prevNode{ probe(probeByte - 1U) };
            if (!ts_node_is_null(prevNode) && !ts_node_eq(prevNode, root))
            {
                return prevNode;
            }
        }

        return node;
    }

    std::string findEnclosingTypeName(
        TSNode anchor,
        const std::string_view source,
        const Language lang)
    {
        if (ts_node_is_null(anchor) || source.empty()) return {};

        TSNode curr{ anchor };
        while (!ts_node_is_null(curr))
        {
            const std::string_view kind{ ts_node_type(curr) };

            if (lang == Language::C || lang == Language::Cpp)
            {
                if (kind == "class_specifier" || kind == "struct_specifier" || kind == "union_specifier")
                {
                    const TSNode nameNode{ ts_node_child_by_field_name(curr, "name", 4U) };
                    const std::string name{ extractShortTypeName(nodeText(nameNode, source)) };
                    if (!name.empty()) return name;
                }
                else if (kind == "function_definition")
                {
                    // Out-of-line C++ method: `void Window::render() { ... }`
                    const TSNode decl{ ts_node_child_by_field_name(curr, "declarator", 10U) };
                    const TSNode funcDecl{ findFunctionDeclarator(decl) };
                    if (!ts_node_is_null(funcDecl))
                    {
                        TSNode nameNode{};
                        std::string fnName;
                        std::string owner;
                        extractCCppFunctionName(funcDecl, source, "", nameNode, fnName, owner);
                        if (!owner.empty()) return owner;
                    }
                }
            }
            else if (lang == Language::Go)
            {
                if (kind == "method_declaration")
                {
                    const TSNode recv{ ts_node_child_by_field_name(curr, "receiver", 8U) };
                    const std::string owner{ extractGoReceiverType(recv, source) };
                    if (!owner.empty()) return owner;
                }
                else if (kind == "type_spec")
                {
                    const TSNode nameNode{ ts_node_child_by_field_name(curr, "name", 4U) };
                    const std::string name{ trimSv(nodeText(nameNode, source)) };
                    if (!name.empty()) return name;
                }
            }
            else if (lang == Language::Rust)
            {
                if (kind == "impl_item")
                {
                    const TSNode typeNode{ ts_node_child_by_field_name(curr, "type", 4U) };
                    const std::string name{ extractShortTypeName(nodeText(typeNode, source)) };
                    if (!name.empty()) return name;
                }
                else if (kind == "trait_item" || kind == "struct_item" || kind == "enum_item")
                {
                    const TSNode nameNode{ ts_node_child_by_field_name(curr, "name", 4U) };
                    const std::string name{ trimSv(nodeText(nameNode, source)) };
                    if (!name.empty()) return name;
                }
            }
            else if (lang == Language::Proto)
            {
                if (kind == "message" || kind == "service" || kind == "enum")
                {
                    const std::string_view fieldKind{
                        (kind == "message") ? "message_name"
                                            : ((kind == "service") ? "service_name" : "enum_name")
                    };
                    const TSNode nameNode{ findFirstNamedChildOfType(curr, fieldKind) };
                    const std::string name{ trimSv(nodeText(nameNode, source)) };
                    if (!name.empty()) return name;
                }
            }
            else
            {
                // JS, Java, C#, Python
                if (kind == "class_declaration" || kind == "class" ||
                    kind == "struct_declaration" || kind == "interface_declaration" ||
                    kind == "enum_declaration" || kind == "record_declaration" ||
                    kind == "class_definition")
                {
                    const TSNode nameNode{ ts_node_child_by_field_name(curr, "name", 4U) };
                    const std::string name{ trimSv(nodeText(nameNode, source)) };
                    if (!name.empty()) return name;
                }
            }

            curr = ts_node_parent(curr);
        }

        return {};
    }

    void collectEnclosingLocals(
        const TSNode anchor,
        const std::string_view source,
        const Language lang,
        const size_t cursorByteOffset,
        std::vector<LocalBinding>& outLocals)
    {
        outLocals.clear();
        if (ts_node_is_null(anchor) || source.empty() || lang == Language::Proto) return;

        std::unordered_set<std::string> seenNames;
        TSNode curr{ anchor };

        auto scanErrorNode = [&](auto& self, const TSNode errNode, const uint32_t depth) -> void {
            const uint32_t ec{ ts_node_named_child_count(errNode) };
            for (uint32_t i{ 0U }; i < ec; ++i)
            {
                const TSNode child{ ts_node_named_child(errNode, i) };
                if (static_cast<size_t>(ts_node_start_byte(child)) >= cursorByteOffset) break;

                if (isNodeType(child, "function_declarator"))
                {
                    const TSNode params{ ts_node_child_by_field_name(child, "parameters", 10U) };
                    extractParametersFromList(params, source, outLocals, seenNames);
                }
                else if (isNodeType(child, "parameter_list") || isNodeType(child, "formal_parameters"))
                {
                    extractParametersFromList(child, source, outLocals, seenNames);
                }
                else if (isNodeType(child, "declaration") || isNodeType(child, "init_declarator"))
                {
                    const TSNode decl{ ts_node_child_by_field_name(child, "declarator", 10U) };
                    const TSNode funcDecl{ findFunctionDeclarator(decl) };
                    if (!ts_node_is_null(funcDecl))
                    {
                        const TSNode params{ ts_node_child_by_field_name(funcDecl, "parameters", 10U) };
                        extractParametersFromList(params, source, outLocals, seenNames);
                    }
                    else if (isNodeType(child, "declaration"))
                    {
                        extractLocalFromStatement(child, source, cursorByteOffset, outLocals, seenNames);
                    }
                }
                else if (depth > 0U && (ts_node_is_error(child) || isNodeType(child, "function_definition")))
                {
                    self(self, child, depth - 1U);
                }
                else
                {
                    extractLocalFromStatement(child, source, cursorByteOffset, outLocals, seenNames);
                }
            }
        };

        while (!ts_node_is_null(curr))
        {
            const std::string_view kind{ ts_node_type(curr) };

            if (kind == "ERROR")
            {
                scanErrorNode(scanErrorNode, curr, 4U);
            }
            else if (kind == "compound_statement" || kind == "block" ||
                     kind == "statement_block" || kind == "statement_list")
            {
                const uint32_t cc{ ts_node_named_child_count(curr) };
                for (uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode child{ ts_node_named_child(curr, i) };
                    if (static_cast<size_t>(ts_node_start_byte(child)) >= cursorByteOffset) break;
                    if (ts_node_is_error(child))
                    {
                        scanErrorNode(scanErrorNode, child, 4U);
                    }
                    else
                    {
                        extractLocalFromStatement(child, source, cursorByteOffset, outLocals, seenNames);
                    }
                }

                // Recover parameters if a broken function header split into a preceding ERROR sibling
                const TSNode prevSib{ ts_node_prev_named_sibling(curr) };
                if (!ts_node_is_null(prevSib) && ts_node_is_error(prevSib))
                {
                    scanErrorNode(scanErrorNode, prevSib, 4U);
                }
            }
            else if (kind == "declaration" || kind == "init_declarator")
            {
                // Recover parameters when a function body without ';' parses as an initializer_list
                const TSNode decl{ ts_node_child_by_field_name(curr, "declarator", 10U) };
                const TSNode funcDecl{ findFunctionDeclarator(decl) };
                if (!ts_node_is_null(funcDecl))
                {
                    const TSNode params{ ts_node_child_by_field_name(funcDecl, "parameters", 10U) };
                    extractParametersFromList(params, source, outLocals, seenNames);
                }
            }

            // Recover parameters/locals if the cursor's enclosing function collapsed into a top-level ERROR node
            if (kind == "translation_unit" || kind == "program" || kind == "source_file")
            {
                const uint32_t cc{ ts_node_named_child_count(curr) };
                for (uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode child{ ts_node_named_child(curr, i) };
                    if (ts_node_is_error(child) &&
                        static_cast<size_t>(ts_node_start_byte(child)) <= cursorByteOffset &&
                        cursorByteOffset <= static_cast<size_t>(ts_node_end_byte(child)))
                    {
                        scanErrorNode(scanErrorNode, child, 4U);
                    }
                }
            }

            // Enclosing loop initializers (e.g. `for (int i = 0; ...)`)
            if (kind == "for_statement" || kind == "for_range_loop")
            {
                const TSNode initNode{ ts_node_child_by_field_name(curr, "initializer", 11U) };
                if (!ts_node_is_null(initNode) &&
                    static_cast<size_t>(ts_node_start_byte(initNode)) < cursorByteOffset)
                {
                    extractLocalFromStatement(initNode, source, cursorByteOffset, outLocals, seenNames);
                }
                const TSNode declNode{ ts_node_child_by_field_name(curr, "declarator", 10U) };
                const TSNode typeNode{ ts_node_child_by_field_name(curr, "type", 4U) };
                if (!ts_node_is_null(declNode) && !ts_node_is_null(typeNode))
                {
                    const TSNode nameNode{ unwrapVariableDeclaratorName(declNode) };
                    pushLocalIfNew(outLocals, seenNames, LocalBinding{
                        std::string(trimSv(nodeText(nameNode, source))),
                        std::string(trimSv(nodeText(typeNode, source))),
                        "",
                        SymbolKind::LocalVariable,
                        ts_node_start_point(curr).row + 1U
                    });
                }
            }

            // Function / method parameter lists
            if (kind == "function_definition" || kind == "function_declaration" ||
                kind == "method_declaration" || kind == "method_definition" ||
                kind == "constructor_declaration" || kind == "function_item" ||
                kind == "lambda_expression" || kind == "arrow_function")
            {
                TSNode params{ ts_node_child_by_field_name(curr, "parameters", 10U) };
                if (ts_node_is_null(params))
                {
                    const TSNode decl{ ts_node_child_by_field_name(curr, "declarator", 10U) };
                    const TSNode funcDecl{ findFunctionDeclarator(decl) };
                    if (!ts_node_is_null(funcDecl))
                    {
                        params = ts_node_child_by_field_name(funcDecl, "parameters", 10U);
                    }
                }
                if (ts_node_is_null(params))
                {
                    params = findFirstNamedChildOfType(curr, "parameter_list");
                }
                if (ts_node_is_null(params))
                {
                    params = findFirstNamedChildOfType(curr, "formal_parameters");
                }
                extractParametersFromList(params, source, outLocals, seenNames);

                // Go receiver variable (e.g. `func (b *Box) Label()`)
                if (kind == "method_declaration" && lang == Language::Go)
                {
                    const TSNode recv{ ts_node_child_by_field_name(curr, "receiver", 8U) };
                    extractParametersFromList(recv, source, outLocals, seenNames);
                }
            }

            curr = ts_node_parent(curr);
        }
    }

    // =========================================================================
    // Receiver Candidate Type Resolution & Top-Level Entry Points
    // =========================================================================

    void resolveReceiverCandidateTypes(
        const AstContext& context,
        const RepoSymbolIndex* index,
        std::vector<CandidateType>& outCandidates,
        const uint32_t maxDepth)
    {
        outCandidates.clear();
        if (context.m_trigger == CompletionTrigger::Untyped ||
            context.m_receiverExpr.empty() ||
            maxDepth == 0U)
        {
            return;
        }

        resolveReceiverExpressionImpl(
            context.m_receiverExpr,
            context.m_trigger,
            context,
            index,
            outCandidates,
            maxDepth
        );
    }

    AstContext extractAstContext(
        const std::string_view source,
        const Language lang,
        const size_t cursorByteOffset,
        const RepoSymbolIndex* index,
        const std::string_view relativePath)
    {
        AstContext ctx;
        detectCompletionTrigger(source, cursorByteOffset, ctx);

        if (source.empty()) return ctx;

        SymbolExtractor extractor;
        ctx.m_fileSymbols = extractor.extractFromSource(source, lang, relativePath);

        const TSLanguage* tsLang{ SymbolExtractor::languageFor(lang) };
        if (tsLang)
        {
            TSParserPtr parser{ ts_parser_new() };
            if (parser && ts_parser_set_language(parser.get(), tsLang))
            {
                TSTreePtr tree{ ts_parser_parse_string(
                    parser.get(),
                    nullptr,
                    source.data(),
                    static_cast<uint32_t>(source.size())
                ) };
                if (tree)
                {
                    const TSNode root{ ts_tree_root_node(tree.get()) };
                    const TSNode anchor{ findAnchorNodeAtCursor(root, std::min(cursorByteOffset, source.size())) };
                    ctx.m_enclosingType = findEnclosingTypeName(anchor, source, lang);
                    collectEnclosingLocals(anchor, source, lang, std::min(cursorByteOffset, source.size()), ctx.m_locals);
                }
            }
        }

        resolveReceiverCandidateTypes(ctx, index, ctx.m_candidateTypes);
        return ctx;
    }

    AstContext extractAstContextFromBuffer(
        const Buffer& buffer,
        const size_t cursorByteOffset,
        const RepoSymbolIndex* index,
        const std::string_view relativePath)
    {
        const std::string_view resolvedPath{
            relativePath.empty() ? std::string_view(buffer.m_filePath) : relativePath
        };
        const std::string source{ buffer.m_data.toString() };
        return extractAstContext(source, buffer.m_language, cursorByteOffset, index, resolvedPath);
    }
}
