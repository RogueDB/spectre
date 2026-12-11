#ifndef INDEXING_SYMBOL_EXTRACTOR_H
#define INDEXING_SYMBOL_EXTRACTOR_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "ast/ast.h"
#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    inline constexpr size_t kMaxSignatureLength{ 120ULL };
    inline constexpr uint32_t kSymbolExtractorVersion{ 1U };

    // Shared formatting & node extraction leaves
    [[nodiscard]] std::string stripQuoteOrAngleDelimiters(std::string_view sv);
    [[nodiscard]] std::string compactAstSignature(TSNode node, std::string_view src);
    [[nodiscard]] std::string extractShortTypeName(std::string_view raw);
    [[nodiscard]] std::string extractTsTypeAnnotation(TSNode typeNode, std::string_view src);

    void pushExtractedSymbol(
        FileSymbols& out,
        TSNode nameNode,
        TSNode sigNode,
        std::string_view src,
        std::string name,
        SymbolKind kind,
        std::string ownerType,
        std::string returnType,
        bool isImpl);
    void pushExtractedImport(FileSymbols& out, std::string importPath);

    void pushExtractedInheritance(FileSymbols& out, std::string derived, std::string base);
    void appendTypeListInheritance(
        FileSymbols& out,
        const std::string& derived,
        TSNode listNode,
        std::string_view src);

    // Language-specific declarator & walker functions (shared with ast_context)
    [[nodiscard]] TSNode findFunctionDeclarator(TSNode node) noexcept;
    [[nodiscard]] TSNode unwrapVariableDeclaratorName(TSNode node) noexcept;
    [[nodiscard]] std::string extractCCppReturnType(TSNode declNode, std::string_view src);
    void extractCCppFunctionName(
        TSNode funcDecl,
        std::string_view src,
        const std::string& currentOwner,
        TSNode& outNameNode,
        std::string& outName,
        std::string& outOwner);
    void extractCCppCallableSymbol(
        TSNode parentNode,
        TSNode funcDecl,
        std::string_view src,
        const std::string& currentOwner,
        SymbolKind defaultNonOwnerKind,
        bool isImpl,
        FileSymbols& out);
    [[nodiscard]] std::string extractGoReceiverType(TSNode receiverList, std::string_view src);

    void extractPythonInitSelfAttrs(
        TSNode blockNode,
        std::string_view src,
        const std::string& classOwner,
        FileSymbols& out);

    void walkCCppNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);
    void walkGoNode(TSNode node, std::string_view src, FileSymbols& out);
    void walkJsTsNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        bool isTypeScript,
        FileSymbols& out);
    void walkRustNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);

    void walkJavaNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);
    void walkCSharpNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);
    void walkPythonNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);
    void walkProtoNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);

    void walkMarkdownNode(TSNode node, std::string_view src, const std::string& currentOwner, FileSymbols& out);

    // Primary entry point: extracts FileSymbols from an ALREADY-PARSED TSTree (zero reparsing!)
    [[nodiscard]] FileSymbols extractSymbolsFromTree(
        const TSTree* tree,
        std::string_view source,
        Language lang,
        std::string_view relativePath = "",
        int64_t mtimeNs = 0LL);

    // Disk batch helper used by BackgroundIndexer worker threads (reuses thread-local TSParser)
    [[nodiscard]] bool extractSymbolsFromDiskFile(
        TSParser* parser,
        const std::filesystem::path& fullPath,
        std::string_view relativePath,
        Language lang,
        FileSymbols& outSymbols);
}

#endif // INDEXING_SYMBOL_EXTRACTOR_H