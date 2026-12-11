#include "indexing/symbol_extractor.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <utility>

namespace rogue
{
    std::string stripQuoteOrAngleDelimiters(std::string_view sv)
    {
        sv = trimAsciiView(sv);
        if(sv.size() >= 2ULL)
        {
            const char f{ sv.front() };
            const char l{ sv.back() };
            if((f == '"' && l == '"') || (f == '\'' && l == '\'') || (f == '<' && l == '>') || (f == '`' && l == '`'))
            {
                sv.remove_prefix(1ULL);
                sv.remove_suffix(1ULL);
            }
        }

        return std::string{ sv };
    }

    std::string compactAstSignature(const TSNode node, const std::string_view src)
    {
        const std::string_view raw{ astNodeText(node, src) };
        std::string out{};
        out.reserve(std::min<size_t>(raw.size(), kMaxSignatureLength));

        bool lastWasSpace{ true };
        for (const char ch : raw)
        {
            if(ch == '{' || ch == ';') break;

            if(isAsciiSpaceByte(ch))
            {
                if(!lastWasSpace)
                {
                    out.push_back(' ');
                    lastWasSpace = true;
                }
            }
            else
            {
                out.push_back(ch);
                lastWasSpace = false;
            }

            if(out.size() >= kMaxSignatureLength) break;
        }
        while(!out.empty() && out.back() == ' ') out.pop_back();

        return out;
    }

    std::string extractShortTypeName(std::string_view raw)
    {
        raw = trimAsciiView(raw);
        if(raw.empty()) return {};

        if(const size_t lt{ raw.find('<') }; lt != std::string_view::npos) raw = trimAsciiView(raw.substr(0ULL, lt));

        if(const size_t lb{ raw.find('[') }; lb != std::string_view::npos) raw = trimAsciiView(raw.substr(0ULL, lb));

        while(!raw.empty() && (raw.back() == '*' || raw.back() == '&' || raw.back() == '?' || isAsciiSpaceByte(raw.back())))
        {
            raw.remove_suffix(1ULL);
        }

        if(const size_t sp{ raw.find_last_of(" \t\r\n") }; sp != std::string_view::npos)
        {
            raw = raw.substr(sp + 1ULL);
        }

        while(!raw.empty() && (raw.front() == '*' || raw.front() == '&')) raw.remove_prefix(1ULL);

        if(const size_t col{ raw.rfind("::") }; col != std::string_view::npos) raw = raw.substr(col + 2ULL);

        if(const size_t dot{ raw.rfind('.') }; dot != std::string_view::npos) raw = raw.substr(dot + 1ULL);

        return std::string{ trimAsciiView(raw) };
    }

    std::string extractTsTypeAnnotation(const TSNode typeNode, const std::string_view src)
    {
        std::string_view sv{ trimAsciiView(astNodeText(typeNode, src)) };
        if(sv.starts_with(':')) sv = trimAsciiView(sv.substr(1ULL));

        return std::string{ sv };
    }

    void pushExtractedSymbol(
        FileSymbols& out,
        const TSNode nameNode,
        const TSNode sigNode,
        const std::string_view src,
        std::string name,
        const SymbolKind kind,
        std::string ownerType,
        std::string returnType,
        const bool isImpl)
    {
        if(name.empty()) return;

        const TSNode anchor{ ts_node_is_null(nameNode) ? sigNode : nameNode };
        const TSPoint pt{ ts_node_is_null(anchor) ? TSPoint{ 0U, 0U } : ts_node_start_point(anchor) };

        out.m_symbols.push_back(IndexedSymbol{ .m_name = std::move(name), .m_kind = kind, .m_ownerType = std::move(ownerType), .m_returnType = std::string{ trimAsciiView(returnType) }, .m_filePath = out.m_relativePath, .m_lineNumber = pt.row + 1U, .m_column = pt.column, .m_signature = compactAstSignature(sigNode, src), .m_isImplementation = isImpl });
    }

    void pushExtractedImport(FileSymbols& out, std::string importPath)
    {
        if(importPath.empty()) return;

        if(std::find(out.m_imports.begin(), out.m_imports.end(), importPath) == out.m_imports.end())
        {
            out.m_imports.push_back(std::move(importPath));
        }
    }

    void pushExtractedInheritance(FileSymbols& out, std::string derived, std::string base)
    {
        if(derived.empty() || base.empty() || derived == base) return;

        out.m_inheritance.push_back(InheritanceEdge{ std::move(derived), std::move(base) });
    }

    void appendTypeListInheritance(
        FileSymbols& out,
        const std::string& derived,
        const TSNode listNode,
        const std::string_view src)
    {
        if(ts_node_is_null(listNode)) return;

        const uint32_t count{ ts_node_named_child_count(listNode) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            pushExtractedInheritance(
                out,
                derived,
                extractShortTypeName(astNodeText(ts_node_named_child(listNode, i), src)));
        }
    }

