#ifndef SESSION_H
#define SESSION_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "algorithms/history.h"
#include "compositor/compositor.h"
#include "document/buffer.h"
#include "workspace/workspace.h"

namespace rogue
{
    inline constexpr std::string_view kHelpBufferPath{ "[Help - Keybindings]" };

    enum class SessionSection : uint8_t
    {
        Root = 0,
        Workspace,
        Tags
    };

    struct SessionLoadResult
    {
        bool m_loaded{ false };
        std::vector<std::string> m_warnings{};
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

    // --- Primitive Helpers ---
    [[nodiscard]] bool isVirtualHelpPath(std::string_view path) noexcept;
    bool parseSizeT(std::string_view sv, size_t& out) noexcept;
    bool parseU32(std::string_view sv, uint32_t& out) noexcept;
    [[nodiscard]] std::vector<std::string_view> splitByTab(std::string_view line);

    // --- Buffer Helpers ---
    [[nodiscard]] uint32_t countLinesInBuffer(const Buffer& buf) noexcept;
    void ensureHelpBufferPopulated(Workspace& ws);
    [[nodiscard]] bool loadDiskFileIntoBuffer(Buffer& buf, const std::string& path);

    // --- Section & Layout Helpers ---
    void parseRootEntry(
        std::string_view key,
        std::string_view val,
        size_t& requestedActiveWorkspace,
        std::vector<std::string>& warnings);

    void loadWorkspaceBufferEntry(
        Workspace& ws,
        std::string_view val,
        std::vector<std::string>& warnings);

    void parseWorkspaceEntry(
        Workspace& ws,
        std::string_view key,
        std::string_view val,
        std::vector<LayoutToken>& outLayoutTokens,
        std::vector<std::string>& warnings);

    void parseTagEntry(
        Compositor& compositor,
        std::string_view key,
        std::string_view val,
        std::vector<std::string>& warnings);

    void serializeLayoutTree(
        const Workspace& ws,
        const LayoutNode* node,
        std::ostream& out);

    [[nodiscard]] bool parseLayoutEntry(
        std::string_view key,
        std::string_view val,
        std::vector<LayoutToken>& outTokens);

    bool restoreWorkspaceLayout(
        Workspace& ws,
        const std::vector<LayoutToken>& tokens,
        std::vector<std::string>& warnings);

    class Session
    {
    public:
    	bool m_swapCapsEsc{ false };
        static constexpr const char* kDefaultFileName{ ".spectre/spectre.conf" };
        static constexpr const char* kDefaultHistoryFileName{ ".spectre/spectre.hist" };
        static constexpr std::chrono::seconds kAutosaveInterval{ 60 };

        explicit Session(
            std::filesystem::path configPath = kDefaultFileName,
            std::filesystem::path historyPath = {});

        [[nodiscard]] bool save(const Compositor& compositor);
        [[nodiscard]] SessionLoadResult load(Compositor& compositor);

        [[nodiscard]] bool saveHistory(const Compositor& compositor) const;
        void loadHistory(Compositor& compositor, std::vector<std::string>& warnings) const;
        
        // Per-workspace persistence stored inside <workspaceDir>/.spectre/spectre.conf & spectre.hist
        [[nodiscard]] static bool saveWorkspace(const Workspace& ws);
        [[nodiscard]] static SessionLoadResult loadWorkspace(Workspace& ws);

        // Call periodically from the main loop; writes spectre.conf + spectre.hist once every 60 seconds
        bool tickAutosave(const Compositor& compositor);

        // Presents any recovery warnings to the user as an acknowledgment popup menu
        static void presentWarningsPopup(Compositor& compositor, const std::vector<std::string>& warnings);

    private:
        std::filesystem::path m_configPath;
        std::filesystem::path m_historyPath;
        std::chrono::steady_clock::time_point m_lastSaveTime;
    };
}

#endif // SESSION_H
