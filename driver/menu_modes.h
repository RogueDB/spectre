#ifndef MENUS_MENUS_H
#define MENUS_MENUS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "input/input.h"
#include "protocol/types.h"
#include "state/editor_state.h"

namespace rogue
{
    struct ScoredPathCandidate
    {
        int32_t m_score{ 0 };
        std::string m_path{};
    };

	std::string expandBrowsePath(const std::string_view rawPath, const std::string_view currentBrowseDir);
    bool tryAddExternalDepRoot(Workspace& ws, OutboxSet& outboxes, const std::string_view candidateDir);
	bool isSymbolIdentChar(const char ch) noexcept;
    std::string extractSymbolUnderCursor(const Buffer& buf, const size_t cursorOffset);

    void dispatchExternalIndexSync(const Workspace& ws, OutboxSet& outboxes, const bool forceRebuild);
    
    // Pure string, fuzzy-score, & comparator helpers (zero anonymous functions)
    [[nodiscard]] std::string_view trimMenuWhitespace(std::string_view sv) noexcept;
    [[nodiscard]] std::pair<std::string_view, std::string_view> splitMenuPath(std::string_view fullPath) noexcept;
    [[nodiscard]] bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept;

    [[nodiscard]] bool fuzzyScoreCandidate(
        std::string_view query,
        std::string_view candidate,
        int32_t& outScore) noexcept;

    [[nodiscard]] bool compareScoredCandidateBetter(const ScoredPathCandidate& a, const ScoredPathCandidate& b) noexcept;
    [[nodiscard]] bool compareReplacePatchDescending(const FileReplacementPatch& a, const FileReplacementPatch& b) noexcept;
    [[nodiscard]] std::string extractBufferLineSnippet(
        const Buffer& buf,
        uint32_t targetLine,
        size_t maxBytes = 120ULL);

    // Common menu lifecycle & navigation helpers
    void beginMenuSession(
        EditorState& state,
        const Mode* returnMode,
        const Mode* inputMode,
        const Mode* listMode,
        std::string_view title,
        bool startInInput,
        bool showPreview,
        MenuRefreshFn onRefresh,
        MenuPreviewFn onPreview,
        MenuAcceptFn onAccept);
    [[nodiscard]] StepOutcome closeMenuAndReturn(EditorState& state) noexcept;

	Buffer* openOrFocusPathInActiveWindow(
	    Workspace& ws,
	    OutboxSet& outboxes,
	    std::string_view targetPath,
	    size_t targetLine);
    
    void collectBufferReplaceRows(
        const Buffer& buf,
        std::string_view sourcePattern,
        std::vector<AsyncMenuRow>& outRows);

    void applyEnabledReplacementsToBuffer(
        Buffer& buf,
        std::span<const ReplaceMatchItem> items,
        std::string_view replacementText,
        OutboxSet& outboxes,
        WorkspaceId wsId);

    // Per-menu refresh, preview, and accept hooks (bound once when each menu opens)
    void refreshFindFileMenu(EditorState& state, OutboxSet& outboxes);
    void refreshFindBufferMenu(EditorState& state, OutboxSet& outboxes);
    void refreshSearchBufferMenu(EditorState& state, OutboxSet& outboxes);
    void refreshFindContentBuffersMenu(EditorState& state, OutboxSet& outboxes);

    void refreshFindContentFilesMenu(EditorState& state, OutboxSet& outboxes);
    void refreshReplaceInBufferMenu(EditorState& state, OutboxSet& outboxes);
    void refreshReplaceInBuffersMenu(EditorState& state, OutboxSet& outboxes);
    void refreshReplaceInFilesMenu(EditorState& state, OutboxSet& outboxes);

    void refreshSelectTagMenu(EditorState& state, OutboxSet& outboxes);
    void refreshSelectMacroMenu(EditorState& state, OutboxSet& outboxes);
    void refreshNewFileMenu(EditorState& state, OutboxSet& outboxes);
    void refreshWorkspaceDirMenu(EditorState& state, OutboxSet& outboxes);

    void refreshRenameWorkspaceMenu(EditorState& state, OutboxSet& outboxes);
    void refreshRenameTerminalMenu(EditorState& state, OutboxSet& outboxes);
    void refreshSymbolLookupMenu(EditorState& state, OutboxSet& outboxes);
    void refreshCodeAnalysisMenu(EditorState& state, OutboxSet& outboxes);

    void refreshHistoryGraphMenu(EditorState& state, OutboxSet& outboxes);
    void refreshAgentAskMenu(EditorState& state, OutboxSet& outboxes);
    void refreshAgentSpawnMenu(EditorState& state, OutboxSet& outboxes);
    void refreshAgentReviewMenu(EditorState& state, OutboxSet& outboxes);

