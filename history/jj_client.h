#ifndef HISTORY_JJ_CLIENT_H
#define HISTORY_JJ_CLIENT_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "menus/graph_dag.h"

namespace rogue
{
    struct JjCommandOutput
    {
        int32_t m_exitCode{ -1 };
        std::string m_stdout{};
    };

    using JjLogEntry = JjRevisionRecord;

    using JjCommandRunnerFn = JjCommandOutput (*)(const std::filesystem::path& workingDir, std::span<const std::string> args);

    // Pure process & log parsing leaves (zero std::function, zero anonymous functions)
    [[nodiscard]] std::string_view trimJjAscii(std::string_view sv) noexcept;
    [[nodiscard]] std::string resolveJjUndoRestoreOpId(std::string_view opLogStdout);
    [[nodiscard]] JjCommandOutput runJjProcess(const std::filesystem::path& workingDir, std::span<const std::string> args);

    class JjClient
    {
    public:
        explicit JjClient(std::filesystem::path workingDir = ".", JjCommandRunnerFn runner = &runJjProcess);

        void setWorkingDirectory(std::filesystem::path workingDir);
        [[nodiscard]] const std::filesystem::path& workingDirectory() const noexcept
        { return m_workingDir; }

        [[nodiscard]] bool isRepository() const;
        [[nodiscard]] std::optional<std::string> getBaseCommitId() const;
        [[nodiscard]] std::optional<std::string> getWorkingCopyCommitId() const;
        [[nodiscard]] std::optional<std::string> showFileAtRevision(std::string_view revision, std::string_view filePath) const;

        [[nodiscard]] bool createNewChange(std::string_view message = "") const;
        [[nodiscard]] std::optional<std::string> getDiff(std::string_view revision = "@") const;
        [[nodiscard]] bool undoOperation() const;
        [[nodiscard]] std::vector<JjRevisionRecord> getRevisionLog(size_t limit = 64ULL) const;

        // Isolated AI Agent Workspaces
        [[nodiscard]] bool createWorkspace(std::string_view workspaceName, const std::filesystem::path& destinationPath) const;
        [[nodiscard]] bool forgetWorkspace(std::string_view workspaceName) const;

        [[nodiscard]] std::vector<std::string> listWorkspaces() const;
        [[nodiscard]] std::optional<std::string> getWorkspaceDiff(std::string_view workspaceName) const;
        [[nodiscard]] bool squashWorkspaceIntoCurrent(std::string_view workspaceName) const;

    private:
        [[nodiscard]] std::string makeRepoRelativePath(std::string_view filePath) const;

        std::filesystem::path m_workingDir{ "." };
        JjCommandRunnerFn m_runner{ &runJjProcess };
    };
}

#endif // HISTORY_JJ_CLIENT_H