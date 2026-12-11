#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "editing/operations.h"
#include "state/editor_state.h"

namespace rogue
{
    namespace
    {
        EditorState makeEditorWithText(const std::string_view text)
        {
            EditorState state{};
            if(state.m_workspaces.m_workspaces.empty())
            {
                Workspace ws{};
                ws.m_id = 1U;
                state.m_workspaces.m_workspaces.push_back(std::move(ws));
                state.m_workspaces.m_activeIndex = 0ULL;
            }

            Workspace& ws{ activeWorkspace(state.m_workspaces) };
            if(ws.m_buffers.empty())
            {
                Buffer b{};
                b.m_id = 1U;
                b.replaceText(text, false);
                ws.m_buffers.push_back(std::move(b));

                Window w{ 1U, 1U };
                w.setBounds(0U, 0U, 80U, 24U, 0U);
                ws.m_windows.push_back(std::move(w));
                ws.m_activeWindowId = 1U;
            }
            else
            {
                Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
                Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
                if(buf) buf->replaceText(text, false);

                if(win)
                {
                    win->setBounds(0U, 0U, 80U, 24U, 0U);
                    win->m_cursorIndex = 0ULL;
                    win->m_preferredColumn = 0U;
                    win->clearSecondaryCursors();

                    win->clearSelection();
                }
            }

            return state;
        }

        Buffer& activeBuf(EditorState& state)
        {
            Workspace& ws{ activeWorkspace(state.m_workspaces) };
            Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
            return *findWorkspaceBuffer(ws, win->m_bufferId);
        }

        Window& activeWin(EditorState& state)
        {
            Workspace& ws{ activeWorkspace(state.m_workspaces) };
            return *findWorkspaceWindow(ws, ws.m_activeWindowId);
        }
    }

    // =========================================================================
    // 1. Pure Slice, Auto-Indent, Comparators & Cursor-Set Helpers
    // =========================================================================

    TEST(OperationsTest, ExtractGapByteSliceAndAutoIndent)
    {
        GapBuffer g{};
        g.insert(" hello\n\t\tworld");

        // Invalid / empty / out-of-bounds slices
        EXPECT_EQ(extractGapByteSlice(g, 5ULL, 5ULL), "");
        EXPECT_EQ(extractGapByteSlice(g, 8ULL, 3ULL), "");
        EXPECT_EQ(extractGapByteSlice(g, 999ULL, 1000ULL), "");
        EXPECT_EQ(extractGapByteSlice(g, 1ULL, 6ULL), "hello");

        EXPECT_EQ(extractGapByteSlice(g, 9ULL, 999ULL), "world");

        // Auto-indent prepends '\n' + leading spaces/tabs (unless skipIndent is true)
        EXPECT_EQ(buildAutoIndentString(g, 4ULL, false), "\n ");
        EXPECT_EQ(buildAutoIndentString(g, 4ULL, true), "\n");
        EXPECT_EQ(buildAutoIndentString(g, 12ULL, false), "\n\t\t");
        EXPECT_EQ(buildAutoIndentString(g, 0ULL, false), "\n");
    }

    TEST(OperationsTest, ComparatorsCollectDeduplicateAndShiftCursors)
    {
        EditCursor a{};
        a.m_offset = 2ULL;
        a.m_spanBegin = 2ULL;
        a.m_spanEnd = 5ULL;

        a.m_isPrimary = true;

        EditCursor b{};
        b.m_offset = 8ULL;
        b.m_spanBegin = 8ULL;
        b.m_spanEnd = 10ULL;

        EXPECT_TRUE(compareEditCursorByOffset(a, b));
        EXPECT_FALSE(compareEditCursorByOffset(b, a));
        EXPECT_TRUE(compareEditCursorBySpan(a, b));
        EXPECT_FALSE(compareEditCursorBySpan(b, a));

        EditorState state{ makeEditorWithText("0123456789") };
        Buffer& buf{ activeBuf(state) };
        Window& win{ activeWin(state) };
        win.m_cursorIndex = 2ULL;

        (void)win.addSecondaryCursor(buf, 6ULL, 6U);

        std::vector<EditCursor> collected{ collectWindowEditCursors(buf, win) };
        ASSERT_EQ(collected.size(), 2ULL);
        EXPECT_TRUE(collected[0].m_isPrimary);
        EXPECT_EQ(collected[0].m_offset, 2ULL);

        EXPECT_EQ(collected[1].m_offset, 6ULL);

        // Cursor i is shifted by cumulative deltas of earlier cursors (0..i-1)
        const std::vector<ptrdiff_t> deltas{ 2, -1 };
        shiftSortedEditCursors(collected, deltas, 12ULL, true);
        EXPECT_EQ(collected[0].m_offset, 2ULL);
        EXPECT_EQ(collected[1].m_offset, 8ULL); // 6 + deltas[0] (+2)

        // Deduplicate colliding cursors -> collapses to single primary
        collected[1].m_offset = collected[0].m_offset;
        deduplicateAndStoreEditCursors(buf, win, collected, true);
        EXPECT_EQ(win.m_cursorIndex, 2ULL);
        EXPECT_FALSE(win.hasMultipleCursors());
    }