    void refreshAiSettingsMenu(EditorState& state, OutboxSet& outboxes);
    void refreshAiModelPickerMenu(EditorState& state, OutboxSet& outboxes);
    void refreshAiScalarEditMenu(EditorState& state, OutboxSet& outboxes);

    void previewSelectedPathOrBuffer(EditorState& state, OutboxSet& outboxes);
    void previewActiveTargetBuffer(EditorState& state, OutboxSet& outboxes);
    void previewSelectedMacroSlot(EditorState& state, OutboxSet& outboxes);
    void previewCodeAnalysisSelection(EditorState& state, OutboxSet& outboxes);

    void previewAiSettingSelection(EditorState& state, OutboxSet& outboxes);
    void previewNone(EditorState& state, OutboxSet& outboxes);

    StepOutcome acceptJumpToTargetMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptReplaceMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptSelectMacroMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptNewFileMenu(EditorState& state, OutboxSet& outboxes);

    StepOutcome acceptWorkspaceDirMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptRenameWorkspaceMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptRenameTerminalMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptCodeAnalysisMenu(EditorState& state, OutboxSet& outboxes);

    StepOutcome acceptHistoryGraphMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptAgentAskMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptAgentSpawnMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptAgentReviewMenu(EditorState& state, OutboxSet& outboxes);

    StepOutcome acceptAiSettingsMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptAiModelPickerMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptAiScalarEditMenu(EditorState& state, OutboxSet& outboxes);

    // Flat step functions bound inside isolated Menu Modes
    StepOutcome stepMenuNoop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuClose(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuSwitchToListMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuSwitchToInputMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepMenuEnterPreviewMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuExitPreviewMode(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepMenuAppendChar(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuBackspaceChar(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuTriggerRefresh(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuTriggerPreview(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepMenuMoveDown(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuMoveUp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuMoveTop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuMoveBottom(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepMenuAccept(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    // Menu-specific isolated steps
    StepOutcome stepMenuCompleteNewFileTab(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepMenuCloseSelectedBuffer(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepReplaceAdvanceFocus(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepReplaceRetreatFocus(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepReplaceToggleOption(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepAgentTerminateSelected(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepGraphReplay(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphMerge(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepGraphSplit(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    // Preview-pane isolated scroll steps
    StepOutcome stepPreviewScrollDown(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepPreviewScrollUp(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepPreviewScrollRight(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepPreviewScrollLeft(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    StepOutcome stepPreviewScrollTop(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepPreviewScrollBottom(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    // Menu opener functions (invoked by Normal / Visual editor mode recipes)
    [[nodiscard]] StepOutcome openFindFileMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openFindBufferMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openSearchBufferMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openFindContentBuffersMenu(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode* returnMode);

    [[nodiscard]] StepOutcome openFindContentFilesMenu(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode* returnMode);

    [[nodiscard]] StepOutcome openReplaceInBufferMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openReplaceInBuffersMenu(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode* returnMode);

    [[nodiscard]] StepOutcome openReplaceInFilesMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);

    [[nodiscard]] StepOutcome openSelectTagMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openSelectMacroMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openNewFileMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openWorkspaceDirMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);

    [[nodiscard]] StepOutcome openRenameWorkspaceMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openRenameTerminalMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openSymbolLookupMenu(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode* returnMode,
        bool diagnosticsOnly);
    [[nodiscard]] StepOutcome openCodeAnalysisMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);

    [[nodiscard]] StepOutcome openHistoryGraphMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openAgentAskMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openAgentSpawnMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    [[nodiscard]] StepOutcome openAgentReviewMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);

    [[nodiscard]] StepOutcome openAiSettingsMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);
    
    StepOutcome openExternalDepsMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode);

    void refreshExternalDepsMenu(EditorState& state, OutboxSet& outboxes);
    void previewExternalDepSelection(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptExternalDepsMenu(EditorState& state, OutboxSet& outboxes);

    void refreshExternalDepDirPickerMenu(EditorState& state, OutboxSet& outboxes);
    StepOutcome acceptExternalDepDirPickerMenu(EditorState& state, OutboxSet& outboxes);

    StepOutcome stepExternalDepRemoveSelected(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);
    StepOutcome stepExternalDepRebuildAll(EditorState& state, OutboxSet& outboxes, const CommandArgs& args);

    // 100% Isolated Menu Mode Descriptors
    extern const Mode kMenuInputMode;
    extern const Mode kMenuListMode;
    extern const Mode kMenuPreviewMode;
    extern const Mode kNewFileInputMode;

    extern const Mode kFindBufferListMode;
    extern const Mode kReplaceInputMode;
    extern const Mode kReplaceListMode;
    extern const Mode kAgentReviewListMode;

    extern const Mode kGraphFilterMode;
    extern const Mode kGraphListMode;
    extern const Mode kExternalDepsListMode;
}

#endif // MENUS_MENUS_H