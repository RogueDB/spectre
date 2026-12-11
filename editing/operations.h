#ifndef EDITING_OPERATIONS_H
#define EDITING_OPERATIONS_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "editing/motion.h"
#include "protocol/types.h"
#include "state/editor_state.h"

namespace rogue
{
    struct EditCursor
    {
        size_t m_offset{ 0ULL };
        uint32_t m_preferredColumn{ 0U };
        bool m_isPrimary{ false };
        bool m_hasYank{ false };

        std::string m_yankText{};
        bool m_yankLinewise{ false };
        size_t m_visualAnchor{ 0ULL };
        size_t m_spanBegin{ 0ULL };

        size_t m_spanEnd{ 0ULL };
        bool m_spanLinewise{ false };
    };

    // Pure slice & cursor-set helpers (zero anonymous functions, zero directed diamonds)
    [[nodiscard]] std::string extractGapByteSlice(const GapBuffer& data, size_t from, size_t to);
    [[nodiscard]] std::string buildAutoIndentString(const GapBuffer& data, size_t offset, bool skipIndent);
    [[nodiscard]] bool compareEditCursorByOffset(const EditCursor& a, const EditCursor& b) noexcept;
    [[nodiscard]] bool compareEditCursorBySpan(const EditCursor& a, const EditCursor& b) noexcept;

    [[nodiscard]] std::vector<EditCursor> collectWindowEditCursors(const Buffer& doc, const Window& win);
    void deduplicateAndStoreEditCursors(
        const Buffer& doc,
        Window& win,
        std::vector<EditCursor>& cursors,
        bool updatePreferredCol);
    void shiftSortedEditCursors(
        std::vector<EditCursor>& cursors,
        std::span<const ptrdiff_t> deltas,
        size_t finalSize,
        bool syncVisualAnchors) noexcept;

    // Atomic span mutation & async undo/AST outbox emitters
    UndoSpanDelta replaceBufferByteSpan(Buffer& buf, size_t from, size_t to, std::string_view replacement);
    void queueBufferUndoAndAstUpdate(
        const Workspace& ws,
        Buffer& buf,
        OutboxSet& outboxes,
        size_t cursorBefore,
        size_t cursorAfter,
        std::vector<UndoSpanDelta> deltas,
        bool autoSaveNow);
    void recordYankForCursor(
        ClipboardRegister& globalClip,
        Window& win,
        EditCursor& cursor,
        std::string text,
        bool linewise,
        bool isMultiCursor);

    // High-level flat operations invoked by driver Mode Steps
    bool applyLockstepMotion(Workspace& ws, MotionKind kind, uint32_t count, char32_t targetChar) noexcept;
    bool applyRoamingPrimaryMotion(Workspace& ws, MotionKind kind, uint32_t count, char32_t targetChar) noexcept;
    bool applyAddCursorDirection(Workspace& ws, MotionKind dirKind, uint32_t count, bool roamingMode);

    bool applyOperatorWithMotion(
        EditorState& state,
        OutboxSet& outboxes,
        OperatorKind op,
        MotionKind kind,
        uint32_t count,
        char32_t targetChar,
        bool& outEnterInsert);

    bool applyDeleteChars(
        EditorState& state,
        OutboxSet& outboxes,
        uint32_t count,
        bool behindCursor,
        bool clampNormalEol);
    bool applyDeleteOrYankLines(EditorState& state, OutboxSet& outboxes, uint32_t count, bool deleteLines);

    bool applyPasteOperation(EditorState& state, OutboxSet& outboxes, uint32_t count, bool pasteAfter);

    void beginInsertSession(EditorState& state, char modeTag);
    bool applyInsertNewlineBelowAndBegin(EditorState& state);
    bool applyInsertStreamText(
        EditorState& state,
        OutboxSet& outboxes,
        std::string_view utf8Text,
        bool autoIndentNewline);
    bool applyInsertStreamErase(EditorState& state, OutboxSet& outboxes, uint32_t count, bool backspace);

    void commitInsertSessionOnEscape(EditorState& state, OutboxSet& outboxes);

    bool applyVisualSelectionInnerContext(Workspace& ws);
    bool applyVisualSelectionOperation(
        EditorState& state,
        OutboxSet& outboxes,
        OperatorKind op,
        bool isPaste,
        uint32_t pasteCount,
        bool& outEnterInsert);

    bool applyBookmarkTagToggle(EditorState& state, bool untagOnly);
    bool applyJumpToBookmarkSlot(EditorState& state, uint32_t oneBasedSlot);
    bool applyUndoOrRedoOperation(EditorState& state, OutboxSet& outboxes, uint32_t count, bool isRedo);
}

#endif // EDITING_OPERATIONS_H