#include "intelligence/symbol_extractor.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <utility>

namespace rogue
{
    namespace
    {
        constexpr std::array<bool, 256> makeSpaceLut() noexcept
        {
            std::array<bool, 256> lut{};
            lut[static_cast<unsigned char>(' ')] = true;
            lut[static_cast<unsigned char>('\t')] = true;
            lut[static_cast<unsigned char>('\n')] = true;
            lut[static_cast<unsigned char>('\r')] = true;
            lut[static_cast<unsigned char>('\v')] = true;
            lut[static_cast<unsigned char>('\f')] = true;
            return lut;
        }

        constexpr std::array<bool, 256> makeWordLut() noexcept
        {
            std::array<bool, 256> lut{};
            for (unsigned char c{ '0' }; c <= '9'; ++c) lut[c] = true;
            for (unsigned char c{ 'A' }; c <= 'Z'; ++c) lut[c] = true;
            for (unsigned char c{ 'a' }; c <= 'z'; ++c) lut[c] = true;
            lut[static_cast<unsigned char>('_')] = true;
            return lut;
        }

        inline constexpr std::array<bool, 256> kSpaceLut{ makeSpaceLut() };
        inline constexpr std::array<bool, 256> kWordLut{ makeWordLut() };

        [[nodiscard]] constexpr bool isSpaceByte(const char ch) noexcept
        {
            return kSpaceLut[static_cast<unsigned char>(ch)];
        }

        [[nodiscard]] constexpr bool isWordByte(const char ch) noexcept
        {
            return kWordLut[static_cast<unsigned char>(ch)];
        }

        struct GapStreamReader
        {
            std::string_view m_prefix{};
            std::string_view m_suffix{};
        };

        const char* gapReadCallback(
            void* payload,
            const uint32_t byteIndex,
            TSPoint /*position*/,
            uint32_t* bytesRead) noexcept
        {
            const auto* reader{ static_cast<const GapStreamReader*>(payload) };
            const size_t pos{ static_cast<size_t>(byteIndex) };
            const size_t pLen{ reader->m_prefix.size() };

            if (pos < pLen)
            {
                *bytesRead = static_cast<uint32_t>(pLen - pos);
                return reader->m_prefix.data() + pos;
            }

            const size_t sPos{ pos - pLen };
            if (sPos < reader->m_suffix.size())
            {
                *bytesRead = static_cast<uint32_t>(reader->m_suffix.size() - sPos);
                return reader->m_suffix.data() + sPos;
            }

            *bytesRead = 0U;
            return nullptr;
        }

        void appendTypeListInheritance(
            FileSymbols& out,
            const std::string& derived,
            const TSNode listNode,
            const std::string_view src)
        {
            if (ts_node_is_null(listNode)) return;
            const uint32_t count{ ts_node_named_child_count(listNode) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                pushInheritance(out, derived, extractShortTypeName(nodeText(ts_node_named_child(listNode, i), src)));
            }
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
            std::string fnName;
            std::string owner;
            extractCCppFunctionName(funcDecl, src, currentOwner, nameNode, fnName, owner);
            const SymbolKind symKind{ owner.empty() ? defaultNonOwnerKind : SymbolKind::MemberFunction };
            pushSymbol(
                out, nameNode, parentNode, src,
                std::move(fnName), symKind, std::move(owner),
                extractCCppReturnType(parentNode, src), isImpl
            );
        }

        void dispatchWalk(
            const TSNode root,
            const Language lang,
            const std::string_view src,
            FileSymbols& out)
        {
            switch (lang)
            {
                case Language::C:
                case Language::Cpp:
                    walkCCppNode(root, src, "", out);
                    break;
                case Language::Go:
                    walkGoNode(root, src, out);
                    break;
                case Language::JavaScript:
                    walkJsNode(root, src, "", out);
                    break;
                case Language::Rust:
                    walkRustNode(root, src, "", out);
                    break;
                case Language::Java:
                    walkJavaNode(root, src, "", out);
                    break;
                case Language::CSharp:
                    walkCSharpNode(root, src, "", out);
                    break;
                case Language::Python:
                    walkPythonNode(root, src, "", out);
                    break;
                case Language::Proto:
                    walkProtoNode(root, src, "", out);
                    break;
                case Language::TypeScript:
                	walkTsNode(root, src, "", out);
                	break;
                case Language::Markdown:
                	walkMarkdownNode(root, src, "", out);
                	break;
                case Language::None:
                default:
                    break;
            }
        }
    
        [[nodiscard]] std::string extractTsTypeAnnotation(const TSNode typeNode, const std::string_view src)
        {
            std::string_view sv{ trimSv(nodeText(typeNode, src)) };
            if (sv.starts_with(':'))
            {
                sv = trimSv(sv.substr(1ULL));
            }
            return std::string(sv);
        }
    } // namespace

    std::string_view trimSv(std::string_view sv) noexcept
    {
        while (!sv.empty() && isSpaceByte(sv.front())) sv.remove_prefix(1ULL);
        while (!sv.empty() && isSpaceByte(sv.back())) sv.remove_suffix(1ULL);
        return sv;
    }

    std::string_view nodeText(const TSNode node, const std::string_view src) noexcept
    {
        if (ts_node_is_null(node)) return {};
        const uint32_t start{ ts_node_start_byte(node) };
        const uint32_t end{ ts_node_end_byte(node) };
        if (start >= end || end > src.size()) return {};
        return src.substr(start, end - start);
    }

    std::string stripDelimiters(std::string_view sv)
    {
        sv = trimSv(sv);
        if (sv.size() >= 2ULL)
        {
            const char first{ sv.front() };
            const char last{ sv.back() };
            if ((first == '"' && last == '"') ||
                (first == '\'' && last == '\'') ||
                (first == '<' && last == '>') ||
                (first == '`' && last == '`'))
            {
                sv.remove_prefix(1ULL);
                sv.remove_suffix(1ULL);
            }
        }
        return std::string(sv);
    }

