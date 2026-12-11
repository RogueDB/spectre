#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "driver/boot_modes.h"
#include "driver/graph_modes.h"

namespace rogue
{
    namespace
    {
        class GraphModesTest : public ::testing::Test
        {
        protected:
            EditorState m_state{};
            OutboxSet m_outboxes{};

            void SetUp() override
            {
                Workspace ws{};
                ws.m_id = 1U;
                ws.m_activeDirectory = "/tmp/rogue_graph_test";
                ws.m_resolvedDirectory = "/tmp/rogue_graph_test";

                Buffer buf{};
                buf.m_id = 1U;
                buf.setFilePath("/tmp/rogue_graph_test/app.cpp");
                buf.hydrateColdPayload("int main() { return 0; }\n");

                Window win{};
                win.m_id = 1U;
                win.m_bufferId = buf.m_id;

                ws.m_buffers.push_back(std::move(buf));
                ws.m_windows.push_back(std::move(win));
                ws.m_activeWindowId = 1U;

                m_state.m_workspaces.m_workspaces.push_back(std::move(ws));
                m_state.m_workspaces.m_activeIndex = 0ULL;
            }

            void seedGraphRow(const std::string_view fileKey, const std::string_view revId, const uint64_t nodeId)
            {
                GraphRow row{};
                row.m_fileKey = std::string{ fileKey };
                row.m_revisionId = std::string{ revId };
                row.m_nodeId = nodeId;

                m_state.m_menu.m_graphSurface.m_rows.push_back(std::move(row));
                m_state.m_menu.m_graphSurface.m_cursor = 0ULL;
            }
        };

        // ---------------------------------------------------------------------
        // 1. Backend Payload Routing (LocalHistory vs Jujutsu)
        // ---------------------------------------------------------------------

        TEST_F(GraphModesTest, QueryPayloadsRouteByBackend)
        {
            // LocalHistory: rows & preview send buffer text
            (void)openHistoryGraphMenu(m_state, m_outboxes, &kNormalMode);
            ASSERT_EQ(m_outboxes.m_storage.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_storage.back().m_kind, StorageRequestKind::QueryGraphRows);
            EXPECT_EQ(m_outboxes.m_storage.back().m_payload, "int main() { return 0; }\n");

            m_outboxes.m_storage.clear();
            queueGraphPreviewQuery(m_state, m_outboxes); // no cursor row -> no-op
            EXPECT_TRUE(m_outboxes.m_storage.empty());

            seedGraphRow("/tmp/rogue_graph_test/app.cpp", "rev1", 42ULL);
            queueGraphPreviewQuery(m_state, m_outboxes);
            ASSERT_EQ(m_outboxes.m_storage.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_storage.back().m_kind, StorageRequestKind::QueryGraphPreview);

            EXPECT_EQ(m_outboxes.m_storage.back().m_payload, "int main() { return 0; }\n");
            EXPECT_EQ(m_outboxes.m_storage.back().m_cursorNodeId, 42ULL);

            // JujutsuLog: rows send filter query, preview sends revisionId
            m_outboxes.m_storage.clear();
            (void)openJjLogMenu(m_state, m_outboxes, &kNormalMode);
            m_outboxes.m_storage.clear();

            m_state.m_menu.m_graphSurface.m_fileFilterQuery = "driver/";
            queueGraphRowsQuery(m_state, m_outboxes);
            ASSERT_EQ(m_outboxes.m_storage.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_storage.back().m_payload, "driver/");

            m_outboxes.m_storage.clear();
            seedGraphRow("driver/app.cpp", "kmkuslsw", 7ULL);
            queueGraphPreviewQuery(m_state, m_outboxes);
            ASSERT_EQ(m_outboxes.m_storage.size(), 1ULL);

            EXPECT_EQ(m_outboxes.m_storage.back().m_payload, "kmkuslsw");
        }

        // ---------------------------------------------------------------------
        // 2. Mutation Guard: LocalHistory Only
        // ---------------------------------------------------------------------

