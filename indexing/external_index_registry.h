#ifndef INDEXING_EXTERNAL_INDEX_REGISTRY_H
#define INDEXING_EXTERNAL_INDEX_REGISTRY_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "indexing/symbol_index.h"
#include "protocol/types.h"

namespace rogue
{
    struct ExternalSymbolHit
    {
        std::string m_depName{};
        std::string m_canonicalRoot{};
        IndexedSymbol m_symbol{};
    };

    struct ExternalMemberHit
    {
        std::string m_depName{};
        std::string m_canonicalRoot{};
        MemberMatch m_match{};
    };

    using ExternalFileExtractorFn = bool (*)(
        const std::filesystem::path& fullPath,
        std::string_view relativePath,
        Language langHint,
        int64_t mtimeNs,
        uint64_t fileSize,
        FileSymbols& outSymbols);

    class ExternalIndexRegistry
    {
    public:
        ExternalIndexRegistry() = default;
        ~ExternalIndexRegistry() = default;
        ExternalIndexRegistry(const ExternalIndexRegistry&) = delete;

        ExternalIndexRegistry& operator=(const ExternalIndexRegistry&) = delete;

        std::vector<ExternalDepStatus> syncWorkspaceRoots(
            WorkspaceId wsId,
            std::string_view workspaceRootDir,
            const std::vector<ExternalDepRoot>& roots,
            bool forceRebuild,
            uint32_t extractorVersion,
            ExternalFileExtractorFn extractor);

        [[nodiscard]] std::vector<ExternalSymbolHit> collectAllSymbols(std::string_view workspaceRootDir) const;

        [[nodiscard]] std::vector<ExternalSymbolHit> queryDefinitionsByName(WorkspaceId wsId, std::string_view name) const;

        [[nodiscard]] std::vector<ExternalMemberHit> queryMembersOfType(
            WorkspaceId wsId,
            std::string_view typeName,
            bool includeInherited = true) const;

    private:
        struct ManagedRoot
        {
            std::string m_canonicalRoot{};
            std::filesystem::path m_cacheFile{};
            std::unique_ptr<RepoSymbolIndex> m_index{ std::make_unique<RepoSymbolIndex>() };
            bool m_cacheLoaded{ false };
        };

        struct WorkspaceBinding
        {
            std::string m_depName{};
            std::string m_configuredPath{};
            std::string m_canonicalRoot{};
        };

        mutable std::shared_mutex m_mutex{};
        std::unordered_map<std::string, std::shared_ptr<ManagedRoot>> m_rootsByCanonicalPath{};
        std::unordered_map<WorkspaceId, std::vector<WorkspaceBinding>> m_bindingsByWorkspace{};
        std::unordered_map<std::string, WorkspaceId> m_workspaceIdByDir{};
    };
}

#endif // INDEXING_EXTERNAL_INDEX_REGISTRY_H