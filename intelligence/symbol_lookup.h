#ifndef SYMBOL_LOOKUP_H
#define SYMBOL_LOOKUP_H

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "document/tree_sitter_wrapper.h"
#include "intelligence/symbol_index.h"

namespace rogue
{
    struct SymbolLookupMatch
    {
        IndexedSymbol m_symbol{};
        bool m_fromDirtyBuffer{ false };
    };

    // Identifier extraction helpers
    [[nodiscard]] bool isIdentifierChar(char ch) noexcept;
    [[nodiscard]] bool isIdentifierNodeType(std::string_view nodeType) noexcept;
    [[nodiscard]] std::string extractIdentifierLexical(
        std::string_view source,
        size_t cursorByteOffset);
    [[nodiscard]] std::string extractIdentifierFromTree(
        const TSTree* tree,
        std::string_view source,
        size_t cursorByteOffset);
    [[nodiscard]] std::string extractIdentifierAtCursor(
        std::string_view source,
        Language lang,
        size_t cursorByteOffset);
    [[nodiscard]] std::string extractIdentifierFromBuffer(
        const Buffer& buffer,
        size_t cursorByteOffset);

    // Definition & implementation lookup (index + live dirty open buffers)
    [[nodiscard]] std::vector<SymbolLookupMatch> lookupSymbolDefinitions(
        const RepoSymbolIndex& index,
        std::string_view symbolName,
        const std::vector<Buffer*>& openBuffers = {},
        const std::filesystem::path& workspaceRoot = {});

    // Menu option formatting
    [[nodiscard]] std::string formatSymbolLookupLabel(const IndexedSymbol& symbol);
    [[nodiscard]] std::string formatSymbolLookupPreview(const IndexedSymbol& symbol);
}

#endif // SYMBOL_LOOKUP_H
