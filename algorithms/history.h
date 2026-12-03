#ifndef ALGORITHMS_HISTORY_H
#define ALGORITHMS_HISTORY_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rogue
{
    inline constexpr uint64_t kNoHistoryNode{ UINT64_MAX };
    inline constexpr uint64_t kGlobalCommitRootId{ 0ULL };

    using StateHash = std::array<uint64_t, 4>;

    // Retrieves the immutable base content for (commitId, fileKey) on demand (e.g. via `jj file show`)
    using BaseContentResolver = std::function<std::optional<std::string>(
        std::string_view commitId,
        std::string_view fileKey)>;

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

    struct Change
    {
        uint32_t m_begin{ 0U };
        uint32_t m_erasedCount{ 0U };
        std::string m_replacement{};
        HistoryAction m_action{ HistoryAction::None };
        bool m_isExternal{ false };
    };

    struct HistoryEdge
    {
        uint64_t m_from{ 0ULL };
        uint64_t m_to{ 0ULL };
    };
    
    struct HistoryPruneLimits
    {
        size_t m_maxNodesPerFile{ 100ULL };
        size_t m_maxBytesPerFile{ 25ULL * 1024ULL };
        size_t m_maxRepoBytes{ 500ULL * 1024ULL };
    };

    enum class DriftStatus : uint8_t
    {
        Clean = 0,
        BaseHashMismatch
    };

    enum class MergeStatus : uint8_t
    {
        Merged = 0,
        ConflictDetected,
        InvalidBranch
    };

    struct MergeResult
    {
        MergeStatus m_status{ MergeStatus::InvalidBranch };
        std::optional<uint64_t> m_mergedNodeId{ std::nullopt };
        std::optional<std::string> m_mergedText{ std::nullopt };
    };

    struct ReplayResult
    {
        uint64_t m_headNodeId{ 0ULL };
        std::string m_text{};
    };

    struct SplitBranchesResult
    {
        uint64_t m_branchAHead{ 0ULL };
        uint64_t m_branchBHead{ 0ULL };
        std::string m_branchAText{};
        std::string m_branchBText{};
    };

    struct FileSubtreeState
    {
        uint64_t m_rootNodeId{ 0ULL };
        uint64_t m_currentNodeId{ 0ULL };
        StateHash m_baseHash{};
        std::vector<uint64_t> m_redoStack{};
        
        uint64_t m_cachedNodeId{ 0ULL };
	    std::string m_cachedText{};

    };

    [[nodiscard]] StateHash computeStateHash(std::string_view content) noexcept;
    [[nodiscard]] std::string formatStateHashHex(const StateHash& hash, size_t hexChars = 16ULL);
    [[nodiscard]] HistoryAction classifyDiffAction(uint32_t erasedCount, std::string_view replacement) noexcept;

    struct HistoryGraph
    {
        std::string m_baseCommitId{};
        std::vector<Change> m_nodes{};
        std::vector<HistoryEdge> m_edges{};
        std::vector<uint64_t> m_primaryParent{};
        std::vector<std::optional<uint64_t>> m_preferredChild{};
        std::vector<uint64_t> m_undoParent{};

        // File-level branching off kGlobalCommitRootId (0)
        std::unordered_map<std::string, FileSubtreeState> m_files{};
        std::unordered_map<uint64_t, std::string> m_fileRootToKey{};
        std::string m_activeFile{};
        
        // Lazy base content provider (typically bound to JjClient::showFileAtRevision)
        BaseContentResolver m_baseResolver{};

        HistoryGraph();
        explicit HistoryGraph(std::string baseCommitId, BaseContentResolver resolver = {});

        void resetForNewCommit(std::string newBaseCommitId);
        void setBaseResolver(BaseContentResolver resolver) noexcept;

        uint64_t registerFile(std::string fileKey, std::string_view workingText);
        void reanchorFile(const std::string& fileKey, std::string_view workingText);

        [[nodiscard]] const FileSubtreeState* subtreeFor(const std::string& fileKey) const noexcept;
        [[nodiscard]] FileSubtreeState* subtreeFor(const std::string& fileKey) noexcept;
        [[nodiscard]] std::optional<uint64_t> rootOfFile(const std::string& fileKey) const noexcept;
        [[nodiscard]] std::optional<uint64_t> currentNodeOfFile(const std::string& fileKey) const noexcept;
        [[nodiscard]] std::optional<uint64_t> fileRootOfNode(uint64_t nodeId) const noexcept;
        [[nodiscard]] const std::string* fileKeyOfNode(uint64_t nodeId) const noexcept;

        // Replays all actions for fileKey and diffs against currentBufferText (and trackedFile if supplied).
        // Appends a marked external Change ('x', 'c', or 'i') if the replayed result differs.
        std::optional<uint64_t> syncExternalChanges(
            const std::string& fileKey,
            std::string_view currentBufferText,
            const std::optional<std::filesystem::path>& trackedFile = std::nullopt);

        DriftStatus verifyIntegrity(
            const std::string& fileKey,
            std::string_view currentBufferText,
            const std::optional<std::filesystem::path>& trackedFile = std::nullopt);

        [[nodiscard]] bool isExternalNode(uint64_t nodeId) const noexcept;
        [[nodiscard]] bool hasExternalChanges(const std::string& fileKey) const noexcept;

        [[nodiscard]] static Change computeDiffChange(
            std::string_view fromText,
            std::string_view toText,
            std::optional<HistoryAction> explicitAction = std::nullopt,
            bool isExternal = false);

        std::optional<uint64_t> recordChange(
            const std::string& fileKey,
            std::string_view currentBufferText,
            uint32_t begin,
            uint32_t erasedCount,
            std::string replacement,
            HistoryAction action = HistoryAction::None);

        std::optional<uint64_t> recordChange(
            const std::string& fileKey,
            std::string_view currentBufferText,
            uint32_t begin,
            uint32_t erasedCount,
            std::string replacement,
            const std::vector<char>& commands);

        std::optional<std::string> undo(const std::string& fileKey, std::string_view currentBufferText);
        std::optional<std::string> redo(
            const std::string& fileKey,
            std::string_view currentBufferText,
            std::optional<size_t> childBranchIdx = std::nullopt);

        std::optional<std::string> checkoutNode(
            const std::string& fileKey,
            uint64_t targetNodeId,
            std::string_view currentBufferText);

        [[nodiscard]] std::optional<std::string> resolveBaseText(const std::string& fileKey) const;
        [[nodiscard]] std::optional<std::string> materializeNode(uint64_t nodeId) const;

        std::optional<ReplayResult> replayOnto(
            const std::string& fileKey,
            uint64_t targetParentId,
            const std::vector<uint64_t>& sourceNodeIds,
            std::string_view currentBufferText);

        std::optional<SplitBranchesResult> splitBetweenBranches(
            const std::string& fileKey,
            uint64_t splitBaseNodeId,
            uint64_t sourceNodeId,
            uint64_t targetNodeId,
            const std::vector<size_t>& branchAIndices,
            const std::vector<size_t>& branchBIndices,
            const std::function<bool(const Change&, const Change&)>& sortLess,
            std::string_view currentBufferText);

        MergeResult mergeBranches(
            const std::string& fileKey,
            uint64_t branchAHead,
            uint64_t branchBHead,
            std::string_view currentBufferText);

        [[nodiscard]] std::optional<uint64_t> parentOf(uint64_t nodeId) const noexcept;
        [[nodiscard]] std::vector<uint64_t> parentsOf(uint64_t nodeId) const;
        [[nodiscard]] std::vector<uint64_t> childrenOf(uint64_t nodeId) const;
        [[nodiscard]] std::vector<uint64_t> lineageToNode(uint64_t nodeId) const;
        [[nodiscard]] std::optional<uint64_t> lowestCommonAncestor(uint64_t nodeA, uint64_t nodeB) const;

        // Direct raw binary serialization (no format conversions or compression)
        [[nodiscard]] std::string serializeHistoryLog() const;
        [[nodiscard]] bool deserializeHistoryLog(std::string_view payload);

    private:
    	size_t m_commitsSincePrune{ 0ULL };
    	void pruneHistory(const HistoryPruneLimits& limits = {});
        void ensureGlobalRoot();
        [[nodiscard]] bool nodeBelongsToFile(uint64_t nodeId, const std::string& fileKey) const noexcept;
        [[nodiscard]] std::optional<uint64_t> findExternalChildMatching(
            uint64_t parentNodeId,
            std::string_view parentText,
            std::string_view targetText) const;
        [[nodiscard]] static bool applyDelta(std::string& text, const Change& delta);
        [[nodiscard]] static bool deltasConflict(const Change& a, const Change& b) noexcept;
        [[nodiscard]] std::optional<uint64_t> undoTargetOf(uint64_t nodeId) const noexcept;
        [[nodiscard]] std::vector<Change> collectPathChanges(uint64_t fromNodeId, uint64_t toNodeId) const;
        uint64_t appendNodeWithEdge(
            uint64_t parentId,
            Change node,
            uint64_t undoParentId,
            bool updatePreferred = true);
    };
}

#endif // ALGORITHMS_HISTORY_H
