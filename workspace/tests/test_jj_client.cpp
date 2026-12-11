#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "workspace/jj_client.h"

namespace
{
    struct RecordedCall
    {
        std::filesystem::path m_workingDir{};
        std::vector<std::string> m_args{};
    };

    struct MockJjRunner
    {
        std::vector<RecordedCall> m_calls{};
        std::vector<rogue::JjCommandOutput> m_responses{};
        size_t m_nextIdx{ 0ULL };

        void enqueue(const int32_t exitCode, std::string stdoutText = {})
        {
            m_responses.push_back(rogue::JjCommandOutput{ exitCode, std::move(stdoutText) });
        }

        [[nodiscard]] rogue::JjCommandRunner asCallable()
        {
            return [this](const std::filesystem::path& workingDir, const std::vector<std::string>& args) -> rogue::JjCommandOutput
            {
                m_calls.push_back(RecordedCall{ workingDir, args });
                if (m_nextIdx < m_responses.size())
                {
                    return m_responses[m_nextIdx++];
                }
                return rogue::JjCommandOutput{ -1, {} };
            };
        }
    };

    [[nodiscard]] std::vector<std::string> expectedOpLogArgs()
    {
        return {
            "--ignore-working-copy", "op", "log", "--no-graph", "-n", "64",
            "-T", "id ++ \"\\t\" ++ description ++ \"\\n\""
        };
    }
} // namespace

// -----------------------------------------------------------------------------
// 1. Struct Defaults, Construction, Working Directory & Null-Runner Fallback
// -----------------------------------------------------------------------------

TEST(JjClientTest, StructDefaultsAndWorkingDirectoryLifecycle)
{
    const rogue::JjCommandOutput defaultOut{};
    EXPECT_EQ(defaultOut.m_exitCode, -1);
    EXPECT_TRUE(defaultOut.m_stdout.empty());

    const rogue::JjLogEntry defaultEntry{};
    EXPECT_TRUE(defaultEntry.m_changeId.empty());
    EXPECT_TRUE(defaultEntry.m_commitId.empty());
    EXPECT_TRUE(defaultEntry.m_description.empty());
    EXPECT_FALSE(defaultEntry.m_isWorkingCopy);

    // Default constructor uses "."
    const rogue::JjClient defaultClient{};
    EXPECT_EQ(defaultClient.workingDirectory(), std::filesystem::path{ "." });

    // Custom working directory + setWorkingDirectory updates subsequent calls
    MockJjRunner mock{};
    mock.enqueue(0, "/repo/a\n");
    mock.enqueue(0, "/repo/b\n");

    rogue::JjClient client{ "/repo/a", mock.asCallable() };
    EXPECT_EQ(client.workingDirectory(), std::filesystem::path{ "/repo/a" });
    EXPECT_TRUE(client.isRepository());

    client.setWorkingDirectory("/repo/b");
    EXPECT_EQ(client.workingDirectory(), std::filesystem::path{ "/repo/b" });
    EXPECT_TRUE(client.isRepository());

    // Empty working directory is accepted without throwing
    client.setWorkingDirectory("");
    EXPECT_TRUE(client.workingDirectory().empty());

    ASSERT_EQ(mock.m_calls.size(), 2ULL);
    EXPECT_EQ(mock.m_calls[0].m_workingDir, std::filesystem::path{ "/repo/a" });
    EXPECT_EQ(mock.m_calls[1].m_workingDir, std::filesystem::path{ "/repo/b" });
}

TEST(JjClientTest, NullRunnerFallsBackToRunJjProcessAndHandlesInvalidArgsSafely)
{
    const std::filesystem::path missingDir{
        std::filesystem::temp_directory_path() / "spectre_nonexistent_jj_dir_9f8a7b"
    };

    // Passing empty/null JjCommandRunner must fall back to runJjProcess (not throw std::bad_function_call)
    const rogue::JjClient client{ missingDir, rogue::JjCommandRunner{} };
    EXPECT_FALSE(client.isRepository());

    // Direct runJjProcess checks: empty workingDir, non-empty workingDir, and shell-quoted args
    const rogue::JjCommandOutput emptyDirOut{
        rogue::runJjProcess("", { "--definitely-invalid-flag-xyz", "arg with 'single' and \"double\" quotes" })
    };
    EXPECT_NE(emptyDirOut.m_exitCode, 0);

    const rogue::JjCommandOutput missingDirOut{
        rogue::runJjProcess(missingDir, { "root" })
    };
    EXPECT_NE(missingDirOut.m_exitCode, 0);
}

