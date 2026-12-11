#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "driver/boot_modes.h"
#include "driver/menu_modes.h"

namespace rogue
{
    namespace
    {
        class MenuModesTest : public ::testing::Test
        {
        protected:
            EditorState m_state{};
            OutboxSet m_outboxes{};

            void SetUp() override
            {
                seedWorkspace("alpha foo beta foo\nsecond line\n\t indented\tline\r\n");
            }

            void seedWorkspace(const std::string_view initialText)
            {
                m_state = EditorState{};
                m_outboxes = OutboxSet{};

                Workspace ws{};
                ws.m_id = 1U;
                ws.m_activeDirectory = "/tmp/rogue_menu_test";

                Buffer buf{};
                buf.m_id = 1U;
                buf.setFilePath("/tmp/rogue_menu_test/main.cpp");
                buf.hydrateColdPayload(std::string{ initialText });

                Window win{};
                win.m_id = 1U;
                win.m_bufferId = buf.m_id;
                win.m_width = 80U;

                win.m_height = 24U;
                win.m_cursorIndex = 0ULL;

                ws.m_buffers.push_back(std::move(buf));
                ws.m_windows.push_back(std::move(win));
                ws.m_activeWindowId = 1U;

                m_state.m_workspaces.m_workspaces.push_back(std::move(ws));
                m_state.m_workspaces.m_activeIndex = 0ULL;
            }

            Workspace& ws()
            { return m_state.m_workspaces.m_workspaces.front(); }
            Buffer& buf()
            { return ws().m_buffers.front(); }

            Window& win()
            { return ws().m_windows.front(); }
        };

        // ---------------------------------------------------------------------
        // 1. Pure Helpers: Trim, Path Split, Case-Insensitive, Fuzzy, Snippets
        // ---------------------------------------------------------------------

        TEST_F(MenuModesTest, StringAndPathHelpers)
        {
            EXPECT_EQ(trimMenuWhitespace(" \t hello \r\n"), "hello");
            EXPECT_EQ(trimMenuWhitespace(" \t\n"), "");

            const auto [f1, d1]{ splitMenuPath("src/driver/menu_modes.cpp") };
            EXPECT_EQ(f1, "menu_modes.cpp");
            EXPECT_EQ(d1, "src/driver");

            const auto [f2, d2]{ splitMenuPath("standalone.txt") };
            EXPECT_EQ(f2, "standalone.txt");
            EXPECT_EQ(d2, "");

            EXPECT_TRUE(containsCaseInsensitive("HelloWorld", "wOrLd"));
            EXPECT_TRUE(containsCaseInsensitive("abc", ""));
            EXPECT_FALSE(containsCaseInsensitive("ab", "abc"));

            // Fuzzy scoring: boundary/consecutive match beats scattered match
            int32_t tightScore{ 0 };
            int32_t looseScore{ 0 };
            EXPECT_TRUE(fuzzyScoreCandidate("menu", "driver/menu_modes.cpp", tightScore));
            EXPECT_TRUE(fuzzyScoreCandidate("menu", "xxmxxexxnxxu", looseScore));
   
            EXPECT_GT(tightScore, looseScore);
            
            int32_t missScore{ 0 };
            EXPECT_FALSE(fuzzyScoreCandidate("zzz", "driver/menu_modes.cpp", missScore));

            // Line snippet extraction: strips leading indent, replaces tabs, respects maxBytes
            EXPECT_EQ(extractBufferLineSnippet(buf(), 0U, 64ULL), "");
            EXPECT_EQ(extractBufferLineSnippet(buf(), 3U, 64ULL), "indented line");
            EXPECT_EQ(extractBufferLineSnippet(buf(), 3U, 8ULL), "indented");
        }

        // ---------------------------------------------------------------------
        // 2. Replace Collection & Descending Patch Application
        // ---------------------------------------------------------------------

