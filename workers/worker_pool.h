#ifndef WORKERS_WORKER_POOL_H
#define WORKERS_WORKER_POOL_H

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "ai/agent_manager.h"
#include "ai/ai_config.h"
#include "ai/graph_rag.h"
#include "ai/llm_client.h"
#include "analysis/metrics.h"
#include "ast/ast.h"
#include "formatting/formatter.h"
#include "highlight/highlighter.h"
#include "history/history.h"
#include "history/jj_client.h"
#include "indexing/background_indexer.h"
#include "indexing/external_index_registry.h"
#include "indexing/symbol_index.h"
#include "platform/terminal.h"
#include "protocol/types.h"
#include "state/editor_state.h"

namespace rogue
{
    struct WatchedTerminalPipe
    {
        BufferId m_bufferId{ kInvalidId };
#ifdef _WIN32
        void* m_handle{ nullptr };
#else
        int m_fd{ -1 };
#endif
    };

    struct AiStreamCallbackCtx
    {
        InboxSet* m_inboxes{ nullptr };
        WakeSignal* m_wake{ nullptr };
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
    };

	bool extractFileSymbolsForIndex(
	    const std::filesystem::path& fullPath,
	    const std::string_view relativePath,
	    const rogue::Language langHint,
	    const int64_t mtimeNs,
	    const uint64_t fileSize,
	    rogue::FileSymbols& outSymbols);

    // Named helpers & C stream callback (zero lambdas, zero anonymous namespaces)
    bool onWorkerLlmStreamToken(std::string_view tokenUtf8, void* userData);
    void enrichAndCoalesceOutboxes(const EditorState& state, OutboxSet& outboxes);
    void buildAnalysisTreeMenuRows(
        const RepoAnalysisState& repoState,
        std::string_view queryFilter,
        const std::vector<std::string>& expandedKeys,
        std::vector<AsyncMenuRow>& outRows);
    [[nodiscard]] std::string buildAnalysisSelectionPreview(const RepoAnalysisState& repoState, std::string_view selectionKey);

    class WorkerPool
    {
    public:
        WorkerPool(InboxSet& inboxes, WakeSignal& wake, std::string_view initialRootDir = ".");
        ~WorkerPool();

        WorkerPool(const WorkerPool&) = delete;
        WorkerPool& operator=(const WorkerPool&) = delete;

        void start();
        void stop();

        void submitOutboxes(OutboxSet& outboxes);
        void syncWatchedTerminalPipes(const EditorState& state);

    private:
        static void searchThreadEntry(WorkerPool* self) noexcept;
        static void storageThreadEntry(WorkerPool* self) noexcept;
        static void analysisThreadEntry(WorkerPool* self) noexcept;

        static void aiThreadEntry(WorkerPool* self) noexcept;
        static void terminalWatchThreadEntry(WorkerPool* self) noexcept;

        void executeSearchJob(const SearchRequest& req);
        void executeStorageJob(StorageRequest& req);
        void executeAnalysisJob(AnalysisRequest& req);
        void executeAiJob(AiRequest& req);

        void refreshRepoAnalysisIfStale(const std::string& rootDir);

        InboxSet& m_inboxes;
        WakeSignal& m_wake;
        std::string m_initialRootDir{ "." };
        std::atomic<bool> m_stopRequested{ false };

        bool m_started{ false };

        // Shared thread-safe symbol index (written by BackgroundIndexer/Analysis, read by Search & AI)
        RepoSymbolIndex m_symbolIndex{};
        ExternalIndexRegistry m_externalRegistry{};
        BackgroundIndexer m_backgroundIndexer;

        // Latest AST & single-file metrics cache shared between Analysis and AI GraphRAG under mutex
        std::mutex m_contextCacheMutex{};
        std::unordered_map<uint64_t, std::string> m_latestSourceByKey{};
        std::unordered_map<uint64_t, GraphRagFileMetrics> m_latestFileMetricsByKey{};

        // 1. Search Queue
        std::mutex m_searchMutex{};
        std::condition_variable m_searchCv{};
        std::vector<SearchRequest> m_searchQueue{};
        std::atomic<uint64_t> m_latestSearchGen{ 0ULL };

        std::atomic<uint64_t> m_latestSearchRev{ 0ULL };
        std::thread m_searchThread{};

        // 2. Storage & History Queue
        std::mutex m_storageMutex{};
        std::condition_variable m_storageCv{};
        std::vector<StorageRequest> m_storageQueue{};
        HistoryGraph m_history{};

        JjClient m_storageJj{};
        std::thread m_storageThread{};

        // 3. Analysis / AST / Highlight / Format Queue
        std::mutex m_analysisMutex{};
        std::condition_variable m_analysisCv{};
        std::vector<AnalysisRequest> m_analysisQueue{};
        std::unordered_map<uint64_t, AstDocument> m_astDocs{};

        SyntaxHighlighter m_highlighter{};
        RepoAnalysisState m_repoAnalysis{};
        TSParserPtr m_formatParser{ nullptr };
        std::thread m_analysisThread{};

        // 4. AI (llama.cpp + AgentManager) Queue
        std::mutex m_aiMutex{};
        std::condition_variable m_aiCv{};
        std::vector<AiRequest> m_aiQueue{};
        std::atomic<bool> m_aiCancelCurrent{ false };

        LlmClient m_llmClient{};
        JjClient m_aiJj{};
        std::unique_ptr<AgentManager> m_agentManager{};
        TSParserPtr m_aiAstParser{ nullptr };

        std::thread m_aiThread{};

        // 5. Conditional 0%-idle-CPU Terminal Pipe Watcher
        std::mutex m_termPipeMutex{};
        std::condition_variable m_termPipeCv{};
        std::vector<WatchedTerminalPipe> m_watchedPipes{};
        std::thread m_termWatchThread{};
    };
}

#endif // WORKERS_WORKER_POOL_H