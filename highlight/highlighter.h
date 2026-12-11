#ifndef HIGHLIGHT_HIGHLIGHTER_H
#define HIGHLIGHT_HIGHLIGHTER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "ast/ast.h"
#include "protocol/types.h"

namespace rogue
{
    struct CaptureStyleSpec
    {
        uint32_t m_color{ 0U };
        bool m_bold{ false };
        bool m_italic{ false };
    };

    [[nodiscard]] std::string_view highlightQuerySourceForLanguage(Language lang) noexcept;
    [[nodiscard]] CaptureStyleSpec classifyHighlightCaptureTag(std::string_view tag) noexcept;

    // Owns compiled TSQuery objects per language and computes immutable RLE
    // SyntaxStyleLayer payloads from an existing TSTree without touching Buffer.
    class SyntaxHighlighter
    {
    public:
        static constexpr size_t kLanguageSlotCount{ 12ULL };

        SyntaxHighlighter();
        ~SyntaxHighlighter() = default;

        SyntaxHighlighter(const SyntaxHighlighter&) = delete;
        SyntaxHighlighter& operator=(const SyntaxHighlighter&) = delete;

        [[nodiscard]] const TSQuery* getOrCompileQuery(Language lang) noexcept;
        [[nodiscard]] SyntaxStyleLayer computeStyles(
            Language lang,
            const TSTree* tree,
            size_t sourceByteLength) noexcept;

    private:
        std::array<TSQueryPtr, kLanguageSlotCount> m_queries{};
        std::array<bool, kLanguageSlotCount> m_attempted{};
        TSQueryCursorPtr m_cursor{ nullptr };
    };
}

#endif // HIGHLIGHT_HIGHLIGHTER_H