#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "completion/completion_popup.h"
#include "document/appearance.h"
#include "driver/boot_modes.h"
#include "driver/terminal_modes.h"

namespace rogue
{
    namespace
    {
        class BootModesTest : public ::testing::Test
        {
        protected:
            EditorState m_state{};
            OutboxSet m_outboxes{};

            void SetUp() override
            {
                seedWorkspace("alpha beta\ngamma delta\nepsilon\n");
            }

            void seedWorkspace(const std::string_view initialText)
            {
                m_state = EditorState{};
                m_outboxes = OutboxSet{};

                Workspace ws{};
                ws.m_id = 1U;
                ws.m_activeDirectory = "/tmp/rogue_test";

                Buffer buf{};
                buf.m_id = 1U;
                buf.setFilePath("/tmp/rogue_test/sample.cpp");
                buf.hydrateColdPayload(std::string{ initialText });

                Window win{};
                win.m_id = 1U;
                win.m_bufferId = buf.m_id;
                win.m_x = 0U;

                win.m_y = 0U;
                win.m_width = 40U;
                win.m_height = 10U;
                win.m_gutterWidth = 4U;

                win.m_showHeader = true;
                win.m_depth = 0U;
                win.m_cursorIndex = 0ULL;

                ws.m_buffers.push_back(std::move(buf));
                ws.m_windows.push_back(std::move(win));
                ws.m_activeWindowId = 1U;

                m_state.m_workspaces.m_workspaces.push_back(std::move(ws));
                m_state.m_workspaces.m_activeIndex = 0ULL;
            }

            Workspace& ws()
            { return m_state.m_workspaces.m_workspaces[m_state.m_workspaces.m_activeIndex]; }
            Buffer& buf()
            { return ws().m_buffers.front(); }

            Window& win()
            { return ws().m_windows.front(); }

            static CommandArgs argsCount(const uint32_t count)
            {
                CommandArgs a{};
                a.m_count = count;
                return a;
            }

            static CommandArgs argsChar(const char32_t ch, const uint32_t count = 1U)
            {
                CommandArgs a{};
                a.m_char = ch;
                a.m_count = count;
                return a;
            }
        };

        // ---------------------------------------------------------------------
        // 1. computeActiveCursorHighlight: geometry, culling, and occlusion
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, CursorHighlightGeometryCullingAndOcclusion)
        {
            // Valid visible cursor with header row (m_y=0 + 1 header = row 1, m_x=0 + 4 gutter = col 4)
            const CursorHighlight visible{ computeActiveCursorHighlight(ws(), ACCENT_YELLOW) };
            EXPECT_TRUE(visible.m_visible);
            EXPECT_EQ(visible.m_screenRow, 1U);
            EXPECT_EQ(visible.m_screenCol, 4U);

            EXPECT_EQ(visible.m_bgColor, ACCENT_YELLOW);

            // Guard: width <= gutterWidth
            win().m_width = win().m_gutterWidth;
            EXPECT_FALSE(computeActiveCursorHighlight(ws(), ACCENT_YELLOW).m_visible);
            win().m_width = 40U;

            // Guard: height <= headerRows
            win().m_height = 1U;
            EXPECT_FALSE(computeActiveCursorHighlight(ws(), ACCENT_YELLOW).m_visible);
            win().m_height = 10U;

            // Culled: cursor above scrollOffset
            win().m_scrollOffset = 2U;
            EXPECT_FALSE(computeActiveCursorHighlight(ws(), ACCENT_YELLOW).m_visible);
            win().m_scrollOffset = 0U;

            // Occluded by a higher-depth overlapping window
            Window overlay{};
            overlay.m_id = 2U;
            overlay.m_bufferId = buf().m_id;
            overlay.m_x = 0U;

            overlay.m_y = 0U;
            overlay.m_width = 20U;
            overlay.m_height = 5U;
            overlay.m_depth = 1U;

            ws().m_windows.push_back(std::move(overlay));
            EXPECT_FALSE(computeActiveCursorHighlight(ws(), ACCENT_YELLOW).m_visible);

            // Non-overlapping higher-depth window does not occlude
            ws().m_windows.back().m_x = 25U;
            EXPECT_TRUE(computeActiveCursorHighlight(ws(), ACCENT_YELLOW).m_visible);
        }

