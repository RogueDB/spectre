#include "tree_sitter_wrapper.h"
#include "appearance.h"
#include <algorithm>
#include <iostream>

namespace rogue
{
    namespace
    {
        struct GapBufferInputPayload
        {
            std::string_view prefix;
            std::string_view suffix;
        };

        const char* readGapBufferInput(void* payload, uint32_t byteIndex, TSPoint /*position*/, uint32_t* bytesRead) noexcept
        {
            const auto* input = static_cast<const GapBufferInputPayload*>(payload);
            const size_t offset = static_cast<size_t>(byteIndex);

            if (offset < input->prefix.size())
            {
                const size_t avail = input->prefix.size() - offset;
                *bytesRead = static_cast<uint32_t>(std::min<size_t>(avail, UINT32_MAX));
                return input->prefix.data() + offset;
            }

            const size_t suffixOffset = offset - input->prefix.size();
            if (suffixOffset < input->suffix.size())
            {
                const size_t avail = input->suffix.size() - suffixOffset;
                *bytesRead = static_cast<uint32_t>(std::min<size_t>(avail, UINT32_MAX));
                return input->suffix.data() + suffixOffset;
            }

            *bytesRead = 0U;
            return nullptr;
        }
        
        [[nodiscard]] bool isParenScopeNodeKind(const std::string_view kind) noexcept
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

        [[nodiscard]] bool isBraceBlockKind(const std::string_view kind) noexcept
        {
            return kind == "compound_statement" ||
                   kind == "block" ||
                   kind == "declaration_list" ||
                   kind == "field_declaration_list";
        }
    
        [[nodiscard]] std::string_view resolveLanguageName(const TSLanguage* language) noexcept
        {
            if (!language) return "null";

            if (const char* name{ ts_language_name(language) }; name && *name != '\0')
            {
                return name;
            }

            // Fallback for grammars compiled with ABI < 15 where ts_language_name() returns nullptr
            if (language == tree_sitter_c())          return "c";
            if (language == tree_sitter_cpp())        return "cpp";
            if (language == tree_sitter_go())         return "go";
            if (language == tree_sitter_javascript()) return "javascript";
            if (language == tree_sitter_rust())       return "rust";
            if (language == tree_sitter_java())       return "java";
            if (language == tree_sitter_c_sharp())    return "c_sharp";
            if (language == tree_sitter_python())     return "python";
            if (language == tree_sitter_proto())      return "proto";
            if (language == tree_sitter_typescript()) return "typescript";
            if (language == tree_sitter_markdown())   return "markdown";

            return "unknown";
        }

        [[nodiscard]] std::string_view queryErrorName(const TSQueryError errorType) noexcept
        {
            switch (errorType)
            {
                case TSQueryErrorNone:      return "None";
                case TSQueryErrorSyntax:    return "Syntax";
                case TSQueryErrorNodeType:  return "NodeType";
                case TSQueryErrorField:     return "Field";
                case TSQueryErrorCapture:   return "Capture";
                case TSQueryErrorStructure: return "Structure";
                case TSQueryErrorLanguage:  return "Language";
                default:                    return "Unknown";
            }
        }
    }

    TreeSitterAdapter::TreeSitterAdapter()
        : m_parser{ ts_parser_new() },
          m_queryCursor{ ts_query_cursor_new() }
    {
    }