        TEST_F(MenuModesTest, CollectAndApplyReplacementsDescendingPreservesOffsets)
        {
            std::vector<AsyncMenuRow> rows{};
            collectBufferReplaceRows(buf(), "", rows);
            EXPECT_TRUE(rows.empty());

            collectBufferReplaceRows(buf(), "foo", rows);
            ASSERT_EQ(rows.size(), 2ULL);
            EXPECT_EQ(rows[0].m_targetLine, 1ULL);
            EXPECT_EQ(rows[1].m_targetLine, 1ULL);

            EXPECT_LT(rows[0].m_targetByteOffset, rows[1].m_targetByteOffset);

            // Build items in ascending order (plus one disabled and one other-file item)
            std::vector<ReplaceMatchItem> items{
                ReplaceMatchItem{
                    .m_targetPath = buf().m_filePath,
                    .m_byteOffset = rows[0].m_targetByteOffset,
                    .m_matchLength = rows[0].m_matchLength,
                    .m_enabled = true
                },
                ReplaceMatchItem{
                    .m_targetPath = buf().m_filePath,
                    .m_byteOffset = rows[1].m_targetByteOffset,
                    .m_matchLength = rows[1].m_matchLength,
                    .m_enabled = true
                },
                ReplaceMatchItem{
                    .m_targetPath = buf().m_filePath,
                    .m_byteOffset = 0ULL,
                    .m_matchLength = 5ULL,
                    .m_enabled = false
                },
                ReplaceMatchItem{
                    .m_targetPath = "/tmp/other.cpp",
                    .m_byteOffset = 0ULL,
                    .m_matchLength = 5ULL,
                    .m_enabled = true
                }
            };

            m_outboxes.m_storage.clear();
            applyEnabledReplacementsToBuffer(buf(), items, "LONGER_BAR", m_outboxes, ws().m_id);

            EXPECT_EQ(buf().m_data.toString(), "alpha LONGER_BAR beta LONGER_BAR\nsecond line\n\t indented\tline\r\n");
            ASSERT_EQ(m_outboxes.m_storage.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_storage.back().m_kind, StorageRequestKind::SaveBuffer);
        }

        // ---------------------------------------------------------------------
        // 3. acceptCodeAnalysisMenu: Expandable Nodes vs Violation Path Parsing
        // ---------------------------------------------------------------------

        TEST_F(MenuModesTest, AcceptCodeAnalysisMenuExpandToggleAndViolationJump)
        {
            (void)openCodeAnalysisMenu(m_state, m_outboxes, &kNormalMode);
            m_outboxes.m_analysis.clear();

            // Expandable node ("violtype:0") toggles expansion and stays in menu
            m_state.m_menu.m_surface.m_options = {
                MenuOption{ .m_label = "Short Functions", .m_targetPath = "violtype:0", .m_expandable = false }
            };
            m_state.m_menu.m_surface.m_selectedIndex = 0ULL;

            const size_t initialExpanded{ m_state.m_menu.m_expandedAnalysisKeys.size() };
            const StepOutcome expOut{ acceptCodeAnalysisMenu(m_state, m_outboxes) };
            EXPECT_EQ(expOut.m_hotSwapMode, nullptr);
            EXPECT_EQ(m_state.m_menu.m_expandedAnalysisKeys.size(), initialExpanded + 1ULL);
   
            EXPECT_EQ(m_state.m_menu.m_expandedAnalysisKeys.back(), "violtype:0");
   
            // Calling again collapses it
            (void)acceptCodeAnalysisMenu(m_state, m_outboxes);
            EXPECT_EQ(m_state.m_menu.m_expandedAnalysisKeys.size(), initialExpanded);
         
            // Violation row ("viol:0") extracts file path from m_detail ("main.cpp:2") and jumps
            m_state.m_menu.m_surface.m_options = {
                MenuOption{
                    .m_label = "Short fn",
                    .m_detail = "main.cpp:2",
                    .m_targetPath = "viol:0",
                    .m_targetLine = 2ULL
                }
            };
            m_state.m_menu.m_surface.m_selectedIndex = 0ULL;

            const StepOutcome jumpOut{ acceptCodeAnalysisMenu(m_state, m_outboxes) };
            EXPECT_EQ(jumpOut.m_hotSwapMode, &kNormalMode);
            EXPECT_FALSE(m_state.m_menu.m_surface.m_visible);
            EXPECT_GT(win().m_cursorIndex, 0ULL);
        }