    // =========================================================================
    // 2. Atomic Span Mutation, Outbox Queuing & Yank Recording
    // =========================================================================

    TEST(OperationsTest, ReplaceSpanQueueUndoAndRecordYank)
    {
        EditorState state{ makeEditorWithText("hello world") };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Buffer& buf{ activeBuf(state) };
        Window& win{ activeWin(state) };

        OutboxSet outboxes{};

        const UndoSpanDelta delta{ replaceBufferByteSpan(buf, 6ULL, 11ULL, "rogue") };
        EXPECT_EQ(buf.m_data.toString(), "hello rogue");
        EXPECT_EQ(delta.m_offset, 6ULL);
        EXPECT_EQ(delta.m_erasedText, "world");

        EXPECT_EQ(delta.m_insertedText, "rogue");

        queueBufferUndoAndAstUpdate(ws, buf, outboxes, 6ULL, 11ULL, { delta }, true);
        EXPECT_FALSE(outboxes.m_storage.empty());

        EditCursor c{};
        c.m_isPrimary = true;
        recordYankForCursor(state.m_clipboard, win, c, "rogue", false, false);
        EXPECT_EQ(state.m_clipboard.m_text, "rogue");

        EXPECT_FALSE(state.m_clipboard.m_linewise);

		recordYankForCursor(state.m_clipboard, win, c, "multi", false, true);
        EXPECT_EQ(state.m_clipboard.m_text, "multi");
        EXPECT_FALSE(state.m_clipboard.m_linewise);
    }

    // =========================================================================
    // 3. Motions: Lockstep, Roaming Primary & Add Cursor Direction
    // =========================================================================

    TEST(OperationsTest, LockstepRoamingAndAddCursorMotions)
    {
        EditorState state{ makeEditorWithText("abc\ndef\nghi") };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window& win{ activeWin(state) };

        // AddCursorDirection leaves secondary at 0 and moves primary down to 4
        EXPECT_TRUE(applyAddCursorDirection(ws, MotionKind::Down, 1U, false));
        EXPECT_TRUE(win.hasMultipleCursors());

        // Lockstep moves both right by 1: primary 4->5, secondary 0->1
        EXPECT_TRUE(applyLockstepMotion(ws, MotionKind::Right, 1U, 0));
        EXPECT_EQ(win.m_cursorIndex, 5ULL);
        ASSERT_EQ(win.m_secondaryCursors.size(), 1ULL);
        EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 1ULL);

