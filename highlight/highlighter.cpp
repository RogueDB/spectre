#include "highlight/highlighter.h"

#include <algorithm>
#include <vector>

#include "document/appearance.h"
#include "highlight/highlight_queries.h"

namespace rogue
{
    std::string_view highlightQuerySourceForLanguage(const Language lang) noexcept
    {
        switch(lang)
        {
        case Language::C:          return kCHighlightQuery;
        case Language::Cpp:        return kCppHighlightQuery;
        case Language::Go:         return kGoHighlightQuery;
        case Language::JavaScript: return kJsHighlightQuery;

        case Language::Rust:       return kRustHighlightQuery;
        case Language::Java:       return kJavaHighlightQuery;
        case Language::CSharp:     return kCSharpHighlightQuery;
        case Language::Python:     return kPythonHighlightQuery;

        case Language::Proto:      return kProtoHighlightQuery;
        case Language::TypeScript: return kTsHighlightQuery;
        case Language::Markdown:   return kMarkdownHighlightQuery;
        case Language::None:

        default:                   return {};
        }
    }

    CaptureStyleSpec classifyHighlightCaptureTag(const std::string_view tag) noexcept
    {
        if(tag == "comment")
        {
            return CaptureStyleSpec{ SYNTAX_COMMENT, false, true };
        }

        if(tag == "keyword.storage")
        {
            return CaptureStyleSpec{ SYNTAX_STORAGE, true, false };
        }

        if(tag == "keyword" || tag == "conditional" || tag == "repeat" || tag.starts_with("keyword."))
        {
            return CaptureStyleSpec{ SYNTAX_KEYWORD, true, false };
        }

        if(tag == "preproc" || tag == "attribute" || tag == "function.macro")
        {
            return CaptureStyleSpec{ SYNTAX_DIRECTIVE, true, false };
        }

        if(tag == "type.builtin")
        {
            return CaptureStyleSpec{ SYNTAX_TYPE_BUILTIN, false, true };
        }

        if(tag == "type" || tag.starts_with("type."))
        {
            return CaptureStyleSpec{ SYNTAX_TYPE, false, false };
        }

        if(tag == "namespace" || tag == "module")
        {
            return CaptureStyleSpec{ SYNTAX_NAMESPACE, false, false };
        }

        if(tag == "function" || tag == "function.method" || tag.starts_with("function."))
        {
            return CaptureStyleSpec{ SYNTAX_FUNCTION, false, false };
        }

        if(tag == "variable.member" || tag == "property")
        {
            return CaptureStyleSpec{ SYNTAX_MEMBER, false, false };
        }

        if(tag == "variable.parameter")
        {
            return CaptureStyleSpec{ SYNTAX_PARAMETER, false, true };
        }

        if(tag == "variable.builtin")
        {
            return CaptureStyleSpec{ SYNTAX_BUILTIN_VAR, false, true };
        }

        if(tag == "string.escape")
        {
            return CaptureStyleSpec{ SYNTAX_ESCAPE, true, false };
        }

        if(tag == "string" || tag == "character")
        {
            return CaptureStyleSpec{ SYNTAX_STRING, false, false };
        }

        if(tag == "number" || tag == "boolean" || tag == "constant" || tag == "constant.builtin")
        {
            return CaptureStyleSpec{ SYNTAX_CONSTANT, false, false };
        }

        return CaptureStyleSpec{ FOREGROUND, false, false };
    }

    SyntaxHighlighter::SyntaxHighlighter()
        : m_cursor(ts_query_cursor_new())
    {
    }

    const TSQuery* SyntaxHighlighter::getOrCompileQuery(const Language lang) noexcept
    {
        const size_t slot{ static_cast<size_t>(lang) };
        if(slot == 0ULL || slot >= kLanguageSlotCount) return nullptr;

        if(m_attempted[slot]) return m_queries[slot].get();

        m_attempted[slot] = true;
        const TSLanguage* tsLang{ resolveTsLanguage(lang) };
        const std::string_view src{ highlightQuerySourceForLanguage(lang) };
        if(!tsLang || src.empty()) return nullptr;

        uint32_t errOff{ 0U };
        TSQueryError errType{ TSQueryErrorNone };
        TSQuery* compiled{ ts_query_new(tsLang, src.data(), static_cast<uint32_t>(src.size()), &errOff, &errType) };
        if(errType != TSQueryErrorNone || !compiled)
        {
            if(compiled) ts_query_delete(compiled);

            return nullptr;
        }

        m_queries[slot].reset(compiled);
        return m_queries[slot].get();
    }

    SyntaxStyleLayer SyntaxHighlighter::computeStyles(
        const Language lang,
        const TSTree* tree,
        const size_t sourceByteLength) noexcept
    {
        SyntaxStyleLayer out{};
        if(!tree || !m_cursor || sourceByteLength == 0ULL) return out;

        const TSQuery* query{ getOrCompileQuery(lang) };
        if(!query) return out;

        const size_t totalWords{ (sourceByteLength + 63ULL) / 64ULL };
        out.m_bold.assign(totalWords, 0ULL);
        out.m_italic.assign(totalWords, 0ULL);
        std::vector<uint32_t> byteFg(sourceByteLength, FOREGROUND);

        const TSNode root{ ts_tree_root_node(tree) };
        ts_query_cursor_exec(m_cursor.get(), query, root);

        TSQueryMatch match{};
        uint32_t captureIndex{ 0U };
        while(ts_query_cursor_next_capture(m_cursor.get(), &match, &captureIndex))
        {
            const TSQueryCapture& cap{ match.captures[captureIndex] };
            const size_t startByte{ static_cast<size_t>(ts_node_start_byte(cap.node)) };
            const size_t endByte{ std::min<size_t>(static_cast<size_t>(ts_node_end_byte(cap.node)), sourceByteLength) };
            if(startByte >= endByte) continue;

            uint32_t nameLen{ 0U };
            const char* namePtr{ ts_query_capture_name_for_id(query, cap.index, &nameLen) };
            const CaptureStyleSpec spec{ classifyHighlightCaptureTag(std::string_view{ namePtr, nameLen }) };
            if(spec.m_color == FOREGROUND) continue;

            for(size_t b{ startByte }; b < endByte; ++b)
            {
                byteFg[b] = spec.m_color;
                const size_t word{ b >> 6ULL };
                const uint64_t mask{ 1ULL << (b & 63U) };
                if(spec.m_bold) out.m_bold[word] |= mask;
                else out.m_bold[word] &= ~mask;

                if(spec.m_italic) out.m_italic[word] |= mask;
                else out.m_italic[word] &= ~mask;
            }
        }

        uint32_t currentFg{ byteFg[0] };
        out.m_foregroundOffset.push_back(0U);
        out.m_foreground.push_back(currentFg);

        for(size_t b{ 1ULL }; b < sourceByteLength; ++b)
        {
            if(byteFg[b] != currentFg)
            {
                currentFg = byteFg[b];
                out.m_foregroundOffset.push_back(static_cast<uint32_t>(b));
                out.m_foreground.push_back(currentFg);
            }
        }
        return out;
    }
}