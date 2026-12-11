#ifndef WORKSPACE_JJ_CLIENT_H
#define WORKSPACE_JJ_CLIENT_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rogue
{
    struct JjCommandOutput
    {
        int32_t m_exitCode{ -1 };
        std::string m_stdout{};
    };

    struct JjLogEntry
    {
        std::string m_changeId{};
        std::string m_commitId{};
        std::string m_description{};
        bool m_isWorkingCopy{ false };
    };

    using JjCommandRunner = std::function<JjCommandOutput(
        const std::filesystem::path& workingDir,
        const std::vector<std::string>& args)>;

    [[nodiscard]] JjCommandOutput runJjProcess(
        const std::filesystem::path& workingDir,
        const std::vector<std::string>& args);

    class JjClient
    {
    public:
        explicit JjClient(
            std::filesystem::path workingDir = ".",
            JjCommandRunner runner = runJjProcess);

        void setWorkingDirectory(std::filesystem::path workingDir);
        [[nodiscard]] const std::filesystem::path& workingDirectory() const noexcept { return m_workingDir; }

        [[nodiscard]] bool isRepository() const;
        [[nodiscard]] std::optional<std::string> getBaseCommitId() const;
        [[nodiscard]] std::optional<std::string> getWorkingCopyCommitId() const;
        [[nodiscard]] std::optional<std::string> showFileAtRevision(
            std::string_view revision,
            std::string_view filePath) const;

        [[nodiscard]] bool createNewChange(std::string_view message = "") const;
        [[nodiscard]] std::optional<std::string> getDiff(std::string_view revision = "@") const;
        [[nodiscard]] bool undoOperation() const;
        [[nodiscard]] std::vector<JjLogEntry> getRevisionLog(size_t limit = 64ULL) const;
        
        // --- Isolated Agent Workspaces ---
        [[nodiscard]] bool createWorkspace(
            std::string_view workspaceName,
            const std::filesystem::path& destinationPath) const;
        [[nodiscard]] bool forgetWorkspace(std::string_view workspaceName) const;
        [[nodiscard]] std::vector<std::string> listWorkspaces() const;
        [[nodiscard]] std::optional<std::string> getWorkspaceDiff(std::string_view workspaceName) const;
        [[nodiscard]] bool squashWorkspaceIntoCurrent(std::string_view workspaceName) const;

    private:
        [[nodiscard]] std::string makeRepoRelativePath(std::string_view filePath) const;

        std::filesystem::path m_workingDir{ "." };
        JjCommandRunner m_runner{};
    };
}

#endif // WORKSPACE_JJ_CLIENT_H