        TEST_F(GraphModesTest, MutationOpBlockedOnNonLocalBackendAndQueuedOnLocal)
        {
            // Jujutsu backend -> rejected with status message, no StorageRequest
            (void)openJjDiffMenu(m_state, m_outboxes, &kNormalMode);
            m_outboxes.m_storage.clear();
            seedGraphRow("app.cpp", "@", 1ULL);

            queueGraphMutationOp(m_state, m_outboxes, GraphOpKind::Rewind);
            EXPECT_TRUE(m_outboxes.m_storage.empty());
            EXPECT_FALSE(m_state.m_menu.m_graphSurface.m_statusMessage.empty());

            // LocalHistory backend -> queues ExecuteGraphOp with cursor node
            (void)openHistoryGraphMenu(m_state, m_outboxes, &kNormalMode);
            m_outboxes.m_storage.clear();
            seedGraphRow("/tmp/rogue_graph_test/app.cpp", "r1", 99ULL);

            queueGraphMutationOp(m_state, m_outboxes, GraphOpKind::Merge);
            ASSERT_EQ(m_outboxes.m_storage.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_storage.back().m_kind, StorageRequestKind::ExecuteGraphOp);
            EXPECT_EQ(m_outboxes.m_storage.back().m_graphOp, GraphOpKind::Merge);

            EXPECT_EQ(m_outboxes.m_storage.back().m_cursorNodeId, 99ULL);
        }

        // ---------------------------------------------------------------------
        // 3. Preview Exit Mode Routing
        // ---------------------------------------------------------------------

        TEST_F(GraphModesTest, ExitPreviewReturnsToFilterOrListBasedOnCaretFlag)
        {
            const CommandArgs empty{};
            GraphMenuModel& g{ m_state.m_menu.m_graphSurface };

            g.m_focusInPreview = true;
            g.m_showFilterCaret = true;
            const StepOutcome toFilter{ stepGraphExitPreviewMode(m_state, m_outboxes, empty) };
            EXPECT_EQ(toFilter.m_hotSwapMode, &kGraphFilterMode);

            EXPECT_FALSE(g.m_focusInPreview);

            g.m_focusInPreview = true;
            g.m_showFilterCaret = false;
            const StepOutcome toList{ stepGraphExitPreviewMode(m_state, m_outboxes, empty) };
            EXPECT_EQ(toList.m_hotSwapMode, &kGraphListMode);

            EXPECT_FALSE(g.m_focusInPreview);
        }

        // ---------------------------------------------------------------------
        // 4. Filter Append / Backspace Cursor Reset & Empty Guard
        // ---------------------------------------------------------------------

        TEST_F(GraphModesTest, FilterAppendAndBackspaceResetCursorAndGuardEmpty)
        {
            const CommandArgs empty{};
            GraphMenuModel& g{ m_state.m_menu.m_graphSurface };

            // Backspace on empty query -> no-op
            EXPECT_EQ(stepGraphFilterBackspace(m_state, m_outboxes, empty).m_damage, DamageNone);

            // Append resets cursor & scroll
            g.m_cursor = 5ULL;
            g.m_scrollRowIndex = 3ULL;
            CommandArgs ch{};
            ch.m_char = U'a';

            EXPECT_EQ(stepGraphFilterAppendChar(m_state, m_outboxes, ch).m_damage, DamageMenu);
            EXPECT_EQ(g.m_fileFilterQuery, "a");
            EXPECT_EQ(g.m_cursor, 0ULL);
            EXPECT_EQ(g.m_scrollRowIndex, 0ULL);

            // Backspace pops and resets cursor & scroll
            g.m_cursor = 4ULL;
            g.m_scrollRowIndex = 2ULL;
            EXPECT_EQ(stepGraphFilterBackspace(m_state, m_outboxes, empty).m_damage, DamageMenu);
            EXPECT_TRUE(g.m_fileFilterQuery.empty());

            EXPECT_EQ(g.m_cursor, 0ULL);
            EXPECT_EQ(g.m_scrollRowIndex, 0ULL);
        }
    } // namespace
} // namespace rogue