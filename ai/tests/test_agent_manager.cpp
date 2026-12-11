#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ai/agent_manager.h"

namespace rogue
{
    class AgentManagerTest : public ::testing::Test
    {
    protected:
        struct MockLlmState
        {
            LlmGenerateRequest m_lastRequest{};
            std::vector<std::string> m_tokens{ "resp", "_ok" };
            uint32_t m_generateCalls{ 0U };
        };

        struct MockJjState
        {
            bool m_isRepo{ true };
            bool m_createWsOk{ true };
            bool m_forgetWsOk{ true };
            bool m_squashOk{ true };
            std::string m_diffText{ "diff --git a/foo/a.cpp b/foo/a.cpp\n+int x = 1;\n" };
            std::vector<std::vector<std::string>> m_calls{};
        };

        static inline MockLlmState* s_llmState{ nullptr };
        std::filesystem::path m_tempDir{};

        void SetUp() override
        {
            s_llmState = nullptr;
            const auto stamp{ std::chrono::steady_clock::now().time_since_epoch().count() };
            m_tempDir = std::filesystem::temp_directory_path() /
                        ("spectre_agent_mgr_test_" + std::to_string(stamp));
            std::error_code ec{};
            std::filesystem::remove_all(m_tempDir, ec);
            std::filesystem::create_directories(m_tempDir, ec);
        }