// -----------------------------------------------------------------------------
// 2. isRepository
// -----------------------------------------------------------------------------

TEST(JjClientTest, IsRepositoryCoversValidWhitespaceEmptyAndFailureBranches)
{
    MockJjRunner mock{};
    mock.enqueue(0, "  \t/home/dev/spectre\r\n "); // valid with surrounding whitespace
    mock.enqueue(0, "");                           // exit 0 but empty stdout
    mock.enqueue(0, "   \t\r\n  ");                // exit 0 but whitespace-only stdout
    mock.enqueue(1, "/home/dev/spectre\n");        // non-zero exit code with stdout
    mock.enqueue(-1, "");                          // negative exit code

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    EXPECT_TRUE(client.isRepository());
    EXPECT_FALSE(client.isRepository());
    EXPECT_FALSE(client.isRepository());
    EXPECT_FALSE(client.isRepository());
    EXPECT_FALSE(client.isRepository());

    const std::vector<std::string> expectedArgs{ "--ignore-working-copy", "root" };
    ASSERT_EQ(mock.m_calls.size(), 5ULL);
    for (const RecordedCall& call : mock.m_calls)
    {
        EXPECT_EQ(call.m_workingDir, std::filesystem::path{ "/repo" });
        EXPECT_EQ(call.m_args, expectedArgs);
    }
}

// -----------------------------------------------------------------------------
// 3. getWorkingCopyCommitId
// -----------------------------------------------------------------------------

TEST(JjClientTest, GetWorkingCopyCommitIdCoversValidTrimmedEmptyAndError)
{
    MockJjRunner mock{};
    mock.enqueue(0, " \t0123456789abcdef\r\n"); // valid with whitespace
    mock.enqueue(0, "");                        // empty stdout
    mock.enqueue(0, "   \r\n\t ");              // whitespace-only
    mock.enqueue(1, "0123456789abcdef\n");      // non-zero exit

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    EXPECT_EQ(client.getWorkingCopyCommitId(), std::optional<std::string>{ "0123456789abcdef" });
    EXPECT_FALSE(client.getWorkingCopyCommitId().has_value());
    EXPECT_FALSE(client.getWorkingCopyCommitId().has_value());
    EXPECT_FALSE(client.getWorkingCopyCommitId().has_value());

    const std::vector<std::string> expectedArgs{
        "--ignore-working-copy", "log", "--no-graph", "-r", "@", "-T", "commit_id"
    };
    ASSERT_EQ(mock.m_calls.size(), 4ULL);
    for (const RecordedCall& call : mock.m_calls)
    {
        EXPECT_EQ(call.m_args, expectedArgs);
    }
}

// -----------------------------------------------------------------------------
// 4. getBaseCommitId
// -----------------------------------------------------------------------------

TEST(JjClientTest, GetBaseCommitIdCoversSingleParentMultiParentAndFallbackBranches)
{
    // Branch 1: @- returns single parent commit ID -> no fallback to @
    {
        MockJjRunner mock{};
        mock.enqueue(0, "  parent_commit_111\r\n");
        const rogue::JjClient client{ "/repo", mock.asCallable() };

        EXPECT_EQ(client.getBaseCommitId(), std::optional<std::string>{ "parent_commit_111" });
        ASSERT_EQ(mock.m_calls.size(), 1ULL);
        EXPECT_EQ(
            mock.m_calls[0].m_args,
            (std::vector<std::string>{
                "--ignore-working-copy", "log", "--no-graph", "-r", "@-", "-T", "commit_id ++ \"\\n\""
            }));
    }

    // Branch 2: @- returns multiple parents (merge commit) -> picks first line only
    {
        MockJjRunner mock{};
        mock.enqueue(0, "\nfirst_parent_aaa\nsecond_parent_bbb\n");
        const rogue::JjClient client{ "/repo", mock.asCallable() };

        EXPECT_EQ(client.getBaseCommitId(), std::optional<std::string>{ "first_parent_aaa" });
        ASSERT_EQ(mock.m_calls.size(), 1ULL);
    }

    // Branch 3: @- succeeds with empty/whitespace output (root commit) -> falls back to @
    {
        MockJjRunner mock{};
        mock.enqueue(0, "   \n\t ");
        mock.enqueue(0, "wc_commit_222\n");
        const rogue::JjClient client{ "/repo", mock.asCallable() };

        EXPECT_EQ(client.getBaseCommitId(), std::optional<std::string>{ "wc_commit_222" });
        ASSERT_EQ(mock.m_calls.size(), 2ULL);
        EXPECT_EQ(mock.m_calls[1].m_args[4], "@");
    }

    // Branch 4: @- fails with non-zero exit -> falls back to @
    {
        MockJjRunner mock{};
        mock.enqueue(1, "error");
        mock.enqueue(0, "wc_commit_333");
        const rogue::JjClient client{ "/repo", mock.asCallable() };

        EXPECT_EQ(client.getBaseCommitId(), std::optional<std::string>{ "wc_commit_333" });
        ASSERT_EQ(mock.m_calls.size(), 2ULL);
    }

    // Branch 5: Both @- and @ fail -> returns nullopt
    {
        MockJjRunner mock{};
        mock.enqueue(1, "");
        mock.enqueue(1, "");
        const rogue::JjClient client{ "/repo", mock.asCallable() };

        EXPECT_FALSE(client.getBaseCommitId().has_value());
        ASSERT_EQ(mock.m_calls.size(), 2ULL);
    }
}

