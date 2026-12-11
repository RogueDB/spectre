#ifndef AI_AGENT_MANAGER_H
#define AI_AGENT_MANAGER_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ai/ai_config.h"
#include "ai/graph_rag.h"
#include "ai/llm_client.h"
#include "history/jj_client.h"
#include "protocol/types.h"

namespace rogue
{
    enum class AgentState : uint8_t
    {
        Idle = 0,
        Running,
        Yielding,
        WaitingConfirmation,
        Completed,
        Failed,
        Terminated
    };

    enum class AgentPendingActionKind : uint8_t
    {
        FileWrite = 0,
        RunCommand
    };

    struct AgentPendingAction
    {
        AgentPendingActionKind m_kind{ AgentPendingActionKind::FileWrite };
        std::string m_targetPath{};
        std::string m_contentUtf8{};
        std::string m_commandKey{};
        std::string m_resolvedCommand{};
        std::string m_summary{};
    };

    struct AgentRecord
    {
        uint32_t m_id{ 0U };
        std::string m_name{};
        std::string m_roleName{};
        std::string m_systemPrompt{};
        std::string m_jjWorkspaceName{};
        std::filesystem::path m_workspacePath{ "." };
        AgentState m_state{ AgentState::Idle };
        std::vector<std::string> m_modifiedFiles{};
        std::vector<AgentPendingAction> m_pendingConfirmations{};
        std::string m_lastOutput{};
        std::string m_lastError{};

        [[nodiscard]] bool hasPendingConfirmation() const noexcept
        {
            return !m_pendingConfirmations.empty();
        }
    };

    enum class LeaseOwner : uint8_t
    {
        User = 0,
        Agent,
        UserRequestedBack
    };

    class ControlLease
    {
    public:
        void yieldToAgent() noexcept { m_owner.store(LeaseOwner::Agent, std::memory_order_release); }
        void requestUserControl() noexcept
        {
            LeaseOwner expected{ LeaseOwner::Agent };
            (void)m_owner.compare_exchange_strong(expected, LeaseOwner::UserRequestedBack, std::memory_order_acq_rel);
        }
        void returnToUser() noexcept { m_owner.store(LeaseOwner::User, std::memory_order_release); }

        [[nodiscard]] bool canAgentEdit() const noexcept
        {
            return m_owner.load(std::memory_order_acquire) == LeaseOwner::Agent;
        }
        [[nodiscard]] bool isUserRequestPending() const noexcept
        {
            return m_owner.load(std::memory_order_acquire) == LeaseOwner::UserRequestedBack;
        }

    private:
        std::atomic<LeaseOwner> m_owner{ LeaseOwner::User };
    };

    struct AgentCommandOutput
    {
        int32_t m_exitCode{ -1 };
        std::string m_output{};
    };

    using AgentCommandRunnerFn = AgentCommandOutput (*)(
        const std::filesystem::path& workingDir,
        std::string_view commandLine);

    struct AnalysisGateResult
    {
        bool m_passed{ true };
        int32_t m_complexityDelta{ 0 };
        float m_duplicationDelta{ 0.0f };
        std::vector<GraphRagViolation> m_newViolations{};
        std::string m_summary{};
    };

    struct AgentSpawnRequest
    {
        std::string m_name{};
        std::string m_roleName{};
        std::string m_systemPromptOverride{};
        bool m_createJjWorkspace{ true };
    };

    struct AgentSession
    {
        AgentRecord m_agent{};
        AgentRole m_role{};
        AnalysisGateResult m_lastAnalysisGate{};
        bool m_hasAnalysisGate{ false };
        std::atomic<bool> m_cancelFlag{ false };
    };

    // Pure helpers (zero std::function, zero anonymous functions)
    [[nodiscard]] std::string_view formatAgentStateBadge(AgentState state) noexcept;
    [[nodiscard]] AgentCommandOutput runAgentShellCommand(
        const std::filesystem::path& workingDir,
        std::string_view commandLine);
    [[nodiscard]] std::string composeAgentSystemPrompt(
        std::string_view basePrompt,
        std::string_view rolePrompt,
        std::string_view perAgentOverride);
    [[nodiscard]] std::string sanitizeJjWorkspaceName(std::string_view rawName, uint32_t agentId);
    [[nodiscard]] AnalysisGateResult evaluateAgentAnalysisGate(
        const GraphRagFileMetrics* beforeMetrics,
        const GraphRagFileMetrics& afterMetrics,
        const AiContextConfig& contextConfig);
    [[nodiscard]] std::string formatAgentReviewSummary(
        const AgentSession& session,
        std::string_view diffText);

