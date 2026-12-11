#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "terminal/terminal_process.h"

namespace rogue
{
    namespace
    {
        class TempTerminalDir
        {
        public:
            TempTerminalDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_terminal_process_tests" };
                std::filesystem::create_directories(base);
                m_root = base / "ws";
                std::filesystem::remove_all(m_root);

                std::filesystem::create_directories(m_root);
            }

            ~TempTerminalDir()
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_root, ec);
            }

            [[nodiscard]] const std::filesystem::path& root() const noexcept
            {
                return m_root;
            }

        private:
            std::filesystem::path m_root{};
        };

        [[nodiscard]] bool readUntilContains(
            TerminalProcess& proc,
            std::string& accumulated,
            const std::string_view needle,
            const std::chrono::milliseconds timeout = std::chrono::milliseconds{ 3000 })
        {
            const auto deadline{ std::chrono::steady_clock::now() + timeout };
            std::string chunk{};

            while(std::chrono::steady_clock::now() < deadline)
            {
                chunk.clear();
                if(proc.readOutput(chunk) > 0ULL)
                {
                    accumulated += chunk;
                    if(accumulated.find(needle) != std::string::npos)
                    {
                        return true;
                    }
                }
                else
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{ 15 });
                }
            }
            return accumulated.find(needle) != std::string::npos;
        }

        [[nodiscard]] bool waitUntilDead(TerminalProcess& proc, const std::chrono::milliseconds timeout = std::chrono::milliseconds{ 3000 })
        {
            const auto deadline{ std::chrono::steady_clock::now() + timeout };
            std::string drain{};
            while(std::chrono::steady_clock::now() < deadline)
            {
                drain.clear();
                (void)proc.readOutput(drain);
                if(!proc.isAlive())
                {
                    return true;
                }

                std::this_thread::sleep_for(std::chrono::milliseconds{ 15 });
            }
            return !proc.isAlive();
        }
    }

    // =========================================================================
    // 1. Unstarted / Default State & Safe No-Ops
    // =========================================================================

    TEST(TerminalProcessTest, DefaultUnstartedStateAndInvalidOps)
    {
        TerminalProcess proc{};

        EXPECT_FALSE(proc.isStarted());
        EXPECT_FALSE(proc.isAlive());
        EXPECT_TRUE(proc.shellCommand().empty());
        EXPECT_TRUE(proc.isPosixShell());

#ifdef _WIN32
        EXPECT_EQ(proc.stdoutNativeHandle(), nullptr);
#else
        EXPECT_EQ(proc.stdoutNativeFd(), -1);
#endif

        std::string out{ "untouched" };
        EXPECT_EQ(proc.readOutput(out), 0ULL);
        EXPECT_EQ(out, "untouched");

        EXPECT_FALSE(proc.writeInput("echo hello\n"));
        EXPECT_FALSE(proc.writeInput(""));
        EXPECT_FALSE(proc.sendInterrupt());

        // Idempotent terminate on unstarted process
        proc.terminate();
        proc.terminate();
        EXPECT_FALSE(proc.isStarted());
        EXPECT_FALSE(proc.isAlive());
    }

    // =========================================================================
    // 2. Start, Live I/O, Empty Write & Clean Exit
    // =========================================================================

    TEST(TerminalProcessTest, StartWriteReadAndCleanExit)
    {
        TempTerminalDir ws{};
        TerminalProcess proc{};

        ASSERT_TRUE(proc.start(ws.root().string(), 24U, 80U));
        EXPECT_TRUE(proc.isStarted());
        EXPECT_TRUE(proc.isAlive());
        EXPECT_FALSE(proc.shellCommand().empty());

#ifdef _WIN32
        EXPECT_NE(proc.stdoutNativeHandle(), nullptr);
#else
        EXPECT_GE(proc.stdoutNativeFd(), 0);
#endif

        // Write a marker command and verify it echoes back through stdout pipe
        ASSERT_TRUE(proc.writeInput("echo ROGUE_PROC_OK_42\n"));
        std::string output{};
        EXPECT_TRUE(readUntilContains(proc, output, "ROGUE_PROC_OK_42"));

        // Empty write on a live process must not fail fatally or kill the shell
        (void)proc.writeInput("");
        EXPECT_TRUE(proc.isAlive());

        // Clean exit
        ASSERT_TRUE(proc.writeInput("exit\n"));
        EXPECT_TRUE(waitUntilDead(proc));
        EXPECT_FALSE(proc.isAlive());

        proc.terminate();
        EXPECT_FALSE(proc.isAlive());
    }

    // =========================================================================
    // 3. Min, Max & Invalid Start Parameters
    // =========================================================================

    TEST(TerminalProcessTest, StartMinMaxAndEdgeWorkingDirs)
    {
        // Min dimensions (0x0) and empty workingDir
        {
            TerminalProcess proc{};
            if(proc.start("", 0U, 0U))
            {
                EXPECT_TRUE(proc.isStarted());
                proc.terminate();
                EXPECT_FALSE(proc.isAlive());
            }
        }

        // Large dimensions
        {
            TerminalProcess proc{};
            ASSERT_TRUE(proc.start(".", 500U, 500U));
            EXPECT_TRUE(proc.isAlive());
            proc.terminate();

            EXPECT_FALSE(proc.isAlive());
        }

        // Nonexistent working directory: must either fail cleanly or fall back safely
        {
            TerminalProcess proc{};
            const bool started{ proc.start("/nonexistent/rogue/terminal/dir/xyz", 24U, 80U) };
            if(started)
            {
                proc.terminate();
            }

            EXPECT_FALSE(proc.isAlive());
        }
    }

    // =========================================================================
    // 4. Interrupt & Idempotent Terminate
    // =========================================================================

    TEST(TerminalProcessTest, SendInterruptAndTerminate)
    {
        TempTerminalDir ws{};
        TerminalProcess proc{};
        ASSERT_TRUE(proc.start(ws.root().string(), 24U, 80U));

        // Interrupt a running shell (must not crash)
        EXPECT_TRUE(proc.sendInterrupt());

        // Terminate twice (idempotent) and verify handles/fds are released
        proc.terminate();
        proc.terminate();
        EXPECT_FALSE(proc.isAlive());
#ifdef _WIN32
        EXPECT_EQ(proc.stdoutNativeHandle(), nullptr);
#else
        EXPECT_EQ(proc.stdoutNativeFd(), -1);
#endif
    }

    // =========================================================================
    // 5. Move Constructor, Move Assignment & Self-Move
    // =========================================================================

    TEST(TerminalProcessTest, MoveSemanticsTransferOwnershipCleanly)
    {
        TempTerminalDir ws{};
        TerminalProcess orig{};
        ASSERT_TRUE(orig.start(ws.root().string(), 24U, 80U));

        // Move construct
        TerminalProcess moved{ std::move(orig) };
        EXPECT_FALSE(orig.isStarted());
        EXPECT_FALSE(orig.isAlive());
#ifdef _WIN32
        EXPECT_EQ(orig.stdoutNativeHandle(), nullptr);
        EXPECT_NE(moved.stdoutNativeHandle(), nullptr);
#else
        EXPECT_EQ(orig.stdoutNativeFd(), -1);
        EXPECT_GE(moved.stdoutNativeFd(), 0);
#endif
        EXPECT_TRUE(moved.isStarted());

        EXPECT_TRUE(moved.isAlive());

        // Moved-to process remains functional
        ASSERT_TRUE(moved.writeInput("echo MOVED_ALIVE_99\n"));
        std::string output{};
        EXPECT_TRUE(readUntilContains(moved, output, "MOVED_ALIVE_99"));

        // Move-assign onto another live process (must terminate previous target cleanly)
        TerminalProcess target{};
        ASSERT_TRUE(target.start(ws.root().string(), 24U, 80U));

        target = std::move(moved);
        EXPECT_FALSE(moved.isStarted());
        EXPECT_FALSE(moved.isAlive());
        EXPECT_TRUE(target.isStarted());

        EXPECT_TRUE(target.isAlive());

        // Self-move assignment must be a safe no-op
        TerminalProcess* selfPtr{ &target };
        target = std::move(*selfPtr);
        EXPECT_TRUE(target.isStarted());
        EXPECT_TRUE(target.isAlive());

        target.terminate();
        EXPECT_FALSE(target.isAlive());
    }
}