    std::string compactSignature(const TSNode node, const std::string_view src)
    {
        const std::string_view raw{ nodeText(node, src) };
        std::string out;
        out.reserve(std::min<size_t>(raw.size(), kMaxSignatureLength));

        bool lastWasSpace{ true };
        for (const char ch : raw)
        {
            if (ch == '{' || ch == '\n' || ch == '\r') break;
            if (isSpaceByte(ch))
            {
                if (!lastWasSpace)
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
            if (out.size() >= kMaxSignatureLength) break;
        }

        while (!out.empty() && (out.back() == ' ' || out.back() == ';')) out.pop_back();
        return out;
    }

    std::string extractShortTypeName(std::string_view raw)
    {
        raw = trimSv(raw);
        if (raw.empty()) return {};

        for (const char delim : { '<', '[' })
        {
            if (const size_t pos{ raw.find(delim) }; pos != std::string_view::npos)
            {
                raw = trimSv(raw.substr(0ULL, pos));
            }
        }

        while (!raw.empty() &&
               (raw.back() == '*' || raw.back() == '&' || raw.back() == '?' || isSpaceByte(raw.back())))
        {
            raw.remove_suffix(1ULL);
        }

        if (const size_t lastSpace{ raw.find_last_of(" \t\r\n") }; lastSpace != std::string_view::npos)
        {
            raw = raw.substr(lastSpace + 1ULL);
        }

        while (!raw.empty() && (raw.front() == '*' || raw.front() == '&')) raw.remove_prefix(1ULL);

        if (const size_t lastColon{ raw.rfind("::") }; lastColon != std::string_view::npos)
        {
            raw = raw.substr(lastColon + 2ULL);
        }
        if (const size_t lastDot{ raw.rfind('.') }; lastDot != std::string_view::npos)
        {
            raw = raw.substr(lastDot + 1ULL);
        }

        return std::string(trimSv(raw));
    }

    bool isNodeType(const TSNode node, const std::string_view expected) noexcept
    {
        return !ts_node_is_null(node) && std::string_view(ts_node_type(node)) == expected;
    }

    TSNode findFirstNamedChildOfType(const TSNode parent, const std::string_view kind) noexcept
    {
        if (ts_node_is_null(parent)) return TSNode{};
        const uint32_t count{ ts_node_named_child_count(parent) };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode child{ ts_node_named_child(parent, i) };
            if (isNodeType(child, kind)) return child;
        }
        return TSNode{};
    }

    void pushSymbol(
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
        if (name.empty()) return;
        const TSNode anchor{ ts_node_is_null(nameNode) ? sigNode : nameNode };
        const TSPoint pt{ ts_node_is_null(anchor) ? TSPoint{ 0U, 0U } : ts_node_start_point(anchor) };

        IndexedSymbol sym;
        sym.m_name = std::move(name);
        sym.m_kind = kind;
        sym.m_ownerType = std::move(ownerType);
        sym.m_returnType = std::string(trimSv(returnType));
        sym.m_filePath = out.m_relativePath;
        sym.m_lineNumber = pt.row + 1U;
        sym.m_column = pt.column;
        sym.m_signature = compactSignature(sigNode, src);
        sym.m_isImplementation = isImpl;
        out.m_symbols.push_back(std::move(sym));
    }

    void pushImport(FileSymbols& out, std::string importPath)
    {
        if (importPath.empty()) return;
        if (std::find(out.m_imports.begin(), out.m_imports.end(), importPath) == out.m_imports.end())
        {
            out.m_imports.push_back(std::move(importPath));
        }
    }

    void pushInheritance(FileSymbols& out, std::string derived, std::string base)
    {
        if (derived.empty() || base.empty() || derived == base) return;
        out.m_inheritance.push_back(InheritanceEdge{ std::move(derived), std::move(base) });
    }

    // =========================================================================
    // C & C++ Extractor
    // =========================================================================

