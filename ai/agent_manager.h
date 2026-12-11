#ifndef AI_AGENT_MANAGER_H
#define AI_AGENT_MANAGER_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "actor/agent.h"
#include "ai/ai_config.h"
#include "ai/graph_rag.h"
#include "ai/llm_client.h"
#include "workspace/jj_client.h"

namespace rogue
{
    struct AgentCommandOutput
    {
        int32_t m_exitCode{ -1 };
        std::string m_output{};
    };

    using AgentCommandRunner = std::function<AgentCommandOutput(
        const std::filesystem::path& workingDir,
        std::string_view commandLine)>;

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
        Agent m_agent{};
        AgentRole m_role{};
        AnalysisGateResult m_lastAnalysisGate{};
        bool m_hasAnalysisGate{ false };
        std::atomic<bool> m_cancelFlag{ false };
    };

    // --- Free Helpers ---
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

    // Coordinates multi-agent sessions, role ACLs, isolated jj workspaces, confirmation gates,
    // static code analysis verification, and in-process llm.cpp inference.
    class AgentManager
    {
    public:
        AgentManager(
            std::filesystem::path workspaceRoot,
            AiConfig config,
            LlmClient* llmClient = nullptr,
            JjClient* jjClient = nullptr,
            AgentCommandRunner commandRunner = runAgentShellCommand);

        void setConfig(AiConfig config);
        [[nodiscard]] const AiConfig& config() const noexcept { return m_config; }
        [[nodiscard]] const std::filesystem::path& workspaceRoot() const noexcept { return m_workspaceRoot; }

        // --- Ask & FIM Completion (m + a, m + c) ---
        [[nodiscard]] LlmGenerateResult ask(
            std::string_view userPrompt,
            const GraphRagPacket& context,
            const LlmTokenCallback& onToken = {},
            const std::atomic<bool>* cancelFlag = nullptr) const;

        [[nodiscard]] LlmGenerateResult completeCode(
            std::string_view prefix,
            std::string_view suffix,
            const GraphRagPacket& context,
            uint32_t maxTokens = 256U,
            const std::atomic<bool>* cancelFlag = nullptr) const;

        // --- Agent Lifecycle (m + g, m + t, m + r) ---
        [[nodiscard]] AgentSession* spawnAgent(const AgentSpawnRequest& request, std::string* outError = nullptr);
        [[nodiscard]] AgentSession* findAgent(uint32_t agentId) noexcept;
        [[nodiscard]] const AgentSession* findAgent(uint32_t agentId) const noexcept;
        [[nodiscard]] AgentSession* activeAgent() noexcept;
        [[nodiscard]] const AgentSession* activeAgent() const noexcept;
        bool setActiveAgent(uint32_t agentId) noexcept;
        [[nodiscard]] const std::deque<std::unique_ptr<AgentSession>>& sessions() const noexcept { return m_sessions; }

        // --- ACL-Gated File Access & Command Execution ---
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

        // --- User Confirmation Controls (m + y, m + n) ---
        [[nodiscard]] bool confirmNextAction(uint32_t agentId, std::string* outResult = nullptr);
        [[nodiscard]] bool denyNextAction(uint32_t agentId);

        // --- Static Analysis Gate & Review / Merge ---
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
        AgentCommandRunner m_commandRunner{};

        uint32_t m_nextAgentId{ 1U };
        uint32_t m_activeAgentId{ 0U };
        std::deque<std::unique_ptr<AgentSession>> m_sessions{};
    };
}

#endif // AI_AGENT_MANAGER_H