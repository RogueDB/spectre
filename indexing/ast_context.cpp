#include "indexing/ast_context.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "indexing/symbol_extractor.h"

namespace rogue
{
    std::string stripOuterBracesOrParens(std::string_view sv)
    {
        sv = trimAsciiView(sv);
        while(sv.size() >= 2ULL && ((sv.front() == '{' && sv.back() == '}') || (sv.front() == '(' && sv.back() == ')')))
        {
            sv.remove_prefix(1ULL);
            sv.remove_suffix(1ULL);
            sv = trimAsciiView(sv);
        }
        return std::string{ sv };
    }

    bool isNodeBeforeByteOffset(const TSNode node, const size_t byteOffset) noexcept
    {
        return !ts_node_is_null(node) && static_cast<size_t>(ts_node_start_byte(node)) < byteOffset;
    }

    std::string decorateCCppDeclaratorType(
        const std::string_view baseType,
        const TSNode decl,
        const std::string_view src)
    {
        std::string out{ baseType };
        if(astNodeHasType(decl, "pointer_declarator")) out.push_back('*');
        else if(astNodeHasType(decl, "reference_declarator"))
        {
            out.append(astNodeText(decl, src).starts_with("&&") ? "&&" : "&");
        }

        return out;
    }

    void pushLocalBindingIfNew(
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames,
        LocalBinding binding)
    {
        if(binding.m_name.empty() || !seenNames.insert(binding.m_name).second) return;

        binding.m_rawType = std::string{ trimAsciiView(binding.m_rawType) };
        binding.m_initializerExpr = stripOuterBracesOrParens(binding.m_initializerExpr);
        outLocals.push_back(std::move(binding));
    }

    void extractParametersFromAstList(
        const TSNode paramList,
        const std::string_view src,
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames)
    {
        if(ts_node_is_null(paramList)) return;

        const uint32_t count{ ts_node_named_child_count(paramList) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode p{ ts_node_named_child(paramList, i) };
            const std::string_view pk{ ts_node_type(p) };
            const uint32_t lineNum{ ts_node_start_point(p).row + 1U };

            if(pk == "parameter_declaration" || pk == "optional_parameter_declaration")
            {
                std::string rawType{ extractCCppReturnType(p, src) };
                if(rawType.empty()) rawType = std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name( p, "type", 4U), src)) };

                TSNode nameNode{ unwrapVariableDeclaratorName(ts_node_child_by_field_name(p, "declarator", 10U)) };
                if(ts_node_is_null(nameNode)) nameNode = ts_node_child_by_field_name(p, "name", 4U);

                if(ts_node_is_null(nameNode)) nameNode = astFirstNamedChildOfType(p, "identifier");