// -----------------------------------------------------------------------------
// 5. showFileAtRevision (and makeRepoRelativePath branches)
// -----------------------------------------------------------------------------

TEST(JjClientTest, ShowFileAtRevisionGuardsEmptyInputsAndNormalizesPathsAndCrlf)
{
    const std::filesystem::path repoRoot{ std::filesystem::temp_directory_path() / "spectre_jj_repo_test" };
    const std::filesystem::path absInside{ repoRoot / "src" / "app.cpp" };

    MockJjRunner mock{};
    mock.enqueue(0, "line1\r\nline2\r\n"); // relative path + CRLF normalization
    mock.enqueue(0, "");                   // absolute path inside repo + empty file content (min)
    mock.enqueue(1, "not found");          // non-zero exit

    const rogue::JjClient client{ repoRoot, mock.asCallable() };

    // Invalid empty revision / filePath short-circuit before invoking runner
    EXPECT_FALSE(client.showFileAtRevision("", "src/app.cpp").has_value());
    EXPECT_FALSE(client.showFileAtRevision("@-", "").has_value());
    EXPECT_FALSE(client.showFileAtRevision("", "").has_value());
    EXPECT_TRUE(mock.m_calls.empty());

    // Valid relative path with CRLF normalization
    const auto relContent{ client.showFileAtRevision("abc123", "src/app.cpp") };
    EXPECT_EQ(relContent, std::optional<std::string>{ "line1\nline2\n" });

    // Valid absolute path inside repoRoot converts to repo-relative generic path; empty file stays valid
    const auto absContent{ client.showFileAtRevision("@-", absInside.string()) };
    EXPECT_EQ(absContent, std::optional<std::string>{ "" });

    // Failed command returns nullopt
    EXPECT_FALSE(client.showFileAtRevision("@-", "missing.cpp").has_value());

    ASSERT_EQ(mock.m_calls.size(), 3ULL);
    EXPECT_EQ(
        mock.m_calls[0].m_args,
        (std::vector<std::string>{ "--ignore-working-copy", "file", "show", "-r", "abc123", "src/app.cpp" }));
    EXPECT_EQ(
        mock.m_calls[1].m_args,
        (std::vector<std::string>{ "--ignore-working-copy", "file", "show", "-r", "@-", "src/app.cpp" }));
    EXPECT_EQ(
        mock.m_calls[2].m_args,
        (std::vector<std::string>{ "--ignore-working-copy", "file", "show", "-r", "@-", "missing.cpp" }));
}

TEST(JjClientTest, ShowFileAtRevisionFallsBackToGenericPathWhenRelativeFails)
{
    // Relative workingDir + absolute filePath causes std::filesystem::relative to return empty
    MockJjRunner mock{};
    mock.enqueue(0, "ok");

    const std::filesystem::path absPath{ std::filesystem::temp_directory_path() / "standalone.txt" };
    const rogue::JjClient client{ "relative_dir", mock.asCallable() };

    EXPECT_EQ(client.showFileAtRevision("@-", absPath.string()), std::optional<std::string>{ "ok" });
    ASSERT_EQ(mock.m_calls.size(), 1ULL);
    EXPECT_EQ(mock.m_calls[0].m_args.back(), absPath.generic_string());
}

