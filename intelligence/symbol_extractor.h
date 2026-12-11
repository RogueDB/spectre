#ifndef SYMBOL_EXTRACTOR_H
#define SYMBOL_EXTRACTOR_H

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "document/buffer.h"
#include "document/tree_sitter_wrapper.h"
#include "intelligence/symbol_index.h"

namespace rogue
{
    inline constexpr size_t kMaxSignatureLength{ 120ULL };

    // Text & AST utilities
    [[nodiscard]] std::string_view trimSv(std::string_view sv) noexcept;
    [[nodiscard]] std::string_view nodeText(TSNode node, std::string_view src) noexcept;
    [[nodiscard]] std::string stripDelimiters(std::string_view sv);
    [[nodiscard]] std::string compactSignature(TSNode node, std::string_view src);
    [[nodiscard]] std::string extractShortTypeName(std::string_view raw);
    [[nodiscard]] bool isNodeType(TSNode node, std::string_view expected) noexcept;
    [[nodiscard]] TSNode findFirstNamedChildOfType(TSNode parent, std::string_view kind) noexcept;

    // Snapshot mutators
    void pushSymbol(
        FileSymbols& out,
        TSNode nameNode,
        TSNode sigNode,
        std::string_view src,
        std::string name,
        SymbolKind kind,
        std::string ownerType,
        std::string returnType,
        bool isImpl);
    void pushImport(FileSymbols& out, std::string importPath);
    void pushInheritance(FileSymbols& out, std::string derived, std::string base);

    // C & C++ helpers and walker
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
    void walkCCppNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);

    // Go helper and walker
    [[nodiscard]] std::string extractGoReceiverType(TSNode receiverList, std::string_view src);
    void walkGoNode(TSNode node, std::string_view src, FileSymbols& out);

    // JavaScript walker
    void walkJsNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);

    // Rust walker
    void walkRustNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);

    // Java walker
    void walkJavaNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);

    // C# walker
    void walkCSharpNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);

    // Python helper and walker
    void extractPythonInitSelfAttrs(
        TSNode blockNode,
        std::string_view src,
        const std::string& classOwner,
        FileSymbols& out);
    void walkPythonNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);

    // Protobuf walker
    void walkProtoNode(
        TSNode node,
        std::string_view src,
        const std::string& currentOwner,
        FileSymbols& out);
        
    void walkTsNode(
    	TSNode node,
    	std::string_view src,
    	const std::string& currentOwner,
    	FileSymbols& out);
    	
    void walkMarkdownNode(
    	TSNode node,
    	std::string_view src,
    	const std::string& currentOwner,
    	FileSymbols& out);

    class SymbolExtractor
    {
    public:
        static constexpr uint32_t kExtractorVersion{ 1U };

        SymbolExtractor();
        ~SymbolExtractor() = default;

        SymbolExtractor(const SymbolExtractor&) = delete;
        SymbolExtractor& operator=(const SymbolExtractor&) = delete;
        SymbolExtractor(SymbolExtractor&&) noexcept = default;
        SymbolExtractor& operator=(SymbolExtractor&&) noexcept = default;

        [[nodiscard]] static const TSLanguage* languageFor(Language lang) noexcept;
        [[nodiscard]] static bool supportsLanguage(Language lang) noexcept;

        [[nodiscard]] FileSymbols extractFromSource(
            std::string_view source,
            Language lang,
            std::string_view relativePath = "",
            int64_t mtimeNs = 0LL) const;

        [[nodiscard]] FileSymbols extractFromBuffer(
            const Buffer& buffer,
            std::string_view relativePath = "",
            int64_t mtimeNs = 0LL) const;

        [[nodiscard]] bool extractFromFile(
            const std::filesystem::path& fullPath,
            std::string_view relativePath,
            FileSymbols& outSymbols) const;

    private:
        mutable TSParserPtr m_parser{ nullptr };
    };
}

#endif // SYMBOL_EXTRACTOR_H