    class AgentManager
    {
    public:
        AgentManager(
            std::filesystem::path workspaceRoot,
            AiConfig config,
            LlmClient* llmClient = nullptr,
            JjClient* jjClient = nullptr,
            AgentCommandRunnerFn commandRunner = &runAgentShellCommand);

        void setConfig(AiConfig config);
        [[nodiscard]] const AiConfig& config() const noexcept { return m_config; }
        [[nodiscard]] const std::filesystem::path& workspaceRoot() const noexcept { return m_workspaceRoot; }
        [[nodiscard]] ControlLease& lease() noexcept { return m_lease; }
        [[nodiscard]] const ControlLease& lease() const noexcept { return m_lease; }

        // Streaming Ask & FIM (invoked strictly on the async AI worker thread)
        [[nodiscard]] LlmGenerateResult askStream(
            std::string_view userPrompt,
            const GraphRagPacket& context,
            LlmTokenCallbackFn onToken = nullptr,
            void* userData = nullptr,
            const std::atomic<bool>* cancelFlag = nullptr) const;

        [[nodiscard]] LlmGenerateResult completeCode(
            std::string_view prefix,
            std::string_view suffix,
            const GraphRagPacket& context,
            uint32_t maxTokens = 256U,
            const std::atomic<bool>* cancelFlag = nullptr) const;

        // Agent lifecycle & menu row projection
        [[nodiscard]] AgentSession* spawnAgent(const AgentSpawnRequest& request, std::string* outError = nullptr);
        [[nodiscard]] AgentSession* findAgent(uint32_t agentId) noexcept;
        [[nodiscard]] const AgentSession* findAgent(uint32_t agentId) const noexcept;
        [[nodiscard]] uint32_t activeAgentId() const noexcept { return m_activeAgentId; }
        bool setActiveAgent(uint32_t agentId) noexcept;
        [[nodiscard]] const std::deque<std::unique_ptr<AgentSession>>& sessions() const noexcept { return m_sessions; }
        [[nodiscard]] std::vector<AsyncMenuRow> buildAgentReviewRows(std::string_view queryFilter = {}) const;

        // ACL-gated actions & user confirmations (m + y, m + n)
        [[nodiscard]] bool canAgentRead(uint32_t agentId, std::string_view targetPath) const;
        [[nodiscard]] bool canAgentWrite(uint32_t agentId, std::string_view targetPath) const;
        [[nodiscard]] bool requestFileWrite(
            uint32_t agentId,
            std::string_view relativePath,
            std::string newContentUtf8,
            std::string* outError = nullptr);
        [[nodiscard]] bool requestCommandExecution(
            uint32_t agentId,
            std::string_view commandKey,
            std::string* outError = nullptr);
        [[nodiscard]] bool confirmNextAction(uint32_t agentId, std::string* outResult = nullptr);
        [[nodiscard]] bool denyNextAction(uint32_t agentId);

        // Static analysis gate, review report, merge, & teardown
        [[nodiscard]] AnalysisGateResult recordAnalysisGate(
            uint32_t agentId,
            const GraphRagFileMetrics* beforeMetrics,
            const GraphRagFileMetrics& afterMetrics);
        [[nodiscard]] std::string buildReviewReport(uint32_t agentId) const;
        [[nodiscard]] bool mergeAgentChanges(uint32_t agentId, std::string* outError = nullptr);
        bool terminateAgent(uint32_t agentId, bool discardWorkspace = true);

    private:
        std::filesystem::path m_workspaceRoot{ "." };
        AiConfig m_config{};
        LlmClient* m_llmClient{ nullptr };
        JjClient* m_jjClient{ nullptr };
        AgentCommandRunnerFn m_commandRunner{ &runAgentShellCommand };
        ControlLease m_lease{};

        uint32_t m_nextAgentId{ 1U };
        uint32_t m_activeAgentId{ 0U };
        std::deque<std::unique_ptr<AgentSession>> m_sessions{};
    };
}

#endif // AI_AGENT_MANAGER_H