// -----------------------------------------------------------------------------
// 6. createNewChange
// -----------------------------------------------------------------------------

TEST(JjClientTest, CreateNewChangeCoversDefaultEmptyMessageCustomMessageAndFailure)
{
    MockJjRunner mock{};
    mock.enqueue(0, "");
    mock.enqueue(0, "");
    mock.enqueue(1, "");
    mock.enqueue(-1, "");

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    EXPECT_TRUE(client.createNewChange());
    EXPECT_TRUE(client.createNewChange("feat: wire jj client"));
    EXPECT_FALSE(client.createNewChange(""));
    EXPECT_FALSE(client.createNewChange("will fail"));

    ASSERT_EQ(mock.m_calls.size(), 4ULL);
    EXPECT_EQ(mock.m_calls[0].m_args, (std::vector<std::string>{ "new" }));
    EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "new", "-m", "feat: wire jj client" }));
    EXPECT_EQ(mock.m_calls[2].m_args, (std::vector<std::string>{ "new" }));
    EXPECT_EQ(mock.m_calls[3].m_args, (std::vector<std::string>{ "new", "-m", "will fail" }));
}

// -----------------------------------------------------------------------------
// 7. getDiff
// -----------------------------------------------------------------------------

TEST(JjClientTest, GetDiffCoversDefaultCustomEmptyCrlfAndFailure)
{
    MockJjRunner mock{};
    mock.enqueue(0, "diff --git a/f b/f\r\n-old\r\n+new\r\n"); // default "@" + CRLF
    mock.enqueue(0, "");                                      // empty diff (clean working copy)
    mock.enqueue(1, "invalid revset");                        // failure

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    EXPECT_EQ(client.getDiff(), std::optional<std::string>{ "diff --git a/f b/f\n-old\n+new\n" });
    EXPECT_EQ(client.getDiff("@-"), std::optional<std::string>{ "" });
    EXPECT_FALSE(client.getDiff("nonexistent_rev").has_value());

    ASSERT_EQ(mock.m_calls.size(), 3ULL);
    EXPECT_EQ(mock.m_calls[0].m_args, (std::vector<std::string>{ "diff", "-r", "@", "--git" }));
    EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "diff", "-r", "@-", "--git" }));
    EXPECT_EQ(mock.m_calls[2].m_args, (std::vector<std::string>{ "diff", "-r", "nonexistent_rev", "--git" }));
}

// -----------------------------------------------------------------------------
// 8. undoOperation: Op-Log Snapshot Skipping, Restore Chains & Fallbacks
// -----------------------------------------------------------------------------

TEST(JjClientTest, UndoOperationSkipsSnapshotsAndMalformedOpLogLines)
{
    // Leading snapshots + malformed lines + intermediate snapshots between target op and parent
    const std::string opLog{
        "\r\n"                                        // blank line -> skipped
        "malformed_no_tab\n"                          // missing tab -> skipped
        "   \twhitespace_id_ignored\n"                // empty trimmed id -> skipped
        "op_snap_top\tsnapshot working copy\r\n"      // leading snapshot -> skipped
        "op_new_cmd\tnew empty commit\r\n"            // real target op to undo
        "op_snap_mid\tsnapshot working copy\n"        // intermediate snapshot -> skipped
        "op_parent_ok\tdescribe commit abc"           // parent op (no trailing \n)
    };

    MockJjRunner mock{};
    mock.enqueue(0, opLog);
    mock.enqueue(0, ""); // op restore succeeds

    const rogue::JjClient client{ "/repo", mock.asCallable() };
    EXPECT_TRUE(client.undoOperation());

    ASSERT_EQ(mock.m_calls.size(), 2ULL);
    EXPECT_EQ(mock.m_calls[0].m_args, expectedOpLogArgs());
    EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "op", "restore", "op_parent_ok" }));

    // op restore non-zero exit returns false directly without falling back to `jj undo`
    MockJjRunner failRestore{};
    failRestore.enqueue(0, "op2\tnew empty commit\nop1\tinitial\n");
    failRestore.enqueue(1, "restore failed");

    const rogue::JjClient failClient{ "/repo", failRestore.asCallable() };
    EXPECT_FALSE(failClient.undoOperation());
    ASSERT_EQ(failRestore.m_calls.size(), 2ULL);
    EXPECT_EQ(failRestore.m_calls[1].m_args, (std::vector<std::string>{ "op", "restore", "op1" }));
}