        // Roaming moves only primary: 5->6
        EXPECT_TRUE(applyRoamingPrimaryMotion(ws, MotionKind::Right, 1U, 0));
        EXPECT_EQ(win.m_cursorIndex, 6ULL);
        EXPECT_EQ(win.m_secondaryCursors[0].m_offset, 1ULL);
    }

    // =========================================================================
    // 4. Operators, Delete Chars/Lines & Paste
    // =========================================================================

    TEST(OperationsTest, OperatorsDeleteCharsLinesAndPaste)
    {
        EditorState state{ makeEditorWithText("alpha beta\ngamma delta\n") };
        OutboxSet outboxes{};

        // Delete word "alpha " via operator + motion
        bool enterInsert{ false };
        EXPECT_TRUE(applyOperatorWithMotion(
            state,
            outboxes,
            OperatorKind::Delete,
            MotionKind::WordStartNext,
            1U,
            0,
            enterInsert));
        EXPECT_FALSE(enterInsert);

        EXPECT_EQ(activeBuf(state).m_data.toString(), "beta\ngamma delta\n");

        // Delete char at cursor ('b') does not overwrite clipboard ("alpha "), so paste inserts "alpha "
        EXPECT_TRUE(applyDeleteChars(state, outboxes, 1U, false, true));
        EXPECT_EQ(activeBuf(state).m_data.toString(), "eta\ngamma delta\n");
        EXPECT_TRUE(applyPasteOperation(state, outboxes, 1U, true));
        EXPECT_EQ(activeBuf(state).m_data.toString(), "ealpha ta\ngamma delta\n");

        // Yank line 1, then delete line 1
        EXPECT_TRUE(applyDeleteOrYankLines(state, outboxes, 1U, false));
        EXPECT_TRUE(state.m_clipboard.m_linewise);
        EXPECT_TRUE(applyDeleteOrYankLines(state, outboxes, 1U, true));
        EXPECT_EQ(activeBuf(state).m_data.toString(), "gamma delta\n");

        // ChangeForward sets enterInsert = true
        EXPECT_TRUE(applyOperatorWithMotion(
            state,
            outboxes,
            OperatorKind::ChangeForward,
            MotionKind::WordStartNext,
            1U,
            0,
            enterInsert));
        EXPECT_TRUE(enterInsert);
    }

    // =========================================================================
    // 5. Insert Session Lifecycle
    // =========================================================================

    TEST(OperationsTest, InsertSessionBeginStreamEraseNewlineAndCommit)
    {
        EditorState state{ makeEditorWithText(" line1") };
        OutboxSet outboxes{};

        beginInsertSession(state, 'a');
        EXPECT_TRUE(applyInsertStreamText(state, outboxes, "X", false));
        EXPECT_TRUE(applyInsertStreamErase(state, outboxes, 1U, true));
        EXPECT_TRUE(applyInsertNewlineBelowAndBegin(state));

        EXPECT_TRUE(applyInsertStreamText(state, outboxes, "line2", false));
        commitInsertSessionOnEscape(state, outboxes);

        EXPECT_NE(activeBuf(state).m_data.toString().find("line2"), std::string::npos);
        EXPECT_FALSE(outboxes.m_storage.empty());
    }

    // =========================================================================
    // 6. Visual Mode, Bookmarks & Undo/Redo
    // =========================================================================

    TEST(OperationsTest, VisualSelectionBookmarksAndUndoRedo)
    {
        EditorState state{ makeEditorWithText("fn(abc)\nline2\n") };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window& win{ activeWin(state) };
        OutboxSet outboxes{};

        // Visual inner context inside "(abc)"
        win.m_cursorIndex = 4ULL; // 'b'
        win.beginSelection(activeBuf(state), false);
        EXPECT_TRUE(applyVisualSelectionInnerContext(ws));

        bool enterInsert{ false };
        EXPECT_TRUE(applyVisualSelectionOperation(state, outboxes, OperatorKind::Delete, false, 1U, enterInsert));
        EXPECT_EQ(activeBuf(state).m_data.toString(), "fn()\nline2\n");

        // Bookmark toggle, jump, and untag
        win.m_cursorIndex = 5ULL; // line 2
        EXPECT_TRUE(applyBookmarkTagToggle(state, false));
        EXPECT_TRUE(activeBuf(state).isLineTagged(2U));

        win.m_cursorIndex = 0ULL;
        EXPECT_TRUE(applyJumpToBookmarkSlot(state, 1U));
        EXPECT_EQ(activeBuf(state).lineNumberAtOffset(win.m_cursorIndex), 2U);

        EXPECT_TRUE(applyBookmarkTagToggle(state, true));
        EXPECT_FALSE(activeBuf(state).isLineTagged(2U));

        // Undo / Redo
        EXPECT_TRUE(applyUndoOrRedoOperation(state, outboxes, 1U, false));
        EXPECT_TRUE(applyUndoOrRedoOperation(state, outboxes, 1U, true));
    }
}
