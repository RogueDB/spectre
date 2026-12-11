#ifndef PROTOCOL_TYPES_H
#define PROTOCOL_TYPES_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rogue
{
    using BufferId    = uint32_t;
    using WindowId    = uint32_t;
    using WorkspaceId = uint32_t;

    inline constexpr uint32_t kInvalidId{ 0U };

    struct EditorState;
    struct OutboxSet;
    struct Mode;

    enum class SplitDirection : uint8_t
    {
        Vertical = 0,
        Horizontal
    };

    enum class FocusDirection : uint8_t
    {
        Left = 0,
        Right,
        Up,
        Down
    };

    enum class MotionKind : uint8_t
    {
        Left = 0,
        Right,
        Up,
        Down,

        WordStartNext,
        WordStartPrev,
        WordEndNext,
        WordEndPrev,

        LineStart,
        LineEnd,
        TopFile,
        BottomFile,

        BlockMatch,
        FindCharForward,
        FindCharBackward,
        InnerContext
    };

    enum class Language : uint8_t
    {
        None = 0,
        C,
        Cpp,
        Go,

        JavaScript,
        Rust,
        Java,
        CSharp,

        Python,
        Proto,
        TypeScript,
        Markdown
    };

    enum class GraphBackendKind : uint8_t
    {
        LocalHistory = 0,
        JujutsuLog,
        JujutsuDiff
    };

    enum class GraphOpKind : uint8_t
    {
        None = 0,
        Rewind,
        Replay,
        Merge,

        Split
    };

    struct BufferEditDelta
    {
        BufferId m_bufferId{ kInvalidId };
        uint64_t m_revision{ 0ULL };
        size_t m_begin{ 0ULL };
        size_t m_oldLen{ 0ULL };

        size_t m_newLen{ 0ULL };
    };

    struct UndoSpanDelta
    {
        size_t m_offset{ 0ULL };
        std::string m_erasedText{};
        std::string m_insertedText{};
    };

    enum class OperatorKind : uint8_t
    {
        None = 0,
        Delete,
        ChangeForward,
        ChangeBackward,

        Yank
    };

    enum DamageBits : uint32_t
    {
        DamageNone         = 0U,
        DamageViewport     = 1U << 0U,
        DamageCursor       = 1U << 1U,
        DamageStatusBar    = 1U << 2U,

        DamageWorkspaceBar = 1U << 3U,
        DamageMenu         = 1U << 4U,
        DamageLayout       = 1U << 5U,
        DamageFull         = 0xFFFFFFFFU
    };

    struct CommandArgs
    {
        OperatorKind m_op{ OperatorKind::None };
        uint32_t m_count{ 1U };
        char32_t m_char{ 0 };

        constexpr bool operator==(const CommandArgs& other) const noexcept = default;
    };

    struct StepOutcome
    {
        const Mode* m_hotSwapMode{ nullptr };
        uint32_t m_damage{ DamageNone };
        bool m_quit{ false };
    };

    using StepFn = StepOutcome (*)(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    using ActionRecipe = std::span<const StepFn>;

    struct ResolvedRecipe
    {
        ActionRecipe m_steps{};
        CommandArgs m_args{};

        [[nodiscard]] constexpr explicit operator bool() const noexcept
        {
            return !m_steps.empty();
        }
    };

    struct AsyncMenuRow
    {
        std::string m_label{};
        std::string m_detail{};
        std::string m_targetPath{};
        size_t m_targetLine{ 0ULL };

        size_t m_targetByteOffset{ 0ULL };
        size_t m_matchLength{ 0ULL };
        uint64_t m_entityId{ 0ULL };
        bool m_isDirectory{ false };

        bool m_isDisabled{ false };
        bool m_expandable{ false };
        bool m_toggleable{ false };
        bool m_checked{ true };
    };

    struct AsyncGraphRow
    {
        uint64_t m_nodeId{ 0ULL };
        std::string m_fileKey{};
        std::string m_revisionId{};
        std::string m_graphRail{};

        std::string m_connectorRail{};
        std::string m_summary{};
        std::vector<uint64_t> m_parents{};
        bool m_isCurrent{ false };

        bool m_isRoot{ false };
        bool m_selected{ false };
    };

    struct FileReplacementPatch
    {
        std::string m_filePath{};
        size_t m_byteOffset{ 0ULL };
        size_t m_matchLength{ 0ULL };
    };

    struct SyntaxStyleLayer
    {
        std::vector<uint32_t> m_foregroundOffset{};
        std::vector<uint32_t> m_foreground{};
        std::vector<uint64_t> m_bold{};
        std::vector<uint64_t> m_italic{};
    };

    struct WindowMetricsSnapshot
    {
        float m_duplicatePercent{ 0.0f };
        uint32_t m_fileComplexity{ 0U };
        bool m_inFunction{ false };
        std::string m_functionName{};

        uint32_t m_functionComplexity{ 0U };
        uint32_t m_functionCallDepth{ 0U };
        bool m_functionCallDepthInfinite{ false };
    };

    enum class SearchRequestKind : uint8_t
    {
        ListWorkspaceFiles = 0,
        GrepWorkspaceFiles,
        ScanReplaceFiles,
        ListDirectoryEntries,

        ListModelEntries,
        LookupSymbols
    };

    struct SearchRequest
    {
        SearchRequestKind m_kind{ SearchRequestKind::ListWorkspaceFiles };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        std::string m_rootDir{};

        std::string m_query{};
        std::vector<std::string> m_takenDirs{};
    };

    struct SearchCompletion
    {
        SearchRequestKind m_kind{ SearchRequestKind::ListWorkspaceFiles };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        bool m_isReplaceList{ false };

        std::vector<std::string> m_discoveredFiles{};
        std::vector<AsyncMenuRow> m_rows{};
    };

    enum class StorageRequestKind : uint8_t
    {
        LoadPreviewFile = 0,
        HydrateBuffer,
        SaveBuffer,
        CreateFileOnDisk,

        ApplyFileReplacements,
        AppendUndoCommit,
        RequestUndoStep,
        RequestRedoStep,

        QueryGraphRows,
        QueryGraphPreview,
        ExecuteGraphOp
    };

    struct StorageRequest
    {
        StorageRequestKind m_kind{ StorageRequestKind::LoadPreviewFile };
        GraphBackendKind m_graphBackend{ GraphBackendKind::LocalHistory };
        GraphOpKind m_graphOp{ GraphOpKind::None };
        uint64_t m_menuGeneration{ 0ULL };

        uint64_t m_ticket{ 0ULL };
        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        uint64_t m_revision{ 0ULL };

        size_t m_cursorBefore{ 0ULL };
        size_t m_cursorAfter{ 0ULL };
        uint32_t m_stepCount{ 1U };
        std::string m_rootDir{};

        std::string m_filePath{};
        std::string m_payload{};
        std::string m_replaceTarget{};
        std::vector<FileReplacementPatch> m_patches{};

        std::vector<UndoSpanDelta> m_undoDeltas{};
        uint64_t m_cursorNodeId{ 0ULL };
        uint64_t m_anchorA{ 0ULL };
        uint64_t m_anchorB{ 0ULL };

        bool m_hasAnchorA{ false };
        bool m_hasAnchorB{ false };
        bool m_graphDiffView{ true };
        std::vector<uint64_t> m_selectedNodeIds{};
    };

    struct StorageCompletion
    {
        StorageRequestKind m_kind{ StorageRequestKind::LoadPreviewFile };
        GraphBackendKind m_graphBackend{ GraphBackendKind::LocalHistory };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_ticket{ 0ULL };

        WorkspaceId m_workspaceId{ kInvalidId };
        BufferId m_bufferId{ kInvalidId };
        uint64_t m_revision{ 0ULL };
        bool m_ok{ true };

        bool m_bufferMutated{ false };
        std::string m_filePath{};
        std::string m_text{};
        std::string m_statusMessage{};

        size_t m_focusLine{ 0ULL };
        size_t m_restoredCursorOffset{ 0ULL };
        size_t m_preferredCursorIndex{ 0ULL };
        bool m_hasPreferredCursor{ false };

        std::vector<AsyncGraphRow> m_graphRows{};
    };

    enum class AnalysisRequestKind : uint8_t
    {
        ParseBufferDelta = 0,
        FormatBufferOnCommit,
        StartWorkspaceIndex,
        QueryAnalysisMenuRows,

        QueryAnalysisPreview,
        RequestCompletions,
        SyncExternalIndex
    };
    
    struct AsyncCompletionItem
    {
        std::string m_label{};
        std::string m_insertText{};
        std::string m_ghostText{};
        std::string m_detail{};

        std::string m_ownerType{};
        std::string m_filePath{};
        uint8_t m_kindRaw{ 0U };
        uint32_t m_tierRaw{ 0U };

        int32_t m_score{ 0 };
        uint32_t m_inheritanceDepth{ 0U };
        bool m_fromLiveBuffer{ false };
    };

    struct AsyncCompletionPayload
    {
        uint8_t m_triggerRaw{ 0U };
        size_t m_replaceStart{ 0ULL };
        size_t m_replaceEnd{ 0ULL };
        std::string m_prefix{};

        std::vector<AsyncCompletionItem> m_items{};
    };
    
    struct ExternalDepRoot
    {
        std::string m_name{};
        std::string m_path{};
        Language m_language{ Language::None };
        bool m_includeExtensionless{ false };

        std::vector<std::string> m_includeGlobs{};
        std::vector<std::string> m_excludeGlobs{};
        size_t m_maxFileBytes{ 2ULL * 1024ULL * 1024ULL };
    };

    struct ExternalDepStatus
    {
        std::string m_path{};
        size_t m_indexedFiles{ 0ULL };
        size_t m_symbolCount{ 0ULL };
        bool m_indexing{ false };
    };

    struct AnalysisRequest
    {
        AnalysisRequestKind m_kind{ AnalysisRequestKind::QueryAnalysisMenuRows };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        WorkspaceId m_workspaceId{ kInvalidId };

        BufferId m_bufferId{ kInvalidId };
        uint64_t m_revision{ 0ULL };
        size_t m_cursorOffset{ 0ULL };
        uint32_t m_cursorLineOneBased{ 1U };

        Language m_language{ Language::None };

        std::string m_rootDir{};
        std::string m_filePath{};
        std::string m_query{};
        std::string m_sourceSnapshot{};

        std::vector<BufferEditDelta> m_deltas{};
        std::vector<size_t> m_cursorOffsets{};
        std::vector<std::string> m_expandedKeys{};
        
        std::vector<ExternalDepRoot> m_externalRoots{};
        bool m_forceRebuildExternal{ false };
    };

    struct AnalysisCompletion
    {
        AnalysisRequestKind m_kind{ AnalysisRequestKind::QueryAnalysisMenuRows };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        WorkspaceId m_workspaceId{ kInvalidId };

        BufferId m_bufferId{ kInvalidId };
        uint64_t m_revision{ 0ULL };
        bool m_hasHighlight{ false };
        SyntaxStyleLayer m_highlight{};

        bool m_hasWindowMetrics{ false };
        WindowMetricsSnapshot m_windowMetrics{};
        bool m_formattedChanged{ false };
        std::string m_formattedText{};

        bool m_hasCompletions{ false };
        AsyncCompletionPayload m_completions{};

        std::vector<size_t> m_mappedCursors{};
        std::string m_previewText{};
        std::vector<AsyncMenuRow> m_rows{};
        
        bool m_hasBackgroundOverlay{ false };
        std::vector<uint32_t> m_backgroundOffset{};
        std::vector<uint32_t> m_background{};
        std::vector<std::pair<uint32_t, uint32_t>> m_boldSpans{};
        
        std::vector<ExternalDepStatus> m_externalStatuses{};
    };

    enum class AiRequestKind : uint8_t
    {
        ReloadConfig = 0,
        AskStream,
        CompleteFim,
        SpawnAgent,

        QueryActiveAgents,
        MergeAgent,
        TerminateAgent,
        ConfirmAgentAction,

        DenyAgentAction
    };

    struct AiRequest
    {
        AiRequestKind m_kind{ AiRequestKind::AskStream };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        WorkspaceId m_workspaceId{ kInvalidId };

        BufferId m_bufferId{ kInvalidId };
        uint64_t m_bufferRevision{ 0ULL };
        Language m_language{ Language::None };
        size_t m_cursorOffset{ 0ULL };

        uint32_t m_agentId{ 0U };
        std::string m_rootDir{};
        std::string m_filePath{};
        std::string m_sourceSnapshot{};

        std::string m_roleName{};
        std::string m_prompt{};
        std::string m_fimPrefix{};
        std::string m_fimSuffix{};

        std::string m_serializedConfigToml{};
    };

    struct AiCompletion
    {
        AiRequestKind m_kind{ AiRequestKind::AskStream };
        uint64_t m_menuGeneration{ 0ULL };
        uint64_t m_queryRevision{ 0ULL };
        WorkspaceId m_workspaceId{ kInvalidId };

        BufferId m_bufferId{ kInvalidId };
        uint64_t m_bufferRevision{ 0ULL };
        bool m_engineReady{ false };
        bool m_finished{ false };

        std::string m_text{};
        std::string m_error{};
        std::vector<std::string> m_roleNames{};
        std::vector<AsyncMenuRow> m_agentRows{};
    };
}

#endif // PROTOCOL_TYPES_H