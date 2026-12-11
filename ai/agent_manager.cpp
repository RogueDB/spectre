#include "ai/agent_manager.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace rogue
{
    std::string_view formatAgentStateBadge(const AgentState state) noexcept
    {
        switch(state)
        {
        case AgentState::Idle:                return "[IDLE]";
        case AgentState::Running:             return "[RUN]";
        case AgentState::Yielding:            return "[YIELD]";
        case AgentState::WaitingConfirmation: return "[CONFIRM]";

        case AgentState::Completed:           return "[DONE]";
        case AgentState::Failed:              return "[FAIL]";
        case AgentState::Terminated:          return "[TERM]";
        default:                              return "[?]";
        }
    }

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
        FILE* pipe{ ::popen(fullCmd.c_str(), "r") };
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
        const int rawStatus{ ::pclose(pipe) };
        result.m_exitCode = (rawStatus >= 0) ? ((rawStatus >> 8) & 0xFF) : -1;
#endif
        return result;
    }

    std::string composeAgentSystemPrompt(
        const std::string_view basePrompt,
        const std::string_view rolePrompt,
        const std::string_view perAgentOverride)
    {
        const std::array<std::string_view, 3> parts{ basePrompt, rolePrompt, perAgentOverride };
        std::string out{};

        for (const std::string_view raw : parts)
        {
            const std::string_view trimmed{ trimConfigLine(raw) };
            if(trimmed.empty()) continue;

            if(!out.empty()) out += "\n\n";

            out.append(trimmed.data(), trimmed.size());
        }
        return out;
    }

    std::string sanitizeJjWorkspaceName(const std::string_view rawName, const uint32_t agentId)
    {
        std::string clean{};
        clean.reserve(rawName.size() + 16ULL);
        for (const char ch : rawName)
        {
            const bool isAlnum{
                (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
            };
            if(isAlnum || ch == '-' || ch == '_') clean.push_back(ch);
            else if(ch == ' ' || ch == '/' || ch == '\\') clean.push_back('-');
        }
        while(!clean.empty() && clean.front() == '-') clean.erase(clean.begin());

        while(!clean.empty() && clean.back() == '-') clean.pop_back();

        return clean.empty()
            ? ("agent-" + std::to_string(agentId))
            : ("agent-" + std::to_string(agentId) + "-" + clean);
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

        // Single loop over before (pass 0) and after (pass 1) keeps isViolationEnabled & formatViolationKindLabel at 1 call site
        std::unordered_set<std::string> baselineSigs{};
        std::vector<std::string> formattedViolations{};

        for(int pass{ 0 }; pass < 2; ++pass)
        {
            const GraphRagFileMetrics* cur{ (pass == 0) ? beforeMetrics : &afterMetrics };
            if(!cur) continue;

            for (const GraphRagViolation& v : cur->m_violations)
            {
                if(!contextConfig.isViolationEnabled(v.m_kind)) continue;

                const std::string_view kindLbl{ formatViolationKindLabel(v.m_kind) };
                std::string sig{ std::string{ kindLbl } + "|" + v.m_functionName + "|" + v.m_message };

                if(pass == 0)
                {
                    baselineSigs.insert(std::move(sig));
                }
                else if(!baselineSigs.contains(sig))
                {
                    res.m_newViolations.push_back(v);
                    std::string line{ "\n  - [" + std::string{ kindLbl } + "]" };
                    if(v.m_line > 0U) line += " L" + std::to_string(v.m_line);

                    if(!v.m_functionName.empty()) line += " " + v.m_functionName;

                    if(!v.m_message.empty()) line += ": " + v.m_message;

                    formattedViolations.push_back(std::move(line));
                }
            }
        }

        if(beforeMetrics)
        {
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

        for (const std::string& line : formattedViolations)
        {
            summary << line;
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
        const AgentCommandRunnerFn commandRunner)
        : m_workspaceRoot(workspaceRoot.empty() ? std::filesystem::path{ "." } : std::move(workspaceRoot))
        , m_config(std::move(config))
        , m_llmClient(llmClient)
        , m_jjClient(jjClient)
        , m_commandRunner(commandRunner != nullptr ? commandRunner : &runAgentShellCommand)
    {
    }

    void AgentManager::setConfig(AiConfig config)
    {
        m_config = std::move(config);
    }

    LlmGenerateResult AgentManager::askStream(
        const std::string_view userPrompt,
        const GraphRagPacket& context,
        const LlmTokenCallbackFn onToken,
        void* userData,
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
        req.m_userPrompt = context.m_promptBlock.empty()
            ? std::string{ userPrompt }
            : (context.m_promptBlock + "\n\n[USER PROMPT]\n" + std::string{ userPrompt });

        req.m_maxTokens = m_config.m_llm.m_maxOutputTokens;
        req.m_temperature = m_config.m_llm.m_temperature;

        return m_llmClient->generateStream(req, onToken, userData, cancelFlag);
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
            err.m_error = "LLM client is not initialized";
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

    bool AgentManager::setActiveAgent(const uint32_t agentId) noexcept
    {
        for (const auto& s : m_sessions)
        {
            if(s && s->m_agent.m_id == agentId)
            {
                m_activeAgentId = agentId;
                return true;
            }
        }
        return false;
    }

    std::vector<AsyncMenuRow> AgentManager::buildAgentReviewRows(const std::string_view queryFilter) const
    {
        std::vector<AsyncMenuRow> rows{};
        for (const auto& sessionPtr : m_sessions)
        {
            if(!sessionPtr) continue;

            const AgentSession& s{ *sessionPtr };
            const std::string roleLabel{ s.m_role.m_name.empty() ? "custom" : s.m_role.m_name };

            if(!queryFilter.empty())
            {
                bool hit{ false };
                const std::array<std::string_view, 2> fields{ s.m_agent.m_name, roleLabel };
                for (const std::string_view hay : fields)
                {
                    if(hay.size() < queryFilter.size()) continue;

                    for(size_t i{ 0ULL }; (i + queryFilter.size()) <= hay.size(); ++i)
                    {
                        bool eq{ true };
                        for(size_t j{ 0ULL }; j < queryFilter.size(); ++j)
                        {
                            if(std::tolower(static_cast<unsigned char>(hay[i + j])) != std::tolower(static_cast<unsigned char>(queryFilter[j])))
                            {
                                eq = false;
                                break;
                            }
                        }
                        if(eq)
                        { hit = true; break; }
                    }
                    if(hit) break;
                }
                if(!hit) continue;
            }

            std::string label{
                "#" + std::to_string(s.m_agent.m_id) + " " +
                std::string{ formatAgentStateBadge(s.m_agent.m_state) } + " " +
                s.m_agent.m_name
            };
            std::string detail{
                "role=" + roleLabel + " files=" + std::to_string(s.m_agent.m_modifiedFiles.size())
            };

            if(s.m_hasAnalysisGate)
            {
                detail += s.m_lastAnalysisGate.m_passed ? " [GATE:PASS]" : " [GATE:FAIL]";
            }

            if(s.m_agent.hasPendingConfirmation())
            {
                detail += " [PENDING:" + std::to_string(s.m_agent.m_pendingConfirmations.size()) + "]";
            }

            rows.push_back(AsyncMenuRow{ .m_label = std::move(label), .m_detail = std::move(detail), .m_targetPath = s.m_agent.m_jjWorkspaceName, .m_targetLine = s.m_agent.m_id, .m_entityId = s.m_agent.m_id });
        }
        return rows;
    }

    bool AgentManager::canAgentRead(const uint32_t agentId, const std::string_view targetPath) const
    {
        const AgentSession* session{ findAgent(agentId) };
        return session != nullptr &&
               canRoleReadPath(session->m_role, targetPath, session->m_agent.m_workspacePath.string());
    }

    bool AgentManager::canAgentWrite(const uint32_t agentId, const std::string_view targetPath) const
    {
        const AgentSession* session{ findAgent(agentId) };
        return session != nullptr &&
               canRoleWritePath(session->m_role, targetPath, session->m_agent.m_workspacePath.string());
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

        const std::string wsDir{ session->m_agent.m_workspacePath.string() };
        if(resolvePathPermission(session->m_role, relativePath, wsDir) != PathPermission::ReadWrite)
        {
            if(outError) *outError = "Write permission denied by role ACL for: " + std::string{ relativePath };

            return false;
        }

        std::string cleanRel{ trimConfigLine(relativePath) };
        std::replace(cleanRel.begin(), cleanRel.end(), '\\', '/');
        while(cleanRel.starts_with("./")) cleanRel.erase(0ULL, 2ULL);

        AgentPendingAction action{};
        action.m_kind = AgentPendingActionKind::FileWrite;
        action.m_targetPath = std::move(cleanRel);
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
        action.m_commandKey.assign(commandKey.data(), commandKey.size());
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
        else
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

        session->m_agent.m_state = !session->m_agent.m_pendingConfirmations.empty()
            ? AgentState::WaitingConfirmation
            : (ok ? AgentState::Idle : AgentState::Failed);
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
        session->m_agent.m_pendingConfirmations.clear();
        session->m_agent.m_state = AgentState::Terminated;

        if(discardWorkspace && !session->m_agent.m_jjWorkspaceName.empty())
        {
            if(m_jjClient)
            {
                (void)m_jjClient->forgetWorkspace(session->m_agent.m_jjWorkspaceName);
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