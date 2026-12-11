#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "analysis/metrics.h"
#include "platform/terminal.h"
#include "protocol/types.h"
#include "state/editor_state.h"
#include "workers/worker_pool.h"

namespace rogue
{
    namespace
    {
        class TempWorkerDir
        {
        public:
            TempWorkerDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_worker_pool_tests" };
                std::filesystem::create_directories(base);
                m_root = base / "repo";
                std::filesystem::remove_all(m_root);

                std::filesystem::create_directories(m_root);
            }

            ~TempWorkerDir()
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_root, ec);
            }

            [[nodiscard]] const std::filesystem::path& root() const noexcept
            {
                return m_root;
            }

            void writeFile(const std::string_view relPath, const std::string_view content) const
            {
                const std::filesystem::path full{ m_root / relPath };
                if(full.has_parent_path())
                {
                    std::filesystem::create_directories(full.parent_path());
                }

                std::ofstream out{ full, std::ios::binary };
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
            }

        private:
            std::filesystem::path m_root{};
        };
    }

    // =========================================================================
    // 1. Free Helpers: LLM Stream Callback, Outbox Coalescing & Analysis Views
    // =========================================================================

    TEST(WorkerPoolHelpersTest, OnWorkerLlmStreamTokenNullAndValidPaths)
    {
        // Null userData -> false
        EXPECT_FALSE(onWorkerLlmStreamToken("hello", nullptr));

        // Context with null inboxes -> false
        AiStreamCallbackCtx nullInboxCtx{};
        EXPECT_FALSE(onWorkerLlmStreamToken("hello", &nullInboxCtx));

        // Valid context with inboxes & wake signal
        InboxSet inboxes{};
        WakeSignal wake{};
        AiStreamCallbackCtx validCtx{};
        validCtx.m_inboxes = &inboxes;

        validCtx.m_wake = &wake;
        validCtx.m_workspaceId = 1U;
        validCtx.m_bufferId = 2U;

        EXPECT_TRUE(onWorkerLlmStreamToken("chunk_1", &validCtx));
        EXPECT_TRUE(onWorkerLlmStreamToken("", &validCtx));

        // Valid inboxes with null wake signal must not crash
        AiStreamCallbackCtx noWakeCtx{ validCtx };
        noWakeCtx.m_wake = nullptr;
        EXPECT_TRUE(onWorkerLlmStreamToken("chunk_2", &noWakeCtx));
    }

    TEST(WorkerPoolHelpersTest, EnrichAndCoalesceOutboxesEmptyState)
    {
        EditorState state{};
        OutboxSet outboxes{};

        // Empty state & empty outboxes must be a safe no-op
        enrichAndCoalesceOutboxes(state, outboxes);
    }

    TEST(WorkerPoolHelpersTest, BuildAnalysisTreeMenuRowsAndPreviewEmptyAndFilters)
    {
        RepoAnalysisState repoState{};
        std::vector<AsyncMenuRow> rows{};
        const std::vector<std::string> emptyExpanded{};
        const std::vector<std::string> someExpanded{ "src", "src/main.cpp" };

        // Empty repoState with empty filter, active filter, and expanded keys
        buildAnalysisTreeMenuRows(repoState, "", emptyExpanded, rows);
        buildAnalysisTreeMenuRows(repoState, "main", someExpanded, rows);

        // Pre-populated rows vector should be cleanly replaced/updated
        rows.resize(3ULL);
        buildAnalysisTreeMenuRows(repoState, "", emptyExpanded, rows);

        // Selection preview: empty key and unknown key must not crash
        (void)buildAnalysisSelectionPreview(repoState, "");
        (void)buildAnalysisSelectionPreview(repoState, "nonexistent/key.cpp");
    }

    // =========================================================================
    // 2. WorkerPool Lifecycle, Idempotency & Thread Shutdown
    // =========================================================================

    TEST(WorkerPoolLifecycleTest, DestructWithoutStartAndStopBeforeStart)
    {
        TempWorkerDir dir{};
        InboxSet inboxes{};
        WakeSignal wake{};

        // Construct and destroy without ever calling start()
        {
            WorkerPool pool{ inboxes, wake, dir.root().string() };
            pool.stop(); // Idempotent no-op before start
            pool.stop();
        }
    }

    TEST(WorkerPoolLifecycleTest, StartStopIdempotencyAndDestructorAutoStop)
    {
        TempWorkerDir dir{};
        dir.writeFile("main.cpp", "int main() { return 0; }\n");

        InboxSet inboxes{};
        WakeSignal wake{};

        // Double start() and double stop() are safe
        {
            WorkerPool pool{ inboxes, wake, dir.root().string() };
            pool.start();
            pool.start();

            OutboxSet emptyOutboxes{};
            pool.submitOutboxes(emptyOutboxes);

            EditorState state{};
            pool.syncWatchedTerminalPipes(state);

            pool.stop();
            pool.stop();
        }

        // Destructor cleanly stops a running pool without explicit stop()
        {
            WorkerPool pool{ inboxes, wake, dir.root().string() };
            pool.start();
            std::this_thread::sleep_for(std::chrono::milliseconds{ 15 });
        }
    }

    TEST(WorkerPoolLifecycleTest, SubmitOutboxesBeforeStartDoesNotDeadlock)
    {
        TempWorkerDir dir{};
        InboxSet inboxes{};
        WakeSignal wake{};

        WorkerPool pool{ inboxes, wake, dir.root().string() };

        OutboxSet outboxes{};
        EditorState state{};
        pool.submitOutboxes(outboxes);
        pool.syncWatchedTerminalPipes(state);

        pool.start();
        pool.submitOutboxes(outboxes);
        pool.syncWatchedTerminalPipes(state);
        pool.stop();
    }
}