TEST(JjClientTest, UndoOperationFollowsConsecutiveRestoreChainsAndHandlesEdgeCases)
{
    // Branch 1: Multi-hop restore chain (with trailing text & prefix match) steps back to earlier parent
    {
        const std::string chainedLog{
            "op6\tsnapshot working copy\n"
            "op5\trestore to operation op3aaa (via undo)\n"
            "op4\tnew empty commit\n"
            "op3aaa999\trestore to operation op2bbb\n"
            "op2bbb888\tdescribe commit\n"
            "op1ccc777\tinitialize repo\n"
        };

        MockJjRunner mock{};
        mock.enqueue(0, chainedLog);
        mock.enqueue(0, "");

        const rogue::JjClient client{ "/repo", mock.asCallable() };
        EXPECT_TRUE(client.undoOperation());

        ASSERT_EQ(mock.m_calls.size(), 2ULL);
        EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "op", "restore", "op1ccc777" }));
    }

    // Branch 2: Restore description with missing/empty token breaks cleanly and restores immediate parent
    {
        const std::string emptyTokenLog{
            "op2\trestore to operation    \n"
            "op1\tprevious op\n"
        };

        MockJjRunner mock{};
        mock.enqueue(0, emptyTokenLog);
        mock.enqueue(0, "");

        const rogue::JjClient client{ "/repo", mock.asCallable() };
        EXPECT_TRUE(client.undoOperation());

        ASSERT_EQ(mock.m_calls.size(), 2ULL);
        EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "op", "restore", "op1" }));
    }

    // Branch 3: Restore prefix not found in remaining op log breaks and restores immediate parent
    {
        const std::string missingPrefixLog{
            "op2\trestore to operation nonexistent_prefix\n"
            "op1\tprevious op\n"
        };

        MockJjRunner mock{};
        mock.enqueue(0, missingPrefixLog);
        mock.enqueue(0, "");

        const rogue::JjClient client{ "/repo", mock.asCallable() };
        EXPECT_TRUE(client.undoOperation());

        ASSERT_EQ(mock.m_calls.size(), 2ULL);
        EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "op", "restore", "op1" }));
    }
}

TEST(JjClientTest, UndoOperationFallsBackToJjUndoWhenOpLogFailsOrHasNoTargetParent)
{
    // Case 1: op log fails -> fallback `jj undo` succeeds
    // Case 2: op log fails -> fallback `jj undo` fails (exit 1)
    // Case 3: op log fails -> fallback `jj undo` fails (exit -1)
    // Case 4: op log succeeds but is empty -> fallback `jj undo`
    // Case 5: op log has only snapshot ops -> fallback `jj undo`
    // Case 6: op log has only 1 real op (no parent) -> fallback `jj undo`
    // Case 7: op log has real op followed only by snapshots -> fallback `jj undo`
    MockJjRunner mock{};
    mock.enqueue(1, "op log unavailable");              mock.enqueue(0, "");
    mock.enqueue(1, "op log unavailable");              mock.enqueue(1, "nothing to undo");
    mock.enqueue(-1, "");                               mock.enqueue(-1, "");
    mock.enqueue(0, "");                                mock.enqueue(0, "");
    mock.enqueue(0, "s1\tsnapshot working copy\n");     mock.enqueue(0, "");
    mock.enqueue(0, "op1\tinitialize repo\n");          mock.enqueue(0, "");
    mock.enqueue(0, "op2\tnew\ns1\tsnapshot working copy\n"); mock.enqueue(0, "");

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    EXPECT_TRUE(client.undoOperation());
    EXPECT_FALSE(client.undoOperation());
    EXPECT_FALSE(client.undoOperation());
    EXPECT_TRUE(client.undoOperation());
    EXPECT_TRUE(client.undoOperation());
    EXPECT_TRUE(client.undoOperation());
    EXPECT_TRUE(client.undoOperation());

    ASSERT_EQ(mock.m_calls.size(), 14ULL);
    for (size_t i{ 0ULL }; i < 7ULL; ++i)
    {
        EXPECT_EQ(mock.m_calls[i * 2ULL].m_args, expectedOpLogArgs());
        EXPECT_EQ(mock.m_calls[i * 2ULL + 1ULL].m_args, (std::vector<std::string>{ "undo" }));
    }
}