        // ---------------------------------------------------------------------
        // 4. AI Settings: Boolean Toggles & Scalar Validation Bounds
        // ---------------------------------------------------------------------

        TEST_F(MenuModesTest, AiSettingsTogglesAndScalarValidation)
        {
            (void)openAiSettingsMenu(m_state, m_outboxes, &kNormalMode);

            // Toggle entity 9 (m_contextEnabled)
            const bool initialCtx{ m_state.m_aiConfig.m_contextEnabled };
            for(size_t i{ 0ULL }; i < m_state.m_menu.m_surface.m_options.size(); ++i)
            {
                if(m_state.m_menu.m_surface.m_options[i].m_entityId == 9ULL)
                {
                    m_state.m_menu.m_surface.m_selectedIndex = i;
                    break;
                }
            }
            const StepOutcome togOut{ acceptAiSettingsMenu(m_state, m_outboxes) };

            EXPECT_EQ(togOut.m_hotSwapMode, nullptr);
            EXPECT_NE(m_state.m_aiConfig.m_contextEnabled, initialCtx);

            // Scalar validation: below min is rejected, valid is applied
            m_state.m_aiConfig.m_maxContextTokens = 4096U;
            m_state.m_menu.m_settingKey = "max_context_tokens";
            m_state.m_menu.m_surface.m_query = "128"; // < 256 min
            (void)acceptAiScalarEditMenu(m_state, m_outboxes);

            EXPECT_EQ(m_state.m_aiConfig.m_maxContextTokens, 4096U);

            m_state.m_menu.m_settingKey = "max_context_tokens";
            m_state.m_menu.m_surface.m_query = "8192";
            (void)acceptAiScalarEditMenu(m_state, m_outboxes);
            EXPECT_EQ(m_state.m_aiConfig.m_maxContextTokens, 8192U);

            // Temperature bounds [0.0, 2.0] and invalid text
            m_state.m_aiConfig.m_temperature = 0.5f;
            m_state.m_menu.m_settingKey = "temperature";
            m_state.m_menu.m_surface.m_query = "2.5"; // > 2.0
            (void)acceptAiScalarEditMenu(m_state, m_outboxes);

            EXPECT_FLOAT_EQ(m_state.m_aiConfig.m_temperature, 0.5f);

            m_state.m_menu.m_settingKey = "temperature";
            m_state.m_menu.m_surface.m_query = "0.75";
            (void)acceptAiScalarEditMenu(m_state, m_outboxes);
            EXPECT_FLOAT_EQ(m_state.m_aiConfig.m_temperature, 0.75f);

            // GPU layers allows -1, rejects -2
            m_state.m_aiConfig.m_gpuLayers = 0;
            m_state.m_menu.m_settingKey = "gpu_layers";
            m_state.m_menu.m_surface.m_query = "-2";
            (void)acceptAiScalarEditMenu(m_state, m_outboxes);

            EXPECT_EQ(m_state.m_aiConfig.m_gpuLayers, 0);

            m_state.m_menu.m_settingKey = "gpu_layers";
            m_state.m_menu.m_surface.m_query = "-1";
            (void)acceptAiScalarEditMenu(m_state, m_outboxes);
            EXPECT_EQ(m_state.m_aiConfig.m_gpuLayers, -1);
        }

