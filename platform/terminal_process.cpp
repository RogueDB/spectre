#include "platform/terminal_process.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace rogue
{
    TerminalProcess::~TerminalProcess()
    {
        terminate();
    }

    TerminalProcess::TerminalProcess(TerminalProcess&& other) noexcept
    {
        moveFrom(other);
    }

    TerminalProcess& TerminalProcess::operator=(TerminalProcess&& other) noexcept
    {
        if (this != &other)
        {
            terminate();
            moveFrom(other);
        }
        return *this;
    }

    void TerminalProcess::moveFrom(TerminalProcess& other) noexcept
    {
        m_started = other.m_started;
        m_shellCommand = std::move(other.m_shellCommand);

#ifdef _WIN32
        m_hStdinWrite = other.m_hStdinWrite;
        m_hStdoutRead = other.m_hStdoutRead;
        m_hProcess = other.m_hProcess;
        m_hThread = other.m_hThread;
        m_processId = other.m_processId;

        other.m_hStdinWrite = nullptr;
        other.m_hStdoutRead = nullptr;
        other.m_hProcess = nullptr;
        other.m_hThread = nullptr;
        other.m_processId = 0U;
#else
        m_stdinWriteFd = other.m_stdinWriteFd;
        m_stdoutReadFd = other.m_stdoutReadFd;
        m_childPid = other.m_childPid;

        other.m_stdinWriteFd = -1;
        other.m_stdoutReadFd = -1;
        other.m_childPid = -1;
#endif
        other.m_started = false;
    }

#ifdef _WIN32

    bool TerminalProcess::start(
        const std::string_view workingDir,
        const uint32_t rows,
        const uint32_t cols)
    {
        terminate();

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.bInheritHandle = TRUE;
        sa.lpSecurityDescriptor = nullptr;

        HANDLE hStdinRead{ nullptr };
        HANDLE hStdinWrite{ nullptr };
        HANDLE hStdoutRead{ nullptr };
        HANDLE hStdoutWrite{ nullptr };

        if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0))
        {
            return false;
        }
        SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);

        if (!CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0))
        {
            CloseHandle(hStdinRead);
            CloseHandle(hStdinWrite);
            return false;
        }
        SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0);

        HANDLE hStderrWrite{ nullptr };
        if (!DuplicateHandle(
                GetCurrentProcess(),
                hStdoutWrite,
                GetCurrentProcess(),
                &hStderrWrite,
                0,
                TRUE,
                DUPLICATE_SAME_ACCESS))
        {
            CloseHandle(hStdinRead);
            CloseHandle(hStdinWrite);
            CloseHandle(hStdoutRead);
            CloseHandle(hStdoutWrite);
            return false;
        }

        const std::string colsStr{ std::to_string(std::max(1U, cols)) };
        const std::string rowsStr{ std::to_string(std::max(1U, rows)) };
        SetEnvironmentVariableA("COLUMNS", colsStr.c_str());
        SetEnvironmentVariableA("LINES", rowsStr.c_str());

        STARTUPINFOW si{};
        si.cb = sizeof(STARTUPINFOW);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = hStdinRead;
        si.hStdOutput = hStdoutWrite;
        si.hStdError = hStderrWrite;

        std::wstring wDir{};
        if (!workingDir.empty())
        {
            const int len{ MultiByteToWideChar(
                CP_UTF8, 0, workingDir.data(), static_cast<int>(workingDir.size()), nullptr, 0) };
            if (len > 0)
            {
                wDir.resize(static_cast<size_t>(len));
                MultiByteToWideChar(
                    CP_UTF8, 0, workingDir.data(), static_cast<int>(workingDir.size()), wDir.data(), len);
            }
        }

        PROCESS_INFORMATION pi{};
        std::wstring pwshCmd{ L"pwsh.exe -NoLogo -NoExit -Command -" };
        BOOL created{ CreateProcessW(
            nullptr,
            pwshCmd.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
            nullptr,
            wDir.empty() ? nullptr : wDir.c_str(),
            &si,
            &pi) };

        if (created)
        {
            m_shellCommand = "pwsh.exe";
        }
        else
        {
            std::wstring fallbackCmd{ L"powershell.exe -NoLogo -NoExit -Command -" };
            created = CreateProcessW(
                nullptr,
                fallbackCmd.data(),
                nullptr,
                nullptr,
                TRUE,
                CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
                nullptr,
                wDir.empty() ? nullptr : wDir.c_str(),
                &si,
                &pi);
            if (created) m_shellCommand = "powershell.exe";
        }

        // Parent closes child-side pipe ends immediately so EOF works cleanly
        CloseHandle(hStdinRead);
        CloseHandle(hStdoutWrite);
        CloseHandle(hStderrWrite);

        if (!created)
        {
            CloseHandle(hStdinWrite);
            CloseHandle(hStdoutRead);
            return false;
        }

        m_hStdinWrite = hStdinWrite;
        m_hStdoutRead = hStdoutRead;
        m_hProcess = pi.hProcess;
        m_hThread = pi.hThread;
        m_processId = static_cast<uint32_t>(pi.dwProcessId);
        m_started = true;
        return true;
    }

    size_t TerminalProcess::readOutput(std::string& outBuffer)
    {
        if (!m_started || !m_hStdoutRead) return 0ULL;

        size_t totalRead{ 0ULL };
        std::array<char, 8192> chunk{};

        for (;;)
        {
            DWORD bytesAvail{ 0 };
            if (!PeekNamedPipe(static_cast<HANDLE>(m_hStdoutRead), nullptr, 0, nullptr, &bytesAvail, nullptr) ||
                bytesAvail == 0)
            {
                break;
            }

            const DWORD toRead{ static_cast<DWORD>(std::min<size_t>(bytesAvail, chunk.size())) };
            DWORD bytesRead{ 0 };
            if (!ReadFile(static_cast<HANDLE>(m_hStdoutRead), chunk.data(), toRead, &bytesRead, nullptr) ||
                bytesRead == 0)
            {
                break;
            }

            outBuffer.append(chunk.data(), static_cast<size_t>(bytesRead));
            totalRead += static_cast<size_t>(bytesRead);
        }

        return totalRead;
    }

    bool TerminalProcess::writeInput(const std::string_view data) noexcept
    {
        if (!m_started || !m_hStdinWrite) return false;
        if (data.empty()) return true;

        size_t offset{ 0ULL };
        while (offset < data.size())
        {
            const DWORD toWrite{ static_cast<DWORD>(std::min<size_t>(data.size() - offset, 65536ULL)) };
            DWORD written{ 0 };
            if (!WriteFile(
                    static_cast<HANDLE>(m_hStdinWrite),
                    data.data() + offset,
                    toWrite,
                    &written,
                    nullptr) ||
                written == 0)
            {
                return false;
            }
            offset += static_cast<size_t>(written);
        }
        return true;
    }

    bool TerminalProcess::sendInterrupt() noexcept
    {
        if (!m_started || m_processId == 0U) return false;
        return GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, static_cast<DWORD>(m_processId)) != FALSE;
    }

    bool TerminalProcess::isAlive() noexcept
    {
        if (!m_started || !m_hProcess) return false;
        DWORD exitCode{ 0 };
        if (!GetExitCodeProcess(static_cast<HANDLE>(m_hProcess), &exitCode))
        {
            return false;
        }
        return exitCode == STILL_ACTIVE;
    }

    void TerminalProcess::terminate() noexcept
    {
        if (m_hStdinWrite)
        {
            CloseHandle(static_cast<HANDLE>(m_hStdinWrite));
            m_hStdinWrite = nullptr;
        }
        if (m_hStdoutRead)
        {
            CloseHandle(static_cast<HANDLE>(m_hStdoutRead));
            m_hStdoutRead = nullptr;
        }
        if (m_hProcess)
        {
            if (isAlive())
            {
                TerminateProcess(static_cast<HANDLE>(m_hProcess), 0);
                WaitForSingleObject(static_cast<HANDLE>(m_hProcess), 250);
            }
            CloseHandle(static_cast<HANDLE>(m_hProcess));
            m_hProcess = nullptr;
        }
        if (m_hThread)
        {
            CloseHandle(static_cast<HANDLE>(m_hThread));
            m_hThread = nullptr;
        }
        m_processId = 0U;
        m_started = false;
        m_shellCommand.clear();
    }

