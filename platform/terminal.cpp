#include "platform/terminal.h"

#include <array>
#include <csignal>
#include <cstdlib>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#else
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace rogue
{
    namespace
    {
#ifdef _WIN32
        volatile bool g_windowResized{ false };
#else
        volatile std::sig_atomic_t g_windowResized{ 0 };
        void handleSigwinch(int) noexcept { g_windowResized = 1; }
#endif
    } // namespace

    bool consumeWindowResized() noexcept
    {
#ifdef _WIN32
        g_windowResized = false;
        return true;
#else
        const bool resized{ g_windowResized != 0 };
        if (resized) g_windowResized = 0;
        return resized;
#endif
    }

    void writeRawStdout(const std::string_view seq) noexcept
    {
        if (seq.empty()) return;
#ifdef _WIN32
        HANDLE hOut{ GetStdHandle(STD_OUTPUT_HANDLE) };
        if (hOut != INVALID_HANDLE_VALUE && hOut != nullptr)
        {
            size_t totalWritten{ 0ULL };
            while (totalWritten < seq.size())
            {
                const size_t remaining{ seq.size() - totalWritten };
                const DWORD chunk{ static_cast<DWORD>(remaining > 32768ULL ? 32768ULL : remaining) };
                DWORD written{ 0 };
                if (!WriteFile(hOut, seq.data() + totalWritten, chunk, &written, nullptr) || written == 0)
                {
                    break;
                }
                totalWritten += static_cast<size_t>(written);
            }
        }
#else
        size_t totalWritten{ 0ULL };
        while (totalWritten < seq.size())
        {
            const ssize_t n{ ::write(STDOUT_FILENO, seq.data() + totalWritten, seq.size() - totalWritten) };
            if (n <= 0) break;
            totalWritten += static_cast<size_t>(n);
        }
#endif
    }

    TerminalSize queryTerminalSize() noexcept
    {
#ifdef _WIN32
        HANDLE hOut{ GetStdHandle(STD_OUTPUT_HANDLE) };
        CONSOLE_SCREEN_BUFFER_INFO csbi{};
        if (hOut != INVALID_HANDLE_VALUE && hOut != nullptr && GetConsoleScreenBufferInfo(hOut, &csbi))
        {
            const uint32_t cols{ static_cast<uint32_t>(csbi.srWindow.Right - csbi.srWindow.Left + 1) };
            const uint32_t rows{ static_cast<uint32_t>(csbi.srWindow.Bottom - csbi.srWindow.Top + 1) };
            return TerminalSize{ rows, cols };
        }
        return TerminalSize{ 24U, 80U };
#else
        winsize ws{};
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0)
        {
            return TerminalSize{ static_cast<uint32_t>(ws.ws_row), static_cast<uint32_t>(ws.ws_col) };
        }
        return TerminalSize{ 24U, 80U };
#endif
    }

    size_t readTerminalBytes(char* buffer, const size_t maxBytes, const int timeoutMs) noexcept
    {
#ifdef _WIN32
        HANDLE hIn{ GetStdHandle(STD_INPUT_HANDLE) };
        if (hIn == INVALID_HANDLE_VALUE || hIn == nullptr || maxBytes == 0ULL) return 0ULL;

        if (WaitForSingleObject(hIn, static_cast<DWORD>(timeoutMs)) != WAIT_OBJECT_0)
        {
            return 0ULL;
        }

        DWORD pending{ 0 };
        if (!GetNumberOfConsoleInputEvents(hIn, &pending) || pending == 0)
        {
            return 0ULL;
        }

        std::array<INPUT_RECORD, 1024> records{};
        const DWORD toRead{ (pending < records.size()) ? pending : static_cast<DWORD>(records.size()) };
        DWORD eventsRead{ 0 };
        if (!ReadConsoleInputW(hIn, records.data(), toRead, &eventsRead) || eventsRead == 0)
        {
            return 0ULL;
        }

        size_t totalBytes{ 0ULL };
        static wchar_t s_highSurrogate{ 0 };

        for (DWORD i{ 0 }; i < eventsRead; ++i)
        {
            const INPUT_RECORD& rec{ records[i] };
            if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT)
            {
                g_windowResized = true;
                continue;
            }
            if (rec.EventType != KEY_EVENT)
            {
                continue;
            }

            if (!rec.Event.KeyEvent.bKeyDown && rec.Event.KeyEvent.wVirtualKeyCode != 0)
            {
                continue;
            }

            wchar_t wc{ rec.Event.KeyEvent.uChar.UnicodeChar };
            if (wc == 0)
            {
                const DWORD ctrlMask{ LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED };
                const DWORD altShiftMask{ LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED | SHIFT_PRESSED };
                if (rec.Event.KeyEvent.bKeyDown &&
                    rec.Event.KeyEvent.wVirtualKeyCode == 'C' &&
                    (rec.Event.KeyEvent.dwControlKeyState & ctrlMask) != 0 &&
                    (rec.Event.KeyEvent.dwControlKeyState & altShiftMask) == 0)
                {
                    wc = 0x03;
                }
                else
                {
                    continue;
                }
            }

            wchar_t utf16[2]{};
            int utf16Len{ 0 };
            if (wc >= 0xD800 && wc <= 0xDBFF)
            {
                s_highSurrogate = wc;
                continue;
            }
            else if (wc >= 0xDC00 && wc <= 0xDFFF && s_highSurrogate != 0)
            {
                utf16[0] = s_highSurrogate;
                utf16[1] = wc;
                utf16Len = 2;
                s_highSurrogate = 0;
            }
            else
            {
                s_highSurrogate = 0;
                utf16[0] = wc;
                utf16Len = 1;
            }

            char utf8[8]{};
            const int utf8Len{ WideCharToMultiByte(CP_UTF8, 0, utf16, utf16Len, utf8, sizeof(utf8), nullptr, nullptr) };
            if (utf8Len <= 0) continue;

            WORD repeat{ rec.Event.KeyEvent.wRepeatCount };
            if (repeat == 0) repeat = 1;

            for (WORD r{ 0 }; r < repeat; ++r)
            {
                if (totalBytes + static_cast<size_t>(utf8Len) > maxBytes)
                {
                    return totalBytes;
                }
                for (int b{ 0 }; b < utf8Len; ++b)
                {
                    buffer[totalBytes++] = utf8[b];
                }
            }
        }

        return totalBytes;
