#include "history/jj_client.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace rogue
{
    std::string_view trimJjAscii(std::string_view sv) noexcept
    {
        while(!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        {
            sv.remove_prefix(1ULL);
        }

        while(!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        {
            sv.remove_suffix(1ULL);
        }

        return sv;
    }

    std::string resolveJjUndoRestoreOpId(const std::string_view opLogStdout)
    {
        struct ParsedJjOp
        {
            std::string_view m_id{};
            std::string_view m_desc{};
        };

        std::vector<ParsedJjOp> ops{};
        size_t pos{ 0ULL };
        while(pos < opLogStdout.size())
        {
            const size_t end{ opLogStdout.find('\n', pos) };
            std::string_view line{
                (end == std::string_view::npos)
                    ? opLogStdout.substr(pos)
                    : opLogStdout.substr(pos, end - pos)
            };
            pos = (end == std::string_view::npos) ? opLogStdout.size() : (end + 1ULL);

            if(!line.empty() && line.back() == '\r') line.remove_suffix(1ULL);

            const size_t tab{ line.find('\t') };
            if(tab == std::string_view::npos) continue;

            std::string_view id{ line.substr(0ULL, tab) };
            while(!id.empty() && (id.front() == ' ' || id.front() == '\t')) id.remove_prefix(1ULL);
            while(!id.empty() && (id.back() == ' ' || id.back() == '\t')) id.remove_suffix(1ULL);

            std::string_view desc{ line.substr(tab + 1ULL) };
            while(!desc.empty() && (desc.front() == ' ' || desc.front() == '\t')) desc.remove_prefix(1ULL);
            if(!id.empty()) ops.push_back(ParsedJjOp{ id, desc });
        }

        size_t idx{ 0ULL };
        while(idx < ops.size() && ops[idx].m_desc.starts_with("snapshot working copy"))
        {
            ++idx;
        }

        constexpr std::string_view kRestorePrefix{ "restore to operation " };
        while(idx < ops.size() && ops[idx].m_desc.starts_with(kRestorePrefix))
        {
            const std::string_view rest{ ops[idx].m_desc.substr(kRestorePrefix.size()) };
            const size_t sp{ rest.find_first_of(" \t\r\n") };
            const std::string_view token{ (sp == std::string_view::npos) ? rest : rest.substr(0ULL, sp) };
            if(token.empty()) break;

            size_t matchIdx{ idx + 1ULL };
            while(matchIdx < ops.size() && !ops[matchIdx].m_id.starts_with(token))
            {
                ++matchIdx;
            }

            if(matchIdx >= ops.size()) break;

            idx = matchIdx;
        }

        if(idx >= ops.size()) return {};

        size_t targetIdx{ idx + 1ULL };
        while(targetIdx < ops.size() && ops[targetIdx].m_desc.starts_with("snapshot working copy"))
        {
            ++targetIdx;
        }

        return (targetIdx < ops.size()) ? std::string{ ops[targetIdx].m_id } : std::string{};
    }

    JjCommandOutput runJjProcess(const std::filesystem::path& workingDir, const std::span<const std::string> args)
    {
        std::vector<std::string> allTokens{};
        allTokens.reserve(args.size() + 2ULL);
        if(!workingDir.empty())
        {
            allTokens.emplace_back("-R");
            allTokens.push_back(workingDir.string());
        }

        for(const std::string& a : args)
        {
            allTokens.push_back(a);
        }

        std::string cmd{ "jj --no-pager --color=never" };
        for(const std::string& tok : allTokens)
        {
            cmd.push_back(' ');
#ifdef _WIN32
            cmd.push_back('"');
            for(const char c : tok)
            {
                if(c == '"') cmd += "\\\"";
                else cmd.push_back(c);
            }
            cmd.push_back('"');
#else
            cmd.push_back('\'');
            for(const char c : tok)
            {
                if(c == '\'') cmd += "'\\''";
                else cmd.push_back(c);
            }
            cmd.push_back('\'');
#endif
        }

#ifdef _WIN32
        cmd += " 2>NUL";
        FILE* pipe{ _popen(cmd.c_str(), "rb") };
#else
        cmd += " 2>/dev/null";
        FILE* pipe{ ::popen(cmd.c_str(), "r") };
#endif
        if(!pipe) return JjCommandOutput{ -1, {} };

        JjCommandOutput result{};
        std::array<char, 4096> buf{};
        for(;;)
        {
            const size_t n{ std::fread(buf.data(), 1ULL, buf.size(), pipe) };
            if(n == 0ULL) break;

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

    JjClient::JjClient(std::filesystem::path workingDir, const JjCommandRunnerFn runner)
        : m_workingDir(std::move(workingDir))
        , m_runner(runner != nullptr ? runner : &runJjProcess)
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
        if(p.is_absolute())
        {
            const std::filesystem::path rel{ std::filesystem::relative(p, m_workingDir, ec) };
            if(!ec && !rel.empty()) return rel.generic_string();
        }

        return p.generic_string();
    }

    bool JjClient::isRepository() const
    {
        const std::array<std::string, 2> args{ "--ignore-working-copy", "root" };
        const JjCommandOutput out{ m_runner(m_workingDir, args) };
        return out.m_exitCode == 0 && !trimJjAscii(out.m_stdout).empty();
    }

    std::optional<std::string> JjClient::getBaseCommitId() const
    {
        const std::array<std::string_view, 2> revCandidates{ "@-", "@" };
        for(const std::string_view rev : revCandidates)
        {
            const std::array<std::string, 7> args{
                "--ignore-working-copy", "log", "--no-graph", "-r", std::string{ rev }, "-T", "commit_id ++ \"\\n\""
            };
            const JjCommandOutput out{ m_runner(m_workingDir, args) };

            if(out.m_exitCode != 0) continue;

            const std::string_view trimmed{ trimJjAscii(out.m_stdout) };
            if(!trimmed.empty())
            {
                const size_t nl{ trimmed.find('\n') };
                return std::string{ (nl == std::string_view::npos) ? trimmed : trimmed.substr(0ULL, nl) };
            }
        }
        return std::nullopt;
    }

    std::optional<std::string> JjClient::getWorkingCopyCommitId() const
    {
        const std::array<std::string, 7> args{
            "--ignore-working-copy", "log", "--no-graph", "-r", "@", "-T", "commit_id"
        };
        const JjCommandOutput out{ m_runner(m_workingDir, args) };

        if(out.m_exitCode != 0) return std::nullopt;

        const std::string_view trimmed{ trimJjAscii(out.m_stdout) };
        return trimmed.empty() ? std::nullopt : std::optional<std::string>{ std::string{ trimmed } };
    }

    std::optional<std::string> JjClient::showFileAtRevision(const std::string_view revision, const std::string_view filePath) const
    {
        if(revision.empty() || filePath.empty()) return std::nullopt;

        const std::string relPath{ makeRepoRelativePath(filePath) };
        const std::array<std::string, 6> args{
            "--ignore-working-copy", "file", "show", "-r", std::string{ revision }, relPath
        };

        JjCommandOutput out{ m_runner(m_workingDir, args) };
        if(out.m_exitCode != 0) return std::nullopt;

        std::erase(out.m_stdout, '\r');
        return std::move(out.m_stdout);
    }

    bool JjClient::createNewChange(const std::string_view message) const
    {
        std::vector<std::string> args{ "new" };
        if(!message.empty())
        {
            args.emplace_back("-m");
            args.emplace_back(message);
        }

        return m_runner(m_workingDir, args).m_exitCode == 0;
    }

    std::optional<std::string> JjClient::getDiff(const std::string_view revision) const
    {
        const std::array<std::string, 4> args{
            "diff", "-r", std::string{ revision }, "--git"
        };
        JjCommandOutput out{ m_runner(m_workingDir, args) };

        if(out.m_exitCode != 0) return std::nullopt;

        std::erase(out.m_stdout, '\r');
        return std::move(out.m_stdout);
    }

    bool JjClient::undoOperation() const
    {
        const std::array<std::string, 8> logArgs{
            "--ignore-working-copy", "op", "log", "--no-graph",
            "-n", "64", "-T", "id ++ \"\\t\" ++ description ++ \"\\n\""
        };

        const JjCommandOutput opLogOut{ m_runner(m_workingDir, logArgs) };

        std::vector<std::string> execArgs{};
        if(opLogOut.m_exitCode == 0)
        {
            const std::string targetOpId{ resolveJjUndoRestoreOpId(opLogOut.m_stdout) };
            if(!targetOpId.empty())
            {
                execArgs = { "op", "restore", targetOpId };
            }
        }

        if(execArgs.empty())
        {
            execArgs = { "undo" };
        }

        return m_runner(m_workingDir, execArgs).m_exitCode == 0;
    }

    std::vector<JjRevisionRecord> JjClient::getRevisionLog(const size_t limit) const
    {
        const std::string tmpl{
            "change_id.short(8) ++ \"\\t\" ++ commit_id.short(12) ++ \"\\t\" ++ "
            "if(current_working_copy, \"1\", \"0\") ++ \"\\t\" ++ "
            "if(description, description.first_line(), \"(no description)\") ++ \"\\n\""
        };
        const std::array<std::string, 7> args{
            "--ignore-working-copy", "log", "--no-graph", "-n", std::to_string(limit), "-T", tmpl
        };

        JjCommandOutput out{ m_runner(m_workingDir, args) };
        if(out.m_exitCode != 0) return {};

        std::erase(out.m_stdout, '\r');
        std::vector<JjRevisionRecord> entries{};
        size_t pos{ 0ULL };

        while(pos < out.m_stdout.size())
        {
            const size_t end{ out.m_stdout.find('\n', pos) };
            const std::string_view line{
                (end == std::string::npos)
                    ? std::string_view{ out.m_stdout }.substr(pos)
                    : std::string_view{ out.m_stdout }.substr(pos, end - pos)
            };
            pos = (end == std::string::npos) ? out.m_stdout.size() : (end + 1ULL);

            if(line.empty()) continue;

            const size_t t1{ line.find('\t') };
            if(t1 == std::string_view::npos) continue;

            const size_t t2{ line.find('\t', t1 + 1ULL) };
            if(t2 == std::string_view::npos) continue;

            const size_t t3{ line.find('\t', t2 + 1ULL) };
            if(t3 == std::string_view::npos) continue;

            entries.push_back(JjRevisionRecord{ .m_changeId = std::string{ line.substr(0ULL, t1) }, .m_commitId = std::string{ line.substr(t1 + 1ULL, t2 - t1 - 1ULL) }, .m_description = std::string{ line.substr(t3 + 1ULL) }, .m_isWorkingCopy = (line.substr(t2 + 1ULL, t3 - t2 - 1ULL) == "1") });
        }
        return entries;
    }

    bool JjClient::createWorkspace(const std::string_view workspaceName, const std::filesystem::path& destinationPath) const
    {
        if(workspaceName.empty() || destinationPath.empty()) return false;

        std::error_code ec{};
        if(destinationPath.has_parent_path())
        {
            std::filesystem::create_directories(destinationPath.parent_path(), ec);
        }

        const std::array<std::string, 5> args{
            "workspace", "add", "--name", std::string{ workspaceName }, destinationPath.string()
        };
        return m_runner(m_workingDir, args).m_exitCode == 0;
    }

    bool JjClient::forgetWorkspace(const std::string_view workspaceName) const
    {
        if(workspaceName.empty()) return false;

        const std::array<std::string, 3> args{
            "workspace", "forget", std::string{ workspaceName }
        };
        return m_runner(m_workingDir, args).m_exitCode == 0;
    }

    std::vector<std::string> JjClient::listWorkspaces() const
    {
        std::vector<std::string> names{};
        const std::array<std::string, 2> args{ "workspace", "list" };
        const JjCommandOutput out{ m_runner(m_workingDir, args) };
        if(out.m_exitCode != 0) return names;

        size_t pos{ 0ULL };
        while(pos < out.m_stdout.size())
        {
            const size_t nl{ out.m_stdout.find('\n', pos) };
            const std::string_view line{
                (nl == std::string::npos)
                    ? std::string_view{ out.m_stdout }.substr(pos)
                    : std::string_view{ out.m_stdout }.substr(pos, nl - pos)
            };
            pos = (nl == std::string::npos) ? out.m_stdout.size() : (nl + 1ULL);

            const size_t colon{ line.find(':') };
            if(colon == std::string_view::npos || colon == 0ULL) continue;

            const std::string_view name{ trimJjAscii(line.substr(0ULL, colon)) };
            if(!name.empty()) names.emplace_back(name);
        }
        return names;
    }

    std::optional<std::string> JjClient::getWorkspaceDiff(const std::string_view workspaceName) const
    {
        if(workspaceName.empty()) return std::nullopt;

        const std::array<std::string, 4> args{
            "diff", "-r", std::string{ workspaceName } + "@", "--git"
        };
        JjCommandOutput out{ m_runner(m_workingDir, args) };

        if(out.m_exitCode != 0) return std::nullopt;

        std::erase(out.m_stdout, '\r');
        return std::move(out.m_stdout);
    }

    bool JjClient::squashWorkspaceIntoCurrent(const std::string_view workspaceName) const
    {
        if(workspaceName.empty()) return false;

        const std::array<std::string, 5> args{
            "squash", "--from", std::string{ workspaceName } + "@", "--into", "@"
        };
        return m_runner(m_workingDir, args).m_exitCode == 0;
    }
}