#else

    bool TerminalProcess::start(
        const std::string_view workingDir,
        const uint32_t rows,
        const uint32_t cols)
    {
        terminate();

        int stdinPipe[2]{ -1, -1 };
        int stdoutPipe[2]{ -1, -1 };

        if (pipe(stdinPipe) != 0)
        {
            return false;
        }
        if (pipe(stdoutPipe) != 0)
        {
            close(stdinPipe[0]);
            close(stdinPipe[1]);
            return false;
        }

        const pid_t pid{ fork() };
        if (pid < 0)
        {
            close(stdinPipe[0]);
            close(stdinPipe[1]);
            close(stdoutPipe[0]);
            close(stdoutPipe[1]);
            return false;
        }

        if (pid == 0)
        {
            setpgid(0, 0);

            close(stdinPipe[1]);
            close(stdoutPipe[0]);

            dup2(stdinPipe[0], STDIN_FILENO);
            dup2(stdoutPipe[1], STDOUT_FILENO);
            dup2(stdoutPipe[1], STDERR_FILENO);

            if (stdinPipe[0] > STDERR_FILENO) close(stdinPipe[0]);
            if (stdoutPipe[1] > STDERR_FILENO) close(stdoutPipe[1]);

            const std::string colsStr{ std::to_string(std::max(1U, cols)) };
            const std::string rowsStr{ std::to_string(std::max(1U, rows)) };
            setenv("COLUMNS", colsStr.c_str(), 1);
            setenv("LINES", rowsStr.c_str(), 1);
            setenv("TERM", "xterm-256color", 1);

            if (!workingDir.empty())
            {
                const std::string dirStr{ workingDir };
                if (chdir(dirStr.c_str()) != 0)
                {
                    // Continue in inherited directory if chdir fails
                }
            }

            execlp("bash", "bash", static_cast<char*>(nullptr));
            execl("/bin/sh", "sh", static_cast<char*>(nullptr));
            _exit(127);
        }

        // Parent closes child-side pipe ends
        close(stdinPipe[0]);
        close(stdoutPipe[1]);

        setpgid(pid, pid);

        const int outFlags{ fcntl(stdoutPipe[0], F_GETFL, 0) };
        if (outFlags >= 0)
        {
            fcntl(stdoutPipe[0], F_SETFL, outFlags | O_NONBLOCK);
        }
        const int inFdFlags{ fcntl(stdinPipe[1], F_GETFD, 0) };
        if (inFdFlags >= 0)
        {
            fcntl(stdinPipe[1], F_SETFD, inFdFlags | FD_CLOEXEC);
        }
        const int outFdFlags{ fcntl(stdoutPipe[0], F_GETFD, 0) };
        if (outFdFlags >= 0)
        {
            fcntl(stdoutPipe[0], F_SETFD, outFdFlags | FD_CLOEXEC);
        }

        m_stdinWriteFd = stdinPipe[1];
        m_stdoutReadFd = stdoutPipe[0];
        m_childPid = static_cast<int>(pid);
        m_shellCommand = "bash";
        m_started = true;
        return true;
    }

    size_t TerminalProcess::readOutput(std::string& outBuffer)
    {
        if (!m_started || m_stdoutReadFd < 0) return 0ULL;

        size_t totalRead{ 0ULL };
        std::array<char, 8192> chunk{};

        for (;;)
        {
            const ssize_t n{ read(m_stdoutReadFd, chunk.data(), chunk.size()) };
            if (n > 0)
            {
                outBuffer.append(chunk.data(), static_cast<size_t>(n));
                totalRead += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR)
            {
                continue;
            }
            break;
        }

        return totalRead;
    }

    bool TerminalProcess::writeInput(const std::string_view data) noexcept
    {
        if (!m_started || m_stdinWriteFd < 0) return false;
        if (data.empty()) return true;

        size_t offset{ 0ULL };
        while (offset < data.size())
        {
            const ssize_t written{ write(m_stdinWriteFd, data.data() + offset, data.size() - offset) };
            if (written > 0)
            {
                offset += static_cast<size_t>(written);
                continue;
            }
            if (written < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            {
                continue;
            }
            return false;
        }
        return true;
    }

    bool TerminalProcess::sendInterrupt() noexcept
    {
        if (!m_started || m_childPid <= 0) return false;
        return kill(-static_cast<pid_t>(m_childPid), SIGINT) == 0;
    }

    bool TerminalProcess::isAlive() noexcept
    {
        if (!m_started || m_childPid <= 0) return false;
        int status{ 0 };
        const pid_t res{ waitpid(static_cast<pid_t>(m_childPid), &status, WNOHANG) };
        if (res == 0) return true;
        if (res == static_cast<pid_t>(m_childPid))
        {
            m_childPid = -1;
            return false;
        }
        return false;
    }

    void TerminalProcess::terminate() noexcept
    {
        if (m_stdinWriteFd >= 0)
        {
            close(m_stdinWriteFd);
            m_stdinWriteFd = -1;
        }
        if (m_stdoutReadFd >= 0)
        {
            close(m_stdoutReadFd);
            m_stdoutReadFd = -1;
        }
        if (m_childPid > 0)
        {
            kill(-static_cast<pid_t>(m_childPid), SIGHUP);
            int status{ 0 };
            if (waitpid(static_cast<pid_t>(m_childPid), &status, WNOHANG) == 0)
            {
                kill(-static_cast<pid_t>(m_childPid), SIGKILL);
                waitpid(static_cast<pid_t>(m_childPid), &status, 0);
            }
            m_childPid = -1;
        }
        m_started = false;
        m_shellCommand.clear();
    }

#endif
}