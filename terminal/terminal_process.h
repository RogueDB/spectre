#ifndef TERMINAL_TERMINAL_PROCESS_H
#define TERMINAL_TERMINAL_PROCESS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rogue
{
    class TerminalProcess
    {
    public:
        TerminalProcess() noexcept = default;
        ~TerminalProcess();

        TerminalProcess(const TerminalProcess&) = delete;
        TerminalProcess& operator=(const TerminalProcess&) = delete;

        TerminalProcess(TerminalProcess&& other) noexcept;
        TerminalProcess& operator=(TerminalProcess&& other) noexcept;

        // Spawns a persistent pipe-backed shell with forced 24-bit/ANSI color env vars
        [[nodiscard]] bool start(std::string_view workingDir, uint32_t rows = 24U, uint32_t cols = 80U);

        [[nodiscard]] size_t readOutput(std::string& outBuffer);
        [[nodiscard]] bool writeInput(std::string_view data) noexcept;
        [[nodiscard]] bool sendInterrupt() noexcept;
        [[nodiscard]] bool isAlive() noexcept;

        void terminate() noexcept;

        [[nodiscard]] bool isStarted() const noexcept
        { return m_started; }
        [[nodiscard]] bool isPosixShell() const noexcept
        {
            return m_shellCommand != "pwsh.exe" && m_shellCommand != "powershell.exe";
        }

        [[nodiscard]] const std::string& shellCommand() const noexcept
        { return m_shellCommand; }

#ifdef _WIN32
        [[nodiscard]] void* stdoutNativeHandle() const noexcept
        { return m_hStdoutRead; }
#else
        [[nodiscard]] int stdoutNativeFd() const noexcept
        { return m_stdoutReadFd; }
#endif

    private:
        bool m_started{ false };
        std::string m_shellCommand{};

#ifdef _WIN32
        void* m_hStdinWrite{ nullptr };
        void* m_hStdoutRead{ nullptr };
        void* m_hProcess{ nullptr };
        void* m_hThread{ nullptr };
        uint32_t m_processId{ 0U };
#else
        int m_stdinWriteFd{ -1 };
        int m_stdoutReadFd{ -1 };
        int m_childPid{ -1 };
#endif
    };
}

#endif // TERMINAL_TERMINAL_PROCESS_H