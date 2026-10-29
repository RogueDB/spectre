#include "intelligence/symbol_lookup.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>
#include <utility>

#include "intelligence/background_indexer.h"
#include "intelligence/symbol_extractor.h"

namespace rogue
{
    bool isIdentifierChar(const char ch) noexcept
    {
        const unsigned char uch{ static_cast<unsigned char>(ch) };
        return std::isalnum(uch) != 0 || ch == '_';
    }

    bool isIdentifierNodeType(const std::string_view nodeType) noexcept
    {
        return nodeType == "identifier" ||
               nodeType == "field_identifier" ||
               nodeType == "type_identifier" ||
               nodeType == "namespace_identifier" ||
               nodeType == "package_identifier" ||
               nodeType == "property_identifier" ||
               nodeType == "shorthand_property_identifier" ||
               nodeType == "shorthand_property_identifier_pattern" ||
               nodeType == "message_name" ||
               nodeType == "enum_name" ||
               nodeType == "service_name" ||
               nodeType == "rpc_name" ||
               nodeType == "full_ident" ||
               nodeType == "destructor_name";
    }

    std::string extractIdentifierLexical(
        const std::string_view source,
        const size_t cursorByteOffset)
    {
        if (source.empty()) return {};

        size_t pos{ std::min(cursorByteOffset, source.size()) };
        if (pos == source.size() || !isIdentifierChar(source[pos]))
        {
            if (pos > 0ULL && isIdentifierChar(source[pos - 1ULL]))
            {
                --pos;
            }
            else
            {
                return {};
            }
        }

        size_t start{ pos };
        while (start > 0ULL && isIdentifierChar(source[start - 1ULL]))
        {
            --start;
        }

        size_t end{ pos + 1ULL };
        while (end < source.size() && isIdentifierChar(source[end]))
        {
            ++end;
        }

        // Reject numeric literals (e.g. "123", "0xFF")
        if (std::isdigit(static_cast<unsigned char>(source[start])) != 0)
        {
            return {};
        }

        return std::string(source.substr(start, end - start));
    }

    std::string extractIdentifierFromTree(
        const TSTree* tree,
        const std::string_view source,
        const size_t cursorByteOffset)
    {
        if (!tree || source.empty()) return {};

        const TSNode root{ ts_tree_root_node(tree) };
        if (ts_node_is_null(root)) return {};

        auto probeAt = [&](const size_t byteIdx) -> std::string {
            if (byteIdx >= source.size()) return {};
            const uint32_t offset32{ static_cast<uint32_t>(byteIdx) };
            TSNode node{ ts_node_descendant_for_byte_range(root, offset32, offset32) };

            while (!ts_node_is_null(node))
            {
                const std::string_view kind{ ts_node_type(node) };
                if (isIdentifierNodeType(kind))
                {
                    return std::string(trimSv(nodeText(node, source)));
                }
                // Stop walking once we leave a leaf/token wrapper
                if (ts_node_named_child_count(node) > 1U)
                {
                    break;
                }
                node = ts_node_parent(node);
            }
            return {};
        };

        const size_t clamped{ std::min(cursorByteOffset, source.size()) };
        if (clamped < source.size())
        {
            std::string direct{ probeAt(clamped) };
            if (!direct.empty()) return direct;
        }

        // Handle cursor sitting immediately after an identifier (e.g. "foo(|)" or EOF)
        if (clamped > 0ULL)
        {
            return probeAt(clamped - 1ULL);
        }

        return {};
    }