    bool TreeSitterAdapter::initializeLanguage(const TSLanguage* language, std::string_view highlightQuerySource)
    {
        if (!m_parser || !language) return false;

        m_tree.reset();
        m_highlightQuery.reset();

        const std::string_view langName{ resolveLanguageName(language) };

        if (!ts_parser_set_language(m_parser.get(), language))
        {
            std::cerr << "[TreeSitter:" << langName << "] Failed to set parser language (ABI version "
                      << ts_language_abi_version(language) << ")\n";
            return false;
        }

        if (!highlightQuerySource.empty())
        {
            uint32_t errorOffset{ 0U };
            TSQueryError errorType{ TSQueryErrorNone };
            TSQuery* q = ts_query_new(
                language,
                highlightQuerySource.data(),
                static_cast<uint32_t>(highlightQuerySource.size()),
                &errorOffset,
                &errorType
            );

            if (errorType != TSQueryErrorNone || !q)
            {
                if (q) ts_query_delete(q);
                std::cerr << "[TreeSitter:" << langName << "] Query compilation failed! Error: "
                          << queryErrorName(errorType) << " (" << errorType << ")"
                          << " at offset " << errorOffset << "\n";

                if (errorOffset < highlightQuerySource.size())
                {
                    std::cerr << "[TreeSitter:" << langName << "] Near text: "
                              << highlightQuerySource.substr(errorOffset, 40) << "\n";
                }
                return false;
            }
            m_highlightQuery.reset(q);
        }
        return true;
    }

    void TreeSitterAdapter::parse(Buffer& buffer)
    {
        if (!m_parser) return;

        GapBufferInputPayload payload{
            buffer.m_data.prefix(),
            buffer.m_data.suffix()
        };

        TSInput input{};
        input.payload = &payload;
        input.read = &readGapBufferInput;
        input.encoding = TSInputEncodingUTF8;

        // Parse directly from the two contiguous UTF-8 GapBuffer spans without copying
        m_tree.reset(ts_parser_parse(m_parser.get(), nullptr, input));
    }

    TSNode TreeSitterAdapter::getNodeAtByte(size_t byteOffset) const
    {
        if (!m_tree)
        {
            return TSNode{};
        }

        const TSNode root{ ts_tree_root_node(m_tree.get()) };
        const uint32_t totalBytes{ ts_node_end_byte(root) };
        if (byteOffset >= totalBytes)
        {
            return TSNode{};
        }

        const uint32_t offset{ static_cast<uint32_t>(byteOffset) };
        return ts_node_descendant_for_byte_range(root, offset, offset);
    }

    size_t TreeSitterAdapter::findMatchingNodeBoundary(size_t byteOffset) const
    {
        const TSNode node{ getNodeAtByte(byteOffset) };
        if (ts_node_is_null(node)) return byteOffset;

        const size_t startByte{ static_cast<size_t>(ts_node_start_byte(node)) };
        const uint32_t rawEndByte{ ts_node_end_byte(node) };
        const size_t endByte{ (rawEndByte > 0U) ? static_cast<size_t>(rawEndByte - 1U) : 0ULL };

        return (byteOffset == startByte) ? endByte : startByte;
    }

    size_t TreeSitterAdapter::findNextSiblingBoundary(size_t byteOffset) const
    {
        TSNode node{ getNodeAtByte(byteOffset) };
        while (!ts_node_is_null(node))
        {
            const TSNode next{ ts_node_next_sibling(node) };
            if (!ts_node_is_null(next))
            {
                return static_cast<size_t>(ts_node_start_byte(next));
            }
            node = ts_node_parent(node);
        }
        return byteOffset;
    }

    size_t TreeSitterAdapter::findPrevSiblingBoundary(size_t byteOffset) const
    {
        TSNode node{ getNodeAtByte(byteOffset) };
        while (!ts_node_is_null(node))
        {
            const TSNode prev{ ts_node_prev_sibling(node) };
            if (!ts_node_is_null(prev))
            {
                return static_cast<size_t>(ts_node_start_byte(prev));
            }
            node = ts_node_parent(node);
        }
        return byteOffset;
    }

    size_t TreeSitterAdapter::findParentNodeStart(size_t byteOffset) const
    {
        const TSNode node{ getNodeAtByte(byteOffset) };
        if (ts_node_is_null(node)) return byteOffset;

        const TSNode parent{ ts_node_parent(node) };
        if (ts_node_is_null(parent)) return byteOffset;

        return static_cast<size_t>(ts_node_start_byte(parent));
    }

