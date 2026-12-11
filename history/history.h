#ifndef HISTORY_HISTORY_H
#define HISTORY_HISTORY_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "menus/graph_dag.h"
#include "protocol/types.h"

namespace rogue
{
    inline constexpr uint64_t kNoHistoryNode{ UINT64_MAX };
    inline constexpr uint64_t kGlobalCommitRootId{ 0ULL };
    inline constexpr size_t kMaxChangesPerFile{ 500ULL };

    using StateHash = std::array<uint64_t, 4>;

    enum class HistoryAction : uint8_t
    {
        None   = 0U,
        Insert = static_cast<uint8_t>('i'),
        Delete = static_cast<uint8_t>('x'),
        Change = static_cast<uint8_t>('c'),

        Undo   = static_cast<uint8_t>('u'),
        Redo   = static_cast<uint8_t>('U'),
        Merge  = static_cast<uint8_t>('m')
    };

    enum class DriftStatus : uint8_t
    {
        Clean = 0,
        ExternalChangeDiscarded
    };

    struct HistoryChange
    {
        size_t m_cursorBefore{ 0ULL };
        size_t m_cursorAfter{ 0ULL };
        HistoryAction m_action{ HistoryAction::None };
        std::vector<UndoSpanDelta> m_spans{};
    };

    struct HistoryEdge
    {
        uint64_t m_from{ 0ULL };
        uint64_t m_to{ 0ULL };
    };

    struct FileSubtreeState
    {
        uint64_t m_rootNodeId{ 0ULL };
        uint64_t m_currentNodeId{ 0ULL };
        StateHash m_currentHash{};
        size_t m_changeCount{ 0ULL };

        std::vector<uint64_t> m_redoStack{};
    };

    struct ParsedHistoryRecord
    {
        uint32_t m_parentLocal{ 0U };
        uint32_t m_undoParentLocal{ UINT32_MAX };
        uint32_t m_prefChildLocal{ UINT32_MAX };
        HistoryChange m_change{};
    };

    struct HistoryGraph;

    [[nodiscard]] StateHash computeStateHash(std::string_view content) noexcept;
    [[nodiscard]] std::string formatStateHashHex(const StateHash& hash, size_t hexChars = 16ULL);
    [[nodiscard]] HistoryAction classifySpanAction(std::span<const UndoSpanDelta> spans) noexcept;
    [[nodiscard]] HistoryAction mapLeadCommandToAction(char leadCmd, std::span<const UndoSpanDelta> spans) noexcept;

    [[nodiscard]] bool applyHistoryChangeSpans(std::string& text, const HistoryChange& change, bool inverse);

    [[nodiscard]] bool readNormalizedHistoryDiskFile(const std::filesystem::path& path, std::string& outText);
    [[nodiscard]] std::string summarizeHistoryNode(
        std::string_view fileKey,
        const HistoryChange& change,
        bool isRoot,
        size_t parentCount);
    [[nodiscard]] std::string encodeFileHistoryBinary(
        const FileSubtreeState& sub,
        std::span<const uint64_t> opNodeIds,
        const HistoryGraph& graph);

    [[nodiscard]] bool decodeFileHistoryBinary(
        std::string_view payload,
        const StateHash& liveHash,
        uint32_t& outCurrentLocal,
        std::vector<ParsedHistoryRecord>& outRecords);

    struct HistoryGraph
    {
        std::vector<HistoryChange> m_nodes{};
        std::vector<HistoryEdge> m_edges{};
        std::vector<uint64_t> m_primaryParent{};
        std::vector<std::optional<uint64_t>> m_preferredChild{};

        std::vector<uint64_t> m_undoParent{};

        std::unordered_map<std::string, FileSubtreeState> m_files{};
        std::unordered_map<uint64_t, std::string> m_fileRootToKey{};
        std::string m_activeFile{};

        HistoryGraph();

        [[nodiscard]] const FileSubtreeState* subtreeFor(const std::string& fileKey) const noexcept;
        [[nodiscard]] FileSubtreeState* subtreeFor(const std::string& fileKey) noexcept;
        [[nodiscard]] std::vector<uint64_t> lineageToNode(uint64_t nodeId) const;
        [[nodiscard]] std::vector<uint64_t> parentsOf(uint64_t nodeId) const;

        [[nodiscard]] std::vector<uint64_t> childrenOf(uint64_t nodeId) const;

        uint64_t registerFile(const std::string& fileKey, std::string_view workingText);
        void discardFileHistory(const std::string& fileKey, std::string_view currentBufferText);

        DriftStatus verifyOrDiscardExternalChanges(
            const std::string& fileKey,
            std::string_view currentBufferText,
            const std::optional<std::filesystem::path>& trackedFile = std::nullopt);

        std::optional<uint64_t> recordCommit(
            const std::string& fileKey,
            std::string_view textAfterEdit,
            size_t cursorBefore,
            size_t cursorAfter,
            std::vector<UndoSpanDelta> spans,
            HistoryAction action = HistoryAction::None);

        std::optional<uint64_t> recordSingleSpanBeforeEdit(
            const std::string& fileKey,
            std::string_view textBeforeEdit,
            uint32_t beginOffset,
            uint32_t erasedCount,
            std::string replacement,
            char leadCommand = '\0');

        std::optional<std::string> undo(
            const std::string& fileKey,
            std::string_view currentBufferText,
            size_t* outRestoredCursor = nullptr);

        std::optional<std::string> redo(
            const std::string& fileKey,
            std::string_view currentBufferText,
            std::optional<size_t> childBranchIdx = std::nullopt,
            size_t* outRestoredCursor = nullptr);
        std::optional<std::string> checkoutNode(
            const std::string& fileKey,
            uint64_t targetNodeId,
            std::string_view currentBufferText,
            size_t* outRestoredCursor = nullptr);

        std::optional<std::string> executeDagOperation(
            GraphOpKind op,
            const std::string& fileKey,
            uint64_t cursorNodeId,
            std::optional<uint64_t> anchorA,
            std::optional<uint64_t> anchorB,
            std::span<const uint64_t> selectedNodeIds,
            std::string_view currentBufferText,
            std::string& outStatusMessage,
            size_t* outRestoredCursor = nullptr);

        [[nodiscard]] DagProjectionOutput buildDagProjection(std::string_view activeFileKey, std::string_view filterQuery) const;
        [[nodiscard]] std::string buildNodePreview(
            uint64_t nodeId,
            std::string_view currentFileText,
            bool showDiffPreview,
            size_t& outFocusLine) const;

        [[nodiscard]] static std::filesystem::path resolveFileHistoryPath(const std::filesystem::path& workspaceRoot, std::string_view fileKey);
        [[nodiscard]] std::string serializeFileHistory(const std::string& fileKey) const;

        bool deserializeFileHistory(
            const std::string& fileKey,
            std::string_view payload,
            std::string_view currentBufferText);

        bool saveFileHistory(const std::filesystem::path& workspaceRoot, const std::string& fileKey) const;
        bool loadFileHistory(
            const std::filesystem::path& workspaceRoot,
            const std::string& fileKey,
            std::string_view currentBufferText);

    private:
        void resetSubtreeToHash(const std::string& fileKey, const StateHash& textHash);
        uint64_t appendNodeWithEdge(
            uint64_t parentId,
            HistoryChange node,
            uint64_t undoParentId,
            bool updatePreferred = true);
        void pruneExcessHistory();
    };
}

#endif // HISTORY_HISTORY_H