        // ---------------------------------------------------------------------
        // 5. stepMenuCompleteNewFileTab: Longest Common Prefix Completion
        // ---------------------------------------------------------------------

        TEST_F(MenuModesTest, NewFileTabCompletesLongestCommonPrefixThenSelected)
        {
            const CommandArgs empty{};
            m_state.m_menu.m_surface.m_query = "dr";
            m_state.m_menu.m_surface.m_options = {
                MenuOption{ .m_label = "driver_alpha.cpp" },
                MenuOption{ .m_label = "driver_beta.cpp" }
            };

            m_state.m_menu.m_surface.m_selectedIndex = 1ULL;

            // First Tab extends query to LCP "driver_"
            (void)stepMenuCompleteNewFileTab(m_state, m_outboxes, empty);
            EXPECT_EQ(m_state.m_menu.m_surface.m_query, "driver_");
            EXPECT_EQ(m_state.m_menu.m_surface.m_selectedIndex, 0ULL);

            // Second Tab (LCP no longer longer than query) completes selected option
            (void)stepMenuCompleteNewFileTab(m_state, m_outboxes, empty);
            EXPECT_EQ(m_state.m_menu.m_surface.m_query, "driver_alpha.cpp");
        }

        // ---------------------------------------------------------------------
        // 6. Dual-Input Replace Focus State Machine & 3-Char Grep Guard
        // ---------------------------------------------------------------------

        TEST_F(MenuModesTest, ReplaceFocusAdvanceRetreatAndGrepMinLengthGuard)
        {
            const CommandArgs empty{};
            (void)openReplaceInBufferMenu(m_state, m_outboxes, &kNormalMode);
            ASSERT_EQ(m_state.m_menu.m_surface.m_activeInputIndex, 0ULL);

            // Advance: Input 0 -> Input 1 -> Options List (kReplaceListMode)
            EXPECT_EQ(stepReplaceAdvanceFocus(m_state, m_outboxes, empty).m_hotSwapMode, nullptr);
            EXPECT_EQ(m_state.m_menu.m_surface.m_activeInputIndex, 1ULL);

            EXPECT_EQ(stepReplaceAdvanceFocus(m_state, m_outboxes, empty).m_hotSwapMode, &kReplaceListMode);
            EXPECT_TRUE(m_state.m_menu.m_surface.m_focusInOptions);

            // Retreat: Options List -> Input 1 -> Input 0 -> Closes menu to kNormalMode
            EXPECT_EQ(stepReplaceRetreatFocus(m_state, m_outboxes, empty).m_hotSwapMode, &kReplaceInputMode);
            EXPECT_FALSE(m_state.m_menu.m_surface.m_focusInOptions);
            EXPECT_EQ(m_state.m_menu.m_surface.m_activeInputIndex, 1ULL);

            EXPECT_EQ(stepReplaceRetreatFocus(m_state, m_outboxes, empty).m_hotSwapMode, nullptr);
            EXPECT_EQ(m_state.m_menu.m_surface.m_activeInputIndex, 0ULL);

            EXPECT_EQ(stepReplaceRetreatFocus(m_state, m_outboxes, empty).m_hotSwapMode, &kNormalMode);
            EXPECT_FALSE(m_state.m_menu.m_surface.m_visible);

            // Grep workspace files requires >= 3 characters
            (void)openFindContentFilesMenu(m_state, m_outboxes, &kNormalMode);
            m_outboxes.m_search.clear();
            m_state.m_menu.m_surface.m_query = "ab";
            refreshFindContentFilesMenu(m_state, m_outboxes);

            EXPECT_TRUE(m_outboxes.m_search.empty());

            m_state.m_menu.m_surface.m_query = "abc";
            refreshFindContentFilesMenu(m_state, m_outboxes);
            ASSERT_EQ(m_outboxes.m_search.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_search.back().m_kind, SearchRequestKind::GrepWorkspaceFiles);
        }
    } // namespace
} // namespace rogue