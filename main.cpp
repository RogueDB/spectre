#include <array>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <windows.h>
#else
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "actor/input.h"
#include "commands/editor_commands.h"
#include "commands/menu_dispatch.h"
#include "compositor/compositor.h"
#include "compositor/session.h"

namespace
{
    struct TerminalSize
    {
        uint32_t rows{ 0U };
        uint32_t cols{ 0U };
    };

#ifdef _WIN32
    volatile bool g_windowResized{ false };
#else
    volatile std::sig_atomic_t g_windowResized{ 0 };
    void handleSigwinch(int) noexcept { g_windowResized = 1; }
#endif

    void ensureWorkspaceIndexed(rogue::Workspace& ws)
    {
        if (ws.backgroundIndexer().workspaceRoot().empty())
        {
            ws.startSymbolIndexing(ws.activeDirectory());
        }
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

    [[nodiscard]] TerminalSize queryTerminalSize() noexcept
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

    [[nodiscard]] size_t readTerminalBytes(char* buffer, const size_t maxBytes, const int timeoutMs) noexcept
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

        std::array<INPUT_RECORD, 64> records{};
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

            // Accept key-down events, plus ConPTY-synthesized VT packet characters (wVirtualKeyCode == 0)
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
#else
        termios originalTermios{};
#endif
        bool active{ false };

        static constexpr std::string_view kEnterSeq{
            "\033[?1049h"
            "\033[?25l"
            "\033[>1u"
        };

        static constexpr std::string_view kExitSeq{
            "\033[0m"
            "\033[<u"
            "\033[?25h"
            "\033[?1049l"
        };

        static TerminalGuard*& instance() noexcept
        {
            static TerminalGuard* inst{ nullptr };
            return inst;
        }

#ifdef _WIN32
        static BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) noexcept
        {
            if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_CLOSE_EVENT)
            {
                if (instance()) instance()->restore();
                std::_Exit(130);
            }
            return FALSE;
        }
#else
        static void signalCleanup(int sig) noexcept
        {
            if (instance()) instance()->restore();
            std::_Exit(128 + sig);
        }
#endif

        void enable() noexcept
        {
            if (active) return;
            instance() = this;

#ifdef _WIN32
            _setmode(_fileno(stdin), _O_BINARY);
            _setmode(_fileno(stdout), _O_BINARY);
            setvbuf(stdout, nullptr, _IONBF, 0);

            origStdIn = GetStdHandle(STD_INPUT_HANDLE);
            origStdOut = GetStdHandle(STD_OUTPUT_HANDLE);

            // Bind directly to CONIN$ and CONOUT$ and point STD_INPUT_HANDLE / STD_OUTPUT_HANDLE
            // at them so Compositor::flushToTerminal() writes straight to the active console buffer.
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
                // Include ENABLE_EXTENDED_FLAGS explicitly so disabling QuickEdit/InsertMode never triggers ERROR_INVALID_PARAMETER!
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

        void restore() noexcept
        {
            if (!active) return;
            active = false;

            writeRawStdout(kExitSeq);

#ifdef _WIN32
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

        ~TerminalGuard()
        {
            restore();
        }
    };
}

