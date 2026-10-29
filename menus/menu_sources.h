#ifndef MENUS_MENU_SOURCES_H
#define MENUS_MENU_SOURCES_H

#include <string>
#include <string_view>
#include <variant>
#include <vector>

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
        SymbolLookupSource>;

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
