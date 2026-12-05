#ifndef HISTORY_H
#define HISTORY_H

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

    struct Change
    {
        uint32_t m_begin{ 0U };
        uint32_t m_erasedCount{ 0U };
        std::string m_beforeText{};
        std::string m_replacement{};
        HistoryAction m_action{ HistoryAction::None };
    };

    struct HistoryEdge
    {
        uint64_t m_from{ 0ULL };
        uint64_t m_to{ 0ULL };
    };

    enum class DriftStatus : uint8_t
    {
        Clean = 0,
        ExternalChangeDiscarded
    };

    struct FileSubtreeState
    {
        uint64_t m_rootNodeId{ 0ULL };
        uint64_t m_currentNodeId{ 0ULL };
        StateHash m_currentHash{};
        size_t m_changeCount{ 0ULL };
        std::vector<uint64_t> m_redoStack{};
    };

    [[nodiscard]] StateHash computeStateHash(std::string_view content) noexcept;
    [[nodiscard]] std::string formatStateHashHex(const StateHash& hash, size_t hexChars = 16ULL);
    [[nodiscard]] HistoryAction classifyDiffAction(uint32_t erasedCount, std::string_view replacement) noexcept;

    struct HistoryGraph
    {
        std::vector<Change> m_nodes{};
        std::vector<HistoryEdge> m_edges{};
        std::vector<uint64_t> m_primaryParent{};
        std::vector<std::optional<uint64_t>> m_preferredChild{};
        std::vector<uint64_t> m_undoParent{};

        // File-level branching off kGlobalCommitRootId (0)
        std::unordered_map<std::string, FileSubtreeState> m_files{};
        std::unordered_map<uint64_t, std::string> m_fileRootToKey{};
        std::string m_activeFile{};

        HistoryGraph();

        uint64_t registerFile(std::string fileKey, std::string_view workingText);
        void discardFileHistory(const std::string& fileKey, std::string_view currentBufferText);

        [[nodiscard]] const FileSubtreeState* subtreeFor(const std::string& fileKey) const noexcept;
        [[nodiscard]] FileSubtreeState* subtreeFor(const std::string& fileKey) noexcept;
        [[nodiscard]] std::optional<uint64_t> rootOfFile(const std::string& fileKey) const noexcept;
        [[nodiscard]] std::optional<uint64_t> currentNodeOfFile(const std::string& fileKey) const noexcept;
        [[nodiscard]] std::optional<uint64_t> fileRootOfNode(uint64_t nodeId) const noexcept;
        [[nodiscard]] const std::string* fileKeyOfNode(uint64_t nodeId) const noexcept;

        // If currentBufferText (or trackedFile on disk) differs from the recorded hash,
        // discards the file's entire undo/redo history and re-anchors cleanly.
        DriftStatus verifyOrDiscardExternalChanges(
            const std::string& fileKey,
            std::string_view currentBufferText,
            const std::optional<std::filesystem::path>& trackedFile = std::nullopt);

        // Directly captures [begin, begin + erasedCount) as m_beforeText without diffing.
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

        [[nodiscard]] std::optional<uint64_t> parentOf(uint64_t nodeId) const noexcept;
        [[nodiscard]] std::vector<uint64_t> parentsOf(uint64_t nodeId) const;
        [[nodiscard]] std::vector<uint64_t> childrenOf(uint64_t nodeId) const;
        [[nodiscard]] std::vector<uint64_t> lineageToNode(uint64_t nodeId) const;
        [[nodiscard]] std::optional<uint64_t> lowestCommonAncestor(uint64_t nodeA, uint64_t nodeB) const;

        // Per-file persistence under <workspaceRoot>/.spectre/history/<hash>.hist
        [[nodiscard]] static std::filesystem::path resolveFileHistoryPath(
            const std::filesystem::path& workspaceRoot,
            std::string_view fileKey);

        [[nodiscard]] std::string serializeFileHistory(const std::string& fileKey) const;
        bool deserializeFileHistory(
            const std::string& fileKey,
            std::string_view payload,
            std::string_view currentBufferText);

        bool saveFileHistory(
            const std::filesystem::path& workspaceRoot,
            const std::string& fileKey) const;

        bool loadFileHistory(
            const std::filesystem::path& workspaceRoot,
            const std::string& fileKey,
            std::string_view currentBufferText);

    private:
        void ensureGlobalRoot();
        void pruneFileHistory(const std::string& fileKey);
        [[nodiscard]] bool nodeBelongsToFile(uint64_t nodeId, const std::string& fileKey) const noexcept;
        [[nodiscard]] static bool applyDelta(std::string& text, const Change& delta);
        [[nodiscard]] static bool applyInverseDelta(std::string& text, const Change& delta);
        [[nodiscard]] std::optional<uint64_t> undoTargetOf(uint64_t nodeId) const noexcept;
        uint64_t appendNodeWithEdge(
            uint64_t parentId,
            Change node,
            uint64_t undoParentId,
            bool updatePreferred = true);
    };
}

#endif // HISTORY_H