#else
        struct pollfd pfd{};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;

        const int pollResult{ poll(&pfd, 1, timeoutMs) };
        if (pollResult > 0 && (pfd.revents & POLLIN))
        {
            const ssize_t bytesRead{ ::read(STDIN_FILENO, buffer, maxBytes) };
            if (bytesRead > 0) return static_cast<size_t>(bytesRead);
        }
        return 0ULL;
#endif
    }

#ifdef _WIN32
    void WinCapsEscSwap::sendKey(const WORD vk, const bool keyUp) noexcept
    {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        in.ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
        SendInput(1, &in, sizeof(INPUT));
    }

    LRESULT CALLBACK WinCapsEscSwap::hookProc(const int code, const WPARAM wParam, const LPARAM lParam) noexcept
    {
        if (code == HC_ACTION)
        {
            const auto* kb{ reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam) };
            const bool isInjected{ (kb->flags & LLKHF_INJECTED) != 0 };
            const HWND target{ s_targetWindow.load(std::memory_order_relaxed) };

            if (!isInjected && target != nullptr && GetForegroundWindow() == target)
            {
                const bool isKeyDown{ wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN };
                const bool isKeyUp{ wParam == WM_KEYUP || wParam == WM_SYSKEYUP };

                if (isKeyDown || isKeyUp)
                {
                    if (kb->vkCode == VK_CAPITAL)
                    {
                        sendKey(VK_ESCAPE, isKeyUp);
                        return 1;
                    }
                    if (kb->vkCode == VK_ESCAPE)
                    {
                        sendKey(VK_CAPITAL, isKeyUp);
                        return 1;
                    }
                }
            }
        }
        return CallNextHookEx(s_hook, code, wParam, lParam);
    }

    void WinCapsEscSwap::start() noexcept
    {
        if (m_thread.joinable()) return;

        const HWND fg{ GetForegroundWindow() };
        s_targetWindow.store(fg ? fg : GetConsoleWindow(), std::memory_order_relaxed);

        try
        {
            std::atomic<DWORD> readyThreadId{ 0 };
            m_thread = std::thread([&readyThreadId]() {
                MSG msg{};
                PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
                s_hook = SetWindowsHookExW(WH_KEYBOARD_LL, hookProc, GetModuleHandleW(nullptr), 0);
                readyThreadId.store(GetCurrentThreadId(), std::memory_order_release);

                if (!s_hook) return;
                while (GetMessageW(&msg, nullptr, 0, 0) > 0)
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                UnhookWindowsHookEx(s_hook);
                s_hook = nullptr;
            });

            while ((m_threadId = readyThreadId.load(std::memory_order_acquire)) == 0)
            {
                Sleep(1);
            }
        }
        catch (...)
        {
            s_targetWindow.store(nullptr, std::memory_order_relaxed);
            m_threadId = 0;
        }
    }

    void WinCapsEscSwap::stop() noexcept
    {
        s_targetWindow.store(nullptr, std::memory_order_relaxed);
        if (m_threadId != 0)
        {
            PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
            m_threadId = 0;
        }
        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }
#endif

    TerminalGuard*& TerminalGuard::instance() noexcept
    {
        static TerminalGuard* inst{ nullptr };
        return inst;
    }

#ifdef _WIN32
    BOOL WINAPI TerminalGuard::consoleCtrlHandler(DWORD ctrlType) noexcept
    {
        if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_CLOSE_EVENT)
        {
            if (instance()) instance()->restore();
            std::_Exit(130);
        }
        return FALSE;
    }
