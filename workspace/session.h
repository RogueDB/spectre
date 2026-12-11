#ifndef WORKSPACE_SESSION_H
#define WORKSPACE_SESSION_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "protocol/types.h"
#include "workspace/workspace.h"

namespace rogue
{
    inline constexpr std::string_view kDefaultSessionRelativePath{ ".spectre/spectre.conf" };

    enum class SessionSection : uint8_t
    {
        Root = 0,
        Workspace,
        Tags
    };

    struct LayoutToken
    {
        bool m_isSplit{ false };
        SplitDirection m_split{ SplitDirection::Vertical };
        float m_ratio{ 0.5f };
        bool m_isActive{ false };

        std::string m_filePath{};
        size_t m_cursorOffset{ 0ULL };
        uint32_t m_scrollOffset{ 0U };
        uint32_t m_preferredColumn{ 0U };
    };

    struct SavedBufferEntry
    {
        std::string m_portablePath{};
        size_t m_cursorOffset{ 0ULL };
        uint32_t m_scrollOffset{ 0U };
        uint32_t m_preferredColumn{ 0U };
    };

    struct WorkspaceSnapshot
    {
        std::string m_activeDirectory{ "." };
        std::string m_name{};
        std::filesystem::path m_configPath{};
        std::vector<SavedBufferEntry> m_buffers{};

        std::vector<LayoutToken> m_layoutTokens{};
    };

    // Pure value snapshot safe to pass across threads to an async Storage worker
    struct SessionSnapshot
    {
        std::filesystem::path m_rootConfigPath{ kDefaultSessionRelativePath };
        size_t m_activeWorkspaceIndex{ 0ULL };
        bool m_swapCapsEsc{ false };
        std::vector<WorkspaceSnapshot> m_workspaces{};

        std::vector<BookmarkTag> m_tags{};
    };

    struct SessionLoadResult
    {
        bool m_loaded{ false };
        bool m_swapCapsEsc{ false };
        std::vector<std::string> m_warnings{};
    };

    // Parsing & path leaves (zero anonymous functions)
    [[nodiscard]] bool parseDecimalSizeT(std::string_view sv, size_t& out) noexcept;
    [[nodiscard]] bool parseDecimalU32(std::string_view sv, uint32_t& out) noexcept;
    [[nodiscard]] std::vector<std::string_view> splitTabFields(std::string_view line);
    [[nodiscard]] bool sessionPathsEquivalent(const std::filesystem::path& a, const std::filesystem::path& b) noexcept;

    [[nodiscard]] std::string makePortableWorkspacePath(std::string_view filePath, std::string_view rootDir);
    [[nodiscard]] bool readConfigLines(const std::filesystem::path& path, std::vector<std::string>& outLines);

    // Serialization leaves & snapshot capture
    [[nodiscard]] WorkspaceSnapshot captureWorkspaceSnapshot(const Workspace& ws);
    [[nodiscard]] SessionSnapshot captureSessionSnapshot(
        const WorkspaceSet& set,
        const std::filesystem::path& rootConfigPath,
        bool swapCapsEsc);

    [[nodiscard]] std::string formatExternalWorkspaceConfig(const WorkspaceSnapshot& snap);
    [[nodiscard]] std::string formatRootSessionConfig(const SessionSnapshot& snap);
    [[nodiscard]] bool writeFileAtomically(const std::filesystem::path& targetPath, std::string_view content);
    [[nodiscard]] bool writeSessionSnapshotToDisk(const SessionSnapshot& snap);

    // Deserialization leaves & session loader
    void parseWorkspaceConfigEntry(
        Workspace& ws,
        std::string_view key,
        std::string_view val,
        bool ignoreDirEntry,
        std::vector<LayoutToken>& outTokens,
        std::vector<std::string>& warnings);
    bool applyLayoutTokensToWorkspace(
        Workspace& ws,
        std::span<const LayoutToken> tokens,
        std::vector<std::string>& warnings);

    void applyRestoredBookmarkTag(WorkspaceSet& set, std::string_view val, std::vector<std::string>& warnings);

    [[nodiscard]] SessionLoadResult loadSessionFromDisk(
        WorkspaceSet& set,
        const std::filesystem::path& rootConfigPath,
        uint32_t viewX,
        uint32_t viewY,
        uint32_t viewWidth,
        uint32_t viewHeight);
}

#endif // WORKSPACE_SESSION_H