int main()
{
    TerminalGuard termGuard;
    termGuard.enable();

    rogue::Compositor compositor{};
    rogue::Buffer scratchPreview{};
    compositor.getActiveWorkspace().populateDefaultHelpBuffer();

    rogue::Session session{ rogue::Session::kDefaultFileName };
    const rogue::SessionLoadResult loadResult{ session.load(compositor) };
    rogue::Workspace& initWs{ compositor.getActiveWorkspace() };
    if (initWs.getDefaultBuffer().m_data.empty())
    {
        initWs.populateDefaultHelpBuffer();
    }
    compositor.getUser().syncTagsWithBuffers(initWs.m_openBuffers, &initWs.getDefaultBuffer());

    for (const auto& wsPtr : compositor.m_workspaces)
    {
        if (wsPtr)
        {
            ensureWorkspaceIndexed(*wsPtr);
        }
    }

    if (!loadResult.m_warnings.empty())
    {
        rogue::Session::presentWarningsPopup(compositor, loadResult.m_warnings);
    }

    TerminalSize size{ queryTerminalSize() };
    compositor.resize(size.rows, size.cols);
    compositor.getActiveWorkspace().calculateLayout(0U, 0U, size.cols, size.rows);
    compositor.getActiveWorkspace().renderWindows();
    compositor.compositeAndPresent();

    bool running{ true };
    std::array<char, 256> inputBuffer{};

    while (running)
    {
#ifndef _WIN32
        const bool checkResize{ g_windowResized != 0 };
        if (checkResize) g_windowResized = 0;
#else
        const bool checkResize{ true };
        g_windowResized = false;
#endif
        if (checkResize)
        {
            const TerminalSize currentSize{ queryTerminalSize() };
            if (currentSize.rows != size.rows || currentSize.cols != size.cols)
            {
                size = currentSize;
                compositor.resize(size.rows, size.cols);
                compositor.getActiveWorkspace().calculateLayout(0U, 0U, size.cols, size.rows);
            }
        }

        const size_t bytesRead{ readTerminalBytes(inputBuffer.data(), inputBuffer.size(), 16) };
        if (bytesRead > 0ULL)
        {
            std::string_view sequence{ inputBuffer.data(), bytesRead };
            rogue::User& user{ compositor.getUser() };

            while (!sequence.empty() && running)
            {
                rogue::Mode effectiveMode{ user.m_mode };
                if (user.m_mode == rogue::Mode::Menu)
                {
                    if (compositor.m_graphMenuOpen)
                    {
                        effectiveMode = compositor.m_graphMenu.m_filterMode ? rogue::Mode::Insert : rogue::Mode::Menu;
                    }
                    else
                    {
                        effectiveMode = (compositor.getActiveMenu().m_model.m_mode == rogue::InputMode::Insert)
                            ? rogue::Mode::Insert
                            : rogue::Mode::Normal;
                    }
                }

                const size_t prevSize{ sequence.size() };
                const rogue::MultiCommand command{ user.m_input.parse(sequence, effectiveMode) };

                if (command.m_action == rogue::Action::Quit)
                {
                    user.m_macros.stopRecording();
                }

                if (command.m_action != rogue::Action::None)
                {
                    if (user.m_mode == rogue::Mode::Menu)
                    {
                        rogue::handleMenuCommand(compositor, command, scratchPreview);
                    }
                    else
                    {
                        rogue::Workspace& ws{ compositor.getActiveWorkspace() };
                        if (ws.getLease().canUserEdit())
                        {
                            rogue::executeEditorCommand(compositor, command, running, scratchPreview);
                        }
                        else
                        {
                            ws.requestUserControl();
                        }
                    }
                }

                if (sequence.size() == prevSize)
                {
                    sequence.remove_prefix(1ULL);
                }
            }
        }

        rogue::Workspace& activeWorkspace{ compositor.getActiveWorkspace() };
        ensureWorkspaceIndexed(activeWorkspace);

        if (activeWorkspace.getLease().canAgentEdit() && activeWorkspace.getAgent())
        {
            rogue::Agent* agent{ activeWorkspace.getAgent() };
            if (activeWorkspace.getLease().isReturnRequested() || !agent->hasPendingWork())
            {
                activeWorkspace.completeAgentHandBack();
            }
            else
            {
                agent->stepOneEdit();
            }
        }

        session.tickAutosave(compositor);
        activeWorkspace.renderWindows();
        compositor.compositeAndPresent();
    }

    for (const auto& wsPtr : compositor.m_workspaces)
    {
        if (!wsPtr) continue;
        if (wsPtr->m_pendingEdit.m_active && wsPtr->m_pendingEdit.m_buffer)
        {
            wsPtr->commitEditCapture(*wsPtr->m_pendingEdit.m_buffer);
        }
        wsPtr->autoSaveAllBuffers();
    }

    session.save(compositor);
    return 0;
}