    void TreeSitterAdapter::applyHighlighting(Buffer& buffer)
    {
        buffer.clearStyles();

        if (!m_tree || !m_highlightQuery || !m_queryCursor) return;

        const size_t totalBytes{ buffer.m_data.logicalSize() };
        if (totalBytes == 0ULL) return;

        const uint64_t totalWords{ (totalBytes + 63ULL) / 64ULL };
        buffer.m_bold.assign(totalWords, 0ULL);
        buffer.m_italic.assign(totalWords, 0ULL);

        std::vector<uint32_t> byteFg(totalBytes, rogue::FOREGROUND);

        const TSNode root{ ts_tree_root_node(m_tree.get()) };
        ts_query_cursor_exec(m_queryCursor.get(), m_highlightQuery.get(), root);

        TSQueryMatch match{};
        uint32_t captureIndex{ 0U };
        while (ts_query_cursor_next_capture(m_queryCursor.get(), &match, &captureIndex))
        {
            const TSQueryCapture& capture{ match.captures[captureIndex] };
            uint32_t nameLen{ 0U };
            const char* captureName{ ts_query_capture_name_for_id(m_highlightQuery.get(), capture.index, &nameLen) };
            const std::string_view tag{ captureName, nameLen };

            const size_t startByte{ static_cast<size_t>(ts_node_start_byte(capture.node)) };
            const size_t endByte{ std::min<size_t>(static_cast<size_t>(ts_node_end_byte(capture.node)), totalBytes) };

            if (startByte >= endByte)
            {
                continue;
            }

            uint32_t color{ rogue::FOREGROUND };
            bool isBold{ false };
            bool isItalic{ false };

            if (tag == "comment")
            {
                color = rogue::SYNTAX_COMMENT;
                isItalic = true;
            }
            else if (tag == "keyword.storage")
            {
                color = rogue::SYNTAX_STORAGE;
                isBold = true;
            }
            else if (tag == "keyword" || tag == "conditional" || tag == "repeat" || tag.starts_with("keyword."))
            {
                color = rogue::SYNTAX_KEYWORD;
                isBold = true;
            }
            else if (tag == "preproc" || tag == "attribute" || tag == "function.macro")
            {
                color = rogue::SYNTAX_DIRECTIVE;
                isBold = true;
            }
            else if (tag == "type.builtin")
            {
                color = rogue::SYNTAX_TYPE_BUILTIN;
                isItalic = true;
            }
            else if (tag == "type" || tag.starts_with("type."))
            {
                color = rogue::SYNTAX_TYPE;
            }
            else if (tag == "namespace" || tag == "module")
            {
                color = rogue::SYNTAX_NAMESPACE;
            }
            else if (tag == "function" || tag == "function.method" || tag.starts_with("function."))
            {
                color = rogue::SYNTAX_FUNCTION;
            }
            else if (tag == "variable.member" || tag == "property")
            {
                color = rogue::SYNTAX_MEMBER;
            }
            else if (tag == "variable.parameter")
            {
                color = rogue::SYNTAX_PARAMETER;
                isItalic = true;
            }
            else if (tag == "variable.builtin")
            {
                color = rogue::SYNTAX_BUILTIN_VAR;
                isItalic = true;
            }
            else if (tag == "string.escape")
            {
                color = rogue::SYNTAX_ESCAPE;
                isBold = true;
            }
            else if (tag == "string" || tag == "character")
            {
                color = rogue::SYNTAX_STRING;
            }
            else if (tag == "number" || tag == "boolean" || tag == "constant" || tag == "constant.builtin")
            {
                color = rogue::SYNTAX_CONSTANT;
            }

            if (color != rogue::FOREGROUND)
            {
                for (size_t b{ startByte }; b < endByte; ++b)
                {
                    byteFg[b] = color;
                    const size_t word{ b >> 6ULL };
                    const uint64_t mask{ 1ULL << (b & 63U) };

                    if (isBold) buffer.m_bold[word] |= mask;
                    else buffer.m_bold[word] &= ~mask;

                    if (isItalic) buffer.m_italic[word] |= mask;
                    else buffer.m_italic[word] &= ~mask;
                }
            }
        }

        // Compress byte-indexed foreground colors into RLE
        uint32_t currentFg{ byteFg[0] };
        buffer.m_foregroundOffset.push_back(0U);
        buffer.m_foreground.push_back(currentFg);

        for (size_t b{ 1ULL }; b < totalBytes; ++b)
        {
            if (byteFg[b] != currentFg)
            {
                currentFg = byteFg[b];
                buffer.m_foregroundOffset.push_back(static_cast<uint32_t>(b));
                buffer.m_foreground.push_back(currentFg);
            }
        }
    }
    