        // ---------------------------------------------------------------------
        // 2. tryActivateTerminalInsert
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, TryActivateTerminalInsertGuardsAndStateReset)
        {
            StepOutcome out{};

            // Non-terminal buffer -> false
            EXPECT_FALSE(tryActivateTerminalInsert(m_state, out));

            // Terminal buffer -> true, clears selection & secondary cursors, clamps saved offset
            buf().m_isTerminal = true;
            buf().m_savedCursorOffset = 9999ULL;
            win().m_secondaryCursors.push_back({ 2ULL });
            win().m_selectionActive = true;

            win().m_selectionLinewise = true;

            EXPECT_TRUE(tryActivateTerminalInsert(m_state, out));
            EXPECT_EQ(out.m_hotSwapMode, &kTerminalInsertMode);
            EXPECT_TRUE(win().m_secondaryCursors.empty());
            EXPECT_FALSE(win().m_selectionActive);

            EXPECT_FALSE(win().m_selectionLinewise);
            EXPECT_EQ(win().m_cursorIndex, buf().m_data.logicalSize());

            // Empty workspace list -> false
            m_state.m_workspaces.m_workspaces.clear();
            EXPECT_FALSE(tryActivateTerminalInsert(m_state, out));
        }

        // ---------------------------------------------------------------------
        // 3. Visual Mode Char/Line Toggles
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, VisualToggleSameExitsCrossFlipsLinewise)
        {
            const CommandArgs empty{};

            // Enter charwise visual, toggle linewise -> stays in Visual, flips flag
            EXPECT_EQ(stepEnterVisualChar(m_state, m_outboxes, empty).m_hotSwapMode, &kVisualMode);
            EXPECT_FALSE(win().m_selectionLinewise);

            const StepOutcome toLine{ stepVisualToggleLineOrExit(m_state, m_outboxes, empty) };
            EXPECT_EQ(toLine.m_hotSwapMode, nullptr);
            EXPECT_TRUE(win().m_selectionLinewise);
            EXPECT_TRUE(win().m_selectionActive);

            // Toggle linewise again -> exits to Normal and clears selection
            const StepOutcome exitFromLine{ stepVisualToggleLineOrExit(m_state, m_outboxes, empty) };
            EXPECT_EQ(exitFromLine.m_hotSwapMode, &kNormalMode);
            EXPECT_FALSE(win().m_selectionActive);

            // Enter linewise, switch to charwise, then toggle charwise to exit
            (void)stepEnterVisualLine(m_state, m_outboxes, empty);
            EXPECT_EQ(stepVisualToggleCharOrExit(m_state, m_outboxes, empty).m_hotSwapMode, nullptr);
            EXPECT_FALSE(win().m_selectionLinewise);
            EXPECT_EQ(stepVisualToggleCharOrExit(m_state, m_outboxes, empty).m_hotSwapMode, &kNormalMode);

            EXPECT_FALSE(win().m_selectionActive);
        }

        // ---------------------------------------------------------------------
        // 4. stepEnterMultiCursorMode: yank preservation & badge
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, EnterMultiCursorPreservesPrimaryYankOntoSecondary)
        {
            const CommandArgs empty{};
            win().m_cursorIndex = 3ULL;
            win().m_selectionActive = true;
            win().m_secondaryCursors.push_back({ 10ULL });

            win().m_hasPrimaryYank = true;
            win().m_primaryYankText = "copied";
            win().m_primaryYankLinewise = true;

            const StepOutcome out{ stepEnterMultiCursorMode(m_state, m_outboxes, empty) };
            EXPECT_EQ(out.m_hotSwapMode, &kMultiCursorMode);
            EXPECT_FALSE(win().m_selectionActive);
            EXPECT_TRUE(win().m_multiCursorBadge);

            bool foundPreserved{ false };
            for (const SecondaryCursor& sc : win().m_secondaryCursors)
            {
                if(sc.m_offset == 3ULL)
                {
                    foundPreserved = sc.m_hasYank && sc.m_yankText == "copied" && sc.m_yankLinewise;
                    break;
                }
            }
            EXPECT_TRUE(foundPreserved);
        }

        // ---------------------------------------------------------------------
        // 5. Insert Mode + Completion Popup Dispatch
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, InsertCompletionPopupDispatchAndGuards)
        {
            const CommandArgs empty{};

            // Guard: null codepoint is a noop
            const StepOutcome nullOut{ stepInsertCodepoint(m_state, m_outboxes, argsChar(0U)) };
            EXPECT_EQ(nullOut.m_damage, DamageNone);

            // Popup inactive: Tab inserts '\t', Newline inserts '\n'
            m_state.m_completionPopup.m_active = false;
            win().m_cursorIndex = 0ULL;
            (void)stepInsertTabOrAcceptCompletion(m_state, m_outboxes, empty);
            EXPECT_EQ(buf().m_data[0], '\t');

            (void)stepInsertNewline(m_state, m_outboxes, empty);
            EXPECT_EQ(buf().m_data[1], '\n');

            // Popup active: Down/Up navigate selection, Tab accepts and queues ParseBufferDelta
            buf().hydrateColdPayload("al");
            win().m_cursorIndex = 2ULL;

            CompletionResult cr{};
            cr.m_replaceStart = 0ULL;
            cr.m_replaceEnd = 2ULL;
            cr.m_prefix = "al";

            cr.m_items.push_back(CompletionItem{ .m_label = "alpha", .m_insertText = "alpha" });
            cr.m_items.push_back(CompletionItem{ .m_label = "align", .m_insertText = "align" });
            openCompletionPopup(m_state.m_completionPopup, std::move(cr));
            ASSERT_TRUE(m_state.m_completionPopup.m_active);

            (void)stepInsertDownOrPopupNext(m_state, m_outboxes, empty);
            EXPECT_EQ(m_state.m_completionPopup.m_selectedIndex, 1ULL);
            (void)stepInsertUpOrPopupPrev(m_state, m_outboxes, empty);
            EXPECT_EQ(m_state.m_completionPopup.m_selectedIndex, 0ULL);

            m_outboxes.m_analysis.clear();
            (void)stepInsertTabOrAcceptCompletion(m_state, m_outboxes, empty);
            EXPECT_FALSE(m_state.m_completionPopup.m_active);
            EXPECT_EQ(buf().m_data.toString(), "alpha");

            ASSERT_FALSE(m_outboxes.m_analysis.empty());
            EXPECT_EQ(m_outboxes.m_analysis.back().m_kind, AnalysisRequestKind::ParseBufferDelta);
        }

        // ---------------------------------------------------------------------
        // 6. Macros: Slot Modulo, Empty vs Non-Empty Record, Repeat Min Count
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, MacroRecordingExecutionAndRepeatCount)
        {
            const uint32_t overflowSlot{ static_cast<uint32_t>(EditorState::kMacroSlotCount) + 2U };

            // Start recording -> wraps slot via modulo
            (void)stepToggleMacroRecord(m_state, m_outboxes, argsCount(overflowSlot));
            EXPECT_TRUE(m_state.m_isRecordingMacro);
            EXPECT_EQ(m_state.m_activeMacroSlot, 2U);

            // Stop with empty chords -> m_lastRepeatWasMacro remains false
            m_state.m_lastRepeatWasMacro = false;
            (void)stepToggleMacroRecord(m_state, m_outboxes, argsCount(0U));
            EXPECT_FALSE(m_state.m_isRecordingMacro);
            EXPECT_FALSE(m_state.m_lastRepeatWasMacro);

            // Record again with a chord -> stopping sets m_lastRepeatWasMacro = true
            (void)stepToggleMacroRecord(m_state, m_outboxes, argsCount(1U));
            m_state.m_macros[1U].m_chords.push_back({});
            (void)stepToggleMacroRecord(m_state, m_outboxes, argsCount(1U));
            EXPECT_TRUE(m_state.m_lastRepeatWasMacro);

            // Repeat with count 0 clamps to 1
            (void)stepRequestRepeatLast(m_state, m_outboxes, argsCount(0U));
            EXPECT_EQ(m_state.m_pendingReplayCount, 1U);
            EXPECT_TRUE(m_state.m_pendingReplayIsMacro);

            // Execute macro sets replay count to 1 and wraps slot
            (void)stepRequestExecuteMacro(m_state, m_outboxes, argsCount(overflowSlot));
            EXPECT_EQ(m_state.m_activeMacroSlot, 2U);
            EXPECT_EQ(m_state.m_pendingReplayCount, 1U);
            EXPECT_TRUE(m_state.m_pendingReplayIsMacro);
        }

        // ---------------------------------------------------------------------
        // 7. stepAgentCompleteFim: Guards & UTF-8 Boundary Alignment
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, AgentCompleteFimGuardsAndUtf8WindowAlignment)
        {
            const CommandArgs empty{};

            // Guard: cold-evicted buffer
            buf().m_isColdEvicted = true;
            (void)stepAgentCompleteFim(m_state, m_outboxes, empty);
            EXPECT_TRUE(m_outboxes.m_ai.empty());
            buf().m_isColdEvicted = false;

            // Guard: terminal buffer
            buf().m_isTerminal = true;
            (void)stepAgentCompleteFim(m_state, m_outboxes, empty);
            EXPECT_TRUE(m_outboxes.m_ai.empty());
            buf().m_isTerminal = false;

            // UTF-8 boundary alignment: "é" is 2 bytes (\xC3\xA9)
            // String: "éXé" -> bytes [0..1]='é', [2]='X', [3..4]='é'
            // Cursor at 2, windowBytes=1 -> raw pStart=1 (continuation byte -> advances to 2),
            // raw sEnd=3 (start of 'é', valid), or cursor at 3 with windowBytes=1 -> sEnd=4 (continuation -> backs to 3)
            buf().hydrateColdPayload("éXé");
            win().m_cursorIndex = 3ULL;
            m_state.m_aiConfig.m_fimWindowBytes = 1U;

            (void)stepAgentCompleteFim(m_state, m_outboxes, empty);
            ASSERT_EQ(m_outboxes.m_ai.size(), 1ULL);
            EXPECT_EQ(m_outboxes.m_ai.back().m_kind, AiRequestKind::CompleteFim);
            EXPECT_EQ(m_outboxes.m_ai.back().m_fimPrefix, "X");

            EXPECT_EQ(m_outboxes.m_ai.back().m_fimSuffix, "");
        }

        // ---------------------------------------------------------------------
        // 8. stepCloseActiveBuffer / stepCloseActiveWorkspace: Terminal Pruning
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, CloseBufferAndWorkspacePruneMatchingTerminalsOnly)
        {
            const CommandArgs empty{};

            // Add a second buffer in workspace 1 so closing buffer 1 succeeds
            Buffer buf2{};
            buf2.m_id = 2U;
            buf2.setFilePath("/tmp/rogue_test/other.cpp");
            ws().m_buffers.push_back(std::move(buf2));

            // Add a second workspace so closing workspace 1 succeeds
            Workspace ws2{};
            ws2.m_id = 2U;
            Buffer ws2Buf{};
            ws2Buf.m_id = 10U;

            Window ws2Win{};
            ws2Win.m_id = 10U;
            ws2Win.m_bufferId = 10U;
            ws2.m_buffers.push_back(std::move(ws2Buf));

            ws2.m_windows.push_back(std::move(ws2Win));
            ws2.m_activeWindowId = 10U;
            m_state.m_workspaces.m_workspaces.push_back(std::move(ws2));

            // Seed 3 terminal entries: (ws1, buf1), (ws1, buf2), (ws2, buf10)
            m_state.m_terminals.push_back({ .m_workspaceId = 1U, .m_bufferId = 1U });
            m_state.m_terminals.push_back({ .m_workspaceId = 1U, .m_bufferId = 2U });
            m_state.m_terminals.push_back({ .m_workspaceId = 2U, .m_bufferId = 10U });

            // Closing buffer 1 in ws 1 removes only (ws1, buf1)
            (void)stepCloseActiveBuffer(m_state, m_outboxes, empty);
            ASSERT_EQ(m_state.m_terminals.size(), 2ULL);
            EXPECT_EQ(m_state.m_terminals[0].m_bufferId, 2U);
            EXPECT_EQ(m_state.m_terminals[1].m_workspaceId, 2U);

            // Closing workspace 1 removes (ws1, buf2) and keeps (ws2, buf10)
            (void)stepCloseActiveWorkspace(m_state, m_outboxes, empty);
            ASSERT_EQ(m_state.m_terminals.size(), 1ULL);
            EXPECT_EQ(m_state.m_terminals[0].m_workspaceId, 2U);
            EXPECT_EQ(m_state.m_terminals[0].m_bufferId, 10U);
        }

        // ---------------------------------------------------------------------
        // 9. stepSwitchWorkspaceNumber: 0-guard, 1-based conversion, out-of-range
        // ---------------------------------------------------------------------

        TEST_F(BootModesTest, SwitchWorkspaceNumberBoundsAndConversion)
        {
            Workspace ws2{};
            ws2.m_id = 2U;
            m_state.m_workspaces.m_workspaces.push_back(std::move(ws2));
            m_state.m_workspaces.m_activeIndex = 0ULL;

            // Count 0 -> noop
            const StepOutcome zeroOut{ stepSwitchWorkspaceNumber(m_state, m_outboxes, argsCount(0U)) };
            EXPECT_EQ(zeroOut.m_damage, DamageNone);
            EXPECT_EQ(zeroOut.m_hotSwapMode, nullptr);
            EXPECT_EQ(m_state.m_workspaces.m_activeIndex, 0ULL);

            // Count 2 -> switches to index 1
            const StepOutcome validOut{ stepSwitchWorkspaceNumber(m_state, m_outboxes, argsCount(2U)) };
            EXPECT_EQ(validOut.m_damage, DamageFull);
            EXPECT_EQ(validOut.m_hotSwapMode, &kNormalMode);
            EXPECT_EQ(m_state.m_workspaces.m_activeIndex, 1ULL);

            // Out-of-range -> noop
            const StepOutcome oobOut{ stepSwitchWorkspaceNumber(m_state, m_outboxes, argsCount(99U)) };
            EXPECT_EQ(oobOut.m_damage, DamageNone);
            EXPECT_EQ(oobOut.m_hotSwapMode, nullptr);
            EXPECT_EQ(m_state.m_workspaces.m_activeIndex, 1ULL);
        }
    } // namespace
} // namespace rogue