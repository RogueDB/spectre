#include <algorithm>
#include <array>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <atomic>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <thread>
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

#ifdef _WIN32
    struct WinCapsEscSwap
    {
        static inline std::atomic<HWND> s_targetWindow{ nullptr };
        static inline HHOOK s_hook{ nullptr };
        DWORD m_threadId{ 0 };
        std::thread m_thread{};

        static void sendKey(const WORD vk, const bool keyUp) noexcept
        {
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
            in.ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
            SendInput(1, &in, sizeof(INPUT));
        }

        static LRESULT CALLBACK hookProc(const int code, const WPARAM wParam, const LPARAM lParam) noexcept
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
                            return 1; // Suppress OS Caps Lock toggle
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

        void start() noexcept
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

        void stop() noexcept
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
            capsEscSwap.start();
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

        ~TerminalGuard()
        {
            restore();
        }
    };

    void bulkInsertPasteChunk(rogue::Compositor& compositor, const std::string_view rawChunk)
    {
        if (rawChunk.empty()) return;

        rogue::Workspace& ws{ compositor.getActiveWorkspace() };
        if (!ws.getLease().canUserEdit())
        {
            ws.requestUserControl();
            return;
        }

        rogue::Window& win{ ws.getActiveWindow() };
        rogue::Buffer& buf{ win.getDocument() };

        if (ws.isCompletionPopupActive()) ws.dismissCompletionPopup();
        if (!ws.m_pendingEdit.m_active || ws.m_pendingEdit.m_buffer != &buf)
        {
            ws.beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'i' });
        }

        std::string normalized;
        normalized.reserve(rawChunk.size());
        for (size_t i{ 0ULL }; i < rawChunk.size(); ++i)
        {
            const unsigned char ch{ static_cast<unsigned char>(rawChunk[i]) };
            if (ch == '\r')
            {
                normalized.push_back('\n');
                if ((i + 1ULL) < rawChunk.size() && rawChunk[i + 1ULL] == '\n') ++i;
            }
            else if (ch == '\n' || ch == '\t' || ch >= 0x20U)
            {
                if (ch != 0x7FU) normalized.push_back(static_cast<char>(ch));
            }
        }

        if (normalized.empty()) return;

        const size_t pos{ std::min(win.m_cursorIndex, buf.m_data.logicalSize()) };
        buf.m_data.moveCursor(pos);
        buf.m_data.insert(normalized);
        win.m_cursorIndex = pos + normalized.size();
        buf.m_data.moveCursor(win.m_cursorIndex);
        buf.markModified();
    }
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
    std::array<char, 4096> inputBuffer{};
    std::string pendingInput{};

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
            pendingInput.append(inputBuffer.data(), bytesRead);
            std::string_view sequence{ pendingInput };
            rogue::User& user{ compositor.getUser() };

            while (!sequence.empty() && running)
            {
                // If a read chunk ends mid-way through "\033[200~" or "\033[201~", wait for the next read
                if (sequence.size() < 6ULL && sequence[0] == '\x1B')
                {
                    constexpr std::string_view kPasteStart{ "\033[200~" };
                    constexpr std::string_view kPasteEnd{ "\033[201~" };
                    if (kPasteStart.starts_with(sequence) || kPasteEnd.starts_with(sequence))
                    {
                        break;
                    }
                }

                // Fast path: bulk-insert bracketed paste chunks directly into the active buffer
                if (user.m_input.isInBracketedPaste() &&
                    user.m_mode == rogue::Mode::Insert &&
                    !compositor.getActiveWorkspace().getActiveWindow().hasMultipleCursors())
                {
                    constexpr std::string_view kPasteEnd{ "\033[201~" };
                    const size_t endPos{ sequence.find(kPasteEnd) };
                    if (endPos != std::string_view::npos)
                    {
                        if (endPos > 0ULL)
                        {
                            bulkInsertPasteChunk(compositor, sequence.substr(0ULL, endPos));
                            sequence.remove_prefix(endPos);
                        }
                        // Fall through to user.m_input.parse() below so it consumes "\033[201~"
                        // and clears m_inBracketedPaste.
                    }
                    else
                    {
                        // Keep a trailing partial "\033[201~" prefix in pendingInput for the next read
                        size_t safeLen{ sequence.size() };
                        const size_t tailCheck{ std::min<size_t>(sequence.size(), kPasteEnd.size() - 1ULL) };
                        for (size_t k{ tailCheck }; k > 0ULL; --k)
                        {
                            if (kPasteEnd.starts_with(sequence.substr(sequence.size() - k)))
                            {
                                safeLen = sequence.size() - k;
                                break;
                            }
                        }

                        if (safeLen > 0ULL)
                        {
                            bulkInsertPasteChunk(compositor, sequence.substr(0ULL, safeLen));
                            sequence.remove_prefix(safeLen);
                        }
                        break;
                    }
                }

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

            pendingInput.assign(sequence.data(), sequence.size());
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

        if (!compositor.getUser().m_input.isInBracketedPaste())
        {
            session.tickAutosave(compositor);
            activeWorkspace.renderWindows();
            compositor.compositeAndPresent();
        }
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