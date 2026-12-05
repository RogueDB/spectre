#ifndef MENUS_MENU_SOURCES_H
#define MENUS_MENU_SOURCES_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

#include "algorithms/metrics.h"
#include "document/buffer.h"
#include "intelligence/symbol_lookup.h"
#include "view/menu_model.h"

namespace rogue
{
    struct SymbolLookupSource
    {
        std::string m_initialSymbol{};
        std::string m_rootDir{ "." };
        const RepoSymbolIndex* m_index{ nullptr };
        std::vector<Buffer*> m_openBuffers{};
        std::vector<SymbolLookupMatch> m_matches{};
        void refresh(MenuModel& model) const;
    };

    struct NewFileSource
    {
        std::string m_rootDir{ "." };
        void refresh(MenuModel& model) const;
    };

    struct TagRef
    {
        Buffer* m_buffer{ nullptr };
        std::string m_filePath{};
        size_t m_byteOffset{ 0ULL };
        uint32_t m_line{ 1U };
    };

    struct FindFileSource
    {
        std::vector<std::string> m_allFiles{};
        void refresh(MenuModel& model) const;
    };

    struct FindBufferSource
    {
        std::vector<Buffer*> m_openBuffers{};
        void refresh(MenuModel& model) const;
    };

    struct SearchBufferSource
    {
        Buffer* m_targetBuffer{ nullptr };
        void refresh(MenuModel& model) const;
    };

    struct FindContentFilesSource
    {
        std::string m_projectRoot{ "." };
        std::string m_ignoreFile{};
        void refresh(MenuModel& model) const;
    };

    struct FindContentBuffersSource
    {
        std::vector<Buffer*> m_openBuffers{};
        void refresh(MenuModel& model) const;
    };

    struct ReplaceInBufferSource
    {
        Buffer* m_targetBuffer{ nullptr };
        void refresh(MenuModel& model) const;
    };

    struct ReplaceInBuffersSource
    {
        std::vector<Buffer*> m_openBuffers{};
        void refresh(MenuModel& model) const;
    };

    struct ReplaceInFilesSource
    {
        std::string m_projectRoot{ "." };
        std::string m_ignoreFile{};
        void refresh(MenuModel& model) const;
    };

    struct SelectTagSource
    {
        std::vector<TagRef> m_allTags{};
        void refresh(MenuModel& model) const;
    };

    struct SelectMacroSource
    {
        void refresh(MenuModel& model) const;
    };

    enum class AnalysisNodeKind : uint8_t
    {
        Repo = 0,
        Folder,
        File,
        Function
    };

    struct AnalysisRowMeta
    {
        AnalysisNodeKind m_kind{ AnalysisNodeKind::Repo };
        std::string m_nodeKey{};      // "repo", "dir:actor", "file:actor/input.cpp", "fn:..."
        std::string m_folderPrefix{}; // e.g. "actor/" for Folder rows
        size_t m_fileIndex{ 0ULL };
        size_t m_functionIndex{ 0ULL };
    };

    struct CodeAnalysisViewState
    {
        std::unordered_set<std::string> m_expandedKeys{ "repo" };
        std::string m_query{};
        std::string m_selectedNodeKey{};
        size_t m_selectedIndex{ 0ULL };
    };

    struct CodeAnalysisSource
    {
        const RepoAnalysisState* m_analysis{ nullptr };
        std::string m_rootDir{ "." };
        std::unordered_set<std::string> m_expandedKeys{ "repo" }; // Repo starts expanded
        mutable std::vector<AnalysisRowMeta> m_visibleRows{};

        void refresh(MenuModel& model) const;
        [[nodiscard]] bool toggleExpandAt(size_t rowIndex);
        [[nodiscard]] bool resolveJumpTarget(size_t rowIndex, std::string& outPath, size_t& outLine) const;
    };

    using ActiveMenuSource = std::variant<
        std::monostate,
        FindFileSource,
        FindBufferSource,
        SearchBufferSource,
        FindContentFilesSource,
        FindContentBuffersSource,
        ReplaceInBufferSource,
        ReplaceInBuffersSource,
        ReplaceInFilesSource,
        SelectTagSource,
        SelectMacroSource,
        NewFileSource,
        SymbolLookupSource,
        CodeAnalysisSource>;

    struct MenuSession
    {
        MenuModel m_model{};
        ActiveMenuSource m_source{ std::monostate{} };

        [[nodiscard]] bool isActive() const noexcept
        {
            return !std::holds_alternative<std::monostate>(m_source);
        }

        void close() noexcept
        {
            m_source = std::monostate{};
            m_model = MenuModel{};
        }

        void refresh();
        void setQuery(std::string_view newQuery);
    };
}

#endif // MENUS_MENU_SOURCES_H