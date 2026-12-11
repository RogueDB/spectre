#ifndef AGENT_H
#define AGENT_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "document/buffer.h"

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
        None = 0,
        FileWrite,
        RunCommand,
        LeaseRequest
    };

    struct AgentEdit
    {
        Buffer* m_targetBuffer{ nullptr };
        size_t m_startByte{ 0ULL };
        size_t m_endByte{ 0ULL };
        std::string m_replacementUtf8{};
    };

    struct AgentPendingAction
    {
        AgentPendingActionKind m_kind{ AgentPendingActionKind::None };
        std::string m_targetPath{};
        std::string m_commandKey{};
        std::string m_resolvedCommand{};
        std::string m_contentUtf8{};
        std::string m_summary{};
    };

    // Cooperative buffer-editing agent: applies atomic edits directly to Buffers while holding ControlLease,
    // and stages guarded file writes / shell commands for user confirmation (m + y|n).
    class Agent
    {
    public:
        uint32_t m_id{ 0U };
        std::string m_name{};
        std::string m_roleName{};
        std::string m_systemPrompt{};
        std::string m_jjWorkspaceName{};
        std::filesystem::path m_workspacePath{};
        AgentState m_state{ AgentState::Idle };

        std::vector<AgentEdit> m_pendingEdits{};
        std::vector<AgentPendingAction> m_pendingConfirmations{};
        std::vector<std::string> m_modifiedFiles{};
        std::string m_lastOutput{};
        std::string m_lastError{};

        [[nodiscard]] bool hasPendingWork() const noexcept { return !m_pendingEdits.empty(); }
        [[nodiscard]] bool hasPendingConfirmation() const noexcept { return !m_pendingConfirmations.empty(); }

        // Applies one atomic edit step to its target Buffer and advances revision
        bool stepOneEdit()
        {
            if (m_pendingEdits.empty())
            {
                m_state = AgentState::Idle;
                return false;
            }

            AgentEdit edit{ std::move(m_pendingEdits.front()) };
            m_pendingEdits.erase(m_pendingEdits.begin());

            if (edit.m_targetBuffer)
            {
                auto& data = edit.m_targetBuffer->m_data;
                if (edit.m_endByte > edit.m_startByte)
                {
                    data.deleteBytes(edit.m_startByte, edit.m_endByte);
                }
                if (!edit.m_replacementUtf8.empty())
                {
                    data.moveCursor(edit.m_startByte);
                    data.insert(edit.m_replacementUtf8);
                }
                edit.m_targetBuffer->syncTaggedLinesWithText();
                edit.m_targetBuffer->markModified();
            }

            if (m_pendingEdits.empty())
            {
                m_state = AgentState::Idle;
            }
            return true;
        }
    };
}

#endif // AGENT_H