    TSNode findFunctionDeclarator(const TSNode node) noexcept
    {
        if(ts_node_is_null(node)) return TSNode{};

        if(astNodeHasType(node, "function_declarator")) return node;

        const std::string_view kind{ ts_node_type(node) };
        if(kind == "pointer_declarator"
            || kind == "reference_declarator"
            || kind == "parenthesized_declarator"
            || kind == "init_declarator")
        {
            if(const TSNode inner{ ts_node_child_by_field_name(node, "declarator", 10U) }; !ts_node_is_null(inner))
            {
                return findFunctionDeclarator(inner);
            }

            const uint32_t count{ ts_node_named_child_count(node) };
            for(uint32_t i{ 0U }; i < count; ++i)
            {
                if(const TSNode found{ findFunctionDeclarator(ts_node_named_child(node, i)) }; !ts_node_is_null(found))
                {
                    return found;
                }
            }
        }

        return TSNode{};
    }

    TSNode unwrapVariableDeclaratorName(TSNode node) noexcept
    {
        while(!ts_node_is_null(node))
        {
            const std::string_view kind{ ts_node_type(node) };
            if(kind == "identifier" || kind == "field_identifier" || kind == "type_identifier") return node;

            if(kind == "function_declarator") return TSNode{};

            if(const TSNode decl{ ts_node_child_by_field_name(node, "declarator", 10U) }; !ts_node_is_null(decl))
            {
                node = decl;
                continue;
            }

            const uint32_t count{ ts_node_named_child_count(node) };
            TSNode next{};
            for(uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                const std::string_view ck{ ts_node_type(child) };
                if(ck == "identifier"
                    || ck == "field_identifier"
                    || ck == "pointer_declarator"
                    || ck == "reference_declarator"
                    || ck == "array_declarator"
                    || ck == "init_declarator")
                {
                    next = child;
                    break;
                }
            }
            node = next;
        }
        return TSNode{};
    }

    std::string extractCCppReturnType(const TSNode declNode, const std::string_view src)
    {
        if(ts_node_is_null(declNode)) return {};

        std::string result{ trimAsciiView(astNodeText(ts_node_child_by_field_name(declNode, "type", 4U), src)) };
        const TSNode declarator{ ts_node_child_by_field_name(declNode, "declarator", 10U) };
        if(astNodeHasType(declarator, "pointer_declarator")) result.push_back('*');
        else if(astNodeHasType(declarator, "reference_declarator"))
        {
            result.append(astNodeText(declarator, src).starts_with("&&") ? "&&" : "&");
        }

        return result;
    }

    void extractCCppFunctionName(
        const TSNode funcDecl,
        const std::string_view src,
        const std::string& currentOwner,
        TSNode& outNameNode,
        std::string& outName,
        std::string& outOwner)
    {
        outNameNode = TSNode{};
        outName.clear();
        outOwner = currentOwner;
        if(ts_node_is_null(funcDecl)) return;

        TSNode decl{ ts_node_child_by_field_name(funcDecl, "declarator", 10U) };
        while(astNodeHasType(decl, "parenthesized_declarator")
            || astNodeHasType(decl, "pointer_declarator")
            || astNodeHasType(decl, "reference_declarator"))
        {
            if(const TSNode inner{ ts_node_child_by_field_name(decl, "declarator", 10U) }; !ts_node_is_null(inner))
            {
                decl = inner;
            }
            else if(ts_node_named_child_count(decl) > 0U)
            {
                decl = ts_node_named_child(decl, 0U);
            }
            else
            {
                decl = TSNode{};
            }
        }
        if(ts_node_is_null(decl)) return;

        if(astNodeHasType(decl, "qualified_identifier"))
        {
            std::string scopeStr{ extractShortTypeName(astNodeText(ts_node_child_by_field_name( decl, "scope", 5U), src)) };

            TSNode nameNode{ ts_node_child_by_field_name(decl, "name", 4U) };
            while(astNodeHasType(nameNode, "qualified_identifier"))
            {
                const std::string innerScope{
                    extractShortTypeName(astNodeText(ts_node_child_by_field_name(nameNode, "scope", 5U), src))
                };
                if(!innerScope.empty()) scopeStr = innerScope;

                nameNode = ts_node_child_by_field_name(nameNode, "name", 4U);
            }
            if(!scopeStr.empty()) outOwner = std::move(scopeStr);

            outNameNode = nameNode;
            outName = std::string{ trimAsciiView(astNodeText(nameNode, src)) };
            return;
        }

        outNameNode = decl;
        outName = std::string{ trimAsciiView(astNodeText(decl, src)) };
    }