#else
    void TerminalGuard::signalCleanup(int sig) noexcept
    {
        if (instance()) instance()->restore();
        std::_Exit(128 + sig);
    }
#endif

    void TerminalGuard::enableCapsEscSwap() noexcept
    {
#ifdef _WIN32
        capsEscSwap.start();
#endif
    }

    void TerminalGuard::enable() noexcept
    {
        if (active) return;
        instance() = this;

#ifdef _WIN32
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        setvbuf(stdout, nullptr, _IONBF, 0);

        origStdIn = GetStdHandle(STD_INPUT_HANDLE);
        origStdOut = GetStdHandle(STD_OUTPUT_HANDLE);

        conIn = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        conOut = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);

        HANDLE hIn{ (conIn != INVALID_HANDLE_VALUE) ? conIn : origStdIn };
        HANDLE hOut{ (conOut != INVALID_HANDLE_VALUE) ? conOut : origStdOut };

        if (conIn != INVALID_HANDLE_VALUE) SetStdHandle(STD_INPUT_HANDLE, conIn);
        if (conOut != INVALID_HANDLE_VALUE) SetStdHandle(STD_OUTPUT_HANDLE, conOut);

        originalInCP = GetConsoleCP();
        originalOutCP = GetConsoleOutputCP();
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);

        if (hOut != INVALID_HANDLE_VALUE && hOut != nullptr && GetConsoleMode(hOut, &originalOutMode))
        {
            const DWORD preferredOut{ originalOutMode |
                                      ENABLE_PROCESSED_OUTPUT |
                                      ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                                      DISABLE_NEWLINE_AUTO_RETURN };
            if (!SetConsoleMode(hOut, preferredOut))
            {
                SetConsoleMode(hOut, originalOutMode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
            }
        }

        if (hIn != INVALID_HANDLE_VALUE && hIn != nullptr && GetConsoleMode(hIn, &originalInMode))
        {
            const DWORD preferredIn{ ENABLE_EXTENDED_FLAGS |
                                     ENABLE_VIRTUAL_TERMINAL_INPUT |
                                     ENABLE_WINDOW_INPUT };
            if (!SetConsoleMode(hIn, preferredIn))
            {
                if (!SetConsoleMode(hIn, ENABLE_EXTENDED_FLAGS | ENABLE_VIRTUAL_TERMINAL_INPUT))
                {
                    DWORD fallbackIn{ (originalInMode | ENABLE_EXTENDED_FLAGS | ENABLE_VIRTUAL_TERMINAL_INPUT) &
                                      ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT | ENABLE_QUICK_EDIT_MODE) };
                    SetConsoleMode(hIn, fallbackIn);
                }
            }
            FlushConsoleInputBuffer(hIn);
        }

        SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
#else
        tcgetattr(STDIN_FILENO, &originalTermios);
        termios raw{ originalTermios };
        raw.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | ISIG | IEXTEN);
        raw.c_iflag &= ~static_cast<tcflag_t>(IXON | ICRNL);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);

        std::signal(SIGINT, signalCleanup);
        std::signal(SIGTERM, signalCleanup);
        std::signal(SIGQUIT, signalCleanup);
        std::signal(SIGWINCH, handleSigwinch);
#endif

        writeRawStdout(kEnterSeq);
        active = true;
    }

    void TerminalGuard::restore() noexcept
    {
        if (!active) return;
        active = false;

        writeRawStdout(kExitSeq);

#ifdef _WIN32
        capsEscSwap.stop();

        HANDLE hIn{ (conIn != INVALID_HANDLE_VALUE) ? conIn : origStdIn };
        HANDLE hOut{ (conOut != INVALID_HANDLE_VALUE) ? conOut : origStdOut };

        if (hIn != INVALID_HANDLE_VALUE && hIn != nullptr)
        {
            SetConsoleMode(hIn, originalInMode | ENABLE_EXTENDED_FLAGS);
        }
        if (hOut != INVALID_HANDLE_VALUE && hOut != nullptr)
        {
            SetConsoleMode(hOut, originalOutMode);
        }

        if (conIn != INVALID_HANDLE_VALUE)
        {
            SetStdHandle(STD_INPUT_HANDLE, origStdIn);
            CloseHandle(conIn);
            conIn = INVALID_HANDLE_VALUE;
        }
        if (conOut != INVALID_HANDLE_VALUE)
        {
            SetStdHandle(STD_OUTPUT_HANDLE, origStdOut);
            CloseHandle(conOut);
            conOut = INVALID_HANDLE_VALUE;
        }

        if (originalInCP != 0) SetConsoleCP(originalInCP);
        if (originalOutCP != 0) SetConsoleOutputCP(originalOutCP);
        SetConsoleCtrlHandler(consoleCtrlHandler, FALSE);
#else
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &originalTermios);
#endif
    }

    TerminalGuard::~TerminalGuard()
    {
        restore();
    }
}