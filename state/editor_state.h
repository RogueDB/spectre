#ifndef STATE_EDITOR_STATE_H
#define STATE_EDITOR_STATE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "completion/completion_popup.h"
#include "document/buffer.h"
#include "input/input.h"
#include "platform/terminal.h"
#include "protocol/types.h"

#include "terminal/terminal_process.h"
#include "terminal/terminal_screen.h"
#include "view/graph_menu_model.h"
#include "view/menu_model.h"

#include "workspace/workspace.h"

namespace rogue
{
    using MenuRefreshFn = void (*)(EditorState& state, OutboxSet& outboxes);
    using MenuPreviewFn = void (*)(EditorState& state, OutboxSet& outboxes);
    using MenuAcceptFn  = StepOutcome (*)(EditorState& state, OutboxSet& outboxes);

    struct ClipboardRegister
    {
        std::string m_text{};
        bool m_linewise{ false };
    };

    struct InsertCaptureSession
    {
        bool m_active{ false };
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        char m_modeTag{ 'i' };

        size_t m_cursorBefore{ 0ULL };
        std::vector<size_t> m_secondaryCursorsBefore{};
        std::vector<UndoSpanDelta> m_deltas{};

        void reset() noexcept
        {
            m_active = false;
            m_workspaceId = kInvalidId;
            m_bufferId = kInvalidId;
            m_modeTag = 'i';

            m_cursorBefore = 0ULL;
            m_deltas.clear();
        }
    };
    
    struct LiveTerminalSession
    {
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        TerminalProcess m_process{};
        TerminalScreen m_screen{};

        std::string m_workingDir{ "." };
        std::string m_readScratch{};
        bool m_exitNotified{ false };
    };

    struct UndoCommitRecord
    {
        size_t m_cursorBefore{ 0ULL };
        size_t m_cursorAfter{ 0ULL };
        std::vector<UndoSpanDelta> m_deltas{};
        std::vector<size_t> m_secondaryCursorsBefore{};

    	std::vector<size_t> m_secondaryCursorsAfter{};
    };

    struct BufferUndoTimeline
    {
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        std::vector<UndoCommitRecord> m_undoStack{};
        std::vector<UndoCommitRecord> m_redoStack{};
    };

    struct RecordedChord
    {
        ActionRecipe m_steps{};
        CommandArgs m_args{};
    };

    struct MacroSlot
    {
        std::vector<RecordedChord> m_chords{};
        std::vector<std::string> m_stepLabels{};
    };

    struct AiRuntimeSnapshot
    {
        bool m_engineReady{ false };
        std::string m_modelPath{};
        uint32_t m_maxContextTokens{ 8192U };
        uint32_t m_maxOutputTokens{ 4096U };

        uint32_t m_fimWindowBytes{ 2048U };
        uint32_t m_fimMaxTokens{ 256U };
        int32_t m_gpuLayers{ -1 };
        uint32_t m_threads{ 0U };

        float m_temperature{ 0.2f };
        std::string m_baseSystemPrompt{ "You are Spectre, a precision code engineering agent." };
        bool m_contextEnabled{ true };
        bool m_contextAst{ true };

        bool m_contextComplexity{ true };
        bool m_contextDuplicate{ true };
        bool m_contextFunctionDepth{ true };
        bool m_violationDiamond{ true };

        bool m_violationDuplicateCall{ true };
        bool m_violationLinearChain{ true };
        bool m_violationShortFunction{ true };
        std::vector<std::string> m_roleNames{};
    };

    struct MenuRuntimeState
    {
        MenuModel m_surface{};
        GraphMenuModel m_graphSurface{};
        Buffer m_previewScratch{};

        uint64_t m_generation{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        uint64_t m_previewTicket{ 0ULL };

        const Mode* m_returnEditorMode{ nullptr };
        const Mode* m_inputMode{ nullptr };
        const Mode* m_listMode{ nullptr };

        MenuRefreshFn m_onRefresh{ nullptr };
        MenuPreviewFn m_onPreview{ nullptr };
        MenuAcceptFn  m_onAccept{ nullptr };

        BufferId m_targetBufferId{ kInvalidId };
        std::string m_browseDir{ "." };
        std::string m_settingKey{};
        std::vector<std::string> m_cachedFiles{};

        std::vector<std::string> m_expandedAnalysisKeys{ "repo" };
    };

    struct OutboxSet
    {
        std::vector<SearchRequest>   m_search{};
        std::vector<StorageRequest>  m_storage{};
        std::vector<AnalysisRequest> m_analysis{};
        std::vector<AiRequest>       m_ai{};

        void clear() noexcept;
    };

    class InboxSet
    {
    public:
        void pushSearch(SearchCompletion msg, WakeSignal& wake);
        void pushStorage(StorageCompletion msg, WakeSignal& wake);
        void pushAnalysis(AnalysisCompletion msg, WakeSignal& wake);

        void pushAi(AiCompletion msg, WakeSignal& wake);

        void drainAll(
            std::vector<SearchCompletion>& outSearch,
            std::vector<StorageCompletion>& outStorage,
            std::vector<AnalysisCompletion>& outAnalysis,
            std::vector<AiCompletion>& outAi);

    private:
        std::mutex m_mutex{};
        std::vector<SearchCompletion>   m_search{};
        std::vector<StorageCompletion>  m_storage{};

        std::vector<AnalysisCompletion> m_analysis{};
        std::vector<AiCompletion>       m_ai{};
    };

    struct EditorState
    {
        TerminalSize m_termSize{};
        bool m_swapCapsEsc{ false };
        bool m_inBracketedPaste{ false };
        WorkspaceSet m_workspaces{};

        MenuRuntimeState m_menu{};
        