    AstInnerRange TreeSitterAdapter::findInnerRange(Buffer& buffer, const size_t byteOffset)
    {
        const size_t totalBytes{ buffer.m_data.logicalSize() };
        if (totalBytes == 0ULL) return {};

        if (!m_tree || buffer.m_isDirty)
        {
            parse(buffer);
        }
        if (!m_tree) return {};

        const size_t pos{ std::min(byteOffset, totalBytes) };
        const TSNode root{ ts_tree_root_node(m_tree.get()) };
        if (ts_node_is_null(root)) return {};

        TSNode cur{ ts_node_descendant_for_byte_range(root, static_cast<uint32_t>(pos), static_cast<uint32_t>(pos)) };
        while (!ts_node_is_null(cur))
        {
            const std::string_view kind{ ts_node_type(cur) };
            const size_t startByte{ static_cast<size_t>(ts_node_start_byte(cur)) };
            const size_t endByte{ static_cast<size_t>(ts_node_end_byte(cur)) };

            if (isParenScopeNodeKind(kind) && startByte < endByte && endByte <= totalBytes)
            {
                const uint32_t childCount{ ts_node_child_count(cur) };
                size_t openParenEnd{ SIZE_MAX };
                size_t closeParenStart{ SIZE_MAX };

                for (uint32_t i{ 0U }; i < childCount; ++i)
                {
                    const TSNode child{ ts_node_child(cur, i) };
                    const std::string_view childKind{ ts_node_type(child) };
                    if (childKind == "(")
                    {
                        openParenEnd = static_cast<size_t>(ts_node_end_byte(child));
                    }
                    else if (childKind == ")" && openParenEnd != SIZE_MAX)
                    {
                        closeParenStart = static_cast<size_t>(ts_node_start_byte(child));
                        break;
                    }
                }

                if (openParenEnd != SIZE_MAX && closeParenStart != SIZE_MAX &&
                    openParenEnd <= closeParenStart &&
                    pos >= openParenEnd && pos <= closeParenStart)
                {
                    return AstInnerRange{ openParenEnd, closeParenStart, false, true };
                }

                if (endByte > startByte + 1ULL &&
                    buffer.m_data[startByte] == '(' &&
                    buffer.m_data[endByte - 1ULL] == ')')
                {
                    const size_t innerBegin{ startByte + 1ULL };
                    const size_t innerEnd{ endByte - 1ULL };
                    if (pos >= innerBegin && pos <= innerEnd)
                    {
                        return AstInnerRange{ innerBegin, innerEnd, false, true };
                    }
                }
            }

            if (isBraceBlockKind(kind) && endByte > startByte + 1ULL)
            {
                const size_t innerBegin{ startByte + 1ULL };
                const size_t innerEnd{ endByte - 1ULL };
                if (pos >= innerBegin && pos <= innerEnd)
                {
                    return AstInnerRange{ innerBegin, innerEnd, false, true };
                }
            }

            cur = ts_node_parent(cur);
        }

        return {};
    }
}
