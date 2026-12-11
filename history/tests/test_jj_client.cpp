#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "history/jj_client.h"

namespace rogue
{
    namespace
    {
        struct RecordedInvocation
        {
            std::filesystem::path m_workingDir{};
            std::vector<std::string> m_args{};
        };

        struct MockRunnerState
        {
            std::deque<JjCommandOutput> m_responses{};
            std::vector<RecordedInvocation> m_calls{};
            JjCommandOutput m_defaultResponse{ 0, "" };

            void reset()
            {
                m_responses.clear();
                m_calls.clear();
                m_defaultResponse = JjCommandOutput{ 0, "" };
            }

            void enqueue(const int32_t exitCode, std::string stdoutText)
            {
                m_responses.push_back(JjCommandOutput{ exitCode, std::move(stdoutText) });
            }
        };

        MockRunnerState g_mock{};

        JjCommandOutput mockJjRunner(const std::filesystem::path& workingDir, const std::span<const std::string> args)
        {
            g_mock.m_calls.push_back(RecordedInvocation{ workingDir, std::vector<std::string>(args.begin(), args.end()) });

            if(!g_mock.m_responses.empty())
            {
                JjCommandOutput out{ std::move(g_mock.m_responses.front()) };
                g_mock.m_responses.pop_front();
                return out;
            }

            return g_mock.m_defaultResponse;
        }

        class JjClientTest : public ::testing::Test
        {
        protected:
            void SetUp() override
            {
                g_mock.reset();
            }
        };
    }

    // =========================================================================
    // 1. Pure Free Functions: trimJjAscii, resolveJjUndoRestoreOpId, runJjProcess
    // =========================================================================

    TEST_F(JjClientTest, TrimJjAscii)
    {
        EXPECT_EQ(trimJjAscii(""), "");
        EXPECT_EQ(trimJjAscii(" \t\r\n "), "");
        EXPECT_EQ(trimJjAscii("abc"), "abc");
        EXPECT_EQ(trimJjAscii(" \t\r\nabc \n\r\t "), "abc");

        EXPECT_EQ(trimJjAscii(" hello world "), "hello world");
        EXPECT_EQ(trimJjAscii("x"), "x");
    }

    TEST_F(JjClientTest, ResolveJjUndoRestoreOpId)
    {
        // Min / invalid / empty
        EXPECT_EQ(resolveJjUndoRestoreOpId(""), "");
        EXPECT_EQ(resolveJjUndoRestoreOpId(" \n\r\n\t "), "");
        EXPECT_EQ(resolveJjUndoRestoreOpId("no_tab_delimiter\n"), "");

        // Single op or only snapshot ops -> no restorable target
        EXPECT_EQ(resolveJjUndoRestoreOpId("aaa111\tnew empty commit\n"), "");
        EXPECT_EQ(resolveJjUndoRestoreOpId("op_2\tnew empty commit\nop_1\tsnapshot working copy\n"), "");

        // Skips leading & trailing "snapshot working copy" ops to find prior real op
        const std::string snapshotSkipLog{
            "op_4\tsnapshot working copy\n"
            "op_3\tnew empty commit\n"
            "op_2\tsnapshot working copy\n"
            "op_1\tinit repo\n"
        };
        EXPECT_EQ(resolveJjUndoRestoreOpId(snapshotSkipLog), "op_1");

        // Follows "restore to operation <id>" chain to step further back
        const std::string restoreChainLog{
            "op_4\trestore to operation op_2\n"
            "op_3\tbad edit\n"
            "op_2\tprevious edit\n"
            "op_1\tinit repo\n"
        };
        EXPECT_EQ(resolveJjUndoRestoreOpId(restoreChainLog), "op_1");

        // Multi-line with leading/trailing whitespace & CRLF
        const std::string paddedLog{
            "\n  op_3\tdescribe commit  \r\n"
            "  op_2\tnew commit\r\n"
            "  op_1\tinit repo\r\n"
        };
        EXPECT_EQ(resolveJjUndoRestoreOpId(paddedLog), "op_2");
    }

    TEST_F(JjClientTest, RunJjProcessInvalidInputs)
    {
        // Empty args or nonexistent working directory must not crash
        const std::vector<std::string> emptyArgs{};
        const JjCommandOutput emptyRes{ runJjProcess("/nonexistent_rogue_jj_dir_xyz", emptyArgs) };
        EXPECT_NE(emptyRes.m_exitCode, 0);
    }

    // =========================================================================
    // 2. Construction & Working Directory
    // =========================================================================

