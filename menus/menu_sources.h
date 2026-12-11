#ifndef MENUS_MENU_SOURCES_H
#define MENUS_MENU_SOURCES_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

#include "ai/agent_manager.h"
#include "ai/ai_config.h"
#include "ai/graph_rag.h"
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
        Function,

        ViolationsRoot,
        ViolationCategory,
        Violation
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

        size_t m_scrollOffset{ 0ULL };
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

    struct WorkspaceDirectorySource
    {
        std::string m_currentDir{ "." };
        std::vector<std::string> m_takenDirs{};
        mutable std::vector<std::string> m_entryPaths{};
        mutable std::vector<bool> m_isSelectCurrent{};

        mutable std::vector<bool> m_isDisabled{};

        void refresh(MenuModel& model) const;
        // Returns true if navigated into a directory (menu stays open);
        // Returns false if an eligible directory was selected (outSelectedDir populated),
        // or if the selected row is disabled (outSelectedDir left empty).

        [[nodiscard]] bool activateRow(size_t rowIndex, std::string& outSelectedDir);
        // Handles typing a trailing '/' in the query to descend/ascend immediately.
        [[nodiscard]] bool tryConsumeTypedPath(std::string& inOutQuery);
    };

    struct RenameWorkspaceSource
    {
        std::string m_currentName{};
        void refresh(MenuModel& model) const;
    };

    struct RenameTerminalSource
    {
        std::string m_currentName{};

        [[nodiscard]] std::string title() const
        {
            return "Rename Terminal (" + m_currentName + ")";
        }

        void refresh(MenuModel& model) const
        {
            model.m_options.clear();
            model.m_showPreview = false;
            model.m_selectedIndex = 0ULL;
            model.m_scrollOffset = 0ULL;
        }
    };

    // =========================================================================
    // AI & Agent Menus (m + a, m + g, m + r, m + s)
    // =========================================================================

    struct AgentAskSource
    {
        GraphRagPacket m_context{};
        std::string m_targetLabel{};
        void refresh(MenuModel& model) const;
    };

    struct AgentSpawnSource
    {
        AiConfig m_config{};
        mutable std::vector<std::string> m_roleKeys{}; // "" for custom/blank role
        void refresh(MenuModel& model) const;
    };

    struct AgentReviewSource
    {
        const AgentManager* m_agentManager{ nullptr };
        mutable std::vector<uint32_t> m_agentIds{};
        void refresh(MenuModel& model) const;
    };

    enum class AiSettingKind : uint8_t
    {
        ModelPath = 0,
        MaxContextTokens,
        MaxOutputTokens,
        KvCacheMemoryMb,

        KvCacheDtype,
        OffloadConfig,
        FimWindowBytes,
        FimMaxTokens,

        GpuLayers,








        Threads,

        Temperature,
        PrefixCaching,
        BaseSystemPrompt,
        ContextEnabled,

        ContextAst,
        ContextComplexity,
        ContextDuplicate,
        ContextFunctionDepth,

        ViolationDirectedDiamond,
        ViolationDuplicateCall,
        ViolationPureLinearChain,
        ViolationShortFunction,

        CommandEntry,
        RoleInfo,
        EditTomlFile
    };

    struct AiSettingRowMeta
    {
        AiSettingKind m_kind{ AiSettingKind::ModelPath };
        std::string m_key{}; // command key or role name when applicable
    };

    struct AiSettingsSource
    {
        AiConfig m_config{};
        std::string m_statusNote{}; // e.g. last llm_engine_load error or save confirmation
        bool m_engineReady{ false };

        mutable std::vector<AiSettingRowMeta> m_rows{};

        void refresh(MenuModel& model) const;
    };

    struct AiModelPickerSource
    {
        std::string m_currentDir{ "." };
        mutable std::vector<std::string> m_entryPaths{};
        mutable std::vector<bool> m_isDirectory{};
        mutable std::vector<bool> m_isSelectableModel{};

        void refresh(MenuModel& model) const;
        // Returns true if navigated into a directory (menu stays open);
        // Returns false if a model file/dir was chosen (outModelPath populated).
        [[nodiscard]] bool activateRow(size_t rowIndex, std::string& outModelPath);

        [[nodiscard]] bool tryConsumeTypedPath(std::string& inOutQuery);
    };

    struct AiSettingEditSource
    {
        AiSettingKind m_kind{ AiSettingKind::MaxContextTokens };
        std::string m_key{};
        std::string m_label{};
        std::string m_currentValue{};

        std::string m_validationHint{};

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
        SymbolLookupSource,
        CodeAnalysisSource,
        WorkspaceDirectorySource,
        RenameWorkspaceSource,
        RenameTerminalSource,
        AgentAskSource,
        AgentSpawnSource,
        AgentReviewSource,
        AiSettingsSource,
        AiModelPickerSource,
        AiSettingEditSource>;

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