// -----------------------------------------------------------------------------
// 9. getRevisionLog
// -----------------------------------------------------------------------------

TEST(JjClientTest, GetRevisionLogCoversLimitBoundsFailuresAndMalformedRows)
{
    constexpr size_t kMaxLimit{ std::numeric_limits<size_t>::max() };

    const std::string mixedPayload{
        "\r\n"                                          // blank line -> skipped
        "no_tabs_at_all\n"                              // 0 tabs -> skipped
        "only_one\ttab\n"                               // 1 tab -> skipped
        "only\ttwo\ttabs\n"                             // 2 tabs -> skipped
        "chg00001\tcmt000000001\t1\tworking copy\r\n"   // valid working copy with CRLF
        "chg00002\tcmt000000002\t0\tdesc\twith\ttabs\n" // valid non-WC preserving embedded tabs
        "chg00003\tcmt000000003\ttrue\t"                // valid last line (no trailing \n, non-"1" flag, empty desc)
    };

    MockJjRunner mock{};
    mock.enqueue(0, "");           // min limit = 0, empty stdout
    mock.enqueue(0, mixedPayload); // default limit = 64, mixed valid/malformed/CRLF
    mock.enqueue(1, mixedPayload); // max limit = SIZE_MAX, non-zero exit -> empty

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    // Min limit (0) + empty output
    EXPECT_TRUE(client.getRevisionLog(0ULL).empty());

    // Default limit (64) + mixed valid/malformed rows
    const auto entries{ client.getRevisionLog() };
    ASSERT_EQ(entries.size(), 3ULL);

    EXPECT_EQ(entries[0].m_changeId, "chg00001");
    EXPECT_EQ(entries[0].m_commitId, "cmt000000001");
    EXPECT_EQ(entries[0].m_description, "working copy");
    EXPECT_TRUE(entries[0].m_isWorkingCopy);

    EXPECT_EQ(entries[1].m_changeId, "chg00002");
    EXPECT_EQ(entries[1].m_commitId, "cmt000000002");
    EXPECT_EQ(entries[1].m_description, "desc\twith\ttabs");
    EXPECT_FALSE(entries[1].m_isWorkingCopy);

    EXPECT_EQ(entries[2].m_changeId, "chg00003");
    EXPECT_EQ(entries[2].m_commitId, "cmt000000003");
    EXPECT_EQ(entries[2].m_description, "");
    EXPECT_FALSE(entries[2].m_isWorkingCopy);

    // Max limit (SIZE_MAX) + non-zero exit returns empty vector
    EXPECT_TRUE(client.getRevisionLog(kMaxLimit).empty());

    ASSERT_EQ(mock.m_calls.size(), 3ULL);
    EXPECT_EQ(mock.m_calls[0].m_args[0], "--ignore-working-copy");
    EXPECT_EQ(mock.m_calls[0].m_args[4], "0");
    EXPECT_EQ(mock.m_calls[1].m_args[4], "64");
    EXPECT_EQ(mock.m_calls[2].m_args[4], std::to_string(kMaxLimit));
}

// -----------------------------------------------------------------------------
// 10. Isolated Agent Workspaces (create / forget / list / diff / squash)
// -----------------------------------------------------------------------------

