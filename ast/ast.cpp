#include "ast/ast.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace rogue
{
    void TsHandleDeleter::operator()(TSParser* p) const noexcept
    { if(p) ts_parser_delete(p); }
    void TsHandleDeleter::operator()(TSTree* t) const noexcept
    { if(t) ts_tree_delete(t); }

    void TsHandleDeleter::operator()(TSQuery* q) const noexcept
    { if(q) ts_query_delete(q); }
    void TsHandleDeleter::operator()(TSQueryCursor* c) const noexcept
    { if(c) ts_query_cursor_delete(c); }

    const TSLanguage* resolveTsLanguage(const Language lang) noexcept
    {
        switch(lang)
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

    bool isTsLanguageSupported(const Language lang) noexcept
    {
        return resolveTsLanguage(lang) != nullptr;
    }

    std::string_view resolveTsLanguageName(const Language lang) noexcept
    {
        switch(lang)
        {
        case Language::C:          return "c";
        case Language::Cpp:        return "cpp";
        case Language::Go:         return "go";
        case Language::JavaScript: return "javascript";

        case Language::Rust:       return "rust";
        case Language::Java:       return "java";
        case Language::CSharp:     return "c_sharp";
        case Language::Python:     return "python";

        case Language::Proto:      return "proto";
        case Language::TypeScript: return "typescript";
        case Language::Markdown:   return "markdown";
        case Language::None:

        default:                   return "none";
        }
    }

    std::string normalizeRepoRelativePath(std::string_view rawPath)
    {
        rawPath = trimAsciiView(rawPath);
        if(rawPath.empty()) return {};

        std::string out{};
        out.reserve(rawPath.size());
        for (const char ch : rawPath)
        {
            out.push_back(ch == '\\' ? '/' : ch);
        }

        while(out.starts_with("./"))
        {
            out.erase(0ULL, 2ULL);
        }

        while(out.size() > 1ULL && out.back() == '/')
        {
            out.pop_back();
        }

        return (out == ".") ? std::string{} : out;
    }

    std::string_view trimAsciiView(std::string_view sv) noexcept
    {
        while(!sv.empty() && isAsciiSpaceByte(sv.front())) sv.remove_prefix(1ULL);
        while(!sv.empty() && isAsciiSpaceByte(sv.back())) sv.remove_suffix(1ULL);
        return sv;
    }

    std::string_view astNodeText(const TSNode node, const std::string_view source) noexcept
    {
        if(ts_node_is_null(node)) return {};

        const uint32_t start{ ts_node_start_byte(node) };
        const uint32_t end{ ts_node_end_byte(node) };
        if(start >= end || end > source.size()) return {};

        return source.substr(start, end - start);
    }

    bool astNodeHasType(const TSNode node, const std::string_view expected) noexcept
    {
        return !ts_node_is_null(node) && std::string_view{ ts_node_type(node) } == expected;
    }

    TSNode astFirstNamedChildOfType(const TSNode parent, const std::string_view expected) noexcept
    {
        if(ts_node_is_null(parent)) return TSNode{};

        const uint32_t count{ ts_node_named_child_count(parent) };
        for(uint32_t i{ 0U }; i < count; ++i)
        {
            const TSNode child{ ts_node_named_child(parent, i) };
            if(astNodeHasType(child, expected)) return child;
        }
        return TSNode{};
    }

    TSPoint computeTsPointAtByte(const std::string_view text, const size_t targetByte) noexcept
    {
        const size_t limit{ std::min(targetByte, text.size()) };
        uint32_t row{ 0U };
        size_t lineStart{ 0ULL };

        for(size_t i{ 0ULL }; i < limit; ++i)
        {
            if(text[i] == '\n')
            {
                ++row;
                lineStart = i + 1ULL;
            }
        }
        return TSPoint{ row, static_cast<uint32_t>(limit - lineStart) };
    }

    bool isAstParenScopeKind(const std::string_view kind) noexcept
    {
        return kind == "parenthesized_expression" ||
               kind == "condition_clause" ||
               kind == "argument_list" ||
               kind == "parameter_list" ||
               kind == "formal_parameters" ||
               kind == "arguments" ||
               kind == "tuple" ||
               kind == "tuple_expression" ||
               kind == "if_statement" ||
               kind == "for_statement" ||
               kind == "for_range_loop" ||
               kind == "for_in_statement" ||
               kind == "for_of_statement" ||
               kind == "while_statement" ||
               kind == "do_statement" ||
               kind == "switch_statement";
    }

    bool isAstBraceBlockKind(const std::string_view kind) noexcept
    {
        return kind == "compound_statement" ||
               kind == "block" ||
               kind == "declaration_list" ||
               kind == "field_declaration_list";
    }

    bool isAstIdentifierKind(const std::string_view kind) noexcept
    {
        return kind == "identifier" ||
               kind == "field_identifier" ||
               kind == "type_identifier" ||
               kind == "namespace_identifier" ||
               kind == "package_identifier" ||
               kind == "property_identifier" ||
               kind == "shorthand_property_identifier" ||
               kind == "shorthand_property_identifier_pattern" ||
               kind == "message_name" ||
               kind == "enum_name" ||
               kind == "service_name" ||
               kind == "rpc_name" ||
               kind == "full_ident" ||
               kind == "destructor_name";
    }

    TSNode probeNonErrorDescendant(const TSNode root, const uint32_t bytePos) noexcept
    {
        TSNode node{ ts_node_descendant_for_byte_range(root, bytePos, bytePos) };
        if(ts_node_is_null(node)) return root;

        while(!ts_node_is_null(node) && ts_node_is_error(node))
        {
            const TSNode parent{ ts_node_parent(node) };
            if(ts_node_is_null(parent)) break;

            node = parent;
        }
        return node;
    }

    TSNode findAstAnchorAtCursor(const TSNode root, const size_t cursorByteOffset) noexcept
    {
        if(ts_node_is_null(root)) return TSNode{};

        const uint32_t rootEnd{ ts_node_end_byte(root) };
        if(rootEnd == 0U) return root;

        const uint32_t probeByte{
            (cursorByteOffset >= static_cast<size_t>(rootEnd))
                ? (rootEnd - 1U)
                : static_cast<uint32_t>(cursorByteOffset)
        };

        const TSNode node{ probeNonErrorDescendant(root, probeByte) };
        if(ts_node_eq(node, root) && probeByte > 0U)
        {
            const TSNode prevNode{ probeNonErrorDescendant(root, probeByte - 1U) };
            if(!ts_node_is_null(prevNode) && !ts_node_eq(prevNode, root))
            {
                return prevNode;
            }
        }

        return node;
    }

    size_t findAstMatchingBoundary(const TSTree* tree, const size_t byteOffset) noexcept
    {
        if(!tree) return byteOffset;

        const TSNode root{ ts_tree_root_node(tree) };
        if(byteOffset >= ts_node_end_byte(root)) return byteOffset;

        const uint32_t off32{ static_cast<uint32_t>(byteOffset) };
        const TSNode node{ ts_node_descendant_for_byte_range(root, off32, off32) };
        if(ts_node_is_null(node)) return byteOffset;

        const size_t startByte{ static_cast<size_t>(ts_node_start_byte(node)) };
        const uint32_t rawEnd{ ts_node_end_byte(node) };
        const size_t endByte{ (rawEnd > 0U) ? static_cast<size_t>(rawEnd - 1U) : 0ULL };
        return (byteOffset == startByte) ? endByte : startByte;
    }

    size_t findAstNextSiblingStart(const TSTree* tree, const size_t byteOffset) noexcept
    {
        if(!tree) return byteOffset;

        const TSNode root{ ts_tree_root_node(tree) };
        if(byteOffset >= ts_node_end_byte(root)) return byteOffset;

        const uint32_t off32{ static_cast<uint32_t>(byteOffset) };
        TSNode node{ ts_node_descendant_for_byte_range(root, off32, off32) };
        while(!ts_node_is_null(node))
        {
            const TSNode next{ ts_node_next_sibling(node) };
            if(!ts_node_is_null(next)) return static_cast<size_t>(ts_node_start_byte(next));

            node = ts_node_parent(node);
        }
        return byteOffset;
    }

    size_t findAstPrevSiblingStart(const TSTree* tree, const size_t byteOffset) noexcept
    {
        if(!tree) return byteOffset;

        const TSNode root{ ts_tree_root_node(tree) };
        if(byteOffset >= ts_node_end_byte(root)) return byteOffset;

        const uint32_t off32{ static_cast<uint32_t>(byteOffset) };
        TSNode node{ ts_node_descendant_for_byte_range(root, off32, off32) };
        while(!ts_node_is_null(node))
        {
            const TSNode prev{ ts_node_prev_sibling(node) };
            if(!ts_node_is_null(prev)) return static_cast<size_t>(ts_node_start_byte(prev));

            node = ts_node_parent(node);
        }
        return byteOffset;
    }

    size_t findAstParentStart(const TSTree* tree, const size_t byteOffset) noexcept
    {
        if(!tree) return byteOffset;

        const TSNode root{ ts_tree_root_node(tree) };
        if(byteOffset >= ts_node_end_byte(root)) return byteOffset;

        const uint32_t off32{ static_cast<uint32_t>(byteOffset) };
        const TSNode node{ ts_node_descendant_for_byte_range(root, off32, off32) };
        if(ts_node_is_null(node)) return byteOffset;

        const TSNode parent{ ts_node_parent(node) };
        return ts_node_is_null(parent) ? byteOffset : static_cast<size_t>(ts_node_start_byte(parent));
    }

    AstInnerSpan findAstInnerSpan(const TSTree* tree, const std::string_view source, const size_t byteOffset) noexcept
    {
        if(!tree || source.empty()) return {};

        const size_t totalBytes{ source.size() };
        const size_t pos{ std::min(byteOffset, totalBytes) };
        const TSNode root{ ts_tree_root_node(tree) };
        if(ts_node_is_null(root)) return {};

        const uint32_t off32{ static_cast<uint32_t>(std::min(pos, totalBytes - 1UL)) };
        TSNode cur{ ts_node_descendant_for_byte_range(root, off32, off32) };

        while(!ts_node_is_null(cur))
        {
            const std::string_view kind{ ts_node_type(cur) };
            const size_t startByte{ static_cast<size_t>(ts_node_start_byte(cur)) };
            const size_t endByte{ static_cast<size_t>(ts_node_end_byte(cur)) };

            if(isAstParenScopeKind(kind) && startByte < endByte && endByte <= totalBytes)
            {
                const uint32_t childCount{ ts_node_child_count(cur) };
                size_t openParenEnd{ SIZE_MAX };
                size_t closeParenStart{ SIZE_MAX };

                for(uint32_t i{ 0U }; i < childCount; ++i)
                {
                    const TSNode child{ ts_node_child(cur, i) };
                    const std::string_view ck{ ts_node_type(child) };
                    if(ck == "(")
                    {
                        openParenEnd = static_cast<size_t>(ts_node_end_byte(child));
                    }
                    else if(ck == ")" && openParenEnd != SIZE_MAX)
                    {
                        closeParenStart = static_cast<size_t>(ts_node_start_byte(child));
                        break;
                    }
                }

                if(openParenEnd != SIZE_MAX
                    && closeParenStart != SIZE_MAX
                    && openParenEnd <= closeParenStart
                    && pos >= openParenEnd
                    && pos <= closeParenStart)
                {
                    return AstInnerSpan{ openParenEnd, closeParenStart, false, true };
                }

                if(endByte > (startByte + 1ULL) && source[startByte] == '(' && source[endByte - 1ULL] == ')')
                {
                    const size_t innerBegin{ startByte + 1ULL };
                    const size_t innerEnd{ endByte - 1ULL };
                    if(pos >= innerBegin && pos <= innerEnd)
                    {
                        return AstInnerSpan{ innerBegin, innerEnd, false, true };
                    }
                }
            }

            if(isAstBraceBlockKind(kind) && endByte > (startByte + 1ULL))
            {
                const size_t innerBegin{ startByte + 1ULL };
                const size_t innerEnd{ endByte - 1ULL };
                if(pos >= innerBegin && pos <= innerEnd)
                {
                    return AstInnerSpan{ innerBegin, innerEnd, false, true };
                }
            }

            cur = ts_node_parent(cur);
        }
        return {};
    }

    std::string probeAstIdentifierAtByte(const TSNode root, const std::string_view source, const size_t byteIdx)
    {
        if(byteIdx >= source.size()) return {};

        const uint32_t off32{ static_cast<uint32_t>(byteIdx) };
        TSNode node{ ts_node_descendant_for_byte_range(root, off32, off32) };

        while(!ts_node_is_null(node))
        {
            if(isAstIdentifierKind(ts_node_type(node)))
            {
                return std::string{ trimAsciiView(astNodeText(node, source)) };
            }

            if(ts_node_named_child_count(node) > 1U)
            {
                break;
            }

            node = ts_node_parent(node);
        }
        return {};
    }

    std::string extractIdentifierAtCursorFromTree(
        const TSTree* tree,
        const std::string_view source,
        const size_t cursorByteOffset)
    {
        if(source.empty()) return {};

        if(tree)
        {
            const TSNode root{ ts_tree_root_node(tree) };
            if(!ts_node_is_null(root))
            {
                const size_t clamped{ std::min(cursorByteOffset, source.size()) };
                if(clamped < source.size())
                {
                    std::string direct{ probeAstIdentifierAtByte(root, source, clamped) };
                    if(!direct.empty()) return direct;
                }

                if(clamped > 0ULL)
                {
                    std::string behind{ probeAstIdentifierAtByte(root, source, clamped - 1ULL) };
                    if(!behind.empty()) return behind;
                }
            }
        }

        // Lexical fallback when tree is null or mid-error
        size_t pos{ std::min(cursorByteOffset, source.size()) };
        if(pos == source.size() || !isAsciiIdentByte(source[pos]))
        {
            if(pos > 0ULL && isAsciiIdentByte(source[pos - 1ULL])) --pos;
            else return {};
        }

        size_t start{ pos };
        while(start > 0ULL && isAsciiIdentByte(source[start - 1ULL])) --start;

        size_t end{ pos + 1ULL };
        while(end < source.size() && isAsciiIdentByte(source[end])) ++end;

        if(std::isdigit(static_cast<unsigned char>(source[start])) != 0)
        {
            return {};
        }

        return std::string{ source.substr(start, end - start) };
    }

    AstDocument::AstDocument()
        : m_parser(ts_parser_new())
    {
    }

    bool AstDocument::resetFullSnapshot(const Language lang, const uint64_t revision, std::string sourceSnapshot)
    {
        m_revision = revision;
        m_source = std::move(sourceSnapshot);
        m_tree.reset();

        const TSLanguage* tsLang{ resolveTsLanguage(lang) };
        if(!m_parser || !tsLang)
        {
            m_language = Language::None;
            return false;
        }

        if(m_language != lang)
        {
            if(!ts_parser_set_language(m_parser.get(), tsLang))
            {
                m_language = Language::None;
                return false;
            }

            m_language = lang;
        }

        m_tree.reset(ts_parser_parse_string(
            m_parser.get(),
            nullptr,
            m_source.data(),
            static_cast<uint32_t>(m_source.size())));
        return m_tree != nullptr;
    }

    bool AstDocument::applyIncrementalEdit(
        const Language lang,
        const uint64_t revision,
        const size_t startByte,
        const size_t oldByteLen,
        const std::string_view insertedText)
    {
        if(!m_tree || m_language != lang || startByte > m_source.size())
        {
            return false;
        }

        const size_t clampedOldLen{ std::min(oldByteLen, m_source.size() - startByte) };
        const size_t oldEndByte{ startByte + clampedOldLen };
        const size_t newEndByte{ startByte + insertedText.size() };

        TSInputEdit edit{};
        edit.start_byte = static_cast<uint32_t>(startByte);
        edit.old_end_byte = static_cast<uint32_t>(oldEndByte);
        edit.new_end_byte = static_cast<uint32_t>(newEndByte);

        edit.start_point = computeTsPointAtByte(m_source, startByte);
        edit.old_end_point = computeTsPointAtByte(m_source, oldEndByte);

        m_source.replace(startByte, clampedOldLen, insertedText);
        edit.new_end_point = computeTsPointAtByte(m_source, newEndByte);
        m_revision = revision;

        ts_tree_edit(m_tree.get(), &edit);
        m_tree.reset(ts_parser_parse_string(
            m_parser.get(),
            m_tree.get(),
            m_source.data(),
            static_cast<uint32_t>(m_source.size())));
        return m_tree != nullptr;
    }

    TSTreePtr parseSourceOnce(TSParser* parser, const Language lang, const std::string_view source) noexcept
    {
        const TSLanguage* tsLang{ resolveTsLanguage(lang) };
        if(!parser || !tsLang || !ts_parser_set_language(parser, tsLang))
        {
            return nullptr;
        }

        return TSTreePtr{
            ts_parser_parse_string(parser, nullptr, source.data(), static_cast<uint32_t>(source.size()))
        };
    }
}