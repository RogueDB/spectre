#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <atomic>
#include <thread>
#include <windows.h>
#else
#include <termios.h>
#endif

namespace rogue
{
    struct TerminalSize
    {
        uint32_t rows{ 0U };
        uint32_t cols{ 0U };
    };

    void writeRawStdout(std::string_view seq) noexcept;
    [[nodiscard]] TerminalSize queryTerminalSize() noexcept;
    [[nodiscard]] size_t readTerminalBytes(char* buffer, size_t maxBytes, int timeoutMs) noexcept;
    [[nodiscard]] bool consumeWindowResized() noexcept;

#ifdef _WIN32
    struct WinCapsEscSwap
    {
        static inline std::atomic<HWND> s_targetWindow{ nullptr };
        static inline HHOOK s_hook{ nullptr };
        DWORD m_threadId{ 0 };
        std::thread m_thread{};

        static void sendKey(WORD vk, bool keyUp) noexcept;
        static LRESULT CALLBACK hookProc(int code, WPARAM wParam, LPARAM lParam) noexcept;

        void start() noexcept;
        void stop() noexcept;
    };
#endif

    struct TerminalGuard
    {
#ifdef _WIN32
        HANDLE origStdIn{ INVALID_HANDLE_VALUE };
        HANDLE origStdOut{ INVALID_HANDLE_VALUE };
        HANDLE conIn{ INVALID_HANDLE_VALUE };
        HANDLE conOut{ INVALID_HANDLE_VALUE };
        DWORD originalInMode{ 0 };
        DWORD originalOutMode{ 0 };
        UINT originalInCP{ 0 };
        UINT originalOutCP{ 0 };
        WinCapsEscSwap capsEscSwap{};
#else
        termios originalTermios{};
#endif
        bool active{ false };

        static constexpr std::string_view kEnterSeq{
            "\033[?1049h"
            "\033[?25l"
            "\033[>1u"
            "\033[?2004h"
        };

        static constexpr std::string_view kExitSeq{
            "\033[0m"
            "\033[?2004l"
            "\033[<u"
            "\033[?25h"
            "\033[?1049l"
        };

        static TerminalGuard*& instance() noexcept;

#ifdef _WIN32
        static BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) noexcept;
#else
        static void signalCleanup(int sig) noexcept;
#endif

        void enableCapsEscSwap() noexcept;
        void enable() noexcept;
        void restore() noexcept;

        ~TerminalGuard();
    };
}