TEST(JjClientTest, CreateAndForgetWorkspaceCoverEmptyValidAndFailureBranches)
{
    const std::filesystem::path tempRoot{
        std::filesystem::temp_directory_path() / "spectre_jj_ws_create_test"
    };
    const std::filesystem::path destPath{ tempRoot / "nested" / "agent-1" };
    std::error_code ec{};
    std::filesystem::remove_all(tempRoot, ec);

    MockJjRunner mock{};
    mock.enqueue(0, ""); // createWorkspace success
    mock.enqueue(1, ""); // createWorkspace failure
    mock.enqueue(0, ""); // forgetWorkspace success
    mock.enqueue(1, ""); // forgetWorkspace failure

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    // Empty inputs short-circuit without invoking runner
    EXPECT_FALSE(client.createWorkspace("", destPath));
    EXPECT_FALSE(client.createWorkspace("agent-1", {}));
    EXPECT_FALSE(client.forgetWorkspace(""));
    EXPECT_TRUE(mock.m_calls.empty());

    // Valid createWorkspace creates parent directory and passes expected args
    EXPECT_TRUE(client.createWorkspace("agent-1", destPath));
    EXPECT_TRUE(std::filesystem::is_directory(destPath.parent_path(), ec));
    EXPECT_FALSE(client.createWorkspace("agent-2", destPath));

    // forgetWorkspace success and failure
    EXPECT_TRUE(client.forgetWorkspace("agent-1"));
    EXPECT_FALSE(client.forgetWorkspace("missing-ws"));

    ASSERT_EQ(mock.m_calls.size(), 4ULL);
    EXPECT_EQ(
        mock.m_calls[0].m_args,
        (std::vector<std::string>{ "workspace", "add", "--name", "agent-1", destPath.string() }));
    EXPECT_EQ(
        mock.m_calls[1].m_args,
        (std::vector<std::string>{ "workspace", "add", "--name", "agent-2", destPath.string() }));
    EXPECT_EQ(
        mock.m_calls[2].m_args,
        (std::vector<std::string>{ "workspace", "forget", "agent-1" }));
    EXPECT_EQ(
        mock.m_calls[3].m_args,
        (std::vector<std::string>{ "workspace", "forget", "missing-ws" }));

    std::filesystem::remove_all(tempRoot, ec);
}

TEST(JjClientTest, ListWorkspacesCoversValidMalformedEmptyAndFailureBranches)
{
    const std::string listOutput{
        "\n"
        "no_colon_line\n"
        ":leading_colon_ignored\n"
        "   \t :whitespace_name_ignored\n"
        "default: abc12345 (empty)\n"
        "  agent-1-impl \t: def67890 working copy\n"
        "agent-2-rev: 99999999"
    };

    MockJjRunner mock{};
    mock.enqueue(0, listOutput);
    mock.enqueue(0, "");
    mock.enqueue(1, listOutput);

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    const std::vector<std::string> names{ client.listWorkspaces() };
    EXPECT_EQ(names, (std::vector<std::string>{ "default", "agent-1-impl", "agent-2-rev" }));
    EXPECT_TRUE(client.listWorkspaces().empty());
    EXPECT_TRUE(client.listWorkspaces().empty());

    ASSERT_EQ(mock.m_calls.size(), 3ULL);
    for (const RecordedCall& call : mock.m_calls)
    {
        EXPECT_EQ(call.m_args, (std::vector<std::string>{ "workspace", "list" }));
    }
}

TEST(JjClientTest, GetWorkspaceDiffAndSquashWorkspaceCoverEmptyValidAndFailureBranches)
{
    MockJjRunner mock{};
    mock.enqueue(0, "diff --git a/x b/x\r\n+ok\r\n"); // getWorkspaceDiff success
    mock.enqueue(1, "unknown workspace");             // getWorkspaceDiff failure
    mock.enqueue(0, "");                              // squashWorkspaceIntoCurrent success
    mock.enqueue(1, "conflict");                      // squashWorkspaceIntoCurrent failure

    const rogue::JjClient client{ "/repo", mock.asCallable() };

    // Empty workspace names short-circuit without invoking runner
    EXPECT_FALSE(client.getWorkspaceDiff("").has_value());
    EXPECT_FALSE(client.squashWorkspaceIntoCurrent(""));
    EXPECT_TRUE(mock.m_calls.empty());

    EXPECT_EQ(client.getWorkspaceDiff("agent-1"), std::optional<std::string>{ "diff --git a/x b/x\n+ok\n" });
    EXPECT_FALSE(client.getWorkspaceDiff("missing").has_value());

    EXPECT_TRUE(client.squashWorkspaceIntoCurrent("agent-1"));
    EXPECT_FALSE(client.squashWorkspaceIntoCurrent("agent-1"));

    ASSERT_EQ(mock.m_calls.size(), 4ULL);
    EXPECT_EQ(mock.m_calls[0].m_args, (std::vector<std::string>{ "diff", "-r", "agent-1@", "--git" }));
    EXPECT_EQ(mock.m_calls[1].m_args, (std::vector<std::string>{ "diff", "-r", "missing@", "--git" }));
    EXPECT_EQ(mock.m_calls[2].m_args, (std::vector<std::string>{ "squash", "--from", "agent-1@", "--into", "@" }));
    EXPECT_EQ(mock.m_calls[3].m_args, (std::vector<std::string>{ "squash", "--from", "agent-1@", "--into", "@" }));
}
