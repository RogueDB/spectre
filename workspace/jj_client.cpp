#include "workspace/jj_client.h"

#include <array>
#include <cstdio>
#include <utility>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace rogue
{
    namespace
    {
        struct JjOpEntry
        {
            std::string m_id{};
            std::string m_description{};
        };

        [[nodiscard]] std::string trimWhitespace(const std::string_view sv)
        {
            size_t start{ 0ULL };
            while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n'))
            {
                ++start;
            }
            size_t end{ sv.size() };
            while (end > start && (sv[end - 1ULL] == ' ' || sv[end - 1ULL] == '\t' || sv[end - 1ULL] == '\r' || sv[end - 1ULL] == '\n'))
            {
                --end;
            }
            return std::string{ sv.substr(start, end - start) };
        }

        [[nodiscard]] std::string quoteShellArg(const std::string_view arg)
        {
#ifdef _WIN32
            std::string out{ "\"" };
            for (const char c : arg)
            {
                if (c == '"') out += "\\\"";
                else out.push_back(c);
            }
            out.push_back('"');
            return out;
#else
            std::string out{ "'" };
            for (const char c : arg)
            {
                if (c == '\'') out += "'\\''";
                else out.push_back(c);
            }
            out.push_back('\'');
            return out;
#endif
        }

        void normalizeLineEndings(std::string& text)
        {
            std::erase(text, '\r');
        }

        [[nodiscard]] bool isSnapshotOperation(const std::string_view desc) noexcept
        {
            return desc.starts_with("snapshot working copy");
        }

        [[nodiscard]] std::optional<std::string_view> extractRestoredOpPrefix(const std::string_view desc) noexcept
        {
            constexpr std::string_view kPrefix{ "restore to operation " };
            if (!desc.starts_with(kPrefix)) return std::nullopt;
            const std::string_view rest{ desc.substr(kPrefix.size()) };
            const size_t space{ rest.find_first_of(" \t\r\n") };
            const std::string_view token{ (space == std::string_view::npos) ? rest : rest.substr(0ULL, space) };
            return token.empty() ? std::nullopt : std::optional<std::string_view>{ token };
        }

        [[nodiscard]] std::vector<JjOpEntry> parseOperationLog(const std::string_view stdoutText)
        {
            std::vector<JjOpEntry> ops{};
            size_t pos{ 0ULL };
            while (pos < stdoutText.size())
            {
                const size_t end{ stdoutText.find('\n', pos) };
                const std::string_view line{
                    stdoutText.substr(pos, (end == std::string_view::npos) ? std::string_view::npos : (end - pos))
                };
                pos = (end == std::string_view::npos) ? stdoutText.size() : (end + 1ULL);
                if (line.empty()) continue;

                const size_t tab{ line.find('\t') };
                if (tab == std::string_view::npos) continue;

                const std::string id{ trimWhitespace(line.substr(0ULL, tab)) };
                if (id.empty()) continue;

                ops.push_back(JjOpEntry{ id, trimWhitespace(line.substr(tab + 1ULL)) });
            }
            return ops;
        }
    } // namespace

    JjCommandOutput runJjProcess(
        const std::filesystem::path& workingDir,
        const std::vector<std::string>& args)
    {
        std::string cmd{ "jj --no-pager --color=never" };
        if (!workingDir.empty())
        {
            cmd += " -R " + quoteShellArg(workingDir.string());
        }
        for (const std::string& arg : args)
        {
            cmd.push_back(' ');
            cmd += quoteShellArg(arg);
        }
#ifdef _WIN32
        cmd += " 2>NUL";
        FILE* pipe{ _popen(cmd.c_str(), "rb") };
#else
        cmd += " 2>/dev/null";
        FILE* pipe{ ::popen(cmd.c_str(), "r") };
#endif
        if (!pipe) return JjCommandOutput{ -1, {} };

        JjCommandOutput result{};
        std::array<char, 4096> buf{};
        while (true)
        {
            const size_t n{ std::fread(buf.data(), 1ULL, buf.size(), pipe) };
            if (n == 0ULL) break;
            result.m_stdout.append(buf.data(), n);
        }

#ifdef _WIN32
        result.m_exitCode = _pclose(pipe);
#else
        const int status{ ::pclose(pipe) };
        result.m_exitCode = (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
#endif
        return result;
    }

    JjClient::JjClient(std::filesystem::path workingDir, JjCommandRunner runner)
        : m_workingDir(std::move(workingDir))
        , m_runner(runner ? std::move(runner) : JjCommandRunner{ runJjProcess })
    {
    }

    void JjClient::setWorkingDirectory(std::filesystem::path workingDir)
    {
        m_workingDir = std::move(workingDir);
    }

    std::string JjClient::makeRepoRelativePath(const std::string_view filePath) const
    {
        std::error_code ec{};
        const std::filesystem::path p{ filePath };
        if (p.is_absolute())
        {
            const std::filesystem::path rel{ std::filesystem::relative(p, m_workingDir, ec) };
            if (!ec && !rel.empty()) return rel.generic_string();
        }
        return std::filesystem::path{ filePath }.generic_string();
    }

    bool JjClient::isRepository() const
    {
        const JjCommandOutput out{ m_runner(m_workingDir, { "--ignore-working-copy", "root" }) };
        return out.m_exitCode == 0 && !trimWhitespace(out.m_stdout).empty();
    }

    std::optional<std::string> JjClient::getBaseCommitId() const
    {
        // Use immutable parent commit (@-) as the initial buffer basis so auto-save snapshots to @ do not invalidate it
        const JjCommandOutput parentOut{
            m_runner(m_workingDir, { "--ignore-working-copy", "log", "--no-graph", "-r", "@-", "-T", "commit_id ++ \"\\n\"" })
        };
        if (parentOut.m_exitCode == 0)
        {
            const std::string trimmed{ trimWhitespace(parentOut.m_stdout) };
            if (!trimmed.empty())
            {
                const size_t nl{ trimmed.find('\n') };
                return (nl == std::string::npos) ? trimmed : trimmed.substr(0ULL, nl);
            }
        }
        return getWorkingCopyCommitId();
    }

    std::optional<std::string> JjClient::getWorkingCopyCommitId() const
    {
        const JjCommandOutput out{
            m_runner(m_workingDir, { "--ignore-working-copy", "log", "--no-graph", "-r", "@", "-T", "commit_id" })
        };
        if (out.m_exitCode != 0) return std::nullopt;
        const std::string trimmed{ trimWhitespace(out.m_stdout) };
        return trimmed.empty() ? std::nullopt : std::optional<std::string>{ trimmed };
    }

    std::optional<std::string> JjClient::showFileAtRevision(
        const std::string_view revision,
        const std::string_view filePath) const
    {
        if (revision.empty() || filePath.empty()) return std::nullopt;
        const std::string relPath{ makeRepoRelativePath(filePath) };
        JjCommandOutput out{
            m_runner(m_workingDir, { "--ignore-working-copy", "file", "show", "-r", std::string{ revision }, relPath })
        };
        if (out.m_exitCode != 0) return std::nullopt;
        normalizeLineEndings(out.m_stdout);
        return out.m_stdout;
    }

    bool JjClient::createNewChange(const std::string_view message) const
    {
        std::vector<std::string> args{ "new" };
        if (!message.empty())
        {
            args.emplace_back("-m");
            args.emplace_back(message);
        }
        return m_runner(m_workingDir, args).m_exitCode == 0;
    }

    std::optional<std::string> JjClient::getDiff(const std::string_view revision) const
    {
        JjCommandOutput out{
            m_runner(m_workingDir, { "diff", "-r", std::string{ revision }, "--git" })
        };
        if (out.m_exitCode != 0) return std::nullopt;
        normalizeLineEndings(out.m_stdout);
        return out.m_stdout;
    }

    bool JjClient::undoOperation() const
    {
        // Query op log without snapshotting so we undo the last real jj command rather than a working-copy snapshot
        JjCommandOutput opLogOut{
            m_runner(
                m_workingDir,
                { "--ignore-working-copy", "op", "log", "--no-graph", "-n", "64", "-T", "id ++ \"\\t\" ++ description ++ \"\\n\"" })
        };

        if (opLogOut.m_exitCode == 0)
        {
            normalizeLineEndings(opLogOut.m_stdout);
            const std::vector<JjOpEntry> ops{ parseOperationLog(opLogOut.m_stdout) };

            size_t idx{ 0ULL };
            while (idx < ops.size() && isSnapshotOperation(ops[idx].m_description))
            {
                ++idx;
            }

            // Follow consecutive undo/restore chains to step further back in the op log
            while (idx < ops.size())
            {
                const auto restoredPrefix{ extractRestoredOpPrefix(ops[idx].m_description) };
                if (!restoredPrefix.has_value()) break;

                size_t matchIdx{ idx + 1ULL };
                while (matchIdx < ops.size() && !ops[matchIdx].m_id.starts_with(*restoredPrefix))
                {
                    ++matchIdx;
                }
                if (matchIdx >= ops.size()) break;
                idx = matchIdx;
            }

            // Restore the parent of the target operation (skipping intermediate snapshots)
            if (idx < ops.size())
            {
                size_t targetIdx{ idx + 1ULL };
                while (targetIdx < ops.size() && isSnapshotOperation(ops[targetIdx].m_description))
                {
                    ++targetIdx;
                }

                if (targetIdx < ops.size())
                {
                    return m_runner(m_workingDir, { "op", "restore", ops[targetIdx].m_id }).m_exitCode == 0;
                }
            }
        }

        // Fallback to standard `jj undo` (e.g., if op log is unavailable or mocked in tests)
        return m_runner(m_workingDir, { "undo" }).m_exitCode == 0;
    }

    std::vector<JjLogEntry> JjClient::getRevisionLog(const size_t limit) const
    {
        const std::string tmpl{
            "change_id.short(8) ++ \"\\t\" ++ commit_id.short(12) ++ \"\\t\" ++ "
            "if(current_working_copy, \"1\", \"0\") ++ \"\\t\" ++ "
            "if(description, description.first_line(), \"(no description)\") ++ \"\\n\""
        };

        JjCommandOutput out{
            m_runner(m_workingDir, { "--ignore-working-copy", "log", "--no-graph", "-n", std::to_string(limit), "-T", tmpl })
        };
        if (out.m_exitCode != 0) return {};

        normalizeLineEndings(out.m_stdout);
        std::vector<JjLogEntry> entries{};
        size_t pos{ 0ULL };
        while (pos < out.m_stdout.size())
        {
            const size_t end{ out.m_stdout.find('\n', pos) };
            const std::string_view line{
                std::string_view(out.m_stdout).substr(pos, (end == std::string_view::npos) ? std::string_view::npos : (end - pos))
            };
            pos = (end == std::string_view::npos) ? out.m_stdout.size() : (end + 1ULL);
            if (line.empty()) continue;

            const size_t t1{ line.find('\t') };
            if (t1 == std::string_view::npos) continue;
            const size_t t2{ line.find('\t', t1 + 1ULL) };
            if (t2 == std::string_view::npos) continue;
            const size_t t3{ line.find('\t', t2 + 1ULL) };
            if (t3 == std::string_view::npos) continue;

            entries.push_back(JjLogEntry{
                std::string{ line.substr(0ULL, t1) },
                std::string{ line.substr(t1 + 1ULL, t2 - t1 - 1ULL) },
                std::string{ line.substr(t3 + 1ULL) },
                line.substr(t2 + 1ULL, t3 - t2 - 1ULL) == "1"
            });
        }
        return entries;
    }
    
    bool JjClient::createWorkspace(
        const std::string_view workspaceName,
        const std::filesystem::path& destinationPath) const
    {
        if (workspaceName.empty() || destinationPath.empty() || !m_runner) return false;

        std::error_code ec{};
        if (destinationPath.has_parent_path())
        {
            std::filesystem::create_directories(destinationPath.parent_path(), ec);
        }

        const JjCommandOutput out{
            m_runner(m_workingDir, {
                "workspace", "add",
                "--name", std::string{ workspaceName },
                destinationPath.string()
            })
        };
        return out.m_exitCode == 0;
    }

    bool JjClient::forgetWorkspace(const std::string_view workspaceName) const
    {
        if (workspaceName.empty() || !m_runner) return false;

        const JjCommandOutput out{
            m_runner(m_workingDir, { "workspace", "forget", std::string{ workspaceName } })
        };
        return out.m_exitCode == 0;
    }

    std::vector<std::string> JjClient::listWorkspaces() const
    {
        std::vector<std::string> names{};
        if (!m_runner) return names;

        const JjCommandOutput out{
            m_runner(m_workingDir, { "workspace", "list" })
        };
        if (out.m_exitCode != 0) return names;

        size_t pos{ 0ULL };
        while (pos < out.m_stdout.size())
        {
            const size_t nl{ out.m_stdout.find('\n', pos) };
            const std::string_view line{
                (nl == std::string::npos)
                    ? std::string_view{ out.m_stdout }.substr(pos)
                    : std::string_view{ out.m_stdout }.substr(pos, nl - pos)
            };
            pos = (nl == std::string::npos) ? out.m_stdout.size() : (nl + 1ULL);

            const size_t colon{ line.find(':') };
            if (colon == std::string_view::npos || colon == 0ULL) continue;

            std::string_view name{ line.substr(0ULL, colon) };
            while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.remove_prefix(1ULL);
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.remove_suffix(1ULL);
            if (!name.empty()) names.emplace_back(name);
        }
        return names;
    }

    std::optional<std::string> JjClient::getWorkspaceDiff(const std::string_view workspaceName) const
    {
        if (workspaceName.empty() || !m_runner) return std::nullopt;
        return getDiff(std::string{ workspaceName } + "@");
    }

    bool JjClient::squashWorkspaceIntoCurrent(const std::string_view workspaceName) const
    {
        if (workspaceName.empty() || !m_runner) return false;

        const JjCommandOutput out{
            m_runner(m_workingDir, {
                "squash",
                "--from", std::string{ workspaceName } + "@",
                "--into", "@"
            })
        };
        return out.m_exitCode == 0;
    }
}