    void extractCCppCallableSymbol(
        const TSNode parentNode,
        const TSNode funcDecl,
        const std::string_view src,
        const std::string& currentOwner,
        const SymbolKind defaultNonOwnerKind,
        const bool isImpl,
        FileSymbols& out)
    {
        TSNode nameNode{};
        std::string fnName{};
        std::string owner{};
        extractCCppFunctionName(funcDecl, src, currentOwner, nameNode, fnName, owner);

        const SymbolKind symKind{ owner.empty() ? defaultNonOwnerKind : SymbolKind::MemberFunction };
        pushExtractedSymbol(
            out,
            nameNode,
            funcDecl,
            src,
            std::move(fnName),
            symKind,
            std::move(owner),
            extractCCppReturnType(parentNode, src),
            isImpl);
    }

    void walkCCppNode(const TSNode node, const std::string_view src, const std::string& currentOwner, FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "preproc_include")
        {
            pushExtractedImport(out, stripQuoteOrAngleDelimiters(astNodeText(ts_node_child_by_field_name( node, "path", 4U), src)));

            return;
        }

        if(kind == "namespace_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            if(const std::string nsName{ trimAsciiView(astNodeText(nameNode, src)) }; !nsName.empty())
            {
                pushExtractedSymbol(out, nameNode, node, src, nsName, SymbolKind::Namespace, "", "", false);
            }

            walkCCppNode(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);
            return;
        }