                pushLocalBindingIfNew(
                    outLocals,
                    seenNames,
                    LocalBinding{
                    std::string{ trimAsciiView(astNodeText(nameNode, src)) }, std::move(rawType), {}, SymbolKind::Parameter, lineNum
                });
            }
            else if(pk == "formal_parameter"
                || pk == "parameter"
                || pk == "spread_parameter"
                || pk == "typed_parameter"
                || pk == "typed_default_parameter"
                || pk == "default_parameter"
                || pk == "required_parameter"
                || pk == "optional_parameter")
            {
                TSNode nameNode{ ts_node_child_by_field_name(p, "name", 4U) };
                if(ts_node_is_null(nameNode)) nameNode = ts_node_child_by_field_name(p, "pattern", 7U);

                if(ts_node_is_null(nameNode)) nameNode = astFirstNamedChildOfType(p, "identifier");

                const TSNode typeNode{ ts_node_child_by_field_name(p, "type", 4U) };

                pushLocalBindingIfNew(
                    outLocals,
                    seenNames,
                    LocalBinding{
                    std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                    extractTsTypeAnnotation(typeNode, src),
                    {},
                    SymbolKind::Parameter,
                    lineNum
                });
            }
            else if(pk == "identifier")
            {
                const std::string name{ trimAsciiView(astNodeText(p, src)) };
                if(name != "self" && name != "cls")
                {
                    pushLocalBindingIfNew(
                        outLocals,
                        seenNames,
                        LocalBinding{ name, {}, {}, SymbolKind::Parameter, lineNum });
                }
            }
        }
    }

    void extractLocalFromAstStatement(
        const TSNode stmt,
        const std::string_view src,
        const size_t cursorByteOffset,
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames)
    {
        if(ts_node_is_null(stmt)) return;

        const std::string_view kind{ ts_node_type(stmt) };
        const uint32_t lineNum{ ts_node_start_point(stmt).row + 1U };

        if(kind == "declaration")
        {
            const std::string_view baseType{ trimAsciiView(astNodeText(ts_node_child_by_field_name( stmt, "type", 4U), src)) };

            const uint32_t cc{ ts_node_named_child_count(stmt) };
            for(uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode child{ ts_node_named_child(stmt, i) };
                if(!ts_node_is_null(findFunctionDeclarator(child))) continue;

                if(astNodeHasType(child, "init_declarator"))
                {
                    const TSNode decl{ ts_node_child_by_field_name(child, "declarator", 10U) };
                    const TSNode val{ ts_node_child_by_field_name(child, "value", 5U) };
                    const TSNode nm{ unwrapVariableDeclaratorName(decl) };
                    if(!isNodeBeforeByteOffset(nm, cursorByteOffset)) continue;

                    pushLocalBindingIfNew(
                        outLocals,
                        seenNames,
                        LocalBinding{
                        std::string{ trimAsciiView(astNodeText(nm, src)) },
                        decorateCCppDeclaratorType(baseType, decl, src),
                        std::string{ trimAsciiView(astNodeText(val, src)) },
                        SymbolKind::LocalVariable,
                        lineNum
                    });
                }
                else
                {
                    const TSNode nm{ unwrapVariableDeclaratorName(child) };
                    if(isNodeBeforeByteOffset(nm, cursorByteOffset) && astNodeHasType(nm, "identifier"))
                    {
                        pushLocalBindingIfNew(
                            outLocals,
                            seenNames,
                            LocalBinding{
                            std::string{ trimAsciiView(astNodeText(nm, src)) },
                            decorateCCppDeclaratorType(baseType, child, src),
                            {},
                            SymbolKind::LocalVariable,
                            lineNum
                        });
                    }
                }
            }
            return;
        }

        if(kind == "let_declaration")
        {
            const TSNode pat{ ts_node_child_by_field_name(stmt, "pattern", 7U) };
            if(!isNodeBeforeByteOffset(pat, cursorByteOffset)) return;

            pushLocalBindingIfNew(
                outLocals,
                seenNames,
                LocalBinding{
                std::string{ trimAsciiView(astNodeText(pat, src)) },
                std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name(stmt, "type", 4U), src)) },
                std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name(stmt, "value", 5U), src)) },
                SymbolKind::LocalVariable,
                lineNum
            });
            return;
        }

        if(kind == "short_var_declaration")
        {
            const TSNode nm{ astFirstNamedChildOfType(ts_node_child_by_field_name(stmt, "left", 4U), "identifier") };
            if(!isNodeBeforeByteOffset(nm, cursorByteOffset)) return;

            pushLocalBindingIfNew(
                outLocals,
                seenNames,
                LocalBinding{
                std::string{ trimAsciiView(astNodeText(nm, src)) },
                {},
                std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name(stmt, "right", 5U), src)) },
                SymbolKind::LocalVariable,
                lineNum
            });
            return;
        }

        if(kind == "local_variable_declaration"
            || kind == "lexical_declaration"
            || kind == "variable_declaration"
            || kind == "local_declaration_statement")
        {
            TSNode container{ stmt };
            if(kind == "local_declaration_statement")
            {
                const TSNode inner{ astFirstNamedChildOfType(stmt, "variable_declaration") };
                if(!ts_node_is_null(inner)) container = inner;
            }

            const std::string rawType{ extractTsTypeAnnotation(ts_node_child_by_field_name( container, "type", 4U), src) };

            const uint32_t cc{ ts_node_named_child_count(container) };
            for(uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode ch{ ts_node_named_child(container, i) };
                if(!astNodeHasType(ch, "variable_declarator")) continue;

                TSNode nm{ ts_node_child_by_field_name(ch, "name", 4U) };
                if(ts_node_is_null(nm)) nm = astFirstNamedChildOfType(ch, "identifier");

                if(!isNodeBeforeByteOffset(nm, cursorByteOffset)) continue;

                pushLocalBindingIfNew(
                    outLocals,
                    seenNames,
                    LocalBinding{
                    std::string{ trimAsciiView(astNodeText(nm, src)) },
                    rawType,
                    std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name(ch, "value", 5U), src)) },
                    SymbolKind::LocalVariable,
                    lineNum
                });
            }
        }

        // C / C++ / Go / C# parameters
        if(kind == "parameter_declaration" || kind == "optional_parameter_declaration" || kind == "parameter")
        {
            const TSNode typeNode{ ts_node_child_by_field_name(stmt, "type", 4U) };
            const TSNode declNode{ ts_node_child_by_field_name(stmt, "declarator", 10U) };
            const TSNode nameField{ ts_node_child_by_field_name(stmt, "name", 4U) };

            TSNode nm{ !ts_node_is_null(declNode) ? unwrapVariableDeclaratorName(declNode) : nameField };
            if(ts_node_is_null(nm)) nm = astFirstNamedChildOfType(stmt, "identifier");

            if(ts_node_is_null(nm)) return;

            const std::string_view baseType{ trimAsciiView(astNodeText(typeNode, src)) };
            const std::string resolvedType{
                !ts_node_is_null(declNode)
                    ? decorateCCppDeclaratorType(baseType, declNode, src)
                    : std::string{ baseType }
            };

            pushLocalBindingIfNew(
                outLocals,
                seenNames,
                LocalBinding{
                    std::string{ trimAsciiView(astNodeText(nm, src)) },
                    resolvedType,
                    {},
                    SymbolKind::Parameter,
                    lineNum
                });
            return;
        }

        // Java / JS / TS / Rust / Python parameters
        if(kind == "formal_parameter"
            || kind == "required_parameter"
            || kind == "optional_parameter"
            || kind == "typed_parameter"
            || kind == "typed_default_parameter")
        {
            TSNode nm{ ts_node_child_by_field_name(stmt, "name", 4U) };
            if(ts_node_is_null(nm)) nm = ts_node_child_by_field_name(stmt, "pattern", 7U);

            if(ts_node_is_null(nm)) nm = astFirstNamedChildOfType(stmt, "identifier");

            if(ts_node_is_null(nm)) return;

            const std::string rawType{ extractTsTypeAnnotation(ts_node_child_by_field_name(stmt, "type", 4U), src) };

            pushLocalBindingIfNew(
                outLocals,
                seenNames,
                LocalBinding{
                    std::string{ trimAsciiView(astNodeText(nm, src)) },
                    rawType,
                    {},
                    SymbolKind::Parameter,
                    lineNum
                });
            return;
        }
    }

    void scanAstErrorNodeForLocals(
        const TSNode errNode,
        const std::string_view src,
        const size_t cursorByteOffset,
        const uint32_t depthRemaining,
        std::vector<LocalBinding>& outLocals,
        std::unordered_set<std::string>& seenNames)
    {
        if(ts_node_is_null(errNode)) return;

        const uint32_t ec{ ts_node_named_child_count(errNode) };
        for(uint32_t i{ 0U }; i < ec; ++i)
        {
            const TSNode child{ ts_node_named_child(errNode, i) };
            if(static_cast<size_t>(ts_node_start_byte(child)) >= cursorByteOffset) break;

            if(astNodeHasType(child, "function_declarator"))
            {
                extractParametersFromAstList(
                    ts_node_child_by_field_name(child, "parameters", 10U),
                    src,
                    outLocals,
                    seenNames);
            }
            else if(astNodeHasType(child, "parameter_list") || astNodeHasType(child, "formal_parameters"))
            {
                extractParametersFromAstList(child, src, outLocals, seenNames);
            }
            else if(depthRemaining > 0U && (ts_node_is_error(child) || astNodeHasType(child, "function_definition")))
            {
                scanAstErrorNodeForLocals(child, src, cursorByteOffset, depthRemaining - 1U, outLocals, seenNames);
            }
            else
            {
                extractLocalFromAstStatement(child, src, cursorByteOffset, outLocals, seenNames);
            }
        }
    }

    std::string extractReceiverExpression(const std::string_view source, const size_t operatorStart)
    {
        if(source.empty() || operatorStart == 0ULL) return {};

        size_t end{ std::min(operatorStart, source.size()) };
        while(end > 0ULL && (source[end - 1ULL] == ' ' || source[end - 1ULL] == '\t')) --end;
        if(end == 0ULL) return {};

        size_t pos{ end };
        int parenDepth{ 0 };
        int bracketDepth{ 0 };

        while(pos > 0ULL)
        {
            const char ch{ source[pos - 1ULL] };
            if(ch == ')')
            { ++parenDepth; --pos; continue; }

            if(ch == '(')
            { if(parenDepth == 0) break; --parenDepth; --pos; continue; }

            if(ch == ']')
            { ++bracketDepth; --pos; continue; }

            if(ch == '[')
            { if(bracketDepth == 0) break; --bracketDepth; --pos; continue; }

            if(parenDepth > 0 || bracketDepth > 0)
            {
                if(ch == '\n') break;

                --pos;
                continue;
            }

            if(isAsciiIdentByte(ch) || ch == '.' || ch == '~')
            { --pos; continue; }

            if(ch == '>' && pos >= 2ULL && source[pos - 2ULL] == '-')
            { pos -= 2ULL; continue; }

            if(ch == ':' && pos >= 2ULL && source[pos - 2ULL] == ':')
            { pos -= 2ULL; continue; }

            break;
        }

        if(parenDepth != 0 || bracketDepth != 0 || pos >= end) return {};

        return std::string{ trimAsciiView(source.substr(pos, end - pos)) };
    }

    void detectCompletionTrigger(const std::string_view source, const size_t cursorByteOffset, AstContext& outContext)
    {
        const size_t clamped{ std::min(cursorByteOffset, source.size()) };
        size_t start{ clamped };
        while(start > 0ULL && isAsciiIdentByte(source[start - 1ULL])) --start;

        outContext.m_replaceStart = start;
        outContext.m_replaceEnd = clamped;
        outContext.m_prefix = std::string{ source.substr(start, clamped - start) };
        outContext.m_trigger = CompletionTrigger::Untyped;

        outContext.m_receiverExpr.clear();

        size_t opEnd{ start };
        while(opEnd > 0ULL && (source[opEnd - 1ULL] == ' ' || source[opEnd - 1ULL] == '\t')) --opEnd;

        if(opEnd >= 2ULL && source[opEnd - 2ULL] == '-' && source[opEnd - 1ULL] == '>')
        {
            outContext.m_trigger = CompletionTrigger::MemberArrow;
            outContext.m_receiverExpr = extractReceiverExpression(source, opEnd - 2ULL);
        }
        else if(opEnd >= 2ULL && source[opEnd - 2ULL] == ':' && source[opEnd - 1ULL] == ':')
        {
            outContext.m_trigger = CompletionTrigger::ScopeResolution;
            outContext.m_receiverExpr = extractReceiverExpression(source, opEnd - 2ULL);
        }
        else if(opEnd >= 1ULL && source[opEnd - 1ULL] == '.' && !(opEnd >= 2ULL && source[opEnd - 2ULL] == '.'))
        {
            outContext.m_trigger = CompletionTrigger::MemberDot;
            outContext.m_receiverExpr = extractReceiverExpression(source, opEnd - 1ULL);
        }
    }

    std::vector<ReceiverSegment> splitReceiverChain(const std::string_view receiverExpr)
    {
        std::vector<ReceiverSegment> segments{};
        const std::string_view trimmed{ trimAsciiView(receiverExpr) };
        size_t pos{ 0ULL };
        CompletionTrigger pendingOp{ CompletionTrigger::Untyped };

        while(pos < trimmed.size())
        {
            while(pos < trimmed.size() && (trimmed[pos] == ' ' || trimmed[pos] == '\t')) ++pos;
            if(pos >= trimmed.size()) break;

            const size_t segStart{ pos };
            int parenDepth{ 0 };
            int bracketDepth{ 0 };

            while(pos < trimmed.size())
            {
                const char ch{ trimmed[pos] };
                if(ch == '(')
                { ++parenDepth; ++pos; continue; }

                if(ch == ')')
                { if(parenDepth > 0) --parenDepth; ++pos; continue; }

                if(ch == '[')
                { ++bracketDepth; ++pos; continue; }

                if(ch == ']')
                { if(bracketDepth > 0) --bracketDepth; ++pos; continue; }

                if(parenDepth == 0 && bracketDepth == 0)
                {
                    if(ch == '.') break;

                    if(ch == '-' && (pos + 1ULL) < trimmed.size() && trimmed[pos + 1ULL] == '>') break;

                    if(ch == ':' && (pos + 1ULL) < trimmed.size() && trimmed[pos + 1ULL] == ':') break;
                }

                ++pos;
            }

            std::string_view rawSeg{ trimAsciiView(trimmed.substr(segStart, pos - segStart)) };
            bool isCall{ false };
            if(const size_t p{ rawSeg.find('(') }; p != std::string_view::npos)
            {
                isCall = true;
                rawSeg = trimAsciiView(rawSeg.substr(0ULL, p));
            }

            if(const size_t b{ rawSeg.find('[') }; b != std::string_view::npos)
            {
                rawSeg = trimAsciiView(rawSeg.substr(0ULL, b));
            }

            if(!rawSeg.empty()) segments.push_back(ReceiverSegment{ std::string{ rawSeg }, isCall, pendingOp });

            if(pos < trimmed.size())
            {
                if(trimmed[pos] == '.')
                { pendingOp = CompletionTrigger::MemberDot; ++pos; }
                else if(trimmed[pos] == '-' && (pos + 1ULL) < trimmed.size() && trimmed[pos + 1ULL] == '>')
                {
                    pendingOp = CompletionTrigger::MemberArrow;
                    pos += 2ULL;
                }
                else if(trimmed[pos] == ':' && (pos + 1ULL) < trimmed.size() && trimmed[pos + 1ULL] == ':')
                {
                    pendingOp = CompletionTrigger::ScopeResolution;
                    pos += 2ULL;
                }
                else ++pos;
            }
        }
        return segments;
    }

    bool isIgnoredTypeKeyword(const std::string_view token) noexcept
    {
        if(token.empty()) return true;

        const unsigned char first{ static_cast<unsigned char>(token.front()) };
        if(std::isdigit(first) != 0) return true;

        bool hasIdentChar{ false };
        for(const char ch : token)
        {
            const unsigned char uc{ static_cast<unsigned char>(ch) };
            if(std::isalnum(uc) != 0 || ch == '_')
            {
                hasIdentChar = true;
            }
        }
        if(!hasIdentChar) return true;

        static constexpr std::array<std::string_view, 6> kUniversalLiterals{{
            "None", "false", "null", "nullptr", "true", "void"
        }};
        return std::binary_search(kUniversalLiterals.begin(), kUniversalLiterals.end(), token);
    }

    void appendCandidateType(
        std::vector<CandidateType>& outCandidates,
        const std::string_view typeName,
        const bool isPrimary)
    {
        const std::string_view trimmed{ trimAsciiView(typeName) };
        if(trimmed.empty() || isIgnoredTypeKeyword(trimmed)) return;

        for (CandidateType& ex : outCandidates)
        {
            if(ex.m_typeName == trimmed)
            {
                if(isPrimary) ex.m_isPrimary = true;

                return;
            }
        }
        outCandidates.push_back(CandidateType{ std::string{ trimmed }, isPrimary });
    }

    void extractCandidateTypeNames(
        std::string_view rawType,
        const CompletionTrigger trigger,
        std::vector<CandidateType>& outCandidates)
    {
        rawType = trimAsciiView(rawType);
        if(rawType.empty()) return;

        size_t openPos{ rawType.find('<') };
        char openCh{ '<' };
        char closeCh{ '>' };
        if(openPos == std::string_view::npos)
        {
            openPos = rawType.find('[');
            openCh = '[';
            closeCh = ']';
        }

        if(openPos == std::string_view::npos)
        {
            appendCandidateType(outCandidates, extractShortTypeName(rawType), true);
            return;
        }

        const std::string outerName{ extractShortTypeName(rawType.substr(0ULL, openPos)) };
        size_t closePos{ std::string_view::npos };
        int depth{ 0 };
        for(size_t i{ openPos }; i < rawType.size(); ++i)
        {
            if(rawType[i] == openCh) ++depth;
            else if(rawType[i] == closeCh && --depth == 0)
            { closePos = i; break; }
        }

        const bool preferInner{ trigger == CompletionTrigger::MemberArrow };
        if(!preferInner) appendCandidateType(outCandidates, outerName, true);

        if(closePos != std::string_view::npos && closePos > (openPos + 1ULL))
        {
            const std::string_view inner{ rawType.substr(openPos + 1ULL, closePos - openPos - 1ULL) };
            size_t argStart{ 0ULL };
            int argDepth{ 0 };
            for(size_t i{ 0ULL }; i <= inner.size(); ++i)
            {
                if(i < inner.size())
                {
                    if(inner[i] == '<' || inner[i] == '[' || inner[i] == '(') ++argDepth;
                    else if(inner[i] == '>' || inner[i] == ']' || inner[i] == ')') --argDepth;
                }

                if(i == inner.size() || (inner[i] == ',' && argDepth == 0))
                {
                    const std::string_view arg{ trimAsciiView(inner.substr(argStart, i - argStart)) };
                    if(!arg.empty())
                    {
                        std::vector<CandidateType> argTypes{};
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

        if(preferInner) appendCandidateType(outCandidates, outerName, false);
    }

    std::string findEnclosingTypeName(TSNode anchor, const std::string_view source, const Language lang)
    {
        while(!ts_node_is_null(anchor))
        {
            const std::string_view kind{ ts_node_type(anchor) };
            if(lang == Language::C || lang == Language::Cpp)
            {
                if(kind == "class_specifier" || kind == "struct_specifier" || kind == "union_specifier")
                {
                    const std::string name{ extractShortTypeName(astNodeText(ts_node_child_by_field_name( anchor, "name", 4U), source)) };

                    if(!name.empty()) return name;
                }
                else if(kind == "function_definition")
                {
                    const TSNode fd{ findFunctionDeclarator(ts_node_child_by_field_name(anchor, "declarator", 10U)) };
                    if(!ts_node_is_null(fd))
                    {
                        TSNode nm{};
                        std::string fnName{};
                        std::string owner{};
                        extractCCppFunctionName(fd, source, "", nm, fnName, owner);

                        if(!owner.empty()) return owner;
                    }
                }
            }
            else if(lang == Language::Go && kind == "method_declaration")
            {
                const std::string owner{ extractGoReceiverType(ts_node_child_by_field_name( anchor, "receiver", 8U), source) };

                if(!owner.empty()) return owner;
            }
            else if(lang == Language::Rust && kind == "impl_item")
            {
                const std::string owner{ extractShortTypeName(astNodeText(ts_node_child_by_field_name( anchor, "type", 4U), source)) };

                if(!owner.empty()) return owner;
            }
            else if(kind == "class_declaration"
                || kind == "struct_declaration"
                || kind == "interface_declaration"
                || kind == "class_definition")
            {
                const std::string name{ trimAsciiView(astNodeText(ts_node_child_by_field_name( anchor, "name", 4U), source)) };

                if(!name.empty()) return name;
            }

            anchor = ts_node_parent(anchor);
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
        if(ts_node_is_null(anchor) || source.empty() || lang == Language::Proto) return;

        std::unordered_set<std::string> seenNames{};
        TSNode curr{ anchor };

        while(!ts_node_is_null(curr))
        {
            const std::string_view kind{ ts_node_type(curr) };
            if(kind == "ERROR")
            {
                scanAstErrorNodeForLocals(curr, source, cursorByteOffset, 4U, outLocals, seenNames);
            }
            else if(kind == "parameter_list" || kind == "formal_parameters" || kind == "parameters")
            {
                extractParametersFromAstList(curr, source, outLocals, seenNames);
            }
            else if(kind == "compound_statement"
                || kind == "block"
                || kind == "statement_block"
                || kind == "statement_list")
            {
                const uint32_t cc{ ts_node_named_child_count(curr) };
                for(uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode ch{ ts_node_named_child(curr, i) };
                    if(static_cast<size_t>(ts_node_start_byte(ch)) >= cursorByteOffset) break;

                    if(ts_node_is_error(ch))
                    {
                        scanAstErrorNodeForLocals(ch, source, cursorByteOffset, 4U, outLocals, seenNames);
                    }
                    else
                    {
                        extractLocalFromAstStatement(ch, source, cursorByteOffset, outLocals, seenNames);
                    }
                }

                // Recover parameters if a broken function header split into a preceding ERROR sibling
                const TSNode prevSib{ ts_node_prev_named_sibling(curr) };
                if(!ts_node_is_null(prevSib) && ts_node_is_error(prevSib))
                {
                    scanAstErrorNodeForLocals(prevSib, source, cursorByteOffset, 4U, outLocals, seenNames);
                }
            }
            else if(kind == "declaration" || kind == "init_declarator" || kind == "field_declaration")
            {
                // Recover parameters for declarations, header methods, or incomplete function bodies
                const TSNode decl{ ts_node_child_by_field_name(curr, "declarator", 10U) };
                const TSNode fd{ findFunctionDeclarator(decl) };
                if(!ts_node_is_null(fd))
                {
                    extractParametersFromAstList(
                        ts_node_child_by_field_name(fd, "parameters", 10U),
                        source,
                        outLocals,
                        seenNames);
                }
            }
            else if(kind == "translation_unit" || kind == "program" || kind == "source_file")
            {
                // Recover parameters/locals if the enclosing function collapsed into a top-level ERROR node
                const uint32_t cc{ ts_node_named_child_count(curr) };
                for(uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode ch{ ts_node_named_child(curr, i) };
                    if(ts_node_is_error(ch)
                        && static_cast<size_t>(ts_node_start_byte(ch)) <= cursorByteOffset
                        && cursorByteOffset <= static_cast<size_t>(ts_node_end_byte(ch)))
                    {
                        scanAstErrorNodeForLocals(ch, source, cursorByteOffset, 4U, outLocals, seenNames);
                    }
                }
            }
            else if(kind == "function_definition"
                || kind == "function_declaration"
                || kind == "function_signature"
                || kind == "function_signature_item"
                || kind == "method_declaration"
                || kind == "method_definition"
                || kind == "method_signature"
                || kind == "abstract_method_signature"
                || kind == "constructor_declaration"
                || kind == "function_item"
                || kind == "lambda_expression"
                || kind == "arrow_function")
            {
                TSNode params{ ts_node_child_by_field_name(curr, "parameters", 10U) };
                if(ts_node_is_null(params))
                {
                    const TSNode fd{ findFunctionDeclarator(ts_node_child_by_field_name(curr, "declarator", 10U)) };
                    if(!ts_node_is_null(fd)) params = ts_node_child_by_field_name(fd, "parameters", 10U);
                }

                if(ts_node_is_null(params)) params = astFirstNamedChildOfType(curr, "parameter_list");

                if(ts_node_is_null(params)) params = astFirstNamedChildOfType(curr, "formal_parameters");

                extractParametersFromAstList(params, source, outLocals, seenNames);
            }

            curr = ts_node_parent(curr);
        }
    }

    void resolveReceiverExpressionChain(
        const std::string_view receiverExpr,
        const CompletionTrigger trigger,
        const AstContext& context,
        const RepoSymbolIndex* index,
        std::vector<CandidateType>& outCandidates,
        const uint32_t depthRemaining)
    {
        const std::string_view trimmed{ trimAsciiView(receiverExpr) };
        if(trimmed.empty() || depthRemaining == 0U) return;

        if(trigger == CompletionTrigger::ScopeResolution)
        {
            appendCandidateType(outCandidates, extractShortTypeName(trimmed), true);
            return;
        }

        const std::vector<ReceiverSegment> chain{ splitReceiverChain(trimmed) };
        if(chain.empty()) return;

        std::vector<CandidateType> currentTypes{};
        const ReceiverSegment& first{ chain.front() };
        const CompletionTrigger firstOp{ (chain.size() > 1ULL) ? chain[1].m_opBefore : trigger };

        if(first.m_name == "this" || first.m_name == "self" || first.m_name == "Self")
        {
            appendCandidateType(currentTypes, context.m_enclosingType, true);
        }
        else
        {
            bool matchedLocal{ false };
            for (const LocalBinding& loc : context.m_locals)
            {
                if(loc.m_name != first.m_name) continue;

                matchedLocal = true;
                const bool inferred{
                    loc.m_rawType.empty() || loc.m_rawType == "auto" ||
                    loc.m_rawType == "const auto" || loc.m_rawType == "auto&" ||
                    loc.m_rawType == "const auto&" || loc.m_rawType == "auto*" || loc.m_rawType == "var"
                };
                if(!inferred)
                {
                    extractCandidateTypeNames(loc.m_rawType, firstOp, currentTypes);
                }
                else if(!loc.m_initializerExpr.empty())
                {
                    resolveReceiverExpressionChain(
                        loc.m_initializerExpr,
                        firstOp,
                        context,
                        index,
                        currentTypes,
                        depthRemaining - 1U);
                }

                break;
            }

            if(!matchedLocal)
            {
                for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                {
                    if(sym.m_name != first.m_name) continue;

                    if(sym.m_kind == SymbolKind::ClassOrStruct) appendCandidateType(currentTypes, sym.m_name, true);
                    else if(!sym.m_returnType.empty() && (sym.m_ownerType.empty() || sym.m_ownerType == context.m_enclosingType))
                    {
                        extractCandidateTypeNames(sym.m_returnType, firstOp, currentTypes);
                    }
                }
            }

            if(index && currentTypes.empty())
            {
                for (const IndexedSymbol& sym : index->getDefinitionsByName(first.m_name))
                {
                    if(sym.m_kind == SymbolKind::ClassOrStruct) appendCandidateType(currentTypes, sym.m_name, true);
                    else if(!sym.m_returnType.empty()) extractCandidateTypeNames(
                        sym.m_returnType,
                        firstOp,
                        currentTypes);
                }
            }
        }

        for(size_t i{ 1ULL }; i < chain.size() && !currentTypes.empty(); ++i)
        {
            const ReceiverSegment& seg{ chain[i] };
            const CompletionTrigger nextOp{ (i + 1ULL < chain.size()) ? chain[i + 1ULL].m_opBefore : trigger };
            std::vector<CandidateType> nextTypes{};

            for (const CandidateType& cand : currentTypes)
            {
                for (const IndexedSymbol& sym : context.m_fileSymbols.m_symbols)
                {
                    if(sym.m_ownerType == cand.m_typeName && sym.m_name == seg.m_name && !sym.m_returnType.empty())
                    {
                        extractCandidateTypeNames(sym.m_returnType, nextOp, nextTypes);
                    }
                }
                if(index)
                {
                    for (const MemberMatch& mm : index->getMembersOfType(cand.m_typeName, true))
                    {
                        if(mm.m_symbol.m_name == seg.m_name && !mm.m_symbol.m_returnType.empty())
                        {
                            extractCandidateTypeNames(mm.m_symbol.m_returnType, nextOp, nextTypes);
                        }
                    }
                }
            }
            currentTypes = std::move(nextTypes);
        }

        for (const CandidateType& ct : currentTypes)
        {
            appendCandidateType(outCandidates, ct.m_typeName, ct.m_isPrimary);
        }
    }

    AstContext buildAstContextFromTree(
        const TSTree* tree,
        const std::string_view source,
        const Language lang,
        const size_t cursorByteOffset,
        const RepoSymbolIndex* index,
        const std::string_view relativePath)
    {
        AstContext ctx{};
        detectCompletionTrigger(source, cursorByteOffset, ctx);
        if(!tree || source.empty()) return ctx;

        ctx.m_fileSymbols = extractSymbolsFromTree(tree, source, lang, relativePath);
        const TSNode root{ ts_tree_root_node(tree) };
        const size_t clamped{ std::min(cursorByteOffset, source.size()) };
        const TSNode anchor{ findAstAnchorAtCursor(root, clamped) };

        ctx.m_enclosingType = findEnclosingTypeName(anchor, source, lang);
        collectEnclosingLocals(anchor, source, lang, clamped, ctx.m_locals);

        if(ctx.m_trigger != CompletionTrigger::Untyped && !ctx.m_receiverExpr.empty())
        {
            resolveReceiverExpressionChain(ctx.m_receiverExpr, ctx.m_trigger, ctx, index, ctx.m_candidateTypes, 4U);
        }

        return ctx;
    }

    bool compareSymbolLookupMatchLess(const SymbolLookupMatch& a, const SymbolLookupMatch& b) noexcept
    {
        if(a.m_symbol.m_isImplementation != b.m_symbol.m_isImplementation) return !a.m_symbol.m_isImplementation;

        if(a.m_symbol.m_filePath != b.m_symbol.m_filePath) return a.m_symbol.m_filePath < b.m_symbol.m_filePath;

        if(a.m_symbol.m_lineNumber != b.m_symbol.m_lineNumber) return a.m_symbol.m_lineNumber < b.m_symbol.m_lineNumber;

        return a.m_symbol.m_column < b.m_symbol.m_column;
    }

    std::vector<SymbolLookupMatch> lookupSymbolDefinitionsFromSnapshots(
        const RepoSymbolIndex& index,
        const std::string_view symbolName,
        const std::span<const DirtyFileSnapshot> dirtySnapshots)
    {
        if(symbolName.empty()) return {};

        std::vector<SymbolLookupMatch> matches{};
        std::unordered_set<std::string> dirtyPaths{};

        for (const DirtyFileSnapshot& snap : dirtySnapshots)
        {
            if(!snap.m_tree || snap.m_source.empty()) continue;

            const std::string rel{ normalizeRepoRelativePath(snap.m_relativePath) };
            if(rel.empty() || !dirtyPaths.insert(rel).second) continue;

            FileSymbols live{ extractSymbolsFromTree(snap.m_tree, snap.m_source, snap.m_language, rel) };
            for (IndexedSymbol& sym : live.m_symbols)
            {
                if(sym.m_name == symbolName)
                {
                    matches.push_back(SymbolLookupMatch{ std::move(sym), true });
                }
            }
        }

        for (IndexedSymbol& sym : index.getDefinitionsByName(symbolName))
        {
            if(!dirtyPaths.contains(sym.m_filePath))
            {
                matches.push_back(SymbolLookupMatch{ std::move(sym), false });
            }
        }

        std::sort(matches.begin(), matches.end(), &compareSymbolLookupMatchLess);
        return matches;
    }

    std::string formatSymbolLookupLabel(const IndexedSymbol& symbol)
    {
        std::string out{ symbol.m_isImplementation ? "[Impl] " : "[Def] " };
        if(!symbol.m_ownerType.empty())
        {
            out.append(symbol.m_ownerType);
            out.append("::");
        }

        out.append(symbol.m_name);
        if(!symbol.m_filePath.empty())
        {
            out.append(" ");
            out.append(symbol.m_filePath);
            if(symbol.m_lineNumber > 0U)
            {
                out.push_back(':');
                out.append(std::to_string(symbol.m_lineNumber));
            }
        }

        return out;
    }

    std::string formatSymbolLookupPreview(const IndexedSymbol& symbol)
    {
        if(!symbol.m_signature.empty()) return symbol.m_signature;

        if(!symbol.m_ownerType.empty() && !symbol.m_name.empty()) return symbol.m_ownerType + "::" + symbol.m_name;

        return symbol.m_name;
    }
}