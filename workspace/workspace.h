#ifndef WORKSPACE_WORKSPACE_H
#define WORKSPACE_WORKSPACE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "document/buffer.h"
#include "protocol/types.h"
#include "view/compositor.h"
#include "view/window.h"

namespace rogue
{
    inline constexpr std::string_view kHelpBufferPath{ "[Help - Keybindings]" };

    struct LayoutNode
    {
        SplitDirection m_split{ SplitDirection::Vertical };
        float m_ratio{ 0.5f };
        WindowId m_windowId{ kInvalidId };
        int32_t m_first{ -1 };
        int32_t m_second{ -1 };
        int32_t m_parent{ -1 };
        bool m_alive{ true };

        [[nodiscard]] constexpr bool isLeaf() const noexcept
        {
            return m_windowId != kInvalidId;
        }
    };

    struct BookmarkTag
    {
        std::string m_filePath{};
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        size_t m_byteOffset{ 0ULL };
        uint32_t m_line{ 1U };
    };

    struct Workspace
    {
        WorkspaceId m_id{ kInvalidId };
        std::string m_name{};
        std::string m_activeDirectory{ "." };
        std::string m_resolvedDirectory{ "." };

        BufferId m_nextBufferId{ 1U };
        WindowId m_nextWindowId{ 1U };
        BufferId m_helpBufferId{ kInvalidId };
        WindowId m_activeWindowId{ kInvalidId };

        std::vector<Buffer> m_buffers{};
        std::vector<Window> m_windows{};
        std::vector<LayoutNode> m_layoutNodes{};
        int32_t m_rootNodeIdx{ -1 };

        std::vector<SplitSeparator> m_separators{};
        uint32_t m_layoutX{ 0U };
        uint32_t m_layoutY{ 0U };
        uint32_t m_layoutWidth{ 0U };
        uint32_t m_layoutHeight{ 0U };
        
    	std::vector<ExternalDepRoot> m_externalDeps{};
    	std::vector<ExternalDepStatus> m_externalDepStatuses{};
    	bool m_externalDepsLoaded{ false };
    };

    struct WorkspaceSet
    {
        std::vector<Workspace> m_workspaces{};
        size_t m_activeIndex{ 0ULL };
        size_t m_previousIndex{ 0ULL };
        WorkspaceId m_nextWorkspaceId{ 1U };
        std::vector<BookmarkTag> m_tags{};

        uint32_t m_viewX{ 0U };
        uint32_t m_viewY{ 0U };
        uint32_t m_viewWidth{ 0U };
        uint32_t m_viewHeight{ 0U };
    };

    // Path & buffer leaf helpers
    [[nodiscard]] std::string resolveCanonicalDirectory(std::string_view rawDir);
    [[nodiscard]] std::string normalizeWorkspaceFilePath(std::string_view rawPath, std::string_view workspaceDir);
    [[nodiscard]] bool pathsMatchBufferFile(
        std::string_view bufPath,
        std::string_view queryPath,
        std::string_view workspaceDir) noexcept;
    void populateHelpBuffer(Buffer& helpBuf);
    bool hydrateBufferFromDisk(Buffer& buf, std::string_view workspaceDir);
    
    constexpr size_t shiftOffsetForEditDelta(
        const size_t offset,
        const size_t begin,
        const size_t oldLen,
        const size_t newLen,
        const size_t maxBytes) noexcept
    {
        if(offset <= begin) return std::min(offset, maxBytes);

        if(offset >= begin + oldLen) return std::min((offset - oldLen) + newLen, maxBytes);

        return std::min(begin + newLen, maxBytes);
    }
    
    // Flat ID-keyed lookups
    [[nodiscard]] Buffer* findWorkspaceBuffer(Workspace& ws, BufferId id) noexcept;
    [[nodiscard]] const Buffer* findWorkspaceBufferConst(const Workspace& ws, BufferId id) noexcept;
    [[nodiscard]] Buffer* findWorkspaceBufferByPath(Workspace& ws, std::string_view path) noexcept;
    [[nodiscard]] Window* findWorkspaceWindow(Workspace& ws, WindowId id) noexcept;
    [[nodiscard]] const Window* findWorkspaceWindowConst(const Workspace& ws, WindowId id) noexcept;
    [[nodiscard]] Workspace& activeWorkspace(WorkspaceSet& set) noexcept;
    [[nodiscard]] const Workspace& activeWorkspaceConst(const WorkspaceSet& set) noexcept;

    // Single-workspace layout, buffer, and window operations
    void initWorkspace(
        Workspace& ws,
        WorkspaceId id,
        std::string_view workingDir,
        std::string_view name,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height);
    void setWorkspaceName(Workspace& ws, std::string_view name);
    void setWorkspaceDirectory(Workspace& ws, std::string_view dir);
    void resetWorkspaceToSingleWindow(Workspace& ws, BufferId bufferId);
    void recalculateWorkspaceLayout(Workspace& ws, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

    Buffer& createOrReuseBuffer(Workspace& ws, std::string_view rawPath, bool hydrateNow);
    bool closeBufferInWorkspace(Workspace& ws, BufferId targetBufferId);
    Window* splitActiveWindow(Workspace& ws, SplitDirection direction, BufferId targetBufferId = kInvalidId);
    bool closeWindowInWorkspace(Workspace& ws, WindowId targetWindowId);
    bool focusWindowInDirection(Workspace& ws, FocusDirection direction) noexcept;

    void reconcileSiblingCursors(Workspace& ws) noexcept;
    void prepareWorkspaceRenderScene(
        Workspace& ws,
        std::vector<const Window*>& outWindowsByZ,
        uint32_t damageMask);

    // Multi-workspace set operations
    void initDefaultWorkspaceSet(
        WorkspaceSet& set,
        std::string_view initialDir,
        uint32_t x,
        uint32_t y,
        uint32_t width,
        uint32_t height);
    void resizeWorkspaceSetViewport(WorkspaceSet& set, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
    Workspace& addWorkspaceToSet(WorkspaceSet& set, std::string_view workingDir, std::string_view name = {});
    bool switchActiveWorkspace(WorkspaceSet& set, size_t targetIndex);
    bool togglePreviousWorkspace(WorkspaceSet& set);
    bool cycleActiveWorkspace(WorkspaceSet& set, int32_t delta);
    bool closeWorkspaceAt(WorkspaceSet& set, size_t targetIndex);
    void buildWorkspaceTabViews(const WorkspaceSet& set, std::vector<WorkspaceTabView>& outTabs);
}

#endif // WORKSPACE_WORKSPACE_H