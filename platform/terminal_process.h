#ifndef PLATFORM_TERMINAL_PROCESS_H
#define PLATFORM_TERMINAL_PROCESS_H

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

        // Spawns a persistent pipe-backed shell (bash on Linux/POSIX, pwsh.exe on Windows)
        // in workingDir with initial COLUMNS/LINES environment hints.
        [[nodiscard]] bool start(
            std::string_view workingDir,
            uint32_t rows = 24U,
            uint32_t cols = 80U);

        // Non-blocking read of available stdout/stderr bytes from the shell pipe.
        // Appends bytes to outBuffer and returns the number of bytes read.
        [[nodiscard]] size_t readOutput(std::string& outBuffer);

        // Writes raw bytes to the shell's stdin pipe.
        [[nodiscard]] bool writeInput(std::string_view data) noexcept;

        // Sends an interrupt signal (SIGINT / CTRL_BREAK_EVENT) to the foreground
        // process group without terminating the persistent shell.
        [[nodiscard]] bool sendInterrupt() noexcept;

        // Checks whether the underlying shell process is still running.
        [[nodiscard]] bool isAlive() noexcept;

        // Terminates the shell process and closes all pipe handles/descriptors.
        void terminate() noexcept;

        [[nodiscard]] bool isStarted() const noexcept { return m_started; }
        [[nodiscard]] const std::string& shellCommand() const noexcept { return m_shellCommand; }

    private:
        void moveFrom(TerminalProcess& other) noexcept;

        bool m_started{ false };
        std::string m_shellCommand{};

#ifdef _WIN32
        void* m_hStdinWrite{ nullptr };  // HANDLE
        void* m_hStdoutRead{ nullptr };  // HANDLE
        void* m_hProcess{ nullptr };     // HANDLE
        void* m_hThread{ nullptr };      // HANDLE
        uint32_t m_processId{ 0U };
#else
        int m_stdinWriteFd{ -1 };
        int m_stdoutReadFd{ -1 };
        int m_childPid{ -1 };
#endif
    };
}

#endif // PLATFORM_TERMINAL_PROCESS_H