    std::string extractIdentifierAtCursor(
        const std::string_view source,
        const Language lang,
        const size_t cursorByteOffset)
    {
        if (source.empty()) return {};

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
                    std::string astIdent{ extractIdentifierFromTree(tree.get(), source, cursorByteOffset) };
                    if (!astIdent.empty()) return astIdent;
                }
            }
        }

        return extractIdentifierLexical(source, cursorByteOffset);
    }

    std::string extractIdentifierFromBuffer(
        const Buffer& buffer,
        const size_t cursorByteOffset)
    {
        const std::string source{ buffer.m_data.toString() };
        return extractIdentifierAtCursor(source, buffer.m_language, cursorByteOffset);
    }

    std::vector<SymbolLookupMatch> lookupSymbolDefinitions(
        const RepoSymbolIndex& index,
        const std::string_view symbolName,
        const std::vector<Buffer*>& openBuffers,
        const std::filesystem::path& workspaceRoot)
    {
        if (symbolName.empty()) return {};

        std::vector<SymbolLookupMatch> matches;
        std::unordered_set<std::string> dirtyPaths;
        SymbolExtractor liveExtractor;

        // 1. Extract live symbols from any modified open buffers first
        for (const Buffer* buf : openBuffers)
        {
            if (!buf || !buf->m_modified) continue;
            if (!SymbolExtractor::supportsLanguage(buf->m_language)) continue;
            if (buf->m_filePath.empty() || buf->m_filePath.front() == '[') continue;

            const std::string relPath{
                makeWorkspaceRelativePath(workspaceRoot, std::filesystem::path(buf->m_filePath))
            };
            if (relPath.empty() || !dirtyPaths.insert(relPath).second) continue;

            FileSymbols liveFile{ liveExtractor.extractFromBuffer(*buf, relPath) };
            for (IndexedSymbol& sym : liveFile.m_symbols)
            {
                if (sym.m_name == symbolName)
                {
                    matches.push_back(SymbolLookupMatch{ std::move(sym), true });
                }
            }
        }

        // 2. Merge RepoSymbolIndex definitions, skipping files overridden by dirty buffers
        std::vector<IndexedSymbol> indexed{ index.getDefinitionsByName(symbolName) };
        for (IndexedSymbol& sym : indexed)
        {
            if (dirtyPaths.contains(sym.m_filePath)) continue;
            matches.push_back(SymbolLookupMatch{ std::move(sym), false });
        }

        // 3. Sort deterministically: [Def] before [Impl], then path, line, column
        std::sort(matches.begin(), matches.end(), [](const SymbolLookupMatch& a, const SymbolLookupMatch& b) {
            if (a.m_symbol.m_isImplementation != b.m_symbol.m_isImplementation)
            {
                return !a.m_symbol.m_isImplementation;
            }
            if (a.m_symbol.m_filePath != b.m_symbol.m_filePath)
            {
                return a.m_symbol.m_filePath < b.m_symbol.m_filePath;
            }
            if (a.m_symbol.m_lineNumber != b.m_symbol.m_lineNumber)
            {
                return a.m_symbol.m_lineNumber < b.m_symbol.m_lineNumber;
            }
            return a.m_symbol.m_column < b.m_symbol.m_column;
        });

        return matches;
    }

    std::string formatSymbolLookupLabel(const IndexedSymbol& symbol)
    {
        std::string out{ symbol.m_isImplementation ? "[Impl] " : "[Def] " };
        if (!symbol.m_ownerType.empty())
        {
            out.append(symbol.m_ownerType);
            out.append("::");
        }
        if (!symbol.m_name.empty())
        {
            out.append(symbol.m_name);
        }
        if (!symbol.m_filePath.empty())
        {
            out.append("  ");
            out.append(symbol.m_filePath);
            if (symbol.m_lineNumber > 0U)
            {
                out.push_back(':');
                out.append(std::to_string(symbol.m_lineNumber));
            }
        }
        return out;
    }

    std::string formatSymbolLookupPreview(const IndexedSymbol& symbol)
    {
        if (!symbol.m_signature.empty())
        {
            return symbol.m_signature;
        }
        if (!symbol.m_ownerType.empty() && !symbol.m_name.empty())
        {
            return symbol.m_ownerType + "::" + symbol.m_name;
        }
        return symbol.m_name;
    }
}