    TEST_F(JjClientTest, ConstructorAndWorkingDirectory)
    {
        JjClient defaultClient{};
        EXPECT_EQ(defaultClient.workingDirectory(), std::filesystem::path{ "." });

        JjClient customClient{ "/tmp/repo", &mockJjRunner };
        EXPECT_EQ(customClient.workingDirectory(), std::filesystem::path{ "/tmp/repo" });

        customClient.setWorkingDirectory("/var/workspace");
        EXPECT_EQ(customClient.workingDirectory(), std::filesystem::path{ "/var/workspace" });

        customClient.setWorkingDirectory("");
        EXPECT_EQ(customClient.workingDirectory(), std::filesystem::path{ "" });
    }

    // =========================================================================
    // 3. Repository & Commit Queries
    // =========================================================================

    TEST_F(JjClientTest, IsRepository)
    {
        JjClient client{ "/repo", &mockJjRunner };

        g_mock.enqueue(0, "/repo\n");
        EXPECT_TRUE(client.isRepository());
        ASSERT_EQ(g_mock.m_calls.size(), 1ULL);
        EXPECT_EQ(g_mock.m_calls[0].m_workingDir, std::filesystem::path{ "/repo" });

        g_mock.enqueue(1, "");
        EXPECT_FALSE(client.isRepository());

        g_mock.enqueue(-1, "error");
        EXPECT_FALSE(client.isRepository());
    }

    TEST_F(JjClientTest, GetBaseAndWorkingCopyCommitIds)
    {
        JjClient client{ "/repo", &mockJjRunner };

        // Valid trimmed output
        g_mock.enqueue(0, " deadbeef1234 \r\n");
        EXPECT_EQ(client.getBaseCommitId(), std::optional<std::string>{ "deadbeef1234" });

        g_mock.enqueue(0, "cafebabe5678\n");
        EXPECT_EQ(client.getWorkingCopyCommitId(), std::optional<std::string>{ "cafebabe5678" });

        // Empty stdout -> nullopt
        g_mock.enqueue(0, " \n");
        EXPECT_EQ(client.getBaseCommitId(), std::nullopt);

        g_mock.enqueue(0, "");
        EXPECT_EQ(client.getWorkingCopyCommitId(), std::nullopt);

        // Non-zero exit code -> nullopt
        g_mock.enqueue(1, "deadbeef1234\n");
        EXPECT_EQ(client.getBaseCommitId(), std::nullopt);

        g_mock.enqueue(127, "cafebabe5678\n");
        EXPECT_EQ(client.getWorkingCopyCommitId(), std::nullopt);
    }

    TEST_F(JjClientTest, ShowFileAtRevision)
    {
        JjClient client{ "/repo", &mockJjRunner };

        // Invalid empty revision or empty path -> short-circuit without invoking runner
        EXPECT_EQ(client.showFileAtRevision("", "src/main.cpp"), std::nullopt);
        EXPECT_EQ(client.showFileAtRevision("@", ""), std::nullopt);
        EXPECT_TRUE(g_mock.m_calls.empty());

        // Valid relative path
        g_mock.enqueue(0, "int main() { return 0; }\n");
        const auto relRes{ client.showFileAtRevision("@-", "src/main.cpp") };
        ASSERT_TRUE(relRes.has_value());
        EXPECT_EQ(*relRes, "int main() { return 0; }\n");

        // Valid absolute path inside workingDir (exercises makeRepoRelativePath)
        g_mock.enqueue(0, "contents");
        const auto absRes{ client.showFileAtRevision("@", "/repo/include/a.h") };
        ASSERT_TRUE(absRes.has_value());
        EXPECT_EQ(*absRes, "contents");

        // Command failure -> nullopt
        g_mock.enqueue(1, "not found");
        EXPECT_EQ(client.showFileAtRevision("@", "missing.cpp"), std::nullopt);
    }

    // =========================================================================
    // 4. Changes, Diffs, Undo & Revision Log
    // =========================================================================

