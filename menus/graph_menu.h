#ifndef MENUS_GRAPH_MENU_H
#define MENUS_GRAPH_MENU_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "algorithms/history.h"
#include "workspace/jj_client.h"
#include "view/graph_menu_model.h"

namespace rogue
{
    // Case-insensitive fuzzy filename matcher; returns positive score on match, 0 on miss
    [[nodiscard]] uint32_t scoreFuzzyFilename(std::string_view filename, std::string_view query) noexcept;

    // Populates the multi-file tree log filtered by model.m_fileFilterQuery (activeFile prioritized first)
    void populateFromHistoryGraph(
        GraphMenuModel& model,
        const HistoryGraph& graph,
        const std::string& activeFileKey = "");

    // Populates the reusable DAG menu from `jj log` entries (Space + ; + h)
    void populateFromJujutsu(
        GraphMenuModel& model,
        const std::vector<JjLogEntry>& entries,
        std::string_view repoLabel);

    [[nodiscard]] GraphMenuActionRequest handleGraphMenuKey(GraphMenuModel& model, char key) noexcept;

    std::optional<std::string> executeHistoryGraphAction(
        GraphMenuModel& model,
        HistoryGraph& graph,
        const GraphMenuActionRequest& req,
        std::string_view currentBufferText);

    [[nodiscard]] std::string buildHistoryPreviewText(
        const GraphMenuModel& model,
        const HistoryGraph& graph);
}

#endif // MENUS_GRAPH_MENU_H