        CompletionPopupState m_completionPopup{};
        uint64_t m_completionTicket{ 0ULL };
        Buffer m_completionPopupBuf{};
        Window m_completionPopupWin{};

        Buffer m_paramHintBuf{};
        Window m_paramHintWin{};

        ClipboardRegister m_clipboard{};
        InsertCaptureSession m_insertSession{};
        std::vector<BufferUndoTimeline> m_undoTimelines{};

        static constexpr size_t kMacroSlotCount{ 10ULL };
        std::array<MacroSlot, kMacroSlotCount> m_macros{};
        uint32_t m_activeMacroSlot{ 0U };
        bool m_isRecordingMacro{ false };

        bool m_isReplayingMacro{ false };
        uint32_t m_pendingReplayCount{ 0U };
        bool m_pendingReplayIsMacro{ false };
        std::vector<RecordedChord> m_lastRepeatableAction{};

        bool m_lastRepeatWasMacro{ false };

        AiRuntimeSnapshot m_aiConfig{};
        std::vector<LiveTerminalSession> m_terminals{};
    };
    
    struct PendingBufferRewrite
    {
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        std::string m_filePath{};
        uint64_t m_expectedRevision{ 0ULL };

        bool m_requireRevisionMatch{ false };
        bool m_queueSave{ false };
        std::string m_newText{};
        size_t m_uniformCursorOffset{ 0ULL };

        std::vector<size_t> m_mappedCursors{};
    };

    struct StagedInboxEffects
    {
        bool m_hasMenuRows{ false };
        bool m_rowsAreReplace{ false };
        bool m_triggerPreview{ false };
        std::vector<AsyncMenuRow> m_menuRows{};

        bool m_hasGraphRows{ false };
        bool m_clearGraphPins{ false };
        bool m_graphHasPrefCursor{ false };
        size_t m_graphPrefCursorIdx{ 0ULL };

        std::vector<AsyncGraphRow> m_graphRows{};

        bool m_hasScratch{ false };
        bool m_attachScratchToGraph{ false };
        std::string m_scratchPath{};
        std::string m_scratchText{};

        size_t m_scratchFocusLine{ 0ULL };

        bool m_hasScratchHighlight{ false };
        SyntaxStyleLayer m_scratchHighlight{};
        bool m_hasScratchBg{ false };
        std::vector<uint32_t> m_scratchBgOffset{};

        std::vector<uint32_t> m_scratchBg{};
        std::vector<std::pair<uint32_t, uint32_t>> m_scratchBoldSpans{};

        std::vector<PendingBufferRewrite> m_rewrites{};
    };

    // Per-channel inbox processors
    [[nodiscard]] uint32_t processSearchCompletions(
        EditorState& state,
        std::span<SearchCompletion> msgs,
        StagedInboxEffects& staged);

    [[nodiscard]] uint32_t processStorageCompletions(
        EditorState& state,
        OutboxSet& outboxes,
        std::span<StorageCompletion> msgs,
        StagedInboxEffects& staged);

    [[nodiscard]] uint32_t processAnalysisCompletions(
        EditorState& state,
        OutboxSet& outboxes,
        std::span<AnalysisCompletion> msgs,
        StagedInboxEffects& staged);

    [[nodiscard]] uint32_t processAiCompletions(
        EditorState& state,
        OutboxSet& outboxes,
        std::span<AiCompletion> msgs,
        StagedInboxEffects& staged);

    // Focused Analysis & AI sub-handlers
    [[nodiscard]] uint32_t applyParseBufferDeltaCompletion(EditorState& state, AnalysisCompletion& msg);

    [[nodiscard]] uint32_t applyAsyncCompletionPopup(EditorState& state, AnalysisCompletion& msg);

    [[nodiscard]] uint32_t applySyncExternalIndexCompletion(
        EditorState& state,
        OutboxSet& outboxes,
        AnalysisCompletion& msg);

    [[nodiscard]] uint32_t applyFimCompletion(EditorState& state, OutboxSet& outboxes, AiCompletion& msg);

    // Staged commit passes
    [[nodiscard]] uint32_t applyStagedBufferRewrites(
        EditorState& state,
        OutboxSet& outboxes,
        std::span<PendingBufferRewrite> rewrites);

    void commitStagedGraphAndMenuRows(EditorState& state, OutboxSet& outboxes, StagedInboxEffects& staged);

    void commitStagedScratchPreview(EditorState& state, OutboxSet& outboxes, StagedInboxEffects& staged);

    // Top-level inbox orchestrator
    [[nodiscard]] uint32_t applyAsyncInboxUpdates(EditorState& state, InboxSet& inboxes, OutboxSet& outboxes);

    [[nodiscard]] BufferUndoTimeline& getOrCreateUndoTimeline(EditorState& state, WorkspaceId wsId, BufferId bufId);

    void syncMacroIndicatorToWindows(EditorState& state) noexcept;
    void populateMenuOptionsFromAsyncRows(MenuModel& surface, std::span<const AsyncMenuRow> rows);
    void populateReplaceOptionsFromAsyncRows(MenuModel& surface, std::span<const AsyncMenuRow> rows);
    
    [[nodiscard]] LiveTerminalSession* findTerminalSession(
        EditorState& state,
        WorkspaceId wsId,
        BufferId bufId) noexcept;

    void syncTerminalSessionToBuffer(
        EditorState& state,
        LiveTerminalSession& session,
        bool followCursorInActiveWindow);

    [[nodiscard]] uint32_t drainLiveTerminalSessions(EditorState& state, bool activeModeIsTerminalInsert);
    
    void queueCompletionRequest(EditorState& state, OutboxSet& outboxes);
}

#endif // STATE_EDITOR_STATE_H