#include "ai/agent_manager.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace rogue
{
    AgentCommandOutput runAgentShellCommand(const std::filesystem::path& workingDir, const std::string_view commandLine)
    {
        AgentCommandOutput result{};
        if(commandLine.empty()) return result;

        std::string fullCmd{};
        if(!workingDir.empty() && workingDir != ".")
        {
#ifdef _WIN32
            fullCmd = "cd /d \"" + workingDir.string() + "\" && " + std::string{ commandLine } + " 2>&1";
#else
            fullCmd = "cd \"" + workingDir.string() + "\" && " + std::string{ commandLine } + " 2>&1";
#endif
        }
        else
        {
            fullCmd = std::string{ commandLine } + " 2>&1";
        }

#ifdef _WIN32
        FILE* pipe{ _popen(fullCmd.c_str(), "r") };
#else
        FILE* pipe{ popen(fullCmd.c_str(), "r") };
#endif
        if(!pipe) return result;

        std::array<char, 4096> chunk{};
        while(const size_t n{ std::fread(chunk.data(), 1ULL, chunk.size(), pipe) })
        {
            result.m_output.append(chunk.data(), n);
        }

#ifdef _WIN32
        result.m_exitCode = _pclose(pipe);
#else
        const int rawStatus{ pclose(pipe) };
        result.m_exitCode = (rawStatus >= 0) ? ((rawStatus >> 8) & 0xFF) : -1;
#endif
        return result;
    }

    std::string composeAgentSystemPrompt(
        const std::string_view basePrompt,
        const std::string_view rolePrompt,
        const std::string_view perAgentOverride)
    {
        std::string out{};
        auto appendSection = [&](const std::string_view section)
        {
            const std::string_view trimmed{ trimConfigLine(section) };
            if(trimmed.empty()) return;

            if(!out.empty()) out += "\n\n";

            out.append(trimmed.data(), trimmed.size());
        };

        appendSection(basePrompt);
        appendSection(rolePrompt);
        appendSection(perAgentOverride);
        return out;
    }

    std::string sanitizeJjWorkspaceName(const std::string_view rawName, const uint32_t agentId)
    {
        std::string clean{};
        clean.reserve(rawName.size() + 16ULL);
        for (const char ch : rawName)
        {
            const bool isAlnum{
                (ch >= 'a' && ch <= 'z') ||
                (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9')
            };
            if(isAlnum || ch == '-' || ch == '_')
            {
                clean.push_back(ch);
            }
            else if(ch == ' ' || ch == '/' || ch == '\\')
            {
                clean.push_back('-');
            }
        }
        while(!clean.empty() && clean.front() == '-') clean.erase(clean.begin());

        while(!clean.empty() && clean.back() == '-') clean.pop_back();

        if(clean.empty())
        {
            return "agent-" + std::to_string(agentId);
        }

        return "agent-" + std::to_string(agentId) + "-" + clean;
    }

    static std::string makeViolationSignature(const GraphRagViolation& v)
    {
        return std::string{ formatViolationKindLabel(v.m_kind) } + "|" + v.m_functionName + "|" + v.m_message;
    }

    AnalysisGateResult evaluateAgentAnalysisGate(
        const GraphRagFileMetrics* beforeMetrics,
        const GraphRagFileMetrics& afterMetrics,
        const AiContextConfig& contextConfig)
    {
        AnalysisGateResult res{};
        if(!contextConfig.m_enabled)
        {
            res.m_passed = true;
            res.m_summary = "Analysis gate skipped (AI context disabled).";
            return res;
        }

        std::unordered_set<std::string> baselineSignatures{};
        if(beforeMetrics)
        {
            for (const GraphRagViolation& v : beforeMetrics->m_violations)
            {
                if(contextConfig.isViolationEnabled(v.m_kind))
                {
                    baselineSignatures.insert(makeViolationSignature(v));
                }
            }
            res.m_complexityDelta =
                static_cast<int32_t>(afterMetrics.m_totalComplexity) -
                static_cast<int32_t>(beforeMetrics->m_totalComplexity);

            res.m_duplicationDelta = afterMetrics.m_duplicationPercent - beforeMetrics->m_duplicationPercent;
        }
        else
        {
            res.m_complexityDelta = static_cast<int32_t>(afterMetrics.m_totalComplexity);
            res.m_duplicationDelta = afterMetrics.m_duplicationPercent;
        }

        for (const GraphRagViolation& v : afterMetrics.m_violations)
        {
            if(!contextConfig.isViolationEnabled(v.m_kind)) continue;

            if(baselineSignatures.find(makeViolationSignature(v)) == baselineSignatures.end())
            {
                res.m_newViolations.push_back(v);
            }
        }

        res.m_passed = res.m_newViolations.empty();

        std::ostringstream summary{};
        summary << (res.m_passed ? "PASS" : "FAIL")
                << " | new_violations=" << res.m_newViolations.size();
        if(contextConfig.m_includeCodeComplexity)
        {
            summary << " | complexity_delta=" << (res.m_complexityDelta >= 0 ? "+" : "") << res.m_complexityDelta;
        }

        if(contextConfig.m_includeDuplicateCode)
        {
            summary << " | dup_delta=" << std::fixed << std::setprecision(1)
                    << (res.m_duplicationDelta >= 0.0f ? "+" : "") << res.m_duplicationDelta << "%";
        }

        for (const GraphRagViolation& v : res.m_newViolations)
        {
            summary << "\n  - [" << formatViolationKindLabel(v.m_kind) << "]";
            if(v.m_line > 0U) summary << " L" << v.m_line;

            if(!v.m_functionName.empty()) summary << " " << v.m_functionName;

            if(!v.m_message.empty()) summary << ": " << v.m_message;
        }
        res.m_summary = summary.str();

        return res;
    }

    std::string formatAgentReviewSummary(const AgentSession& session, const std::string_view diffText)
    {
        std::ostringstream out{};
        out << "=== Agent #" << session.m_agent.m_id << ": " << session.m_agent.m_name << " ===\n";
        out << "Role: " << (session.m_role.m_name.empty() ? "(custom)" : session.m_role.m_name) << "\n";
        if(!session.m_agent.m_jjWorkspaceName.empty())
        {
            out << "JJ Workspace: " << session.m_agent.m_jjWorkspaceName << "\n";
        }

        out << "Modified Files: " << session.m_agent.m_modifiedFiles.size() << "\n";
        for (const std::string& f : session.m_agent.m_modifiedFiles)
        {
            out << "  - " << f << "\n";
        }

        if(session.m_hasAnalysisGate)
        {
            out << "\n[STATIC ANALYSIS GATE]\n" << session.m_lastAnalysisGate.m_summary << "\n";
        }

        if(!session.m_agent.m_pendingConfirmations.empty())
        {
            out << "\n[PENDING CONFIRMATION]\n" << session.m_agent.m_pendingConfirmations.front().m_summary << "\n";
        }

        out << "\n[DIFF]\n" << (diffText.empty() ? "(no diff)" : std::string{ diffText }) << "\n";
        return out.str();
    }

    AgentManager::AgentManager(
        std::filesystem::path workspaceRoot,
        AiConfig config,
        LlmClient* llmClient,
        JjClient* jjClient,
        AgentCommandRunner commandRunner)
        : m_workspaceRoot(workspaceRoot.empty() ? std::filesystem::path{ "." } : std::move(workspaceRoot))
        , m_config(std::move(config))
        , m_llmClient(llmClient)
        , m_jjClient(jjClient)
        , m_commandRunner(commandRunner ? std::move(commandRunner) : AgentCommandRunner{ runAgentShellCommand })
    {
    }

    void AgentManager::setConfig(AiConfig config)
    {
        m_config = std::move(config);
    }

    LlmGenerateResult AgentManager::ask(
        const std::string_view userPrompt,
        const GraphRagPacket& context,
        const LlmTokenCallback& onToken,
        const std::atomic<bool>* cancelFlag) const
    {
        if(!m_llmClient || !m_llmClient->isReady())
        {
            LlmGenerateResult err{};
            err.m_error = "LLM client is not initialized";
            return err;
        }

        LlmGenerateRequest req{};
        req.m_systemPrompt = m_config.m_baseSystemPrompt;
        if(!context.m_promptBlock.empty())
        {
            req.m_userPrompt = context.m_promptBlock + "\n\n[USER PROMPT]\n" + std::string{ userPrompt };
        }
        else
        {
            req.m_userPrompt = std::string{ userPrompt };
        }

        req.m_maxTokens = m_config.m_llm.m_maxOutputTokens;
        req.m_temperature = m_config.m_llm.m_temperature;

        return m_llmClient->generateStream(req, onToken, cancelFlag);
    }

    LlmGenerateResult AgentManager::completeCode(
        const std::string_view prefix,
        const std::string_view suffix,
        const GraphRagPacket& context,
        const uint32_t maxTokens,
        const std::atomic<bool>* cancelFlag) const
    {
        if(!m_llmClient || !m_llmClient->isReady())
        {
            LlmGenerateResult err{};
            err.m_error = "llm client is not initialized";
            return err;
        }

        return m_llmClient->completeFim(
            m_config.m_baseSystemPrompt,
            context.m_promptBlock,
            prefix,
            suffix,
            maxTokens,
            cancelFlag);
    }

    AgentSession* AgentManager::spawnAgent(const AgentSpawnRequest& request, std::string* outError)
    {
        AgentRole resolvedRole{};
        if(!request.m_roleName.empty())
        {
            const AgentRole* found{ m_config.findRole(request.m_roleName) };
            if(!found)
            {
                if(outError) *outError = "Unknown agent role: " + request.m_roleName;

                return nullptr;
            }

            resolvedRole = *found;
        }

        const uint32_t id{ m_nextAgentId++ };
        auto sessionPtr{ std::make_unique<AgentSession>() };
        AgentSession& session{ *sessionPtr };

        session.m_role = std::move(resolvedRole);
        session.m_agent.m_id = id;
        session.m_agent.m_name = request.m_name.empty() ? ("agent-" + std::to_string(id)) : request.m_name;
        session.m_agent.m_roleName = session.m_role.m_name;

        session.m_agent.m_systemPrompt = composeAgentSystemPrompt(
            m_config.m_baseSystemPrompt,
            session.m_role.m_systemPrompt,
            request.m_systemPromptOverride);

        session.m_agent.m_workspacePath = m_workspaceRoot;
        session.m_agent.m_state = AgentState::Idle;

        if(request.m_createJjWorkspace && m_jjClient && m_jjClient->isRepository())
        {
            const std::string jjName{ sanitizeJjWorkspaceName(session.m_agent.m_name, id) };
            const std::filesystem::path wsPath{ m_workspaceRoot / ".spectre" / "agents" / jjName };
            if(!m_jjClient->createWorkspace(jjName, wsPath))
            {
                if(outError) *outError = "Failed to create jj workspace: " + jjName;

                return nullptr;
            }

            session.m_agent.m_jjWorkspaceName = jjName;
            session.m_agent.m_workspacePath = wsPath;
        }

        AgentSession* rawPtr{ sessionPtr.get() };
        m_sessions.push_back(std::move(sessionPtr));
        m_activeAgentId = id;
        return rawPtr;
    }

    AgentSession* AgentManager::findAgent(const uint32_t agentId) noexcept
    {
        for (auto& s : m_sessions)
        {
            if(s && s->m_agent.m_id == agentId) return s.get();
        }

        return nullptr;
    }

    const AgentSession* AgentManager::findAgent(const uint32_t agentId) const noexcept
    {
        for (const auto& s : m_sessions)
        {
            if(s && s->m_agent.m_id == agentId) return s.get();
        }

        return nullptr;
    }

    AgentSession* AgentManager::activeAgent() noexcept
    {
        return findAgent(m_activeAgentId);
    }

    const AgentSession* AgentManager::activeAgent() const noexcept
    {
        return findAgent(m_activeAgentId);
    }

    bool AgentManager::setActiveAgent(const uint32_t agentId) noexcept
    {
        if(!findAgent(agentId)) return false;

        m_activeAgentId = agentId;
        return true;
    }

    bool AgentManager::canAgentRead(const uint32_t agentId, const std::string_view targetPath) const
    {
        const AgentSession* session{ findAgent(agentId) };
        if(!session) return false;

        return canRoleReadPath(session->m_role, targetPath, session->m_agent.m_workspacePath.string());
    }

    bool AgentManager::canAgentWrite(const uint32_t agentId, const std::string_view targetPath) const
    {
        const AgentSession* session{ findAgent(agentId) };
        if(!session) return false;

        return canRoleWritePath(session->m_role, targetPath, session->m_agent.m_workspacePath.string());
    }

    bool AgentManager::requestFileWrite(
        const uint32_t agentId,
        const std::string_view relativePath,
        std::string newContentUtf8,
        std::string* outError)
    {
        AgentSession* session{ findAgent(agentId) };
        if(!session)
        {
            if(outError) *outError = "Agent not found";

            return false;
        }

        if(session->m_agent.m_state == AgentState::Terminated)
        {
            if(outError) *outError = "Agent is terminated";

            return false;
        }

        const std::optional<std::string> normPath{
            normalizeWorkspaceRelativePath(relativePath, session->m_agent.m_workspacePath.string())
        };
        if(!normPath.has_value() || normPath->empty())
        {
            if(outError) *outError = "Invalid write path: " + std::string{ relativePath };

            return false;
        }

        if(!canRoleWritePath(session->m_role, *normPath, session->m_agent.m_workspacePath.string()))
        {
            if(outError) *outError = "Write permission denied by role ACL for: " + *normPath;

            return false;
        }

        AgentPendingAction action{};
        action.m_kind = AgentPendingActionKind::FileWrite;
        action.m_targetPath = *normPath;
        action.m_contentUtf8 = std::move(newContentUtf8);

        action.m_summary = "Write file: " + action.m_targetPath +
                           " (" + std::to_string(action.m_contentUtf8.size()) + " bytes)";

        session->m_agent.m_pendingConfirmations.push_back(std::move(action));
        session->m_agent.m_state = AgentState::WaitingConfirmation;
        return true;
    }

    bool AgentManager::requestCommandExecution(
        const uint32_t agentId,
        const std::string_view commandKey,
        std::string* outError)
    {
        AgentSession* session{ findAgent(agentId) };
        if(!session)
        {
            if(outError) *outError = "Agent not found";

            return false;
        }

        if(session->m_agent.m_state == AgentState::Terminated)
        {
            if(outError) *outError = "Agent is terminated";

            return false;
        }

        const std::optional<std::string> resolved{ m_config.resolveCommand(session->m_role, commandKey) };
        if(!resolved.has_value())
        {
            if(outError) *outError = "Command not allowed or undefined for role: " + std::string{ commandKey };

            return false;
        }

        AgentPendingAction action{};
        action.m_kind = AgentPendingActionKind::RunCommand;
        action.m_commandKey = std::string{ commandKey };
        action.m_resolvedCommand = *resolved;

        action.m_summary = "Run command [" + action.m_commandKey + "]: " + action.m_resolvedCommand;

        session->m_agent.m_pendingConfirmations.push_back(std::move(action));
        session->m_agent.m_state = AgentState::WaitingConfirmation;
        return true;
    }

    bool AgentManager::confirmNextAction(const uint32_t agentId, std::string* outResult)
    {
        AgentSession* session{ findAgent(agentId) };
        if(!session || session->m_agent.m_pendingConfirmations.empty()) return false;

        AgentPendingAction action{ std::move(session->m_agent.m_pendingConfirmations.front()) };
        session->m_agent.m_pendingConfirmations.erase(session->m_agent.m_pendingConfirmations.begin());

        bool ok{ false };
        if(action.m_kind == AgentPendingActionKind::FileWrite)
        {
            const std::filesystem::path fullPath{ session->m_agent.m_workspacePath / action.m_targetPath };
            std::error_code ec{};
            if(fullPath.has_parent_path())
            {
                std::filesystem::create_directories(fullPath.parent_path(), ec);
            }

            std::ofstream out{ fullPath, std::ios::binary | std::ios::trunc };
            if(out.is_open())
            {
                out.write(action.m_contentUtf8.data(), static_cast<std::streamsize>(action.m_contentUtf8.size()));
                out.flush();
                ok = out.good();
            }

            if(ok)
            {
                if(std::find(
                    session->m_agent.m_modifiedFiles.begin(),
                    session->m_agent.m_modifiedFiles.end(),
                    action.m_targetPath) == session->m_agent.m_modifiedFiles.end())
                {
                    session->m_agent.m_modifiedFiles.push_back(action.m_targetPath);
                }

                session->m_agent.m_lastOutput = "Wrote " + action.m_targetPath;
                if(outResult) *outResult = session->m_agent.m_lastOutput;
            }
            else
            {
                session->m_agent.m_lastError = "Failed writing " + action.m_targetPath;
                if(outResult) *outResult = session->m_agent.m_lastError;
            }
        }
        else if(action.m_kind == AgentPendingActionKind::RunCommand)
        {
            const AgentCommandOutput cmdOut{
                m_commandRunner(session->m_agent.m_workspacePath, action.m_resolvedCommand)
            };
            ok = (cmdOut.m_exitCode == 0);

            session->m_agent.m_lastOutput = cmdOut.m_output;
            if(!ok)
            {
                session->m_agent.m_lastError = "Command failed (exit " + std::to_string(cmdOut.m_exitCode) + ")";
            }

            if(outResult) *outResult = cmdOut.m_output;
        }

        if(!session->m_agent.m_pendingConfirmations.empty())
        {
            session->m_agent.m_state = AgentState::WaitingConfirmation;
        }
        else
        {
            session->m_agent.m_state = ok ? AgentState::Idle : AgentState::Failed;
        }

        return ok;
    }

    bool AgentManager::denyNextAction(const uint32_t agentId)
    {
        AgentSession* session{ findAgent(agentId) };
        if(!session || session->m_agent.m_pendingConfirmations.empty()) return false;

        session->m_agent.m_pendingConfirmations.erase(session->m_agent.m_pendingConfirmations.begin());
        session->m_agent.m_state = session->m_agent.m_pendingConfirmations.empty()
            ? AgentState::Idle
            : AgentState::WaitingConfirmation;

        return true;
    }

    AnalysisGateResult AgentManager::recordAnalysisGate(
        const uint32_t agentId,
        const GraphRagFileMetrics* beforeMetrics,
        const GraphRagFileMetrics& afterMetrics)
    {
        AnalysisGateResult result{ evaluateAgentAnalysisGate(beforeMetrics, afterMetrics, m_config.m_context) };
        if(AgentSession* session{ findAgent(agentId) })
        {
            session->m_lastAnalysisGate = result;
            session->m_hasAnalysisGate = true;
        }

        return result;
    }

    std::string AgentManager::buildReviewReport(const uint32_t agentId) const
    {
        const AgentSession* session{ findAgent(agentId) };
        if(!session) return {};

        std::string diffText{};
        if(m_jjClient && !session->m_agent.m_jjWorkspaceName.empty())
        {
            diffText = m_jjClient->getWorkspaceDiff(session->m_agent.m_jjWorkspaceName).value_or("");
        }

        return formatAgentReviewSummary(*session, diffText);
    }

    bool AgentManager::mergeAgentChanges(const uint32_t agentId, std::string* outError)
    {
        AgentSession* session{ findAgent(agentId) };
        if(!session)
        {
            if(outError) *outError = "Agent not found";

            return false;
        }

        if(session->m_hasAnalysisGate && !session->m_lastAnalysisGate.m_passed)
        {
            if(outError) *outError = "Static analysis gate failed; resolve new violations before merging";

            return false;
        }

        if(!m_jjClient || session->m_agent.m_jjWorkspaceName.empty())
        {
            session->m_agent.m_state = AgentState::Completed;
            return true;
        }

        if(!m_jjClient->squashWorkspaceIntoCurrent(session->m_agent.m_jjWorkspaceName))
        {
            if(outError) *outError = "jj squash failed for workspace: " + session->m_agent.m_jjWorkspaceName;

            return false;
        }

        session->m_agent.m_state = AgentState::Completed;
        return true;
    }

    bool AgentManager::terminateAgent(const uint32_t agentId, const bool discardWorkspace)
    {
        AgentSession* session{ findAgent(agentId) };
        if(!session) return false;

        session->m_cancelFlag.store(true, std::memory_order_release);
        session->m_agent.m_pendingEdits.clear();
        session->m_agent.m_pendingConfirmations.clear();
        session->m_agent.m_state = AgentState::Terminated;

        if(discardWorkspace && !session->m_agent.m_jjWorkspaceName.empty())
        {
            if(m_jjClient)
            {
                m_jjClient->forgetWorkspace(session->m_agent.m_jjWorkspaceName);
            }

            if(!session->m_agent.m_workspacePath.empty() && session->m_agent.m_workspacePath != m_workspaceRoot)
            {
                std::error_code ec{};
                std::filesystem::remove_all(session->m_agent.m_workspacePath, ec);
            }

            session->m_agent.m_jjWorkspaceName.clear();
        }

        return true;
    }
}