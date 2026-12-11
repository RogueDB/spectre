#ifndef PLATFORM_TERMINAL_H
#define PLATFORM_TERMINAL_H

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
        uint32_t m_rows{ 0U };
        uint32_t m_cols{ 0U };
    };

    enum WakeReason : uint8_t
    {
        WakeNone   = 0U,
        WakeInput  = 1U << 0U,
        WakeAsync  = 1U << 1U,
        WakeResize = 1U << 2U
    };

    class WakeSignal
    {
    public:
        WakeSignal() noexcept;
        ~WakeSignal();

        WakeSignal(const WakeSignal&) = delete;
        WakeSignal& operator=(const WakeSignal&) = delete;

        void notify() noexcept;
        void clear() noexcept;

#ifdef _WIN32
        [[nodiscard]] HANDLE nativeHandle() const noexcept { return m_event; }
#else
        [[nodiscard]] int nativeFd() const noexcept { return m_fd; }
#endif

    private:
#ifdef _WIN32
        HANDLE m_event{ nullptr };
#else
        int m_fd{ -1 };
#endif
    };

#ifndef _WIN32
    void handleSigwinch(int sig) noexcept;
#endif

    [[nodiscard]] uint8_t waitForTerminalOrWake(WakeSignal& wake) noexcept;
    [[nodiscard]] size_t drainTerminalInput(char* buffer, size_t maxBytes) noexcept;
    void writeRawStdout(std::string_view seq) noexcept;
    [[nodiscard]] TerminalSize queryTerminalSize() noexcept;
    [[nodiscard]] bool consumeWindowResized() noexcept;

#ifdef _WIN32
    void winCapsEscHookThreadProc(std::atomic<DWORD>* readyThreadId) noexcept;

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
        HANDLE m_origStdIn{ INVALID_HANDLE_VALUE };
        HANDLE m_origStdOut{ INVALID_HANDLE_VALUE };
        HANDLE m_conIn{ INVALID_HANDLE_VALUE };
        HANDLE m_conOut{ INVALID_HANDLE_VALUE };
        DWORD m_originalInMode{ 0 };
        DWORD m_originalOutMode{ 0 };
        UINT m_originalInCP{ 0 };
        UINT m_originalOutCP{ 0 };
        WinCapsEscSwap m_capsEscSwap{};
#else
        termios m_originalTermios{};
#endif
        bool m_active{ false };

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

#endif // PLATFORM_TERMINAL_H