    TSNode findFunctionDeclarator(const TSNode node) noexcept
    {
        if (ts_node_is_null(node)) return TSNode{};
        if (isNodeType(node, "function_declarator")) return node;

        const std::string_view kind{ ts_node_type(node) };
        if (kind == "pointer_declarator" || kind == "reference_declarator" ||
            kind == "parenthesized_declarator" || kind == "init_declarator")
        {
            if (const TSNode inner{ ts_node_child_by_field_name(node, "declarator", 10U) }; !ts_node_is_null(inner))
            {
                return findFunctionDeclarator(inner);
            }
            const uint32_t count{ ts_node_named_child_count(node) };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                if (const TSNode found{ findFunctionDeclarator(ts_node_named_child(node, i)) }; !ts_node_is_null(found))
                {
                    return found;
                }
            }
        }
        return TSNode{};
    }

    TSNode unwrapVariableDeclaratorName(TSNode node) noexcept
    {
        while (!ts_node_is_null(node))
        {
            const std::string_view kind{ ts_node_type(node) };
            if (kind == "identifier" || kind == "field_identifier" || kind == "type_identifier") return node;
            if (kind == "function_declarator") return TSNode{};

            if (const TSNode decl{ ts_node_child_by_field_name(node, "declarator", 10U) }; !ts_node_is_null(decl))
            {
                node = decl;
                continue;
            }

            const uint32_t count{ ts_node_named_child_count(node) };
            TSNode next{};
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                const std::string_view ck{ ts_node_type(child) };
                if (ck == "identifier" || ck == "field_identifier" ||
                    ck == "pointer_declarator" || ck == "reference_declarator" ||
                    ck == "array_declarator" || ck == "init_declarator")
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
        if (ts_node_is_null(declNode)) return {};
        const TSNode typeNode{ ts_node_child_by_field_name(declNode, "type", 4U) };
        std::string result{ trimSv(nodeText(typeNode, src)) };

        const TSNode declarator{ ts_node_child_by_field_name(declNode, "declarator", 10U) };
        if (isNodeType(declarator, "pointer_declarator"))
        {
            result.push_back('*');
        }
        else if (isNodeType(declarator, "reference_declarator"))
        {
            result.append(nodeText(declarator, src).starts_with("&&") ? "&&" : "&");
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
        if (ts_node_is_null(funcDecl)) return;

        TSNode decl{ ts_node_child_by_field_name(funcDecl, "declarator", 10U) };
        while (isNodeType(decl, "parenthesized_declarator") ||
               isNodeType(decl, "pointer_declarator") ||
               isNodeType(decl, "reference_declarator"))
        {
            if (const TSNode inner{ ts_node_child_by_field_name(decl, "declarator", 10U) }; !ts_node_is_null(inner))
            {
                decl = inner;
            }
            else if (ts_node_named_child_count(decl) > 0U)
            {
                decl = ts_node_named_child(decl, 0U);
            }
            else
            {
                decl = TSNode{};
            }
        }

        if (ts_node_is_null(decl)) return;

        if (isNodeType(decl, "qualified_identifier"))
        {
            const TSNode scopeNode{ ts_node_child_by_field_name(decl, "scope", 5U) };
            TSNode nameNode{ ts_node_child_by_field_name(decl, "name", 4U) };
            std::string scopeStr{ extractShortTypeName(nodeText(scopeNode, src)) };

            while (isNodeType(nameNode, "qualified_identifier"))
            {
                const TSNode innerScope{ ts_node_child_by_field_name(nameNode, "scope", 5U) };
                if (const std::string innerScopeStr{ extractShortTypeName(nodeText(innerScope, src)) }; !innerScopeStr.empty())
                {
                    scopeStr = innerScopeStr;
                }
                nameNode = ts_node_child_by_field_name(nameNode, "name", 4U);
            }

            if (!scopeStr.empty()) outOwner = std::move(scopeStr);
            outNameNode = nameNode;
            outName = std::string(trimSv(nodeText(nameNode, src)));
            return;
        }

        outNameNode = decl;
        outName = std::string(trimSv(nodeText(decl, src)));
    }

    void walkCCppNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "preproc_include")
        {
            pushImport(out, stripDelimiters(nodeText(ts_node_child_by_field_name(node, "path", 4U), src)));
            return;
        }

        if (kind == "namespace_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            if (const std::string nsName{ trimSv(nodeText(nameNode, src)) }; !nsName.empty())
            {
                pushSymbol(out, nameNode, node, src, nsName, SymbolKind::Namespace, "", "", false);
            }
            walkCCppNode(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);
            return;
        }

        if (kind == "class_specifier" || kind == "struct_specifier" || kind == "union_specifier")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ extractShortTypeName(nodeText(nameNode, src)) };
            const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) };

            if (!typeName.empty() && !ts_node_is_null(body))
            {
                pushSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, currentOwner, "", false);

                const TSNode baseClause{ findFirstNamedChildOfType(node, "base_class_clause") };
                if (!ts_node_is_null(baseClause))
                {
                    const uint32_t baseCount{ ts_node_named_child_count(baseClause) };
                    for (uint32_t i{ 0U }; i < baseCount; ++i)
                    {
                        const TSNode bc{ ts_node_named_child(baseClause, i) };
                        const std::string_view bk{ ts_node_type(bc) };
                        if (bk == "type_identifier" || bk == "qualified_identifier" || bk == "template_type")
                        {
                            pushInheritance(out, typeName, extractShortTypeName(nodeText(bc, src)));
                        }
                    }
                }

                walkCCppNode(body, src, typeName, out);
            }
            return;
        }

        if (kind == "enum_specifier")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string enumName{ extractShortTypeName(nodeText(nameNode, src)) };
            const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) };

            if (!enumName.empty() && !ts_node_is_null(body))
            {
                pushSymbol(out, nameNode, node, src, enumName, SymbolKind::ClassOrStruct, currentOwner, "", false);
            }
            if (!ts_node_is_null(body))
            {
                const std::string evOwner{ enumName.empty() ? currentOwner : enumName };
                const uint32_t childCount{ ts_node_named_child_count(body) };
                for (uint32_t i{ 0U }; i < childCount; ++i)
                {
                    const TSNode ev{ ts_node_named_child(body, i) };
                    if (isNodeType(ev, "enumerator"))
                    {
                        const TSNode evName{ ts_node_child_by_field_name(ev, "name", 4U) };
                        pushSymbol(out, evName, ev, src, std::string(trimSv(nodeText(evName, src))),
                                   SymbolKind::EnumConstant, evOwner, "", false);
                    }
                }
            }
            return;
        }

        if (kind == "type_definition")
        {
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            const TSNode aliasNameNode{ unwrapVariableDeclaratorName(ts_node_child_by_field_name(node, "declarator", 10U)) };
            const std::string aliasName{ trimSv(nodeText(aliasNameNode, src)) };

            if (!aliasName.empty())
            {
                pushSymbol(out, aliasNameNode, node, src, aliasName, SymbolKind::ClassOrStruct, currentOwner, "", false);
            }

            if (!ts_node_is_null(typeNode))
            {
                const std::string_view tk{ ts_node_type(typeNode) };
                if (tk == "struct_specifier" || tk == "union_specifier" || tk == "enum_specifier")
                {
                    const TSNode innerName{ ts_node_child_by_field_name(typeNode, "name", 4U) };
                    const TSNode innerBody{ ts_node_child_by_field_name(typeNode, "body", 4U) };
                    if (ts_node_is_null(innerName) && !ts_node_is_null(innerBody))
                    {
                        if (tk == "enum_specifier")
                        {
                            const uint32_t evCount{ ts_node_named_child_count(innerBody) };
                            for (uint32_t i{ 0U }; i < evCount; ++i)
                            {
                                const TSNode ev{ ts_node_named_child(innerBody, i) };
                                if (isNodeType(ev, "enumerator"))
                                {
                                    const TSNode evName{ ts_node_child_by_field_name(ev, "name", 4U) };
                                    pushSymbol(out, evName, ev, src, std::string(trimSv(nodeText(evName, src))),
                                               SymbolKind::EnumConstant, aliasName, "", false);
                                }
                            }
                        }
                        else
                        {
                            walkCCppNode(innerBody, src, aliasName, out);
                        }
                    }
                    else if (!ts_node_is_null(innerName))
                    {
                        walkCCppNode(typeNode, src, currentOwner, out);
                    }
                }
            }
            return;
        }

        if (kind == "alias_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::ClassOrStruct, currentOwner, std::string(trimSv(nodeText(typeNode, src))), false);
            return;
        }

        if (kind == "function_definition")
        {
            if (const TSNode funcDecl{ findFunctionDeclarator(ts_node_child_by_field_name(node, "declarator", 10U)) };
                !ts_node_is_null(funcDecl))
            {
                extractCCppCallableSymbol(node, funcDecl, src, currentOwner, SymbolKind::Function, true, out);
            }
            return;
        }

        if (kind == "field_declaration")
        {
            const std::string fieldType{ extractCCppReturnType(node, src) };
            const uint32_t childCount{ ts_node_named_child_count(node) };
            for (uint32_t i{ 0U }; i < childCount; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if (const TSNode funcDecl{ findFunctionDeclarator(child) }; !ts_node_is_null(funcDecl))
                {
                    extractCCppCallableSymbol(node, funcDecl, src, currentOwner, SymbolKind::MemberFunction, false, out);
                    continue;
                }

                if (const TSNode fieldNameNode{ unwrapVariableDeclaratorName(child) };
                    !ts_node_is_null(fieldNameNode) && isNodeType(fieldNameNode, "field_identifier"))
                {
                    pushSymbol(out, fieldNameNode, node, src, std::string(trimSv(nodeText(fieldNameNode, src))),
                               SymbolKind::MemberVariable, currentOwner, fieldType, false);
                }
            }
            return;
        }

        if (kind == "declaration")
        {
            if (const TSNode funcDecl{ findFunctionDeclarator(ts_node_child_by_field_name(node, "declarator", 10U)) };
                !ts_node_is_null(funcDecl))
            {
                extractCCppCallableSymbol(node, funcDecl, src, currentOwner, SymbolKind::Function, false, out);
                return;
            }
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkCCppNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // Go Extractor
    // =========================================================================

    std::string extractGoReceiverType(const TSNode receiverList, const std::string_view src)
    {
        if (ts_node_is_null(receiverList)) return {};
        const TSNode param{ findFirstNamedChildOfType(receiverList, "parameter_declaration") };
        if (ts_node_is_null(param)) return {};
        return extractShortTypeName(nodeText(ts_node_child_by_field_name(param, "type", 4U), src));
    }

    void walkGoNode(const TSNode node, const std::string_view src, FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "package_clause")
        {
            const TSNode pkg{ findFirstNamedChildOfType(node, "package_identifier") };
            pushSymbol(out, pkg, node, src, std::string(trimSv(nodeText(pkg, src))), SymbolKind::Namespace, "", "", false);
            return;
        }

        if (kind == "import_spec")
        {
            pushImport(out, stripDelimiters(nodeText(ts_node_child_by_field_name(node, "path", 4U), src)));
            return;
        }

        if (kind == "type_spec")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ trimSv(nodeText(nameNode, src)) };
            const TSNode typeBody{ ts_node_child_by_field_name(node, "type", 4U) };

            pushSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, "", "", false);

            if (isNodeType(typeBody, "struct_type"))
            {
                const TSNode fieldList{ findFirstNamedChildOfType(typeBody, "field_declaration_list") };
                if (!ts_node_is_null(fieldList))
                {
                    const uint32_t fCount{ ts_node_named_child_count(fieldList) };
                    for (uint32_t i{ 0U }; i < fCount; ++i)
                    {
                        const TSNode fd{ ts_node_named_child(fieldList, i) };
                        if (!isNodeType(fd, "field_declaration")) continue;

                        const std::string fTypeStr{ trimSv(nodeText(ts_node_child_by_field_name(fd, "type", 4U), src)) };
                        bool hasFieldName{ false };

                        const uint32_t fc{ ts_node_named_child_count(fd) };
                        for (uint32_t j{ 0U }; j < fc; ++j)
                        {
                            const TSNode child{ ts_node_named_child(fd, j) };
                            if (isNodeType(child, "field_identifier"))
                            {
                                hasFieldName = true;
                                pushSymbol(out, child, fd, src, std::string(trimSv(nodeText(child, src))),
                                           SymbolKind::MemberVariable, typeName, fTypeStr, false);
                            }
                        }
                        if (!hasFieldName && !fTypeStr.empty())
                        {
                            pushInheritance(out, typeName, extractShortTypeName(fTypeStr));
                        }
                    }
                }
            }
            else if (isNodeType(typeBody, "interface_type"))
            {
                const uint32_t ic{ ts_node_named_child_count(typeBody) };
                for (uint32_t i{ 0U }; i < ic; ++i)
                {
                    const TSNode elem{ ts_node_named_child(typeBody, i) };
                    const std::string_view ek{ ts_node_type(elem) };
                    if (ek == "method_elem" || ek == "method_spec")
                    {
                        const TSNode mName{ ts_node_child_by_field_name(elem, "name", 4U) };
                        const TSNode mResult{ ts_node_child_by_field_name(elem, "result", 6U) };
                        pushSymbol(out, mName, elem, src, std::string(trimSv(nodeText(mName, src))),
                                   SymbolKind::MemberFunction, typeName, std::string(trimSv(nodeText(mResult, src))), false);
                    }
                    else if (ek == "type_elem")
                    {
                        pushInheritance(out, typeName, extractShortTypeName(nodeText(elem, src)));
                    }
                }
            }
            return;
        }

        if (kind == "function_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode resNode{ ts_node_child_by_field_name(node, "result", 6U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::Function, "", std::string(trimSv(nodeText(resNode, src))), true);
            return;
        }

        if (kind == "method_declaration")
        {
            const TSNode recvNode{ ts_node_child_by_field_name(node, "receiver", 8U) };
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode resNode{ ts_node_child_by_field_name(node, "result", 6U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberFunction, extractGoReceiverType(recvNode, src),
                       std::string(trimSv(nodeText(resNode, src))), true);
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkGoNode(ts_node_named_child(node, i), src, out);
        }
    }

    // =========================================================================
    // JavaScript Extractor
    // =========================================================================

    void walkJsNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "import_statement")
        {
            pushImport(out, stripDelimiters(nodeText(ts_node_child_by_field_name(node, "source", 6U), src)));
            return;
        }

        if (kind == "class_declaration" || kind == "class")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string className{ trimSv(nodeText(nameNode, src)) };
            if (!className.empty())
            {
                pushSymbol(out, nameNode, node, src, className, SymbolKind::ClassOrStruct, currentOwner, "", false);
                if (const TSNode heritage{ findFirstNamedChildOfType(node, "class_heritage") };
                    !ts_node_is_null(heritage) && ts_node_named_child_count(heritage) > 0U)
                {
                    pushInheritance(out, className, extractShortTypeName(nodeText(ts_node_named_child(heritage, 0U), src)));
                }
            }
            walkJsNode(ts_node_child_by_field_name(node, "body", 4U), src, className.empty() ? currentOwner : className, out);
            return;
        }

        if (kind == "method_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberFunction, currentOwner, "", true);
            return;
        }

        if (kind == "field_definition")
        {
            const TSNode propNode{ ts_node_child_by_field_name(node, "property", 8U) };
            pushSymbol(out, propNode, node, src, std::string(trimSv(nodeText(propNode, src))),
                       SymbolKind::MemberVariable, currentOwner, "", false);
            return;
        }

        if (kind == "function_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::Function, currentOwner, "", true);
            return;
        }

        if (kind == "variable_declarator")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode valueNode{ ts_node_child_by_field_name(node, "value", 5U) };
            if (isNodeType(valueNode, "arrow_function") || isNodeType(valueNode, "function_expression"))
            {
                pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                           SymbolKind::Function, currentOwner, "", true);
                return;
            }
            if (isNodeType(valueNode, "call_expression") &&
                trimSv(nodeText(ts_node_child_by_field_name(valueNode, "function", 8U), src)) == "require")
            {
                if (const TSNode args{ ts_node_child_by_field_name(valueNode, "arguments", 9U) };
                    !ts_node_is_null(args) && ts_node_named_child_count(args) > 0U)
                {
                    if (const TSNode firstArg{ ts_node_named_child(args, 0U) }; isNodeType(firstArg, "string"))
                    {
                        pushImport(out, stripDelimiters(nodeText(firstArg, src)));
                    }
                }
                return;
            }
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkJsNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // Rust Extractor
    // =========================================================================

    void walkRustNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "use_declaration")
        {
            pushImport(out, std::string(trimSv(nodeText(ts_node_child_by_field_name(node, "argument", 8U), src))));
            return;
        }

        if (kind == "mod_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::Namespace, "", "", false);
            walkRustNode(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);
            return;
        }

        if (kind == "struct_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string structName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, structName, SymbolKind::ClassOrStruct, "", "", false);

            if (const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) };
                isNodeType(body, "field_declaration_list"))
            {
                const uint32_t fc{ ts_node_named_child_count(body) };
                for (uint32_t i{ 0U }; i < fc; ++i)
                {
                    const TSNode fd{ ts_node_named_child(body, i) };
                    if (!isNodeType(fd, "field_declaration")) continue;
                    const TSNode fName{ ts_node_child_by_field_name(fd, "name", 4U) };
                    const TSNode fType{ ts_node_child_by_field_name(fd, "type", 4U) };
                    pushSymbol(out, fName, fd, src, std::string(trimSv(nodeText(fName, src))),
                               SymbolKind::MemberVariable, structName, std::string(trimSv(nodeText(fType, src))), false);
                }
            }
            return;
        }

        if (kind == "enum_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string enumName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, enumName, SymbolKind::ClassOrStruct, "", "", false);

            if (const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) };
                isNodeType(body, "enum_variant_list"))
            {
                const uint32_t vc{ ts_node_named_child_count(body) };
                for (uint32_t i{ 0U }; i < vc; ++i)
                {
                    const TSNode ev{ ts_node_named_child(body, i) };
                    if (!isNodeType(ev, "enum_variant")) continue;
                    const TSNode vName{ ts_node_child_by_field_name(ev, "name", 4U) };
                    pushSymbol(out, vName, ev, src, std::string(trimSv(nodeText(vName, src))),
                               SymbolKind::EnumConstant, enumName, "", false);
                }
            }
            return;
        }

        if (kind == "trait_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string traitName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, traitName, SymbolKind::ClassOrStruct, "", "", false);
            appendTypeListInheritance(out, traitName, ts_node_child_by_field_name(node, "bounds", 6U), src);
            walkRustNode(ts_node_child_by_field_name(node, "body", 4U), src, traitName, out);
            return;
        }

        if (kind == "impl_item")
        {
            const std::string implOwner{ extractShortTypeName(nodeText(ts_node_child_by_field_name(node, "type", 4U), src)) };
            if (const TSNode traitNode{ ts_node_child_by_field_name(node, "trait", 5U) }; !ts_node_is_null(traitNode))
            {
                pushInheritance(out, implOwner, extractShortTypeName(nodeText(traitNode, src)));
            }
            walkRustNode(ts_node_child_by_field_name(node, "body", 4U), src, implOwner, out);
            return;
        }

        if (kind == "function_item" || kind == "function_signature_item")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode retNode{ ts_node_child_by_field_name(node, "return_type", 11U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       currentOwner.empty() ? SymbolKind::Function : SymbolKind::MemberFunction,
                       currentOwner, std::string(trimSv(nodeText(retNode, src))), kind == "function_item");
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkRustNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // Java Extractor
    // =========================================================================

    void walkJavaNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "package_declaration")
        {
            TSNode pkg{ findFirstNamedChildOfType(node, "scoped_identifier") };
            if (ts_node_is_null(pkg)) pkg = findFirstNamedChildOfType(node, "identifier");
            pushSymbol(out, pkg, node, src, std::string(trimSv(nodeText(pkg, src))), SymbolKind::Namespace, "", "", false);
            return;
        }

        if (kind == "import_declaration")
        {
            TSNode imp{ findFirstNamedChildOfType(node, "scoped_identifier") };
            if (ts_node_is_null(imp)) imp = findFirstNamedChildOfType(node, "identifier");
            pushImport(out, std::string(trimSv(nodeText(imp, src))));
            return;
        }

        if (kind == "class_declaration" || kind == "interface_declaration" ||
            kind == "enum_declaration" || kind == "record_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, currentOwner, "", false);

            if (const TSNode superNode{ ts_node_child_by_field_name(node, "superclass", 10U) };
                !ts_node_is_null(superNode) && ts_node_named_child_count(superNode) > 0U)
            {
                pushInheritance(out, typeName, extractShortTypeName(nodeText(ts_node_named_child(superNode, 0U), src)));
            }

            for (const std::string_view ifaceField : { std::string_view("interfaces"), std::string_view("super_interfaces") })
            {
                if (const TSNode ifaces{ ts_node_child_by_field_name(node, ifaceField.data(), static_cast<uint32_t>(ifaceField.size())) };
                    !ts_node_is_null(ifaces))
                {
                    const TSNode typeList{ findFirstNamedChildOfType(ifaces, "type_list") };
                    appendTypeListInheritance(out, typeName, ts_node_is_null(typeList) ? ifaces : typeList, src);
                }
            }
            if (const TSNode extIfaces{ findFirstNamedChildOfType(node, "extends_interfaces") }; !ts_node_is_null(extIfaces))
            {
                appendTypeListInheritance(out, typeName, findFirstNamedChildOfType(extIfaces, "type_list"), src);
            }

            walkJavaNode(ts_node_child_by_field_name(node, "body", 4U), src, typeName, out);
            return;
        }

        if (kind == "field_declaration")
        {
            const std::string typeStr{ trimSv(nodeText(ts_node_child_by_field_name(node, "type", 4U), src)) };
            const uint32_t cc{ ts_node_named_child_count(node) };
            for (uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if (isNodeType(child, "variable_declarator"))
                {
                    const TSNode vName{ ts_node_child_by_field_name(child, "name", 4U) };
                    pushSymbol(out, vName, node, src, std::string(trimSv(nodeText(vName, src))),
                               SymbolKind::MemberVariable, currentOwner, typeStr, false);
                }
            }
            return;
        }

        if (kind == "method_declaration" || kind == "constructor_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            const TSNode bodyNode{ ts_node_child_by_field_name(node, "body", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberFunction, currentOwner, std::string(trimSv(nodeText(typeNode, src))),
                       !ts_node_is_null(bodyNode));
            return;
        }

        if (kind == "enum_constant")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::EnumConstant, currentOwner, "", false);
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkJavaNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // C# Extractor
    // =========================================================================

    void walkCSharpNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "using_directive")
        {
            TSNode target{ findFirstNamedChildOfType(node, "qualified_name") };
            if (ts_node_is_null(target)) target = findFirstNamedChildOfType(node, "identifier");
            pushImport(out, std::string(trimSv(nodeText(target, src))));
            return;
        }

        if (kind == "namespace_declaration" || kind == "file_scoped_namespace_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::Namespace, "", "", false);
            if (const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) }; !ts_node_is_null(body))
            {
                walkCSharpNode(body, src, currentOwner, out);
                return;
            }
        }

        if (kind == "class_declaration" || kind == "struct_declaration" ||
            kind == "interface_declaration" || kind == "enum_declaration" ||
            kind == "record_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string typeName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, typeName, SymbolKind::ClassOrStruct, currentOwner, "", false);
            appendTypeListInheritance(out, typeName, findFirstNamedChildOfType(node, "base_list"), src);
            walkCSharpNode(ts_node_child_by_field_name(node, "body", 4U), src, typeName, out);
            return;
        }

        if (kind == "field_declaration")
        {
            if (const TSNode varDecl{ findFirstNamedChildOfType(node, "variable_declaration") }; !ts_node_is_null(varDecl))
            {
                const std::string typeStr{ trimSv(nodeText(ts_node_child_by_field_name(varDecl, "type", 4U), src)) };
                const uint32_t vc{ ts_node_named_child_count(varDecl) };
                for (uint32_t i{ 0U }; i < vc; ++i)
                {
                    const TSNode child{ ts_node_named_child(varDecl, i) };
                    if (isNodeType(child, "variable_declarator"))
                    {
                        TSNode vName{ ts_node_child_by_field_name(child, "name", 4U) };
                        if (ts_node_is_null(vName)) vName = findFirstNamedChildOfType(child, "identifier");
                        pushSymbol(out, vName, node, src, std::string(trimSv(nodeText(vName, src))),
                                   SymbolKind::MemberVariable, currentOwner, typeStr, false);
                    }
                }
            }
            return;
        }

        if (kind == "property_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberVariable, currentOwner, std::string(trimSv(nodeText(typeNode, src))), false);
            return;
        }

        if (kind == "method_declaration" || kind == "constructor_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            TSNode retNode{ ts_node_child_by_field_name(node, "returns", 7U) };
            if (ts_node_is_null(retNode)) retNode = ts_node_child_by_field_name(node, "type", 4U);
            const TSNode bodyNode{ ts_node_child_by_field_name(node, "body", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberFunction, currentOwner, std::string(trimSv(nodeText(retNode, src))),
                       !ts_node_is_null(bodyNode));
            return;
        }

        if (kind == "enum_member_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::EnumConstant, currentOwner, "", false);
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkCSharpNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // Python Extractor
    // =========================================================================

    void extractPythonInitSelfAttrs(
        const TSNode blockNode,
        const std::string_view src,
        const std::string& classOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(blockNode) || classOwner.empty()) return;
        const uint32_t count{ ts_node_named_child_count(blockNode) };
        for (uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode stmt{ ts_node_named_child(blockNode, i) };
            if (!isNodeType(stmt, "expression_statement")) continue;
            const TSNode assign{ findFirstNamedChildOfType(stmt, "assignment") };
            if (ts_node_is_null(assign)) continue;

            const TSNode left{ ts_node_child_by_field_name(assign, "left", 4U) };
            if (!isNodeType(left, "attribute")) continue;

            if (trimSv(nodeText(ts_node_child_by_field_name(left, "object", 6U), src)) == "self")
            {
                const TSNode attr{ ts_node_child_by_field_name(left, "attribute", 9U) };
                const TSNode typeNode{ ts_node_child_by_field_name(assign, "type", 4U) };
                pushSymbol(out, attr, assign, src, std::string(trimSv(nodeText(attr, src))),
                           SymbolKind::MemberVariable, classOwner, std::string(trimSv(nodeText(typeNode, src))), false);
            }
        }
    }

    void walkPythonNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "import_statement")
        {
            const uint32_t cc{ ts_node_named_child_count(node) };
            for (uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if (isNodeType(child, "dotted_name"))
                {
                    pushImport(out, std::string(trimSv(nodeText(child, src))));
                }
                else if (isNodeType(child, "aliased_import"))
                {
                    pushImport(out, std::string(trimSv(nodeText(ts_node_child_by_field_name(child, "name", 4U), src))));
                }
            }
            return;
        }

        if (kind == "import_from_statement")
        {
            pushImport(out, std::string(trimSv(nodeText(ts_node_child_by_field_name(node, "module_name", 11U), src))));
            return;
        }

        if (kind == "class_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string className{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, className, SymbolKind::ClassOrStruct, currentOwner, "", false);

            if (const TSNode supers{ ts_node_child_by_field_name(node, "superclasses", 12U) }; !ts_node_is_null(supers))
            {
                const uint32_t sc{ ts_node_named_child_count(supers) };
                for (uint32_t i{ 0U }; i < sc; ++i)
                {
                    pushInheritance(out, className, extractShortTypeName(nodeText(ts_node_named_child(supers, i), src)));
                }
            }

            walkPythonNode(ts_node_child_by_field_name(node, "body", 4U), src, className, out);
            return;
        }

        if (kind == "function_definition")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode retNode{ ts_node_child_by_field_name(node, "return_type", 11U) };
            const std::string fnName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, fnName,
                       currentOwner.empty() ? SymbolKind::Function : SymbolKind::MemberFunction,
                       currentOwner, std::string(trimSv(nodeText(retNode, src))), true);

            if (!currentOwner.empty() && fnName == "__init__")
            {
                extractPythonInitSelfAttrs(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);
            }
            return;
        }

        if (kind == "expression_statement" && !currentOwner.empty())
        {
            if (const TSNode assign{ findFirstNamedChildOfType(node, "assignment") }; !ts_node_is_null(assign))
            {
                const TSNode left{ ts_node_child_by_field_name(assign, "left", 4U) };
                if (isNodeType(left, "identifier"))
                {
                    const TSNode typeNode{ ts_node_child_by_field_name(assign, "type", 4U) };
                    pushSymbol(out, left, assign, src, std::string(trimSv(nodeText(left, src))),
                               SymbolKind::MemberVariable, currentOwner, std::string(trimSv(nodeText(typeNode, src))), false);
                }
            }
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkPythonNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // Protobuf Extractor
    // =========================================================================

    void walkProtoNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "import")
        {
            pushImport(out, stripDelimiters(nodeText(findFirstNamedChildOfType(node, "string"), src)));
            return;
        }

        if (kind == "package")
        {
            const TSNode ident{ findFirstNamedChildOfType(node, "full_ident") };
            pushSymbol(out, ident, node, src, std::string(trimSv(nodeText(ident, src))), SymbolKind::Namespace, "", "", false);
            return;
        }

        if (kind == "message")
        {
            const TSNode nameNode{ findFirstNamedChildOfType(node, "message_name") };
            const std::string msgName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, msgName, SymbolKind::ClassOrStruct, currentOwner, "", false);
            walkProtoNode(findFirstNamedChildOfType(node, "message_body"), src, msgName, out);
            return;
        }

        if (kind == "enum")
        {
            const TSNode nameNode{ findFirstNamedChildOfType(node, "enum_name") };
            const std::string enumName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, enumName, SymbolKind::ClassOrStruct, currentOwner, "", false);
            walkProtoNode(findFirstNamedChildOfType(node, "enum_body"), src, enumName, out);
            return;
        }

        if (kind == "service")
        {
            const TSNode nameNode{ findFirstNamedChildOfType(node, "service_name") };
            const std::string svcName{ trimSv(nodeText(nameNode, src)) };
            pushSymbol(out, nameNode, node, src, svcName, SymbolKind::ClassOrStruct, currentOwner, "", false);

            const uint32_t cc{ ts_node_named_child_count(node) };
            for (uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if (!isNodeType(child, "service_name")) walkProtoNode(child, src, svcName, out);
            }
            return;
        }

        if (kind == "field" || kind == "oneof_field")
        {
            const TSNode typeNode{ findFirstNamedChildOfType(node, "type") };
            const TSNode nameNode{ findFirstNamedChildOfType(node, "identifier") };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberVariable, currentOwner, std::string(trimSv(nodeText(typeNode, src))), false);
            return;
        }

        if (kind == "map_field")
        {
            const TSNode nameNode{ findFirstNamedChildOfType(node, "identifier") };
            const TSNode keyNode{ findFirstNamedChildOfType(node, "key_type") };
            const TSNode valNode{ findFirstNamedChildOfType(node, "type") };
            std::string mapType{ "map<" };
            mapType.append(trimSv(nodeText(keyNode, src)));
            mapType.append(", ");
            mapType.append(trimSv(nodeText(valNode, src)));
            mapType.push_back('>');
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberVariable, currentOwner, std::move(mapType), false);
            return;
        }

        if (kind == "enum_field")
        {
            const TSNode nameNode{ findFirstNamedChildOfType(node, "identifier") };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::EnumConstant, currentOwner, "", false);
            return;
        }

        if (kind == "rpc")
        {
            const TSNode nameNode{ findFirstNamedChildOfType(node, "rpc_name") };
            std::string respType;
            const uint32_t cc{ ts_node_named_child_count(node) };
            uint32_t msgTypeSeen{ 0U };
            for (uint32_t i{ 0U }; i < cc; ++i)
            {
                const TSNode child{ ts_node_named_child(node, i) };
                if (isNodeType(child, "message_or_enum_type") && ++msgTypeSeen == 2U)
                {
                    respType = std::string(trimSv(nodeText(child, src)));
                    break;
                }
            }
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberFunction, currentOwner, std::move(respType), false);
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkProtoNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // TypeScript Extractor
    // =========================================================================

    void walkTsNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "import_statement")
        {
            pushImport(out, stripDelimiters(nodeText(ts_node_child_by_field_name(node, "source", 6U), src)));
            return;
        }

        if (kind == "internal_module" || kind == "module")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string nsName{ stripDelimiters(nodeText(nameNode, src)) };
            if (!nsName.empty())
            {
                pushSymbol(out, nameNode, node, src, nsName, SymbolKind::Namespace, currentOwner, "", false);
            }
            walkTsNode(ts_node_child_by_field_name(node, "body", 4U), src, currentOwner, out);
            return;
        }

        if (kind == "class_declaration" || kind == "abstract_class_declaration" || kind == "class")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string className{ trimSv(nodeText(nameNode, src)) };
            if (!className.empty())
            {
                pushSymbol(out, nameNode, node, src, className, SymbolKind::ClassOrStruct, currentOwner, "", false);

                if (const TSNode heritage{ findFirstNamedChildOfType(node, "class_heritage") }; !ts_node_is_null(heritage))
                {
                    const uint32_t hc{ ts_node_named_child_count(heritage) };
                    for (uint32_t i{ 0U }; i < hc; ++i)
                    {
                        const TSNode clause{ ts_node_named_child(heritage, i) };
                        const std::string_view ck{ ts_node_type(clause) };
                        if (ck == "extends_clause" || ck == "implements_clause")
                        {
                            appendTypeListInheritance(out, className, clause, src);
                        }
                    }
                }
            }
            walkTsNode(ts_node_child_by_field_name(node, "body", 4U), src, className.empty() ? currentOwner : className, out);
            return;
        }

        if (kind == "interface_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string ifaceName{ trimSv(nodeText(nameNode, src)) };
            if (!ifaceName.empty())
            {
                pushSymbol(out, nameNode, node, src, ifaceName, SymbolKind::ClassOrStruct, currentOwner, "", false);
                appendTypeListInheritance(out, ifaceName, findFirstNamedChildOfType(node, "extends_type_clause"), src);
            }
            walkTsNode(ts_node_child_by_field_name(node, "body", 4U), src, ifaceName.empty() ? currentOwner : ifaceName, out);
            return;
        }

        if (kind == "type_alias_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode valueNode{ ts_node_child_by_field_name(node, "value", 5U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::ClassOrStruct, currentOwner, std::string(trimSv(nodeText(valueNode, src))), false);
            return;
        }

        if (kind == "enum_declaration")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const std::string enumName{ trimSv(nodeText(nameNode, src)) };
            if (!enumName.empty())
            {
                pushSymbol(out, nameNode, node, src, enumName, SymbolKind::ClassOrStruct, currentOwner, "", false);
            }

            if (const TSNode body{ ts_node_child_by_field_name(node, "body", 4U) }; !ts_node_is_null(body))
            {
                const std::string evOwner{ enumName.empty() ? currentOwner : enumName };
                const uint32_t cc{ ts_node_named_child_count(body) };
                for (uint32_t i{ 0U }; i < cc; ++i)
                {
                    const TSNode member{ ts_node_named_child(body, i) };
                    const std::string_view mk{ ts_node_type(member) };
                    if (mk == "enum_assignment")
                    {
                        const TSNode mName{ ts_node_child_by_field_name(member, "name", 4U) };
                        pushSymbol(out, mName, member, src, std::string(trimSv(nodeText(mName, src))),
                                   SymbolKind::EnumConstant, evOwner, "", false);
                    }
                    else if (mk == "property_identifier")
                    {
                        pushSymbol(out, member, member, src, std::string(trimSv(nodeText(member, src))),
                                   SymbolKind::EnumConstant, evOwner, "", false);
                    }
                }
            }
            return;
        }

        if (kind == "method_definition" || kind == "method_signature" || kind == "abstract_method_signature")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode retNode{ ts_node_child_by_field_name(node, "return_type", 11U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberFunction, currentOwner, extractTsTypeAnnotation(retNode, src),
                       kind == "method_definition");
            return;
        }

        if (kind == "public_field_definition" || kind == "property_signature")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode typeNode{ ts_node_child_by_field_name(node, "type", 4U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::MemberVariable, currentOwner, extractTsTypeAnnotation(typeNode, src), false);
            return;
        }

        if (kind == "function_declaration" || kind == "function_signature")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode retNode{ ts_node_child_by_field_name(node, "return_type", 11U) };
            pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                       SymbolKind::Function, currentOwner, extractTsTypeAnnotation(retNode, src),
                       kind == "function_declaration");
            return;
        }

        if (kind == "variable_declarator")
        {
            const TSNode nameNode{ ts_node_child_by_field_name(node, "name", 4U) };
            const TSNode valueNode{ ts_node_child_by_field_name(node, "value", 5U) };
            if (isNodeType(valueNode, "arrow_function") || isNodeType(valueNode, "function_expression"))
            {
                const TSNode retNode{ ts_node_child_by_field_name(valueNode, "return_type", 11U) };
                pushSymbol(out, nameNode, node, src, std::string(trimSv(nodeText(nameNode, src))),
                           SymbolKind::Function, currentOwner, extractTsTypeAnnotation(retNode, src), true);
                return;
            }
            if (isNodeType(valueNode, "call_expression") &&
                trimSv(nodeText(ts_node_child_by_field_name(valueNode, "function", 8U), src)) == "require")
            {
                if (const TSNode args{ ts_node_child_by_field_name(valueNode, "arguments", 9U) };
                    !ts_node_is_null(args) && ts_node_named_child_count(args) > 0U)
                {
                    if (const TSNode firstArg{ ts_node_named_child(args, 0U) }; isNodeType(firstArg, "string"))
                    {
                        pushImport(out, stripDelimiters(nodeText(firstArg, src)));
                    }
                }
                return;
            }
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkTsNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // Markdown Extractor
    // =========================================================================

    void walkMarkdownNode(
        const TSNode node,
        const std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out)
    {
        if (ts_node_is_null(node)) return;
        const std::string_view kind{ ts_node_type(node) };

        if (kind == "atx_heading" || kind == "setext_heading")
        {
            const TSNode contentNode{ ts_node_child_by_field_name(node, "heading_content", 15U) };
            if (const std::string title{ trimSv(nodeText(contentNode, src)) }; !title.empty())
            {
                pushSymbol(out, contentNode, node, src, title, SymbolKind::Namespace, currentOwner, "", false);
            }
            return;
        }

        if (kind == "link_reference_definition")
        {
            const TSNode labelNode{ findFirstNamedChildOfType(node, "link_label") };
            const TSNode destNode{ findFirstNamedChildOfType(node, "link_destination") };
            std::string_view labelSv{ trimSv(nodeText(labelNode, src)) };
            if (labelSv.size() >= 2ULL && labelSv.front() == '[' && labelSv.back() == ']')
            {
                labelSv.remove_prefix(1ULL);
                labelSv.remove_suffix(1ULL);
            }
            if (!labelSv.empty())
            {
                pushSymbol(out, labelNode, node, src, std::string(trimSv(labelSv)),
                           SymbolKind::EnumConstant, currentOwner, std::string(trimSv(nodeText(destNode, src))), false);
            }
            return;
        }

        const uint32_t childCount{ ts_node_named_child_count(node) };
        for (uint32_t i{ 0U }; i < childCount; ++i)
        {
            walkMarkdownNode(ts_node_named_child(node, i), src, currentOwner, out);
        }
    }

    // =========================================================================
    // SymbolExtractor
    // =========================================================================

    SymbolExtractor::SymbolExtractor()
        : m_parser(ts_parser_new())
    {
    }

    const TSLanguage* SymbolExtractor::languageFor(const Language lang) noexcept
    {
        switch (lang)
        {
            case Language::C:          return tree_sitter_c();
            case Language::Cpp:        return tree_sitter_cpp();
            case Language::Go:         return tree_sitter_go();
            case Language::JavaScript: return tree_sitter_javascript();
            case Language::Rust:       return tree_sitter_rust();
            case Language::Java:       return tree_sitter_java();
            case Language::CSharp:     return tree_sitter_c_sharp();
            case Language::Python:     return tree_sitter_python();
            case Language::Proto:      return tree_sitter_proto();
            case Language::TypeScript: return tree_sitter_typescript();
            case Language::Markdown:   return tree_sitter_markdown();
            case Language::None:
            default:                   return nullptr;
        }
    }

    bool SymbolExtractor::supportsLanguage(const Language lang) noexcept
    {
        return languageFor(lang) != nullptr;
    }

    FileSymbols SymbolExtractor::extractFromSource(
        const std::string_view source,
        const Language lang,
        const std::string_view relativePath,
        const int64_t mtimeNs) const
    {
        FileSymbols out;
        out.m_relativePath = normalizeRelativePath(relativePath);
        out.m_mtimeNs = mtimeNs;
        out.m_fileSize = source.size();
        out.m_language = static_cast<uint8_t>(lang);

        const TSLanguage* tsLang{ languageFor(lang) };
        if (!m_parser || !tsLang || source.empty() || !ts_parser_set_language(m_parser.get(), tsLang))
        {
            return out;
        }

        TSTreePtr tree{ ts_parser_parse_string(
            m_parser.get(), nullptr, source.data(), static_cast<uint32_t>(source.size())) };
        if (!tree) return out;

        const TSNode root{ ts_tree_root_node(tree.get()) };
        if (!ts_node_is_null(root))
        {
            dispatchWalk(root, lang, source, out);
        }
        return out;
    }

    FileSymbols SymbolExtractor::extractFromBuffer(
        const Buffer& buffer,
        const std::string_view relativePath,
        const int64_t mtimeNs) const
    {
        const std::string_view resolvedPath{
            relativePath.empty() ? std::string_view(buffer.m_filePath) : relativePath
        };
        const std::string_view prefix{ buffer.m_data.prefix() };
        const std::string_view suffix{ buffer.m_data.suffix() };
        const size_t totalSize{ prefix.size() + suffix.size() };

        FileSymbols out;
        out.m_relativePath = normalizeRelativePath(resolvedPath);
        out.m_mtimeNs = mtimeNs;
        out.m_fileSize = totalSize;
        out.m_language = static_cast<uint8_t>(buffer.m_language);

        const TSLanguage* tsLang{ languageFor(buffer.m_language) };
        if (!m_parser || !tsLang || totalSize == 0ULL || !ts_parser_set_language(m_parser.get(), tsLang))
        {
            return out;
        }

        GapStreamReader reader{ prefix, suffix };
        TSInput tsInput{ &reader, gapReadCallback, TSInputEncodingUTF8 };
        TSTreePtr tree{ ts_parser_parse(m_parser.get(), nullptr, tsInput) };
        if (!tree) return out;

        const TSNode root{ ts_tree_root_node(tree.get()) };
        if (ts_node_is_null(root)) return out;

        // When the gap is at the end (common during typing), prefix is contiguous with zero copy;
        // when split across prefix+suffix, materialize once so nodeText() slices across the gap cleanly.
        if (suffix.empty())
        {
            dispatchWalk(root, buffer.m_language, prefix, out);
        }
        else
        {
            const std::string combined{ buffer.m_data.toString() };
            dispatchWalk(root, buffer.m_language, combined, out);
        }
        return out;
    }

    bool SymbolExtractor::extractFromFile(
        const std::filesystem::path& fullPath,
        const std::string_view relativePath,
        FileSymbols& outSymbols) const
    {
        outSymbols = FileSymbols{};
        if (fullPath.empty()) return false;

        const std::string pathStr{ relativePath.empty() ? fullPath.string() : std::string(relativePath) };
        const Language lang{ Buffer::detectLanguage(pathStr) };
        if (!supportsLanguage(lang)) return false;

        std::error_code ec;
        const auto ftime{ std::filesystem::last_write_time(fullPath, ec) };
        if (ec) return false;

        const int64_t mtimeNs{
            std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch()).count()
        };

        std::ifstream ifs{ fullPath, std::ios::binary | std::ios::ate };
        if (!ifs.is_open()) return false;

        const std::streampos endPos{ ifs.tellg() };
        if (endPos < 0) return false;

        std::string source(static_cast<size_t>(endPos), '\0');
        ifs.seekg(0, std::ios::beg);
        if (!source.empty() && !ifs.read(source.data(), static_cast<std::streamsize>(source.size())))
        {
            return false;
        }

        outSymbols = extractFromSource(source, lang, pathStr, mtimeNs);
        return true;
    }
}
