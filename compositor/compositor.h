#ifndef COMPOSITOR_H
#define COMPOSITOR_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <io.h>
#ifndef STDOUT_FILENO
#define STDOUT_FILENO 1
#endif
#else
#include <unistd.h>
#endif

#include "algorithms/metrics.h"
#include "actor/agent.h"
#include "actor/user.h"
#include "document/buffer.h"
#include "menus/menu_sources.h"
#include "view/graph_menu_model.h"
#include "view/view_buffer.h"
#include "workspace/workspace.h"

namespace rogue
{
    // Top-level owner: 1+ Workspaces, MenuSession & GraphMenu, 0+ Agents, 1 User, and dual ViewBuffers.
    class Compositor
    {
    public:
        explicit Compositor(int32_t outputFd = STDOUT_FILENO, std::string_view initialDirectory = ".");

        Compositor(const Compositor&) = delete;
        Compositor& operator=(const Compositor&) = delete;
        Compositor(Compositor&&) = delete;
        Compositor& operator=(Compositor&&) = delete;
        ~Compositor();

        // --- Owned State Accessors ---
        [[nodiscard]] Workspace& getActiveWorkspace() noexcept
        {
            return *m_workspaces[m_activeWorkspaceIndex];
        }

        [[nodiscard]] const Workspace& getActiveWorkspace() const noexcept
        {
            return *m_workspaces[m_activeWorkspaceIndex];
        }

        Workspace& addWorkspace(std::string_view workingDirectory = ".", std::string_view name = "");
        bool setActiveWorkspace(size_t index) noexcept;
        bool switchToWorkspaceNumber(size_t oneBasedNumber) noexcept;
        bool togglePreviousWorkspace() noexcept;
        bool cycleWorkspace(int32_t delta) noexcept;
        bool renameActiveWorkspace(std::string_view newName);
        bool removeWorkspace(size_t index);
        bool closeActiveWorkspace();

        [[nodiscard]] size_t workspaceCount() const noexcept { return m_workspaces.size(); }

        [[nodiscard]] User& getUser() noexcept { return m_user; }
        [[nodiscard]] const User& getUser() const noexcept { return m_user; }

        // --- AI Engine (shared across workspaces) & Per-Workspace AgentManagers ---
        Agent& addAgent(std::string_view name);
        [[nodiscard]] LlmClient& getLlmClient() noexcept { return m_llmClient; }
        [[nodiscard]] const LlmClient& getLlmClient() const noexcept { return m_llmClient; }
        [[nodiscard]] AgentManager& getOrCreateAgentManager(Workspace& ws);
        [[nodiscard]] bool ensureLlmInitialized(Workspace& ws, std::string* outError = nullptr);

        [[nodiscard]] MenuSession& getActiveMenu() noexcept { return m_activeMenu; }
        [[nodiscard]] const MenuSession& getActiveMenu() const noexcept { return m_activeMenu; }

        void closeGraphMenu() noexcept
        {
            m_graphMenuOpen = false;
            m_graphMenu.m_filterMode = false;
        }

        // --- Terminal Geometry & Surfaces ---
        static constexpr uint32_t kWorkspaceBarHeight{ 1U };

        uint32_t m_rows{ 0U };
        uint32_t m_columns{ 0U };
        int32_t m_outputFd{ STDOUT_FILENO };

        std::vector<std::unique_ptr<Workspace>> m_workspaces{};
        size_t m_activeWorkspaceIndex{ 0ULL };
        size_t m_previousWorkspaceIndex{ 0ULL };

        [[nodiscard]] constexpr uint32_t contentTopRow() const noexcept
        {
            return (m_rows > kWorkspaceBarHeight) ? kWorkspaceBarHeight : 0U;
        }

        [[nodiscard]] constexpr uint32_t contentHeight() const noexcept
        {
            return (m_rows > kWorkspaceBarHeight) ? (m_rows - kWorkspaceBarHeight) : m_rows;
        }

        User m_user{};
        std::deque<Agent> m_agents{};
        MenuSession m_activeMenu{};

        GraphMenuModel m_graphMenu{};
        bool m_graphMenuOpen{ false };
        Buffer m_graphPreviewBuffer{};

        RepoAnalysisState m_repoAnalysis{};
        CodeAnalysisViewState m_analysisMenuState{};

        ViewBuffer m_physicalFront{};
        ViewBuffer m_physicalBack{};
        std::string m_renderBuffer{};

        [[nodiscard]] constexpr uint32_t getPhysicalIndex(const uint32_t row, const uint32_t col) const noexcept
        {
            return (row * m_columns) + col;
        }

        void resize(uint32_t newRows, uint32_t newColumns);
        void clear(uint32_t backgroundColor);
        void compositeAndPresent();

        using LanguageResolver = std::function<const TSLanguage*(std::string_view)>;

        [[nodiscard]] RepoAnalysisState& getRepoAnalysis() noexcept { return m_repoAnalysis; }
        [[nodiscard]] const RepoAnalysisState& getRepoAnalysis() const noexcept { return m_repoAnalysis; }

        void invalidateRepoAnalysis() noexcept { m_repoAnalysis.m_dirty = true; }
        bool refreshRepoAnalysis();
        bool refreshRepoAnalysis(const LanguageResolver& resolveLanguage);

        void startAsyncRepoAnalysis();
        void startAsyncRepoAnalysis(LanguageResolver resolveLanguage);
        bool pollAsyncRepoAnalysis();
        void stopAsyncRepoAnalysis();
        [[nodiscard]] bool isRepoAnalysisRunning() const noexcept
        {
            return m_analysisRunning.load(std::memory_order_acquire);
        }

    private:
        struct PendingAnalysisResult
        {
            std::string m_rootDir{};
            RepoAnalysisResult m_result{};
        };

        void renderWorkspaceBar();
        void flushToTerminal();
        
        LlmClient m_llmClient{};
        std::unordered_map<const Workspace*, std::unique_ptr<AgentManager>> m_agentManagers{};

        std::thread m_analysisThread{};
        std::atomic<bool> m_analysisRunning{ false };
        std::atomic<bool> m_analysisCancel{ false };
        std::mutex m_analysisMutex{};
        std::optional<PendingAnalysisResult> m_completedAnalysis{};
    };
}

#endif // COMPOSITOR_H