        if(kind == "class_specifier" || kind == "struct_specifier" || kind == "union_specifier")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ extractShortTypeName(astNodeText(nameNode, src)) };
            const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) };
            if(!typeName.empty() && !ts_node_is_null(body))
            {
                pushExtractedSymbol(
                    out,
                    nameNode,
                    node,
                    src,
                    typeName,
                    SymbolKind::ClassOrStruct,
                    currentOwner,
                    "",
                    true);
                if(const TSNode baseClause{ astFirstNamedChildOfType(node, "base_class_clause") }; !ts_node_is_null(baseClause))
                {
                    const uint32_t bcCount{ ts_node_named_child_count(baseClause) };
                    for(uint32_t i{ 0U }; i < bcCount; ++i)
                    {
                        const TSNode bc{ ts_node_named_child(baseClause, i) };
                        const std::string_view bk{ ts_node_type(bc) };
                        if(bk == "type_identifier" || bk == "qualified_identifier" || bk == "template_type")
                        {
                            pushExtractedInheritance(out, typeName, extractShortTypeName(astNodeText(bc, src)));
                        }
                    }
                }

                walkCCppNode(body, src, typeName, out);
            }

            return;
        }

        if(kind == "enum_specifier")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string enumName{ extractShortTypeName(astNodeText(nameNode, src)) };
            const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) };
            if(!enumName.empty() && !ts_node_is_null(body))
            {
                pushExtractedSymbol(
                    out,
                    nameNode,
                    node,
                    src,
                    enumName,
                    SymbolKind::ClassOrStruct,
                    currentOwner,
                    "",
                    true);
            }

            if(!ts_node_is_null(body))
            {
                const std::string evOwner{ enumName.empty() ? currentOwner : enumName };
                const uint32_t cc{ ts_node_named_child_count(body) };
                for(uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode ev{ ts_node_named_child(body, i) };
                    if(astNodeHasType(ev, "enumerator"))
                    {
                        const TSNode evName{ ts_node_child_by_field_name(ev, "name", 4U) };
                        pushExtractedSymbol(
                            out,
                            evName,
                            ev,
                            src,
                            std::string{ trimAsciiView(astNodeText(evName, src)) },
                            SymbolKind::EnumConstant,
                            evOwner,
                            "",
                            false);
                    }
                }
            }

            return;
        }

        if(kind == "alias_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::ClassOrStruct,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(typeNode, src)) },
                true);

            return;
        }

        if(kind == "function_definition")
        {
            if(const TSNode fd{ findFunctionDeclarator(ts_node_child_by_field_name( node, "declarator", 10U)) }; !ts_node_is_null(fd))
            {
                extractCCppCallableSymbol(node, fd, src, currentOwner, SymbolKind::Function, true, out);
            }

            return;
        }

        if(kind == "field_declaration")
        {
            const std::string fieldType{ extractCCppReturnType(node, src) };
            const uint32_t cc{ ts_node_named_child_count(node) };
            for(uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if(const TSNode fd{ findFunctionDeclarator(child) }; !ts_node_is_null(fd))
                {
                    extractCCppCallableSymbol(node, fd, src, currentOwner, SymbolKind::MemberFunction, false, out);
                }
                else if(const TSNode fn{ unwrapVariableDeclaratorName(child) }; astNodeHasType(fn, "field_identifier"))
                {
                    pushExtractedSymbol(
                        out,
                        fn,
                        node,
                        src,
                        std::string{ trimAsciiView(astNodeText(fn, src)) },
                        SymbolKind::MemberVariable,
                        currentOwner,
                        fieldType,
                        false);
                }
            }
            return;
        }

        if(kind == "declaration")
        {
            if(const TSNode fd{ findFunctionDeclarator(ts_node_child_by_field_name( node, "declarator", 10U)) }; !ts_node_is_null(fd))
            {
                extractCCppCallableSymbol(node, fd, src, currentOwner, SymbolKind::Function, false, out);
                return;
            }
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkCCppNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    std::string extractGoReceiverType(const TSNode receiverList, const std::string_view src)
    {
        const TSNode param{ astFirstNamedChildOfType(receiverList, "parameter_declaration") };
        return ts_node_is_null(param)
            ? std::string{}
            : extractShortTypeName(astNodeText(ts_node_child_by_field_name(param, "type", 4U), src));
    }

    void walkGoNode(const TSNode node, const std::string_view src, FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "package_clause")
        {
            const TSNode pkg{ astFirstNamedChildOfType(node, "package_identifier") };
            pushExtractedSymbol(
                out,
                pkg,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(pkg, src)) },
                SymbolKind::Namespace,
                "",
                "",
                false);
            return;
        }

        if(kind == "import_spec")
        {
            pushExtractedImport(out, stripQuoteOrAngleDelimiters(astNodeText(ts_node_child_by_field_name( node, "path", 4U), src)));

            return;
        }

        if(kind == "type_spec")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ trimAsciiView(astNodeText(nameNode, src)) };
            const TSNode typeBody{ ts_node_child_by_field_name(node, "type", 4U) };
            pushExtractedSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, "", "", true);

            if(astNodeHasType(typeBody, "struct_type"))
            {
                const TSNode fl{ astFirstNamedChildOfType(typeBody, "field_declaration_list") };
                const uint32_t fCount{ ts_node_is_null(fl) ? 0U : ts_node_named_child_count(fl) };
                for(uint32_t i{ 0U }; i < fCount; ++i)
                {
                    const TSNode fd{ ts_node_named_child(fl, i) };
                    if(!astNodeHasType(fd, "field_declaration")) continue;

                    const std::string fType{ trimAsciiView(astNodeText(ts_node_child_by_field_name( fd, "type", 4U), src)) };

                    bool hasName{ false };
                    const uint32_t fc{ ts_node_named_child_count(fd) };
                    for(uint32_t j{ 0U }; j < fc; ++j)
                    {
                        const TSNode ch{ ts_node_named_child(fd, j) };
                        if(astNodeHasType(ch, "field_identifier"))
                        {
                            hasName = true;
                            pushExtractedSymbol(
                                out,
                                ch,
                                fd,
                                src,
                                std::string{ trimAsciiView(astNodeText(ch, src)) },
                                SymbolKind::MemberVariable,
                                typeName,
                                fType,
                                false);
                        }
                    }
                    if(!hasName && !fType.empty()) pushExtractedInheritance(
                        out,
                        typeName,
                        extractShortTypeName(fType));
                }
            }

            return;
        }

        if(kind == "function_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode resNode{ ts_node_child_by_field_name(node, "result", 6U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::Function,
                "",
                std::string{ trimAsciiView(astNodeText(resNode, src)) },
                true);

            return;
        }

        if(kind == "method_declaration")
        {
            const TSNode recvNode{ ts_node_child_by_field_name(node, "receiver", 8U) };
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode resNode{ ts_node_child_by_field_name(node, "result", 6U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::MemberFunction,
                extractGoReceiverType(recvNode, src),
                std::string{ trimAsciiView(astNodeText(resNode, src)) },
                true);

            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkGoNode(ts_node_named_child(node, i), src, out);
    }

    // Unified JavaScript + TypeScript AST walker (replaces separate walkJsNode & walkTsNode)
    void walkJsTsNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        const bool isTypeScript,
        FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "import_statement")
        {
            pushExtractedImport(out, stripQuoteOrAngleDelimiters(astNodeText(ts_node_child_by_field_name( node, "source", 6U), src)));

            return;
        }

        if(isTypeScript && (kind == "internal_module" || kind == "module"))
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string nsName{ stripQuoteOrAngleDelimiters(astNodeText(nameNode, src)) };
            if(!nsName.empty()) pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                nsName,
                SymbolKind::Namespace,
                currentOwner,
                "",
                false);

            walkJsTsNode(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, isTypeScript, out);
            return;
        }

        if(kind == "class_declaration" || kind == "abstract_class_declaration" || kind == "class")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string className{ trimAsciiView(astNodeText(nameNode, src)) };
            if(!className.empty())
            {
                pushExtractedSymbol(
                    out,
                    nameNode,
                    node,
                    src,
                    className,
                    SymbolKind::ClassOrStruct,
                    currentOwner,
                    "",
                    true);
                if(const TSNode heritage{ astFirstNamedChildOfType(node, "class_heritage") }; !ts_node_is_null(heritage))
                {
                    if(!isTypeScript && ts_node_named_child_count(heritage) > 0U)
                    {
                        pushExtractedInheritance(
                            out,
                            className,
                            extractShortTypeName(astNodeText(ts_node_named_child(heritage, 0U), src)));
                    }
                    else
                    {
                        const uint32_t hc{ ts_node_named_child_count(heritage) };
                        for(uint32_t i{ 0U }; i < hc; ++i)
                        {
                            appendTypeListInheritance(out, className, ts_node_named_child(heritage, i), src);
                        }
                    }
                }
            }

            walkJsTsNode(
                ts_node_child_by_field_name(node, "body", 4U),
                src,
                className.empty() ? currentOwner : className,
                isTypeScript,
                out);
            return;
        }

        if(isTypeScript && kind == "interface_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string ifaceName{ trimAsciiView(astNodeText(nameNode, src)) };
            if(!ifaceName.empty())
            {
                pushExtractedSymbol(
                    out,
                    nameNode,
                    node,
                    src,
                    ifaceName,
                    SymbolKind::ClassOrStruct,
                    currentOwner,
                    "",
                    true);
                appendTypeListInheritance(out, ifaceName, astFirstNamedChildOfType(node, "extends_type_clause"), src);
            }

            walkJsTsNode(
                ts_node_child_by_field_name(node, "body", 4U),
                src,
                ifaceName.empty() ? currentOwner : ifaceName,
                true,
                out);
            return;
        }

        if(isTypeScript && kind == "type_alias_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode valNode{ ts_node_child_by_field_name(node, "value", 5U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::ClassOrStruct,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(valNode, src)) },
                true);

            return;
        }

        if(kind == "method_definition" || kind == "method_signature" || kind == "abstract_method_signature")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string retType{ isTypeScript ? extractTsTypeAnnotation(ts_node_child_by_field_name( node, "return_type", 11U), src) : std::string{} };

            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::MemberFunction,
                currentOwner,
                retType,
                kind == "method_definition");

            return;
        }

        if(kind == "field_definition" || kind == "public_field_definition" || kind == "property_signature")
        {
            TSNode propNode{ ts_node_child_by_field_name(node, "name", 4U) };
            if(ts_node_is_null(propNode)) propNode = ts_node_child_by_field_name(node, "property", 8U);

            const std::string fType{ isTypeScript ? extractTsTypeAnnotation(ts_node_child_by_field_name( node, "type", 4U), src) : std::string{} };

            pushExtractedSymbol(
                out,
                propNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(propNode, src)) },
                SymbolKind::MemberVariable,
                currentOwner,
                fType,
                false);
            return;
        }

        if(kind == "function_declaration" || kind == "function_signature")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string retType{ isTypeScript ? extractTsTypeAnnotation(ts_node_child_by_field_name( node, "return_type", 11U), src) : std::string{} };

            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::Function,
                currentOwner,
                retType,
                kind == "function_declaration");

            return;
        }

        if(kind == "variable_declarator")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode valNode{ ts_node_child_by_field_name(node, "value", 5U) };
            if(astNodeHasType(valNode, "arrow_function") || astNodeHasType(valNode, "function_expression"))
            {
                const std::string retType{ isTypeScript ? extractTsTypeAnnotation(ts_node_child_by_field_name( valNode, "return_type", 11U), src) : std::string{} };

                pushExtractedSymbol(
                    out,
                    nameNode,
                    node,
                    src,
                    std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                    SymbolKind::Function,
                    currentOwner,
                    retType,
                    true);
                return;
            }
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkJsTsNode(
            ts_node_named_child(node, i),
            src,
            currentOwner,
            isTypeScript,
            out);
    }

    void walkRustNode(const TSNode node, const std::string_view src, const std::string& currentOwner, FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "use_declaration")
        {
            pushExtractedImport(out, std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name( node, "argument", 8U), src)) });

            return;
        }

        if(kind == "mod_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::Namespace,
                "",
                "",
                false);
            walkRustNode(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);

            return;
        }

        if(kind == "struct_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string structName{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(out, nameNode, node, src, structName, SymbolKind::ClassOrStruct, "", "", true);
            if(const TSNode body{ ts_node_child_by_field_name(
                node,
                "body",
                4U) }; astNodeHasType(body, "field_declaration_list"))
            {
                const uint32_t fc{ ts_node_named_child_count(body) };
                for(uint32_t i{ 0U }; i < fc; ++i)
                {
                    const TSNode fd{ ts_node_named_child(body, i) };
                    if(!astNodeHasType(fd, "field_declaration")) continue;

                    const TSNode fName{ ts_node_child_by_field_name(fd, "name", 4U) };
                    const TSNode fType{ ts_node_child_by_field_name(fd, "type", 4U) };
                    pushExtractedSymbol(
                        out,
                        fName,
                        fd,
                        src,
                        std::string{ trimAsciiView(astNodeText(fName, src)) },
                        SymbolKind::MemberVariable,
                        structName,
                        std::string{ trimAsciiView(astNodeText(fType, src)) },
                        false);
                }
            }

            return;
        }

        if(kind == "enum_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string enumName{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(out, nameNode, node, src, enumName, SymbolKind::ClassOrStruct, "", "", true);
            if(const TSNode body{ ts_node_child_by_field_name(
                node,
                "body",
                4U) }; astNodeHasType(body, "enum_variant_list"))
            {
                const uint32_t vc{ ts_node_named_child_count(body) };
                for(uint32_t i{ 0U }; i < vc; ++i)
                {
                    const TSNode ev{ ts_node_named_child(body, i) };
                    if(!astNodeHasType(ev, "enum_variant")) continue;

                    const TSNode vName{ ts_node_child_by_field_name(ev, "name", 4U) };
                    pushExtractedSymbol(
                        out,
                        vName,
                        ev,
                        src,
                        std::string{ trimAsciiView(astNodeText(vName, src)) },
                        SymbolKind::EnumConstant,
                        enumName,
                        "",
                        false);
                }
            }

            return;
        }

        if(kind == "trait_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string traitName{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(out, nameNode, node, src, traitName, SymbolKind::ClassOrStruct, "", "", true);
            appendTypeListInheritance(out, traitName, ts_node_child_by_field_name(node, "bounds", 6U), src);

            walkRustNode(ts_node_child_by_field_name(node, "body", 4U), src, traitName, out);
            return;
        }

        if(kind == "impl_item")
        {
            const std::string implOwner{ extractShortTypeName(astNodeText(ts_node_child_by_field_name( node, "type", 4U), src)) };

            if(const TSNode traitNode{ ts_node_child_by_field_name(node, "trait", 5U) }; !ts_node_is_null(traitNode))
            {
                pushExtractedInheritance(out, implOwner, extractShortTypeName(astNodeText(traitNode, src)));
            }

            walkRustNode(ts_node_child_by_field_name(node, "body", 4U), src, implOwner, out);
            return;
        }

        if(kind == "function_item" || kind == "function_signature_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode retNode{ ts_node_child_by_field_name(node, "return_type", 11U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                currentOwner.empty() ? SymbolKind::Function : SymbolKind::MemberFunction,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(retNode, src)) },
                kind == "function_item");

            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkRustNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    void walkJavaNode(const TSNode node, const std::string_view src, const std::string& currentOwner, FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "package_declaration")
        {
            TSNode pkg{ astFirstNamedChildOfType(node, "scoped_identifier") };
            if(ts_node_is_null(pkg)) pkg = astFirstNamedChildOfType(node, "identifier");

            pushExtractedSymbol(
                out,
                pkg,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(pkg, src)) },
                SymbolKind::Namespace,
                "",
                "",
                false);
            return;
        }

        if(kind == "import_declaration")
        {
            TSNode imp{ astFirstNamedChildOfType(node, "scoped_identifier") };
            if(ts_node_is_null(imp)) imp = astFirstNamedChildOfType(node, "identifier");

            pushExtractedImport(out, std::string{ trimAsciiView(astNodeText(imp, src)) });
            return;
        }

        if(kind == "class_declaration"
            || kind == "interface_declaration"
            || kind == "enum_declaration"
            || kind == "record_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, currentOwner, "", true);
            if(const TSNode superNode{ ts_node_child_by_field_name(node, "superclass", 10U) };
                !ts_node_is_null(superNode) && ts_node_named_child_count(superNode) > 0U)
            {
                pushExtractedInheritance(
                    out,
                    typeName,
                    extractShortTypeName(astNodeText(ts_node_named_child(superNode, 0U), src)));
            }

            walkJavaNode(ts_node_child_by_field_name(node, "body", 4U), src, typeName, out);
            return;
        }

        if(kind == "field_declaration")
        {
            const std::string typeStr{ trimAsciiView(astNodeText(ts_node_child_by_field_name( node, "type", 4U), src)) };

            const uint32_t cc{ ts_node_named_child_count(node) };
            for(uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode ch{ ts_node_named_child(node, i) };
                if(astNodeHasType(ch, "variable_declarator"))
                {
                    const TSNode vName{ ts_node_child_by_field_name(ch, "name", 4U) };
                    pushExtractedSymbol(
                        out,
                        vName,
                        node,
                        src,
                        std::string{ trimAsciiView(astNodeText(vName, src)) },
                        SymbolKind::MemberVariable,
                        currentOwner,
                        typeStr,
                        false);
                }
            }
            return;
        }

        if(kind == "method_declaration" || kind == "constructor_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            const TSNode bodyNode{ ts_node_child_by_field_name(node, "body", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::MemberFunction,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(typeNode, src)) },
                !ts_node_is_null(bodyNode));

            return;
        }

        if(kind == "enum_constant")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::EnumConstant,
                currentOwner,
                "",
                false);
            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkJavaNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    void walkCSharpNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "using_directive")
        {
            TSNode target{ astFirstNamedChildOfType(node, "qualified_name") };
            if(ts_node_is_null(target)) target = astFirstNamedChildOfType(node, "identifier");

            pushExtractedImport(out, std::string{ trimAsciiView(astNodeText(target, src)) });
            return;
        }

        if(kind == "namespace_declaration" || kind == "file_scoped_namespace_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::Namespace,
                "",
                "",
                false);
            if(const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) }; !ts_node_is_null(body))
            {
                walkCSharpNode(body, src, currentOwner, out);
                return;
            }
        }

        if(kind == "class_declaration"
            || kind == "struct_declaration"
            || kind == "interface_declaration"
            || kind == "enum_declaration"
            || kind == "record_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, currentOwner, "", true);
            appendTypeListInheritance(out, typeName, astFirstNamedChildOfType(node, "base_list"), src);

            walkCSharpNode(ts_node_child_by_field_name(node, "body", 4U), src, typeName, out);
            return;
        }

        if(kind == "property_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::MemberVariable,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(typeNode, src)) },
                false);

            return;
        }

        if(kind == "method_declaration" || kind == "constructor_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            TSNode retNode{ ts_node_child_by_field_name(node, "returns", 7U) };
            if(ts_node_is_null(retNode)) retNode = ts_node_child_by_field_name(node, "type", 4U);

            const TSNode bodyNode{ ts_node_child_by_field_name(node, "body", 4U) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nameNode, src)) },
                SymbolKind::MemberFunction,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(retNode, src)) },
                !ts_node_is_null(bodyNode));

            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkCSharpNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    void extractPythonInitSelfAttrs(
        const TSNode blockNode,
        const std::string_view src,
        const std::string& classOwner,
        FileSymbols& out)
    {
        if(ts_node_is_null(blockNode) || classOwner.empty()) return;

        const uint32_t count{ ts_node_named_child_count(blockNode) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode stmt{ ts_node_named_child(blockNode, i) };
            if(!astNodeHasType(stmt, "expression_statement")) continue;

            const TSNode assign{ astFirstNamedChildOfType(stmt, "assignment") };
            const TSNode left{ ts_node_is_null(assign) ? TSNode{} : ts_node_child_by_field_name(assign, "left", 4U) };
            if(!astNodeHasType(left, "attribute")) continue;

            if(trimAsciiView(astNodeText(ts_node_child_by_field_name(left, "object", 6U), src)) == "self")
            {
                const TSNode attr{ ts_node_child_by_field_name(left, "attribute", 9U) };
                const TSNode typeNode{ ts_node_child_by_field_name(assign, "type", 4U) };
                pushExtractedSymbol(
                    out,
                    attr,
                    assign,
                    src,
                    std::string{ trimAsciiView(astNodeText(attr, src)) },
                    SymbolKind::MemberVariable,
                    classOwner,
                    std::string{ trimAsciiView(astNodeText(typeNode, src)) },
                    false);
            }
        }
    }

    void walkPythonNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "import_from_statement")
        {
            pushExtractedImport(out, std::string{ trimAsciiView(astNodeText(ts_node_child_by_field_name( node, "module_name", 11U), src)) });

            return;
        }

        if(kind == "class_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string className{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                className,
                SymbolKind::ClassOrStruct,
                currentOwner,
                "",
                true);
            appendTypeListInheritance(out, className, ts_node_child_by_field_name(node, "superclasses", 12U), src);

            walkPythonNode(ts_node_child_by_field_name(node, "body", 4U), src, className, out);
            return;
        }

        if(kind == "function_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode retNode{ ts_node_child_by_field_name(node, "return_type", 11U) };
            const std::string fnName{ trimAsciiView(astNodeText(nameNode, src)) };
            pushExtractedSymbol(
                out,
                nameNode,
                node,
                src,
                fnName,
                currentOwner.empty() ? SymbolKind::Function : SymbolKind::MemberFunction,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(retNode, src)) },
                true);

            if(!currentOwner.empty() && fnName == "__init__")
            {
                extractPythonInitSelfAttrs(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);
            }

            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkPythonNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    void walkProtoNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "import")
        {
            pushExtractedImport(out, stripQuoteOrAngleDelimiters(astNodeText(astFirstNamedChildOfType(node, "string"), src)));
            return;
        }

        if(kind == "package")
        {
            const TSNode id{ astFirstNamedChildOfType(node, "full_ident") };
            pushExtractedSymbol(
                out,
                id,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(id, src)) },
                SymbolKind::Namespace,
                "",
                "",
                false);
            return;
        }

        if(kind == "message")
        {
            const TSNode nm{ astFirstNamedChildOfType(node, "message_name") };
            const std::string msgName{ trimAsciiView(astNodeText(nm, src)) };
            pushExtractedSymbol(out, nm, node, src, msgName, SymbolKind::ClassOrStruct, currentOwner, "", true);
            walkProtoNode(astFirstNamedChildOfType(node, "message_body"), src, msgName, out);

            return;
        }

        if(kind == "field" || kind == "oneof_field")
        {
            const TSNode tp{ astFirstNamedChildOfType(node, "type") };
            const TSNode nm{ astFirstNamedChildOfType(node, "identifier") };
            pushExtractedSymbol(
                out,
                nm,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nm, src)) },
                SymbolKind::MemberVariable,
                currentOwner,
                std::string{ trimAsciiView(astNodeText(tp, src)) },
                false);

            return;
        }

        if(kind == "rpc")
        {
            const TSNode nm{ astFirstNamedChildOfType(node, "rpc_name") };
            pushExtractedSymbol(
                out,
                nm,
                node,
                src,
                std::string{ trimAsciiView(astNodeText(nm, src)) },
                SymbolKind::MemberFunction,
                currentOwner,
                "",
                false);
            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkProtoNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    void walkMarkdownNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if(ts_node_is_null(node)) return;

        const std::string_view kind{ ts_node_type(node) };

        if(kind == "atx_heading" || kind == "setext_heading")
        {
            const TSNode content{ ts_node_child_by_field_name(node, "heading_content", 15U) };
            if(const std::string title{ trimAsciiView(astNodeText(content, src)) }; !title.empty())
            {
                pushExtractedSymbol(out, content, node, src, title, SymbolKind::Namespace, currentOwner, "", false);
            }

            return;
        }

        const uint32_t cc{ ts_node_named_child_count(node) };
        for(uint32_t i{ 0U }; i < cc; ++i) walkMarkdownNode(ts_node_named_child(node, i), src, currentOwner, out);
    }

    FileSymbols extractSymbolsFromTree(
        const TSTree* tree,
        const std::string_view source,
        const Language lang,
        const std::string_view relativePath,
        const int64_t mtimeNs)
    {
        FileSymbols out{};
        out.m_relativePath = normalizeRepoRelativePath(relativePath);
        out.m_mtimeNs = mtimeNs;
        out.m_fileSize = source.size();

        out.m_language = static_cast<uint8_t>(lang);

        if(!tree || source.empty()) return out;

        const TSNode root{ ts_tree_root_node(tree) };
        if(ts_node_is_null(root)) return out;

        switch(lang)
        {
        case Language::C:
        case Language::Cpp:        walkCCppNode(root, source, "", out); break;
        case Language::Go:         walkGoNode(root, source, out); break;
        case Language::JavaScript: walkJsTsNode(root, source, "", false, out); break;

        case Language::TypeScript: walkJsTsNode(root, source, "", true, out); break;
        case Language::Rust:       walkRustNode(root, source, "", out); break;
        case Language::Java:       walkJavaNode(root, source, "", out); break;
        case Language::CSharp:     walkCSharpNode(root, source, "", out); break;

        case Language::Python:     walkPythonNode(root, source, "", out); break;
        case Language::Proto:      walkProtoNode(root, source, "", out); break;
        case Language::Markdown:   walkMarkdownNode(root, source, "", out); break;
        case Language::None:

        default:                   break;
        }

        return out;
    }

    bool extractSymbolsFromDiskFile(
        TSParser* parser,
        const std::filesystem::path& fullPath,
        const std::string_view relativePath,
        const Language lang,
        FileSymbols& outSymbols)
    {
        outSymbols = FileSymbols{};
        if(!parser || fullPath.empty() || !isTsLanguageSupported(lang)) return false;

        std::error_code ec{};
        const auto ftime{ std::filesystem::last_write_time(fullPath, ec) };
        if(ec) return false;

        const int64_t mtimeNs{
            std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch()).count()
        };

        std::ifstream ifs{ fullPath, std::ios::binary | std::ios::ate };
        if(!ifs.is_open()) return false;

        const std::streampos endPos{ ifs.tellg() };
        if(endPos < 0) return false;

        std::string source(static_cast<size_t>(endPos), '\0');
        ifs.seekg(0, std::ios::beg);
        if(!source.empty() && !ifs.read(source.data(), static_cast<std::streamsize>(source.size())))
        {
            return false;
        }

        const TSTreePtr tree{ parseSourceOnce(parser, lang, source) };
        if(!tree) return false;

        const std::string pathStr{ relativePath.empty() ? fullPath.generic_string() : std::string{ relativePath } };
        outSymbols = extractSymbolsFromTree(tree.get(), source, lang, pathStr, mtimeNs);
        return true;
    }
}