    TEST_F(JjClientTest, CreateNewChangeAndGetDiff)
    {
        JjClient client{ "/repo", &mockJjRunner };

        // createNewChange without message vs with message vs failure
        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.createNewChange(""));
        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.createNewChange("feat: add tests"));

        g_mock.enqueue(1, "failed");
        EXPECT_FALSE(client.createNewChange("fail"));

        // getDiff default "@", custom revision, empty revision, and failure
        g_mock.enqueue(0, "diff --git a/a.cpp b/a.cpp\n+int x;\n");
        const auto diffOk{ client.getDiff() };
        ASSERT_TRUE(diffOk.has_value());
        EXPECT_NE(diffOk->find("+int x;"), std::string::npos);

        g_mock.enqueue(0, "");
        EXPECT_EQ(client.getDiff("@-"), std::optional<std::string>{ "" });

        g_mock.enqueue(1, "err");
        EXPECT_EQ(client.getDiff("@"), std::nullopt);
    }

    TEST_F(JjClientTest, UndoOperation)
    {
        JjClient client{ "/repo", &mockJjRunner };

        // Branch 1: op log fails -> falls back to `jj undo` (fail -> false, ok -> true)
        g_mock.enqueue(1, "");
        g_mock.enqueue(1, "undo failed");
        EXPECT_FALSE(client.undoOperation());
        ASSERT_EQ(g_mock.m_calls.size(), 2ULL);

        EXPECT_EQ(g_mock.m_calls[1].m_args, (std::vector<std::string>{ "undo" }));

        // Branch 2: op log has no restorable op -> falls back to `jj undo`
        g_mock.reset();
        g_mock.enqueue(0, "only_one_op\tinit\n");
        g_mock.enqueue(0, "undone");
        EXPECT_TRUE(client.undoOperation());

        ASSERT_EQ(g_mock.m_calls.size(), 2ULL);
        EXPECT_EQ(g_mock.m_calls[1].m_args, (std::vector<std::string>{ "undo" }));

        // Branch 3: op log resolves target op -> runs `jj op restore <id>` (ok -> true)
        g_mock.reset();
        g_mock.enqueue(0, "op_2\tedit\nop_1\tbase\n");
        g_mock.enqueue(0, "Restored to op_1\n");
        EXPECT_TRUE(client.undoOperation());

        ASSERT_EQ(g_mock.m_calls.size(), 2ULL);
        EXPECT_EQ(g_mock.m_calls[1].m_args, (std::vector<std::string>{ "op", "restore", "op_1" }));

        // Branch 4: op log resolves target op -> `jj op restore <id>` fails -> false
        g_mock.reset();
        g_mock.enqueue(0, "op_2\tedit\nop_1\tbase\n");
        g_mock.enqueue(1, "restore failed");
        EXPECT_FALSE(client.undoOperation());
    }

    TEST_F(JjClientTest, GetRevisionLog)
    {
        JjClient client{ "/repo", &mockJjRunner };

        // Failure exit code -> empty
        g_mock.enqueue(1, "ignored");
        EXPECT_TRUE(client.getRevisionLog(10ULL).empty());

        // Empty stdout -> empty
        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.getRevisionLog(64ULL).empty());

        // Min (0) and max (SIZE_MAX) limits handled safely
        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.getRevisionLog(0ULL).empty());

        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.getRevisionLog(std::numeric_limits<size_t>::max()).empty());

        // Malformed lines do not crash
        g_mock.enqueue(0, "malformed_line_without_delimiters\n\n");
        const auto malformed{ client.getRevisionLog(5ULL) };
        (void)malformed;
    }

    // =========================================================================
    // 5. Isolated AI Agent Workspaces
    // =========================================================================

    TEST_F(JjClientTest, WorkspaceLifecycleAndDiff)
    {
        JjClient client{ "/repo", &mockJjRunner };

        // createWorkspace: invalid empty name or empty destination -> false without runner call
        EXPECT_FALSE(client.createWorkspace("", "/tmp/ws1"));
        EXPECT_FALSE(client.createWorkspace("agent1", ""));
        EXPECT_TRUE(g_mock.m_calls.empty());

        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.createWorkspace("agent1", "/tmp/ws1"));
        g_mock.enqueue(1, "exists");
        EXPECT_FALSE(client.createWorkspace("agent1", "/tmp/ws1"));

        // forgetWorkspace: empty -> false; valid ok / fail
        EXPECT_FALSE(client.forgetWorkspace(""));
        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.forgetWorkspace("agent1"));
        g_mock.enqueue(1, "not found");

        EXPECT_FALSE(client.forgetWorkspace("agent1"));

        // listWorkspaces: failure, empty, multi-line with whitespace
        g_mock.enqueue(1, "default\n");
        EXPECT_TRUE(client.listWorkspaces().empty());

        g_mock.enqueue(0, " \n\n");
        EXPECT_TRUE(client.listWorkspaces().empty());

        g_mock.enqueue(0, "default: abc123\n agent1: def456 \r\n\n");
        const std::vector<std::string> wsList{ client.listWorkspaces() };
        EXPECT_EQ(wsList.size(), 2ULL);

        // getWorkspaceDiff: empty name -> nullopt; valid ok / fail
        EXPECT_EQ(client.getWorkspaceDiff(""), std::nullopt);
        g_mock.enqueue(0, "+added line\n");
        EXPECT_EQ(client.getWorkspaceDiff("agent1"), std::optional<std::string>{ "+added line\n" });
        g_mock.enqueue(1, "err");

        EXPECT_EQ(client.getWorkspaceDiff("agent1"), std::nullopt);

        // squashWorkspaceIntoCurrent: empty name -> false; valid ok / fail
        EXPECT_FALSE(client.squashWorkspaceIntoCurrent(""));
        g_mock.enqueue(0, "");
        EXPECT_TRUE(client.squashWorkspaceIntoCurrent("agent1"));
        g_mock.enqueue(1, "conflict");

        EXPECT_FALSE(client.squashWorkspaceIntoCurrent("agent1"));
    }
}