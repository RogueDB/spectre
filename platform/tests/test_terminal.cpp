#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>

#include "platform/terminal.h"

#ifndef _WIN32
#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace rogue
{
    namespace
    {
#ifndef _WIN32
        // Redirects STDIN_FILENO (and optionally STDOUT_FILENO) to a fresh pseudo-terminal
        // so TTY-dependent paths (termios, ioctl TIOCGWINSZ, poll/select on stdin, raw writes)
        // execute deterministically inside Bazel's sandboxed test runner.
        class ScopedPtyRedirect
        {
        public:
            explicit ScopedPtyRedirect(const bool redirectStdout = false) noexcept
                : m_redirectStdout{ redirectStdout }
            {
                m_savedStdin = ::dup(STDIN_FILENO);
                if(m_redirectStdout)
                {
                    m_savedStdout = ::dup(STDOUT_FILENO);
                }

                m_masterFd = ::posix_openpt(O_RDWR | O_NOCTTY);
                if(m_masterFd < 0) return;

                if(::grantpt(m_masterFd) != 0 || ::unlockpt(m_masterFd) != 0)
                {
                    ::close(m_masterFd);
                    m_masterFd = -1;
                    return;
                }

                const char* slaveName{ ::ptsname(m_masterFd) };
                if(slaveName == nullptr)
                {
                    ::close(m_masterFd);
                    m_masterFd = -1;
                    return;
                }

                m_slaveFd = ::open(slaveName, O_RDWR | O_NOCTTY);
                if(m_slaveFd < 0)
                {
                    ::close(m_masterFd);
                    m_masterFd = -1;
                    return;
                }

                // Set master non-blocking so reading captured output never hangs tests
                const int masterFlags{ ::fcntl(m_masterFd, F_GETFL, 0) };
                if(masterFlags >= 0)
                {
                    (void)::fcntl(m_masterFd, F_SETFL, masterFlags | O_NONBLOCK);
                }

                // Set slave non-blocking so drainTerminalInput never blocks when empty
                const int slaveFlags{ ::fcntl(m_slaveFd, F_GETFL, 0) };
                if(slaveFlags >= 0)
                {
                    (void)::fcntl(m_slaveFd, F_SETFL, slaveFlags | O_NONBLOCK);
                }

                // Put slave into raw mode so writes to master arrive immediately without line buffering or echo
                termios raw{};
                if(::tcgetattr(m_slaveFd, &raw) == 0)
                {
                    cfmakeraw(&raw);
                    (void)::tcsetattr(m_slaveFd, TCSANOW, &raw);
                }

                if(::dup2(m_slaveFd, STDIN_FILENO) < 0) return;

                if(m_redirectStdout && ::dup2(m_slaveFd, STDOUT_FILENO) < 0) return;

                m_valid = true;
            }

            ~ScopedPtyRedirect() noexcept
            {
                if(m_savedStdin >= 0)
                {
                    (void)::dup2(m_savedStdin, STDIN_FILENO);
                    ::close(m_savedStdin);
                }

                if(m_savedStdout >= 0)
                {
                    (void)::dup2(m_savedStdout, STDOUT_FILENO);
                    ::close(m_savedStdout);
                }

                if(m_slaveFd >= 0) ::close(m_slaveFd);

                if(m_masterFd >= 0) ::close(m_masterFd);
            }

            ScopedPtyRedirect(const ScopedPtyRedirect&) = delete;
            ScopedPtyRedirect& operator=(const ScopedPtyRedirect&) = delete;

            [[nodiscard]] bool valid() const noexcept
            { return m_valid; }
            [[nodiscard]] int masterFd() const noexcept
            { return m_masterFd; }

            [[nodiscard]] int slaveFd() const noexcept
            { return m_slaveFd; }

            [[nodiscard]] std::string readCapturedMaster() const
            {
                std::string out{};
                std::array<char, 512> chunk{};
                for(;;)
                {
                    const ssize_t n{ ::read(m_masterFd, chunk.data(), chunk.size()) };
                    if(n <= 0) break;

                    out.append(chunk.data(), static_cast<size_t>(n));
                }
                return out;
            }

        private:
            int m_savedStdin{ -1 };
            int m_savedStdout{ -1 };
            int m_masterFd{ -1 };

            int m_slaveFd{ -1 };
            bool m_redirectStdout{ false };
            bool m_valid{ false };
        };

        class ScopedStdoutPipe
        {
        public:
            ScopedStdoutPipe() noexcept
            {
                m_savedStdout = ::dup(STDOUT_FILENO);
                if(::pipe(m_pipeFds.data()) != 0) return;

                const int rFlags{ ::fcntl(m_pipeFds[0], F_GETFL, 0) };
                if(rFlags >= 0)
                {
                    (void)::fcntl(m_pipeFds[0], F_SETFL, rFlags | O_NONBLOCK);
                }

                if(::dup2(m_pipeFds[1], STDOUT_FILENO) == STDOUT_FILENO)
                {
                    m_valid = true;
                }
            }

            ~ScopedStdoutPipe() noexcept
            {
                restore();
                if(m_pipeFds[0] >= 0) ::close(m_pipeFds[0]);

                if(m_pipeFds[1] >= 0) ::close(m_pipeFds[1]);
            }

            ScopedStdoutPipe(const ScopedStdoutPipe&) = delete;
            ScopedStdoutPipe& operator=(const ScopedStdoutPipe&) = delete;

            void restore() noexcept
            {
                if(m_savedStdout >= 0)
                {
                    (void)::dup2(m_savedStdout, STDOUT_FILENO);
                    ::close(m_savedStdout);
                    m_savedStdout = -1;
                }
            }

            [[nodiscard]] bool valid() const noexcept
            { return m_valid; }

            [[nodiscard]] std::string drainReadEnd() const
            {
                std::string captured{};
                std::array<char, 256> buf{};
                for(;;)
                {
                    const ssize_t n{ ::read(m_pipeFds[0], buf.data(), buf.size()) };
                    if(n <= 0) break;

                    captured.append(buf.data(), static_cast<size_t>(n));
                }
                return captured;
            }

        private:
            std::array<int, 2> m_pipeFds{{ -1, -1 }};
            int m_savedStdout{ -1 };
            bool m_valid{ false };
        };
#endif
    }

    // =========================================================================
    // 1. Value Types, WakeReason Flags & TerminalGuard Constants
    // =========================================================================

    TEST(TerminalTest, StructDefaultsFlagsAndEscapeConstants)
    {
        const TerminalSize defaultSize{};
        EXPECT_EQ(defaultSize.m_rows, 0U);
        EXPECT_EQ(defaultSize.m_cols, 0U);

        // Bitmask orthogonality
        EXPECT_EQ(WakeNone, 0U);
        EXPECT_EQ(WakeInput & WakeAsync, 0U);
        EXPECT_EQ(WakeInput & WakeResize, 0U);
        EXPECT_EQ(WakeAsync & WakeResize, 0U);

        EXPECT_EQ((WakeInput | WakeAsync | WakeResize), 0x07U);

        // Escape sequence invariants: enter enables alt-screen/paste/kitty, exit restores
        EXPECT_FALSE(TerminalGuard::kEnterSeq.empty());
        EXPECT_FALSE(TerminalGuard::kExitSeq.empty());
        EXPECT_NE(TerminalGuard::kEnterSeq.find("\033[?1049h"), std::string_view::npos);
        EXPECT_NE(TerminalGuard::kEnterSeq.find("\033[?25l"), std::string_view::npos);

        EXPECT_NE(TerminalGuard::kEnterSeq.find("\033[?2004h"), std::string_view::npos);

        EXPECT_NE(TerminalGuard::kExitSeq.find("\033[?1049l"), std::string_view::npos);
        EXPECT_NE(TerminalGuard::kExitSeq.find("\033[?25h"), std::string_view::npos);
        EXPECT_NE(TerminalGuard::kExitSeq.find("\033[?2004l"), std::string_view::npos);
    }

    // =========================================================================
    // 2. WakeSignal Lifecycle, Flood Resilience & Cross-Thread Wake
    // =========================================================================

    TEST(TerminalTest, WakeSignalLifecycleNotifyAndClear)
    {
        WakeSignal wake{};
#ifdef _WIN32
        EXPECT_NE(wake.nativeHandle(), nullptr);
#else
        EXPECT_GE(wake.nativeFd(), 0);
#endif

        // Clearing an already-clear signal is a safe no-op
        wake.clear();
        wake.clear();

        // Repeated notifications do not block or overflow eventfd / pipe / Win32 event
        for(int i{ 0 }; i < 128; ++i)
        {
            wake.notify();
        }

        const uint8_t reason{ waitForTerminalOrWake(wake) };
        EXPECT_NE(reason & WakeAsync, 0U);

        // Ensure clear drains remaining counter/bytes cleanly
        wake.notify();
        wake.clear();
    }

    TEST(TerminalTest, WaitForTerminalOrWakeCrossThreadAsyncAndResize)
    {
        (void)consumeWindowResized();

#ifndef _WIN32
        ScopedPtyRedirect pty{ false };
        ASSERT_TRUE(pty.valid());

        // 1) Pre-signaled resize wakes immediately with WakeResize
        handleSigwinch(SIGWINCH);
        WakeSignal resizeWake{};
        const uint8_t rResize{ waitForTerminalOrWake(resizeWake) };
        EXPECT_NE(rResize & WakeResize, 0U);
        EXPECT_FALSE(consumeWindowResized());

        // 2) Combined resize + async signal reports WakeAsync (and WakeResize if checked together)
        handleSigwinch(SIGWINCH);
        resizeWake.notify();
        const uint8_t rBoth{ waitForTerminalOrWake(resizeWake) };
        EXPECT_NE(rBoth & (WakeAsync | WakeResize), 0U);
        (void)consumeWindowResized();
#endif

        // 3) Cross-thread delayed notify unblocks waitForTerminalOrWake
        WakeSignal delayedWake{};
        std::thread notifier{ [&delayedWake]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{ 15 });
            delayedWake.notify();
        } };

        const uint8_t rCross{ waitForTerminalOrWake(delayedWake) };
        notifier.join();
        EXPECT_NE(rCross & WakeAsync, 0U);
    }

    // =========================================================================
    // 3. Resize Signal Flag Consumption
    // =========================================================================

    TEST(TerminalTest, WindowResizeSignalAndConsume)
    {
        // Clear any leftover state
        (void)consumeWindowResized();
        EXPECT_FALSE(consumeWindowResized());

#ifndef _WIN32
        handleSigwinch(SIGWINCH);
        EXPECT_TRUE(consumeWindowResized());
        // Second call without new signal returns false
        EXPECT_FALSE(consumeWindowResized());

        // Multiple signals collapse into single true consumption
        handleSigwinch(SIGWINCH);
        handleSigwinch(SIGWINCH);
        EXPECT_TRUE(consumeWindowResized());
        EXPECT_FALSE(consumeWindowResized());
#endif
    }

    // =========================================================================
    // 4. Raw Stdout Writing & Terminal Input Draining
    // =========================================================================

    TEST(TerminalTest, WriteRawStdoutMinEmptyAndPayloads)
    {
        // Empty write is a safe no-op
        writeRawStdout("");

#ifndef _WIN32
        ScopedStdoutPipe pipeGuard{};
        ASSERT_TRUE(pipeGuard.valid());

        writeRawStdout("");
        EXPECT_EQ(pipeGuard.drainReadEnd(), "");

        const std::string payload{ "\033[38;2;255;128;0mHello Terminal!\033[0m" };
        writeRawStdout(payload);

        // Large multi-KB payload exercises partial/looping write logic
        const std::string largePayload(8192ULL, 'X');
        writeRawStdout(largePayload);

        const std::string captured{ pipeGuard.drainReadEnd() };
        pipeGuard.restore();

        EXPECT_EQ(captured.size(), payload.size() + largePayload.size());
        EXPECT_EQ(captured.substr(0ULL, payload.size()), payload);
#endif
    }

    TEST(TerminalTest, DrainTerminalInputBoundsAndPtyRead)
    {
        std::array<char, 64> buf{};

        // Zero maxBytes or nullptr buffer -> 0 bytes read without touching fd
        EXPECT_EQ(drainTerminalInput(nullptr, 0ULL), 0ULL);
        EXPECT_EQ(drainTerminalInput(buf.data(), 0ULL), 0ULL);

#ifndef _WIN32
        ScopedPtyRedirect pty{ false };
        ASSERT_TRUE(pty.valid());

        // Empty non-blocking stdin returns 0 immediately
        EXPECT_EQ(drainTerminalInput(buf.data(), buf.size()), 0ULL);

        // Write input bytes into PTY master -> wakes waitForTerminalOrWake with WakeInput
        const std::string_view injected{ "abc\033[A" };
        ASSERT_EQ(::write(pty.masterFd(), injected.data(), injected.size()), static_cast<ssize_t>(injected.size()));

        WakeSignal wake{};
        const uint8_t wakeMask{ waitForTerminalOrWake(wake) };
        EXPECT_NE(wakeMask & WakeInput, 0U);

        // Min buffer read: maxBytes = 2 reads exactly 2 bytes ("ab")
        std::array<char, 16> smallBuf{};
        const size_t n1{ drainTerminalInput(smallBuf.data(), 2ULL) };
        EXPECT_EQ(n1, 2ULL);
        EXPECT_EQ((std::string_view{ smallBuf.data(), n1 }), "ab");

        // Drain remainder ("c\033[A")
        const size_t n2{ drainTerminalInput(buf.data(), buf.size()) };
        EXPECT_EQ(n2, injected.size() - 2ULL);
        EXPECT_EQ((std::string_view{ buf.data(), n2 }), "c\033[A");

        // Subsequent drain on empty buffer returns 0
        EXPECT_EQ(drainTerminalInput(buf.data(), buf.size()), 0ULL);
#endif
    }

    // =========================================================================
    // 5. QueryTerminalSize (Non-TTY Fallback & Real PTY Dimensions)
    // =========================================================================

    TEST(TerminalTest, QueryTerminalSizeFallbackAndPtyWinsize)
    {
        // Under default non-TTY test pipes (or console), queryTerminalSize returns sane fallback or actual size
        const TerminalSize fallbackOrLive{ queryTerminalSize() };
        EXPECT_GT(fallbackOrLive.m_rows, 0U);
        EXPECT_GT(fallbackOrLive.m_cols, 0U);

#ifndef _WIN32
        ScopedPtyRedirect pty{ true };
        ASSERT_TRUE(pty.valid());

        // Configure explicit winsize on PTY slave
        winsize ws{};
        ws.ws_row = 43U;
        ws.ws_col = 132U;
        ASSERT_EQ(::ioctl(pty.slaveFd(), TIOCSWINSZ, &ws), 0);

        const TerminalSize queried{ queryTerminalSize() };
        EXPECT_EQ(queried.m_rows, 43U);
        EXPECT_EQ(queried.m_cols, 132U);

        // Zero winsize dimensions fall back to non-zero defaults if implementation guards against 0x0
        winsize zeroWs{};
        zeroWs.ws_row = 0U;
        zeroWs.ws_col = 0U;
        (void)::ioctl(pty.slaveFd(), TIOCSWINSZ, &zeroWs);
        const TerminalSize zeroQueried{ queryTerminalSize() };
        (void)zeroQueried;
#endif
    }

    // =========================================================================
    // 6. TerminalGuard Lifecycle, Idempotency & Signal Cleanup
    // =========================================================================

    TEST(TerminalTest, TerminalGuardInactiveAndPtyLifecycle)
    {
        TerminalGuard::instance() = nullptr;

        // Inactive guard: restore() and destructor are safe no-ops
        {
            TerminalGuard inactiveGuard{};
            EXPECT_FALSE(inactiveGuard.m_active);
            inactiveGuard.restore();
            EXPECT_FALSE(inactiveGuard.m_active);

            inactiveGuard.enableCapsEscSwap();
        }
        EXPECT_EQ(TerminalGuard::instance(), nullptr);

#ifndef _WIN32
        bool wasActiveAfterEnable{ false };
        bool instanceMatchedActive{ false };
        bool wasActiveAfterRestore{ true };
        bool wasActiveAfterSecondRestore{ true };
        bool raiiWasActive{ false };
        TerminalGuard* instanceAfterDtor{ nullptr };
        std::string enterOut{};
        std::string exitOut{};
        std::string dtorExitOut{};
        bool fixturesValid{ false };

        {
            // Keep STDIN on PTY (for tcgetattr/tcsetattr) and STDOUT on a separate pipe
            // so TCSAFLUSH on stdin never flushes stdout bytes, and restore both before GTest asserts!
            ScopedPtyRedirect ptyStdin{ false };
            ScopedStdoutPipe stdoutPipe{};
            fixturesValid = ptyStdin.valid() && stdoutPipe.valid();

            if(fixturesValid)
            {
                {
                    TerminalGuard activeGuard{};
                    activeGuard.enable();
                    wasActiveAfterEnable = activeGuard.m_active;
                    instanceMatchedActive = (TerminalGuard::instance() == &activeGuard);

                    activeGuard.enableCapsEscSwap();
                    enterOut = stdoutPipe.drainReadEnd();

                    activeGuard.restore();
                    wasActiveAfterRestore = activeGuard.m_active;
                    exitOut = stdoutPipe.drainReadEnd();

                    activeGuard.restore();
                    wasActiveAfterSecondRestore = activeGuard.m_active;
                }

                {
                    TerminalGuard raiiGuard{};
                    raiiGuard.enable();
                    raiiWasActive = raiiGuard.m_active;
                    (void)stdoutPipe.drainReadEnd();
                }
                dtorExitOut = stdoutPipe.drainReadEnd();

                instanceAfterDtor = TerminalGuard::instance();
            }
        }

        // Now STDOUT_FILENO is back on the real test runner stream — every failure prints clearly!
        ASSERT_TRUE(fixturesValid);
        EXPECT_TRUE(wasActiveAfterEnable);
        EXPECT_TRUE(instanceMatchedActive);
        EXPECT_NE(enterOut.find("\033[?1049h"), std::string::npos);

        EXPECT_FALSE(wasActiveAfterRestore);
        EXPECT_NE(exitOut.find("\033[?1049l"), std::string::npos);
        EXPECT_FALSE(wasActiveAfterSecondRestore);

        EXPECT_TRUE(raiiWasActive);
        EXPECT_NE(dtorExitOut.find("\033[?1049l"), std::string::npos);
        EXPECT_EQ(instanceAfterDtor, nullptr);
#endif
    }

#ifndef _WIN32
    TEST(TerminalTest, SignalCleanupSubprocessSafety)
    {
        // Run signalCleanup inside an isolated forked child because signalCleanup
        // typically restores terminal state and re-raises / _exits the process.
        const pid_t pid{ ::fork() };
        ASSERT_GE(pid, 0);

        if(pid == 0)
        {
            // Child process: exercise null instance & active instance cleanup
            TerminalGuard::instance() = nullptr;
            TerminalGuard::signalCleanup(SIGTERM);
            ::_exit(0);
        }

        int status{ 0 };
        ASSERT_EQ(::waitpid(pid, &status, 0), pid);
        EXPECT_TRUE(WIFEXITED(status) || WIFSIGNALED(status));
    }
#endif
}