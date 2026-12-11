#ifndef GRAPH_MENU_MODEL_H
#define GRAPH_MENU_MODEL_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "document/buffer.h"

namespace rogue
{
    enum class GraphBackend : uint8_t
    {
        LocalHistory = 0,
        Jujutsu
    };

    enum class GraphOp : uint8_t
    {
        None = 0,
        Close,
        Rewind,
        Replay,
        Merge,
        Split,
        TogglePreviewMode
    };

    struct GraphRow
    {
        uint64_t m_nodeId{ 0ULL };
        std::string m_fileKey{};        // File subtree this row belongs to (UI projection only)
        std::string m_revisionId{};     // 8-char SHA-256 hex, #nodeId, or jj change ID
        std::string m_graphRail{};      // UTF-8 DAG node rail ("@ ", "│ ○ ", "○ │ ")
        std::string m_connectorRail{};  // UTF-8 DAG edge connector below row ("│", "├─╯", "├─╮")
        std::string m_summary{};        // File branch header, command delta, or jj description
        std::vector<uint64_t> m_parents{};
        bool m_isCurrent{ false };
        bool m_isRoot{ false };
        bool m_selected{ false };
    };

    struct GraphMenuActionRequest
    {
        GraphOp m_op{ GraphOp::None };
        std::string m_fileKey{};
        uint64_t m_cursorNodeId{ 0ULL };
        std::optional<uint64_t> m_anchorA{ std::nullopt };
        std::optional<uint64_t> m_anchorB{ std::nullopt };
        std::vector<uint64_t> m_selectedNodeIds{};
    };

    struct GraphMenuModel
    {
        GraphBackend m_backend{ GraphBackend::LocalHistory };
        std::string m_title{};
        std::string m_fileKey{};          // Currently focused file subtree
        std::string m_fileFilterQuery{};  // Fuzzy filename search filter
        bool m_filterMode{ false };       // True while typing into m_fileFilterQuery
        std::string m_statusMessage{};
        bool m_showDiffPreview{ true };

        std::vector<GraphRow> m_rows{};
        size_t m_cursor{ 0ULL };
        std::optional<uint64_t> m_anchorA{ std::nullopt };
        std::optional<uint64_t> m_anchorB{ std::nullopt };

        const Buffer* m_previewBuffer{ nullptr };
        size_t m_focusLine{ 0ULL };
        bool m_focusInPreview{ false };
        mutable uint32_t m_previewScrollOffset{ 0U };
        mutable bool m_previewScrollManual{ false };
        uint32_t m_previewHorizontalOffset{ 0U };

        [[nodiscard]] const GraphRow* cursorRow() const noexcept
        {
            return (m_cursor < m_rows.size()) ? &m_rows[m_cursor] : nullptr;
        }

        [[nodiscard]] bool canFocusPreview() const noexcept;
        bool focusPreview() noexcept;
        bool focusList() noexcept;
        void resetPreviewScroll() noexcept;
        void scrollPreviewVertical(int32_t delta, uint32_t visibleRows = 0U) noexcept;
        void scrollPreviewHorizontal(int32_t delta) noexcept;
    };
}

#endif // GRAPH_MENU_MODEL_H