        void TearDown() override
        {
            s_llmState = nullptr;
            if (!m_tempDir.empty())
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_tempDir, ec);
            }
        }

        static void* mockLlmCreate(const LlmEngineConfig&, std::string&) noexcept
        {
            return s_llmState;
        }

        static void mockLlmDestroy(void*) noexcept {}

        static LlmGenerateResult mockLlmGenerate(
            void* handle,
            const LlmGenerateRequest& req,
            const LlmTokenCallback& onToken,
            const std::atomic<bool>* cancelFlag)
        {
            LlmGenerateResult res{};
            auto* st{ static_cast<MockLlmState*>(handle) };
            if (!st) return res;

            ++st->m_generateCalls;
            st->m_lastRequest = req;

            for (const std::string& tok : st->m_tokens)
            {
                if (cancelFlag && cancelFlag->load(std::memory_order_acquire))
                {
                    res.m_cancelled = true;
                    return res;
                }
                res.m_text += tok;
                ++res.m_completionTokens;
                if (onToken && !onToken(tok))
                {
                    res.m_cancelled = true;
                    return res;
                }
            }
            res.m_success = true;
            return res;
        }

        [[nodiscard]] static LlmClient makeReadyMockClient(MockLlmState& state)
        {
            s_llmState = &state;
            LlmClient client{ LlmEngineOps{
                &AgentManagerTest::mockLlmCreate,
                &AgentManagerTest::mockLlmDestroy,
                &AgentManagerTest::mockLlmGenerate,
                nullptr
            } };
            LlmEngineConfig cfg{};
            cfg.m_modelPath = "/mock/model.gguf";
            EXPECT_TRUE(client.initialize(cfg));
            return client;
        }

        [[nodiscard]] static JjCommandRunner makeMockJjRunner(MockJjState& jj)
        {
            return [&jj](const std::filesystem::path&, const std::vector<std::string>& args) -> JjCommandOutput
            {
                jj.m_calls.push_back(args);
                if (args.size() >= 2ULL && args[0] == "--ignore-working-copy" && args[1] == "root")
                {
                    return jj.m_isRepo ? JjCommandOutput{ 0, "/repo\n" } : JjCommandOutput{ 1, "" };
                }
                if (args.size() >= 2ULL && args[0] == "workspace" && args[1] == "add")
                {
                    if (jj.m_createWsOk && !args.empty())
                    {
                        std::error_code ec{};
                        std::filesystem::create_directories(std::filesystem::path{ args.back() }, ec);
                    }
                    return JjCommandOutput{ jj.m_createWsOk ? 0 : 1, "" };
                }
                if (args.size() >= 2ULL && args[0] == "workspace" && args[1] == "forget")
                {
                    return JjCommandOutput{ jj.m_forgetWsOk ? 0 : 1, "" };
                }
                if (!args.empty() && args[0] == "diff")
                {
                    return JjCommandOutput{ 0, jj.m_diffText };
                }
                if (!args.empty() && args[0] == "squash")
                {
                    return JjCommandOutput{ jj.m_squashOk ? 0 : 1, "" };
                }
                return JjCommandOutput{ 1, "" };
            };
        }

        [[nodiscard]] static AiConfig makeScopedConfig()
        {
            AiConfig cfg{ makeDefaultAiConfig() };
            AgentRole scoped{};
            scoped.m_name = "scoped_dev";
            scoped.m_systemPrompt = "Only modify foo/ production code.";
            scoped.m_writeDirs = { "foo" };
            scoped.m_readDirs = { "foo/tests", "docs" };
            scoped.m_denyDirs = { "foo/secrets" };
            scoped.m_allowedCommands = { "build", "test" };
            cfg.m_roles["scoped_dev"] = std::move(scoped);
            return cfg;
        }
    };

    // =========================================================================
    // 1. Free Helpers
    // =========================================================================

    TEST_F(AgentManagerTest, RunAgentShellCommand_EmptyValidCustomDirAndFailure)
    {
        const AgentCommandOutput emptyOut{ runAgentShellCommand(m_tempDir, "") };
        EXPECT_EQ(emptyOut.m_exitCode, -1);
        EXPECT_TRUE(emptyOut.m_output.empty());

        const AgentCommandOutput okOut{ runAgentShellCommand(m_tempDir, "echo AGENT_CMD_OK") };
        EXPECT_EQ(okOut.m_exitCode, 0);
        EXPECT_NE(okOut.m_output.find("AGENT_CMD_OK"), std::string::npos);

        const AgentCommandOutput dotOut{ runAgentShellCommand(".", "echo DOT_OK") };
        EXPECT_EQ(dotOut.m_exitCode, 0);
        EXPECT_NE(dotOut.m_output.find("DOT_OK"), std::string::npos);

        const AgentCommandOutput failOut{ runAgentShellCommand(m_tempDir, "exit 7") };
        EXPECT_NE(failOut.m_exitCode, 0);
    }

    TEST_F(AgentManagerTest, ComposeAgentSystemPrompt_AllCombinationsAndTrimming)
    {
        EXPECT_EQ(composeAgentSystemPrompt("", "", ""), "");
        EXPECT_EQ(composeAgentSystemPrompt("  \t\n ", "", "  "), "");
        EXPECT_EQ(composeAgentSystemPrompt("Base", "", ""), "Base");
        EXPECT_EQ(composeAgentSystemPrompt("", "Role", ""), "Role");
        EXPECT_EQ(composeAgentSystemPrompt("", "", "Override"), "Override");
        EXPECT_EQ(
            composeAgentSystemPrompt("  Base  ", "\nRole\n", "  Override  "),
            "Base\n\nRole\n\nOverride");
    }

    TEST_F(AgentManagerTest, SanitizeJjWorkspaceName_MinMaxEmptyAndSpecialChars)
    {
        EXPECT_EQ(sanitizeJjWorkspaceName("", 0U), "agent-0");
        EXPECT_EQ(sanitizeJjWorkspaceName("!!!///   ---", 3U), "agent-3");
        EXPECT_EQ(sanitizeJjWorkspaceName("feat/ai auth\\v2", 12U), "agent-12-feat-ai-auth-v2");
        EXPECT_EQ(sanitizeJjWorkspaceName("--clean_name--", 5U), "agent-5-clean_name");
        EXPECT_EQ(
            sanitizeJjWorkspaceName("max", std::numeric_limits<uint32_t>::max()),
            "agent-" + std::to_string(std::numeric_limits<uint32_t>::max()) + "-max");
    }

    TEST_F(AgentManagerTest, EvaluateAgentAnalysisGate_DisabledBaselineNewOptOutAndDeltas)
    {
        GraphRagFileMetrics before{};
        before.m_totalComplexity = 10U;
        before.m_duplicationPercent = 5.0f;
        before.m_violations = {
            GraphRagViolation{ ViolationKind::ShortFunction, "oldFn", 3U, "3 lines" }
        };

        GraphRagFileMetrics after{};
        after.m_totalComplexity = 14U;
        after.m_duplicationPercent = 7.5f;
        after.m_violations = {
            GraphRagViolation{ ViolationKind::ShortFunction, "oldFn", 3U, "3 lines" }, // pre-existing
            GraphRagViolation{ ViolationKind::DirectedDiamond, "newFn", 20U, "Diamond A->B->C" } // new
        };

        // 1. Context disabled -> skipped & passed
        {
            AiContextConfig disabledCfg{};
            disabledCfg.m_enabled = false;
            const AnalysisGateResult res{ evaluateAgentAnalysisGate(&before, after, disabledCfg) };
            EXPECT_TRUE(res.m_passed);
            EXPECT_NE(res.m_summary.find("skipped"), std::string::npos);
        }

        // 2. Default config -> fails on new DirectedDiamond, ignores pre-existing ShortFunction
        {
            const AiContextConfig cfg{};
            const AnalysisGateResult res{ evaluateAgentAnalysisGate(&before, after, cfg) };
            EXPECT_FALSE(res.m_passed);
            ASSERT_EQ(res.m_newViolations.size(), 1ULL);
            EXPECT_EQ(res.m_newViolations[0].m_kind, ViolationKind::DirectedDiamond);
            EXPECT_EQ(res.m_complexityDelta, 4);
            EXPECT_FLOAT_EQ(res.m_duplicationDelta, 2.5f);
            EXPECT_NE(res.m_summary.find("FAIL"), std::string::npos);
            EXPECT_NE(res.m_summary.find("complexity_delta=+4"), std::string::npos);
            EXPECT_NE(res.m_summary.find("dup_delta=+2.5%"), std::string::npos);
            EXPECT_NE(res.m_summary.find("[directed_diamond] L20 newFn: Diamond A->B->C"), std::string::npos);
        }

        // 3. Opting out DirectedDiamond + complexity/dup metrics -> passes with clean summary
        {
            AiContextConfig optOutCfg{};
            optOutCfg.m_violationDirectedDiamond = false;
            optOutCfg.m_includeCodeComplexity = false;
            optOutCfg.m_includeDuplicateCode = false;
            const AnalysisGateResult res{ evaluateAgentAnalysisGate(&before, after, optOutCfg) };
            EXPECT_TRUE(res.m_passed);
            EXPECT_TRUE(res.m_newViolations.empty());
            EXPECT_NE(res.m_summary.find("PASS"), std::string::npos);
            EXPECT_EQ(res.m_summary.find("complexity_delta"), std::string::npos);
            EXPECT_EQ(res.m_summary.find("dup_delta"), std::string::npos);
        }

        // 4. Null beforeMetrics (brand new file) -> all enabled violations are new
        {
            const AiContextConfig cfg{};
            const AnalysisGateResult res{ evaluateAgentAnalysisGate(nullptr, after, cfg) };
            EXPECT_FALSE(res.m_passed);
            EXPECT_EQ(res.m_newViolations.size(), 2ULL);
            EXPECT_EQ(res.m_complexityDelta, 14);
            EXPECT_FLOAT_EQ(res.m_duplicationDelta, 7.5f);
        }
    }

    TEST_F(AgentManagerTest, FormatAgentReviewSummary_MinimalAndFullBranches)
    {
        AgentSession session{};
        session.m_agent.m_id = 1U;
        session.m_agent.m_name = "worker";

        const std::string minimal{ formatAgentReviewSummary(session, "") };
        EXPECT_NE(minimal.find("Role: (custom)"), std::string::npos);
        EXPECT_NE(minimal.find("(no diff)"), std::string::npos);
        EXPECT_EQ(minimal.find("JJ Workspace:"), std::string::npos);

        session.m_role.m_name = "scoped_dev";
        session.m_agent.m_jjWorkspaceName = "agent-1-worker";
        session.m_agent.m_modifiedFiles = { "foo/a.cpp" };
        session.m_hasAnalysisGate = true;
        session.m_lastAnalysisGate.m_summary = "PASS | new_violations=0";
        session.m_agent.m_pendingConfirmations.push_back(AgentPendingAction{
            AgentPendingActionKind::RunCommand, "", "test", "bazel test //...", "", "Run command [test]"
        });

        const std::string full{ formatAgentReviewSummary(session, "+int y = 2;") };
        EXPECT_NE(full.find("Role: scoped_dev"), std::string::npos);
        EXPECT_NE(full.find("JJ Workspace: agent-1-worker"), std::string::npos);
        EXPECT_NE(full.find("- foo/a.cpp"), std::string::npos);
        EXPECT_NE(full.find("[STATIC ANALYSIS GATE]"), std::string::npos);
        EXPECT_NE(full.find("[PENDING CONFIRMATION]"), std::string::npos);
        EXPECT_NE(full.find("+int y = 2;"), std::string::npos);
    }

    // =========================================================================
    // 2. Ask & FIM Code Completion
    // =========================================================================

    TEST_F(AgentManagerTest, AskAndCompleteCode_NullClientValidAndWithContext)
    {
        // Null llm client returns clean error
        {
            AgentManager mgr{ "", makeDefaultAiConfig(), nullptr, nullptr, {} };
            EXPECT_EQ(mgr.workspaceRoot(), std::filesystem::path{ "." });

            const GraphRagPacket emptyPkt{};
            EXPECT_FALSE(mgr.ask("explain", emptyPkt).m_success);
            EXPECT_FALSE(mgr.completeCode("int x = ", ";", emptyPkt).m_success);
        }

        // Ready mock client: ask without context, ask with context + streaming, and completeCode
        MockLlmState llmState{};
        LlmClient client{ makeReadyMockClient(llmState) };
        AgentManager mgr{ m_tempDir, makeDefaultAiConfig(), &client, nullptr };

        GraphRagPacket emptyPkt{};
        const LlmGenerateResult r1{ mgr.ask("hello", emptyPkt) };
        EXPECT_TRUE(r1.m_success);
        EXPECT_EQ(r1.m_text, "resp_ok");
        EXPECT_EQ(llmState.m_lastRequest.m_userPrompt, "hello");

        GraphRagPacket ctxPkt{};
        ctxPkt.m_promptBlock = "[SPECTRE CONTEXT scope=function]";
        std::string streamed{};
        const LlmGenerateResult r2{
            mgr.ask("refactor", ctxPkt, [&](const std::string_view tok) -> bool {
                streamed.append(tok);
                return true;
            })
        };
        EXPECT_TRUE(r2.m_success);
        EXPECT_EQ(streamed, "resp_ok");
        EXPECT_NE(llmState.m_lastRequest.m_userPrompt.find("[SPECTRE CONTEXT scope=function]"), std::string::npos);
        EXPECT_NE(llmState.m_lastRequest.m_userPrompt.find("[USER PROMPT]\nrefactor"), std::string::npos);

        const LlmGenerateResult fim{ mgr.completeCode("return ", ";", ctxPkt, 64U) };
        EXPECT_TRUE(fim.m_success);
        EXPECT_EQ(llmState.m_lastRequest.m_maxTokens, 64U);
        EXPECT_NE(llmState.m_lastRequest.m_userPrompt.find("<|fim_prefix|>"), std::string::npos);
    }

    // =========================================================================
    // 3. Spawning, Role ACLs (foo/ Write + foo/tests/ Read-Only) & Commands
    // =========================================================================

    TEST_F(AgentManagerTest, SpawnAgent_UnknownRoleJjWorkspaceCreationAndSelection)
    {
        MockJjState jjState{};
        JjClient jjClient{ m_tempDir, makeMockJjRunner(jjState) };
        AgentManager mgr{ m_tempDir, makeScopedConfig(), nullptr, &jjClient };

        // Unknown role fails with error
        std::string err{};
        EXPECT_EQ(mgr.spawnAgent(AgentSpawnRequest{ "a1", "does_not_exist", "", true }, &err), nullptr);
        EXPECT_NE(err.find("Unknown agent role"), std::string::npos);
        EXPECT_EQ(mgr.activeAgent(), nullptr);
        EXPECT_FALSE(mgr.setActiveAgent(999U));

        // Failed jj workspace creation fails spawn cleanly
        jjState.m_createWsOk = false;
        err.clear();
        EXPECT_EQ(mgr.spawnAgent(AgentSpawnRequest{ "a1", "scoped_dev", "", true }, &err), nullptr);
        EXPECT_NE(err.find("Failed to create jj workspace"), std::string::npos);

        // Successful spawn with jj workspace + per-agent system prompt override
        jjState.m_createWsOk = true;
        AgentSession* s1{ mgr.spawnAgent(AgentSpawnRequest{ "dev", "scoped_dev", "Extra rule.", true }, &err) };
        ASSERT_NE(s1, nullptr);
        EXPECT_EQ(s1->m_agent.m_id, 2U);
        EXPECT_EQ(s1->m_agent.m_jjWorkspaceName, "agent-2-dev");
        EXPECT_NE(s1->m_agent.m_systemPrompt.find("Only modify foo/ production code."), std::string::npos);
        EXPECT_NE(s1->m_agent.m_systemPrompt.find("Extra rule."), std::string::npos);
        EXPECT_EQ(mgr.activeAgent(), s1);

        // Spawn without jj workspace and with empty name -> auto-named agent-N
        AgentSession* s2{ mgr.spawnAgent(AgentSpawnRequest{ "", "", "", false }) };
        ASSERT_NE(s2, nullptr);
        EXPECT_EQ(s2->m_agent.m_name, "agent-3");
        EXPECT_TRUE(s2->m_agent.m_jjWorkspaceName.empty());
        EXPECT_EQ(mgr.sessions().size(), 2ULL);
        EXPECT_TRUE(mgr.setActiveAgent(s1->m_agent.m_id));
        EXPECT_EQ(mgr.activeAgent(), s1);
        EXPECT_EQ(std::as_const(mgr).findAgent(999U), nullptr);
    }

    TEST_F(AgentManagerTest, RolePermissionsAndConfirmationWorkflow_WriteReadDenyAndCommands)
    {
        std::vector<std::string> executedCommands{};
        int32_t nextExitCode{ 0 };
        AgentCommandRunner mockCmd = [&](const std::filesystem::path&, const std::string_view cmd) -> AgentCommandOutput
        {
            executedCommands.emplace_back(cmd);
            return AgentCommandOutput{ nextExitCode, nextExitCode == 0 ? "BUILD OK" : "BUILD FAIL" };
        };

        AgentManager mgr{ m_tempDir, makeScopedConfig(), nullptr, nullptr, mockCmd };
        AgentSession* s{ mgr.spawnAgent(AgentSpawnRequest{ "dev", "scoped_dev", "", false }) };
        ASSERT_NE(s, nullptr);
        const uint32_t id{ s->m_agent.m_id };

        // Invalid agent IDs -> false
        EXPECT_FALSE(mgr.canAgentRead(999U, "foo/a.cpp"));
        EXPECT_FALSE(mgr.canAgentWrite(999U, "foo/a.cpp"));

        // Longest-prefix ACL verification: write foo/, read-only foo/tests/, deny foo/secrets/ & bar/
        EXPECT_TRUE(mgr.canAgentRead(id, "foo/core.cpp"));
        EXPECT_TRUE(mgr.canAgentWrite(id, "foo/core.cpp"));
        EXPECT_TRUE(mgr.canAgentRead(id, "foo/tests/test_core.cpp"));
        EXPECT_FALSE(mgr.canAgentWrite(id, "foo/tests/test_core.cpp"));
        EXPECT_FALSE(mgr.canAgentRead(id, "foo/secrets/key.pem"));
        EXPECT_FALSE(mgr.canAgentWrite(id, "foo/secrets/key.pem"));
        EXPECT_FALSE(mgr.canAgentRead(id, "bar/other.cpp"));
        EXPECT_FALSE(mgr.canAgentWrite(id, "bar/other.cpp"));

        // requestFileWrite rejects unknown agent, invalid/traversal path, and read-only foo/tests/
        std::string err{};
        EXPECT_FALSE(mgr.requestFileWrite(999U, "foo/a.cpp", "x", &err));
        EXPECT_FALSE(mgr.requestFileWrite(id, "../escape.cpp", "x", &err));
        EXPECT_FALSE(mgr.requestFileWrite(id, "", "x", &err));
        EXPECT_FALSE(mgr.requestFileWrite(id, "foo/tests/test_a.cpp", "x", &err));
        EXPECT_NE(err.find("Write permission denied"), std::string::npos);

        // requestCommandExecution rejects unknown agent, disallowed command ("deps"), and empty key
        EXPECT_FALSE(mgr.requestCommandExecution(999U, "build", &err));
        EXPECT_FALSE(mgr.requestCommandExecution(id, "deps", &err));
        EXPECT_FALSE(mgr.requestCommandExecution(id, "", &err));

        // Queue 2 file writes + 2 commands (1 to deny, 1 to confirm)
        ASSERT_TRUE(mgr.requestFileWrite(id, "foo/core.cpp", "int main() { return 0; }\n"));
        ASSERT_TRUE(mgr.requestFileWrite(id, "foo/core.cpp", "int main() { return 1; }\n")); // tests dedup of m_modifiedFiles
        ASSERT_TRUE(mgr.requestCommandExecution(id, "build"));
        ASSERT_TRUE(mgr.requestCommandExecution(id, "test"));
        EXPECT_EQ(s->m_agent.m_state, AgentState::WaitingConfirmation);

        // Confirm first write -> file written on disk, still WaitingConfirmation
        std::string resMsg{};
        EXPECT_TRUE(mgr.confirmNextAction(id, &resMsg));
        EXPECT_EQ(s->m_agent.m_state, AgentState::WaitingConfirmation);
        EXPECT_TRUE(std::filesystem::is_regular_file(m_tempDir / "foo" / "core.cpp"));

        // Confirm second write to same file -> m_modifiedFiles stays deduplicated (size 1)
        EXPECT_TRUE(mgr.confirmNextAction(id, &resMsg));
        EXPECT_EQ(s->m_agent.m_modifiedFiles.size(), 1ULL);

        // Deny "build" command -> skipped, still WaitingConfirmation for "test"
        EXPECT_TRUE(mgr.denyNextAction(id));
        EXPECT_TRUE(executedCommands.empty());
        EXPECT_EQ(s->m_agent.m_state, AgentState::WaitingConfirmation);

        // Confirm "test" command with non-zero exit -> state transitions to Failed
        nextExitCode = 1;
        EXPECT_FALSE(mgr.confirmNextAction(id, &resMsg));
        EXPECT_EQ(resMsg, "BUILD FAIL");
        EXPECT_EQ(s->m_agent.m_state, AgentState::Failed);
        ASSERT_EQ(executedCommands.size(), 1ULL);
        EXPECT_EQ(executedCommands[0], "bazel test //...");

        // Empty confirmation queue returns false for confirm/deny
        EXPECT_FALSE(mgr.confirmNextAction(id));
        EXPECT_FALSE(mgr.denyNextAction(id));

        // Write failure branch: target path under an existing regular file
        ASSERT_TRUE(mgr.requestFileWrite(id, "foo/core.cpp/child.cpp", "blocked"));
        EXPECT_FALSE(mgr.confirmNextAction(id, &resMsg));
        EXPECT_EQ(s->m_agent.m_state, AgentState::Failed);
    }

    // =========================================================================
    // 4. Analysis Gate, Review Report, Merge & Termination
    // =========================================================================

    TEST_F(AgentManagerTest, AnalysisGateMergeReviewAndTerminateBranches)
    {
        MockJjState jjState{};
        JjClient jjClient{ m_tempDir, makeMockJjRunner(jjState) };
        AgentManager mgr{ m_tempDir, makeScopedConfig(), nullptr, &jjClient };

        AgentSession* s{ mgr.spawnAgent(AgentSpawnRequest{ "worker", "scoped_dev", "", true }) };
        ASSERT_NE(s, nullptr);
        const uint32_t id{ s->m_agent.m_id };
        const std::filesystem::path wsDir{ s->m_agent.m_workspacePath };
        EXPECT_TRUE(std::filesystem::is_directory(wsDir));

        // Record failing analysis gate -> blocks mergeAgentChanges
        GraphRagFileMetrics before{};
        GraphRagFileMetrics afterFail{};
        afterFail.m_violations = {
            GraphRagViolation{ ViolationKind::DuplicateCall, "foo", 10U, "Dup call" }
        };
        const AnalysisGateResult failGate{ mgr.recordAnalysisGate(id, &before, afterFail) };
        EXPECT_FALSE(failGate.m_passed);

        std::string err{};
        EXPECT_FALSE(mgr.mergeAgentChanges(999U, &err));
        EXPECT_FALSE(mgr.mergeAgentChanges(id, &err));
        EXPECT_NE(err.find("Static analysis gate failed"), std::string::npos);

        // Review report includes diff and analysis gate summary
        EXPECT_TRUE(mgr.buildReviewReport(999U).empty());
        const std::string report{ mgr.buildReviewReport(id) };
        EXPECT_NE(report.find("FAIL"), std::string::npos);
        EXPECT_NE(report.find("diff --git a/foo/a.cpp"), std::string::npos);

        // Passing analysis gate + jj squash failure -> returns false
        GraphRagFileMetrics afterPass{};
        EXPECT_TRUE(mgr.recordAnalysisGate(id, &before, afterPass).m_passed);
        jjState.m_squashOk = false;
        EXPECT_FALSE(mgr.mergeAgentChanges(id, &err));
        EXPECT_NE(err.find("jj squash failed"), std::string::npos);

        // Passing analysis gate + jj squash success -> Completed
        jjState.m_squashOk = true;
        EXPECT_TRUE(mgr.mergeAgentChanges(id, &err));
        EXPECT_EQ(s->m_agent.m_state, AgentState::Completed);

        // Terminate with discardWorkspace=false retains jj workspace name, then discardWorkspace=true cleans up
        EXPECT_FALSE(mgr.terminateAgent(999U));
        EXPECT_TRUE(mgr.terminateAgent(id, false));
        EXPECT_EQ(s->m_agent.m_state, AgentState::Terminated);
        EXPECT_TRUE(s->m_cancelFlag.load());
        EXPECT_FALSE(s->m_agent.m_jjWorkspaceName.empty());

        // Requests on a terminated agent are rejected
        EXPECT_FALSE(mgr.requestFileWrite(id, "foo/x.cpp", "x", &err));
        EXPECT_FALSE(mgr.requestCommandExecution(id, "build", &err));

        // Terminate with discardWorkspace=true forgets jj workspace and deletes directory
        EXPECT_TRUE(mgr.terminateAgent(id, true));
        EXPECT_TRUE(s->m_agent.m_jjWorkspaceName.empty());
        EXPECT_FALSE(std::filesystem::exists(wsDir));
    }
}