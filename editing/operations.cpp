#include "editing/operations.h"

#include <algorithm>
#include <utility>

#include "platform/clipboard.h"

namespace rogue
{
    static std::vector<size_t> snapshotSecondaryCursorOffsets(const Window& win)
    {
        std::vector<size_t> out{};
        out.reserve(win.m_secondaryCursors.size());
        for (const SecondaryCursor& sc : win.m_secondaryCursors)
        {
            out.push_back(sc.m_offset);
        }

        return out;
    }

    static void restoreSecondaryCursorOffsets(const Buffer& buf, Window& win, const std::vector<size_t>& offsets)
    {
        win.m_secondaryCursors.clear();
        win.m_secondaryCursors.reserve(offsets.size());

        const size_t total{ buf.m_data.logicalSize() };
        for (const size_t raw : offsets)
        {
            const size_t clamped{ clampCodepointOffset(buf, std::min(raw, total)) };
            const uint32_t prefCol{ computeVisualColumn(buf.m_data, clamped) };
            win.m_secondaryCursors.push_back(SecondaryCursor{ clamped, prefCol, false, {}, false, clamped });
        }
    }

    std::string extractGapByteSlice(const GapBuffer& data, const size_t from, const size_t to)
    {
        const size_t total{ data.logicalSize() };
        const size_t cFrom{ std::min(from, total) };
        const size_t cTo{ std::min(to, total) };
        if(cFrom >= cTo) return {};

        std::string out{};
        out.reserve(cTo - cFrom);
        const std::string_view pfx{ data.prefix() };
        const std::string_view sfx{ data.suffix() };

        if(cFrom < pfx.size())
        {
            const size_t len{ std::min(cTo, pfx.size()) - cFrom };
            out.append(pfx.data() + cFrom, len);
        }

        if(cTo > pfx.size())
        {
            const size_t sStart{ std::max(cFrom, pfx.size()) - pfx.size() };
            const size_t sEnd{ cTo - pfx.size() };
            out.append(sfx.data() + sStart, sEnd - sStart);
        }

        return out;
    }

    std::string buildAutoIndentString(const GapBuffer& data, const size_t offset, const bool skipIndent)
    {
        std::string out{ "\n" };
        const size_t total{ data.logicalSize() };
        if(skipIndent || total == 0ULL) return out;

        const size_t clamped{ std::min(offset, total) };
        size_t lineStart{ clamped };
        while(lineStart > 0ULL && data[lineStart - 1ULL] != '\n')
        {
            --lineStart;
        }

        size_t indentEnd{ lineStart };
        while(indentEnd < clamped && (data[indentEnd] == ' ' || data[indentEnd] == '\t'))
        {
            out.push_back(data[indentEnd]);
            ++indentEnd;
        }
        return out;
    }

    bool compareEditCursorByOffset(const EditCursor& a, const EditCursor& b) noexcept
    {
        if(a.m_offset != b.m_offset) return a.m_offset < b.m_offset;

        return static_cast<int>(a.m_isPrimary) > static_cast<int>(b.m_isPrimary);
    }

    bool compareEditCursorBySpan(const EditCursor& a, const EditCursor& b) noexcept
    {
        if(a.m_spanBegin != b.m_spanBegin) return a.m_spanBegin < b.m_spanBegin;

        if(a.m_spanEnd != b.m_spanEnd) return a.m_spanEnd < b.m_spanEnd;

        return static_cast<int>(a.m_isPrimary) > static_cast<int>(b.m_isPrimary);
    }

    std::vector<EditCursor> collectWindowEditCursors(const Buffer& doc, const Window& win)
    {
        const size_t primaryOff{ clampCodepointOffset(doc, win.m_cursorIndex) };
        const size_t primaryAnc{ clampCodepointOffset(doc, win.m_visualAnchor) };

        std::vector<EditCursor> out{};
        out.reserve(1ULL + win.m_secondaryCursors.size());

        EditCursor primary{};
        primary.m_offset = primaryOff;
        primary.m_preferredColumn = win.m_preferredColumn;
        primary.m_isPrimary = true;

        primary.m_hasYank = win.m_hasPrimaryYank;
        primary.m_yankText = win.m_primaryYankText;
        primary.m_yankLinewise = win.m_primaryYankLinewise;
        primary.m_visualAnchor = primaryAnc;

        // Linear merge of primary cursor into already-sorted secondary cursors
        bool insertedPrimary{ false };
        for (const SecondaryCursor& sc : win.m_secondaryCursors)
        {
            const size_t scOff{ clampCodepointOffset(doc, sc.m_offset) };
            if(scOff == primaryOff)
            {
                if(!primary.m_hasYank && sc.m_hasYank)
                {
                    primary.m_hasYank = true;
                    primary.m_yankText = sc.m_yankText;
                    primary.m_yankLinewise = sc.m_yankLinewise;
                }

                continue;
            }

            if(!insertedPrimary && primaryOff < scOff)
            {
                out.push_back(std::move(primary));
                insertedPrimary = true;
            }

            EditCursor item{};
            item.m_offset = scOff;
            item.m_preferredColumn = sc.m_preferredColumn;
            item.m_isPrimary = false;

            item.m_hasYank = sc.m_hasYank;
            item.m_yankText = sc.m_yankText;
            item.m_yankLinewise = sc.m_yankLinewise;
            item.m_visualAnchor = clampCodepointOffset(doc, sc.m_visualAnchor);

            out.push_back(std::move(item));
        }

        if(!insertedPrimary)
        {
            out.push_back(std::move(primary));
        }

        return out;
    }

    void deduplicateAndStoreEditCursors(
        const Buffer& doc,
        Window& win,
        std::vector<EditCursor>& cursors,
        const bool updatePreferredCol)
    {
        if(cursors.empty()) return;

        const size_t total{ doc.m_data.logicalSize() };
        for (EditCursor& c : cursors)
        {
            size_t cl{ std::min(c.m_offset, total) };
            if(cl < total && isUtf8Continuation(doc.m_data[cl]))
            {
                cl = doc.m_data.prevCodepointOffset(cl);
            }

            c.m_offset = cl;

            size_t anc{ std::min(c.m_visualAnchor, total) };
            if(anc < total && isUtf8Continuation(doc.m_data[anc]))
            {
                anc = doc.m_data.prevCodepointOffset(anc);
            }

            c.m_visualAnchor = anc;
        }

        const size_t beforeCount{ cursors.size() };
        std::sort(cursors.begin(), cursors.end(), &compareEditCursorByOffset);

        size_t writeIdx{ 0ULL };
        for(size_t readIdx{ 1ULL }; readIdx < cursors.size(); ++readIdx)
        {
            if(cursors[readIdx].m_offset != cursors[writeIdx].m_offset)
            {
                ++writeIdx;
                if(writeIdx != readIdx) cursors[writeIdx] = std::move(cursors[readIdx]);

                continue;
            }

            cursors[writeIdx].m_isPrimary = cursors[writeIdx].m_isPrimary || cursors[readIdx].m_isPrimary;
            if(!cursors[writeIdx].m_hasYank && cursors[readIdx].m_hasYank)
            {
                cursors[writeIdx].m_hasYank = true;
                cursors[writeIdx].m_yankText = std::move(cursors[readIdx].m_yankText);
                cursors[writeIdx].m_yankLinewise = cursors[readIdx].m_yankLinewise;
            }
        }
        cursors.resize(writeIdx + 1ULL);

        if(cursors.size() != beforeCount)
        {
            win.invalidateCursorUndoBatches();
        }

        bool foundPrimary{ false };
        win.m_secondaryCursors.clear();
        win.m_secondaryCursors.reserve(cursors.size() - 1ULL);

        for (EditCursor& c : cursors)
        {
            if(updatePreferredCol)
            {
                c.m_preferredColumn = computeVisualColumn(doc.m_data, c.m_offset);
            }

            if(c.m_isPrimary && !foundPrimary)
            {
                foundPrimary = true;
                win.m_cursorIndex = c.m_offset;
                win.m_preferredColumn = c.m_preferredColumn;
                win.m_hasPrimaryYank = c.m_hasYank;

                win.m_primaryYankText = std::move(c.m_yankText);
                win.m_primaryYankLinewise = c.m_yankLinewise;
                win.m_visualAnchor = c.m_visualAnchor;
            }
            else
            {
                win.m_secondaryCursors.push_back(SecondaryCursor{ c.m_offset, c.m_preferredColumn, c.m_hasYank, std::move(c.m_yankText), c.m_yankLinewise, c.m_visualAnchor });
            }
        }

        if(!foundPrimary && !win.m_secondaryCursors.empty())
        {
            SecondaryCursor first{ std::move(win.m_secondaryCursors.front()) };
            win.m_secondaryCursors.erase(win.m_secondaryCursors.begin());
            win.m_cursorIndex = first.m_offset;
            win.m_preferredColumn = first.m_preferredColumn;

            win.m_hasPrimaryYank = first.m_hasYank;
            win.m_primaryYankText = std::move(first.m_yankText);
            win.m_primaryYankLinewise = first.m_yankLinewise;
            win.m_visualAnchor = first.m_visualAnchor;
        }

        win.snapScrollOffset(doc, win.m_cursorIndex);
    }

    void shiftSortedEditCursors(
        std::vector<EditCursor>& cursors,
        const std::span<const ptrdiff_t> deltas,
        const size_t finalSize,
        const bool syncVisualAnchors) noexcept
    {
        ptrdiff_t cumulative{ 0 };
        size_t prevOffset{ 0ULL };
        const size_t count{ std::min(cursors.size(), deltas.size()) };

        for(size_t i{ 0ULL }; i < count; ++i)
        {
            const ptrdiff_t raw{ static_cast<ptrdiff_t>(cursors[i].m_offset) + cumulative };
            size_t clamped{ std::min(static_cast<size_t>(std::max<ptrdiff_t>(0, raw)), finalSize) };
            if(i > 0ULL) clamped = std::max(clamped, prevOffset);

            cursors[i].m_offset = clamped;
            if(syncVisualAnchors) cursors[i].m_visualAnchor = clamped;

            prevOffset = clamped;
            cumulative += deltas[i];
        }
    }

    UndoSpanDelta replaceBufferByteSpan(
        Buffer& buf,
        const size_t from,
        const size_t to,
        const std::string_view replacement)
    {
        const size_t total{ buf.m_data.logicalSize() };
        const size_t cFrom{ std::min(from, total) };
        const size_t cTo{ std::min(to, total) };
        const size_t oldLen{ (cTo > cFrom) ? (cTo - cFrom) : 0ULL };

        UndoSpanDelta delta{};
        delta.m_offset = cFrom;
        delta.m_insertedText.assign(replacement.data(), replacement.size());

        uint32_t delNewlines{ 0U };
        if(oldLen > 0ULL)
        {
            delta.m_erasedText.reserve(oldLen);
            for(size_t i{ cFrom }; i < cTo; ++i)
            {
                const char ch{ buf.m_data[i] };
                if(ch == '\n') ++delNewlines;

                delta.m_erasedText.push_back(ch);
            }
        }

        if(oldLen == 0ULL && replacement.empty())
        {
            return delta;
        }

        const uint32_t editLine{ buf.lineNumberAtOffset(cFrom) };
        const bool atLineStart{ cFrom == 0ULL || buf.m_data[cFrom - 1ULL] == '\n' };
        const uint32_t insNewlines{ countNewlinesInSpan(replacement) };

        if(oldLen > 0ULL)
        {
            (void)buf.m_data.deleteBytes(cFrom, cTo);
        }

        if(!replacement.empty())
        {
            buf.m_data.moveCursor(cFrom);
            buf.m_data.insert(replacement);
        }

        buf.recordEdit(cFrom, oldLen, replacement.size(), editLine, atLineStart, delNewlines, insNewlines);
        return delta;
    }

    void queueBufferUndoAndAstUpdate(
        const Workspace& ws,
        Buffer& buf,
        OutboxSet& outboxes,
        const size_t cursorBefore,
        const size_t cursorAfter,
        std::vector<UndoSpanDelta> deltas,
        const bool autoSaveNow)
    {
        if(deltas.empty()) return;

        if(!buf.m_pendingDeltas.empty())
        {
            const size_t takeCount{ std::min(deltas.size(), buf.m_pendingDeltas.size()) };
            std::vector<BufferEditDelta> recentDeltas(buf.m_pendingDeltas.end() - static_cast<ptrdiff_t>(takeCount), buf.m_pendingDeltas.end());

            outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf.m_id, .m_revision = buf.m_revision, .m_language = buf.m_language, .m_filePath = buf.m_filePath, .m_deltas = std::move(recentDeltas) });
        }

        outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::AppendUndoCommit, .m_workspaceId = ws.m_id, .m_bufferId = buf.m_id, .m_revision = buf.m_revision, .m_cursorBefore = cursorBefore, .m_cursorAfter = cursorAfter, .m_filePath = buf.m_filePath, .m_undoDeltas = std::move(deltas) });

        if(autoSaveNow
            && !buf.m_isTerminal
            && !buf.m_filePath.empty()
            && buf.m_filePath != kHelpBufferPath
            && buf.m_filePath[0] != '[')
        {
            outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::SaveBuffer, .m_workspaceId = ws.m_id, .m_bufferId = buf.m_id, .m_revision = buf.m_revision, .m_filePath = buf.m_filePath, .m_payload = buf.m_data.toString() });
        }
    }

    void recordYankForCursor(
        ClipboardRegister& globalClip,
        Window& win,
        EditCursor& cursor,
        std::string text,
        const bool linewise,
        const bool isMultiCursor)
    {
        if(isMultiCursor)
        {
            cursor.m_hasYank = true;
            cursor.m_yankLinewise = linewise;
            if(cursor.m_isPrimary && !text.empty())
            {
                globalClip.m_text = text;
                globalClip.m_linewise = linewise;
                (void)setSystemClipboardText(text);
            }

            cursor.m_yankText = std::move(text);
            return;
        }

        win.clearPerCursorYanks();
        if(!text.empty())
        {
            (void)setSystemClipboardText(text);
            globalClip.m_text = std::move(text);
            globalClip.m_linewise = linewise;
        }
    }

    bool applyLockstepMotion(
        Workspace& ws,
        const MotionKind kind,
        const uint32_t count,
        const char32_t targetChar) noexcept
    {
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc) return false;

        bool updatePrefCol{ true };
        win->m_cursorIndex = evaluateMotionOffset(
            doc->m_data,
            kind,
            win->m_cursorIndex,
            win->m_preferredColumn,
            count,
            targetChar,
            updatePrefCol);

        for (SecondaryCursor& sc : win->m_secondaryCursors)
        {
            bool dummyPref{ true };
            sc.m_offset = evaluateMotionOffset(
                doc->m_data,
                kind,
                sc.m_offset,
                sc.m_preferredColumn,
                count,
                targetChar,
                dummyPref);
            if(updatePrefCol)
            {
                sc.m_preferredColumn = computeVisualColumn(doc->m_data, sc.m_offset);
            }
        }

        win->normalizeCursors(*doc, true);
        if(updatePrefCol)
        {
            win->m_preferredColumn = computeVisualColumn(doc->m_data, win->m_cursorIndex);
        }

        win->snapScrollOffset(*doc, win->m_cursorIndex);
        return true;
    }

    bool applyRoamingPrimaryMotion(
        Workspace& ws,
        const MotionKind kind,
        const uint32_t count,
        const char32_t targetChar) noexcept
    {
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc) return false;

        bool updatePrefCol{ true };
        win->m_cursorIndex = evaluateMotionOffset(
            doc->m_data,
            kind,
            win->m_cursorIndex,
            win->m_preferredColumn,
            count,
            targetChar,
            updatePrefCol);
        win->normalizeCursors(*doc, false);

        if(updatePrefCol)
        {
            win->m_preferredColumn = computeVisualColumn(doc->m_data, win->m_cursorIndex);
        }

        win->snapScrollOffset(*doc, win->m_cursorIndex);
        return true;
    }

    bool applyAddCursorDirection(Workspace& ws, const MotionKind dirKind, const uint32_t count, const bool roamingMode)
    {
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc) return false;

        const uint32_t steps{ std::max(1U, count) };
        bool anyMoved{ false };

        for(uint32_t i{ 0U }; i < steps; ++i)
        {
            const size_t src{ win->m_cursorIndex };
            const uint32_t srcPref{ win->m_preferredColumn };
            bool updatePref{ true };
            const size_t dst{ evaluateMotionOffset(doc->m_data, dirKind, src, srcPref, 1U, 0, updatePref) };

            if(dst == src) break;

            const uint32_t dstPref{ updatePref ? computeVisualColumn(doc->m_data, dst) : srcPref };
            anyMoved = true;

            if(roamingMode)
            {
                if(win->hasSecondaryCursorAt(dst))
                {
                    (void)win->removeSecondaryCursorAt(src);
                }
                else
                {
                    (void)win->addSecondaryCursor(*doc, src, srcPref);
                    (void)win->addSecondaryCursor(*doc, dst, dstPref);
                }
            }
            else
            {
                if(win->hasSecondaryCursorAt(dst))
                {
                    (void)win->removeSecondaryCursorAt(src);
                    (void)win->removeSecondaryCursorAt(dst);
                }
                else
                {
                    (void)win->addSecondaryCursor(*doc, src, srcPref);
                }
            }

            win->m_cursorIndex = dst;
            win->m_preferredColumn = dstPref;
        }

        if(anyMoved)
        {
            win->snapScrollOffset(*doc, win->m_cursorIndex);
        }

        return anyMoved;
    }

    bool applyOperatorWithMotion(
        EditorState& state,
        OutboxSet& outboxes,
        const OperatorKind op,
        const MotionKind kind,
        const uint32_t count,
        const char32_t targetChar,
        bool& outEnterInsert)
    {
        outEnterInsert = false;
        if(op == OperatorKind::None) return false;

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf) return false;

        if(buf->m_isTerminal && op != OperatorKind::Yank) return false;

        const bool isMulti{ win->hasMultipleCursors() };
        const bool isChange{ op == OperatorKind::ChangeForward || op == OperatorKind::ChangeBackward };
        const size_t cursorBefore{ win->m_cursorIndex };
        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };

        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        bool anyNonEmpty{ false };

        for (EditCursor& c : cursors)
        {
            const ByteSpan span{ computeOperatorSpan(
                buf->m_data,
                kind,
                c.m_offset,
                c.m_preferredColumn,
                count,
                targetChar,
                isChange) };
            c.m_spanBegin = span.m_begin;

            c.m_spanEnd = span.m_end;

            c.m_spanLinewise = span.m_linewise;

            if(span.m_begin < span.m_end)
            {
                anyNonEmpty = true;
                recordYankForCursor(
                    state.m_clipboard,
                    *win,
                    c,
                    extractGapByteSlice(buf->m_data, span.m_begin, span.m_end),
                    span.m_linewise,
                    isMulti);
            }
            else if(isMulti)
            {
                recordYankForCursor(state.m_clipboard, *win, c, {}, span.m_linewise, true);
            }
        }

        if(op == OperatorKind::Yank || (!isMulti && !anyNonEmpty))
        {
            deduplicateAndStoreEditCursors(*buf, *win, cursors, true);
            return anyNonEmpty;
        }

        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        std::vector<UndoSpanDelta> undoDeltas{};
        size_t minEditedStart{ buf->m_data.logicalSize() };

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            const size_t from{ cursors[i].m_spanBegin };
            const size_t to{ std::min(cursors[i].m_spanEnd, minEditedStart) };
            cursors[i].m_offset = std::min(from, buf->m_data.logicalSize());

            if(from >= to) continue;

            const size_t beforeSz{ buf->m_data.logicalSize() };
            undoDeltas.push_back(replaceBufferByteSpan(*buf, from, to, {}));
            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
            minEditedStart = from;
        }

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

        if(isChange)
        {
            outEnterInsert = true;
            state.m_insertSession.m_active = true;
            state.m_insertSession.m_workspaceId = ws.m_id;
            state.m_insertSession.m_bufferId = buf->m_id;

            state.m_insertSession.m_modeTag = 'c';
            state.m_insertSession.m_cursorBefore = cursorBefore;
            state.m_insertSession.m_secondaryCursorsBefore = secondariesBefore;
            state.m_insertSession.m_deltas = std::move(undoDeltas);

            return true;
        }

        if(!undoDeltas.empty())
        {
            BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
            tl.m_undoStack.push_back(UndoCommitRecord{ cursorBefore, win->m_cursorIndex, undoDeltas, secondariesBefore, snapshotSecondaryCursorOffsets(*win) });
            tl.m_redoStack.clear();

            queueBufferUndoAndAstUpdate(
                ws,
                *buf,
                outboxes,
                cursorBefore,
                win->m_cursorIndex,
                std::move(undoDeltas),
                true);
        }

        return true;
    }

    bool applyDeleteChars(
        EditorState& state,
        OutboxSet& outboxes,
        const uint32_t count,
        const bool behindCursor,
        const bool clampNormalEol)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isTerminal) return false;

        const uint32_t reps{ std::max(1U, count) };
        const size_t cursorBefore{ win->m_cursorIndex };
        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };
        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };

        std::vector<ptrdiff_t> deltas(cursors.size(), 0);

        std::vector<UndoSpanDelta> undoDeltas{};

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            size_t from{ cursors[i].m_offset };
            size_t to{ cursors[i].m_offset };

            if(behindCursor)
            {
                for(uint32_t r{ 0U }; r < reps && from > 0ULL; ++r)
                {
                    from = buf->m_data.prevCodepointOffset(from);
                }
            }
            else
            {
                for(uint32_t r{ 0U }; r < reps && to < buf->m_data.logicalSize(); ++r)
                {
                    to = buf->m_data.nextCodepointOffset(to);
                }
            }

            if(from >= to) continue;

            const size_t beforeSz{ buf->m_data.logicalSize() };
            undoDeltas.push_back(replaceBufferByteSpan(*buf, from, to, {}));
            cursors[i].m_offset = from;
            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
        }

        if(undoDeltas.empty()) return false;

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        if(clampNormalEol && buf->m_data.logicalSize() > 0ULL)
        {
            const size_t len{ buf->m_data.logicalSize() };
            for (EditCursor& c : cursors)
            {
                if(c.m_offset >= len)
                {
                    c.m_offset = buf->m_data.prevCodepointOffset(len);
                }
            }
        }

        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);
        BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
        tl.m_undoStack.push_back(UndoCommitRecord{ cursorBefore, win->m_cursorIndex, undoDeltas, secondariesBefore, snapshotSecondaryCursorOffsets(*win) });
        tl.m_redoStack.clear();

        queueBufferUndoAndAstUpdate(ws, *buf, outboxes, cursorBefore, win->m_cursorIndex, std::move(undoDeltas), true);
        return true;
    }

    bool applyDeleteOrYankLines(EditorState& state, OutboxSet& outboxes, const uint32_t count, const bool deleteLines)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_data.empty()) return false;

        if(deleteLines && buf->m_isTerminal) return false;

        const bool isMulti{ win->hasMultipleCursors() };
        const uint32_t lineCount{ std::max(1U, count) };
        const size_t total{ buf->m_data.logicalSize() };
        const size_t cursorBefore{ win->m_cursorIndex };

        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };

        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        for (EditCursor& c : cursors)
        {
            const size_t lStart{ findLineStartByte(buf->m_data, c.m_offset) };
            size_t lEnd{ lStart };
            for(uint32_t r{ 0U }; r < lineCount && lEnd < total; ++r)
            {
                lEnd = findLineEndByte(buf->m_data, lEnd);
                if(lEnd < total) ++lEnd;
            }
            c.m_spanBegin = lStart;

            c.m_spanEnd = lEnd;
            recordYankForCursor(
                state.m_clipboard,
                *win,
                c,
                extractGapByteSlice(buf->m_data, lStart, lEnd),
                true,
                isMulti);
        }

        if(!deleteLines)
        {
            if(isMulti) deduplicateAndStoreEditCursors(*buf, *win, cursors, false);

            return true;
        }

        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        std::vector<UndoSpanDelta> undoDeltas{};
        size_t minDeletedStart{ total };

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            const size_t from{ cursors[i].m_spanBegin };
            const size_t to{ std::min(cursors[i].m_spanEnd, minDeletedStart) };
            cursors[i].m_offset = std::min(from, buf->m_data.logicalSize());

            if(from >= to) continue;

            const size_t beforeSz{ buf->m_data.logicalSize() };
            undoDeltas.push_back(replaceBufferByteSpan(*buf, from, to, {}));
            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
            minDeletedStart = from;
        }

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        const size_t newLen{ buf->m_data.logicalSize() };
        if(newLen > 0ULL && buf->m_data[newLen - 1ULL] == '\n')
        {
            for (EditCursor& c : cursors)
            {
                if(c.m_offset == newLen)
                {
                    c.m_offset = buf->m_data.prevCodepointOffset(newLen);
                }
            }
        }

        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);
        if(!undoDeltas.empty())
        {
            BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
            tl.m_undoStack.push_back(UndoCommitRecord{ cursorBefore, win->m_cursorIndex, undoDeltas, secondariesBefore, snapshotSecondaryCursorOffsets(*win) });
            tl.m_redoStack.clear();

            queueBufferUndoAndAstUpdate(
                ws,
                *buf,
                outboxes,
                cursorBefore,
                win->m_cursorIndex,
                std::move(undoDeltas),
                true);
        }

        return true;
    }

    bool applyPasteOperation(EditorState& state, OutboxSet& outboxes, const uint32_t count, const bool pasteAfter)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isTerminal) return false;

        const bool isMulti{ win->hasMultipleCursors() };
        const uint32_t reps{ std::max(1U, count) };
        const size_t cursorBefore{ win->m_cursorIndex };
        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };

        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        std::vector<UndoSpanDelta> undoDeltas{};

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            const bool useLocal{ isMulti && cursors[i].m_hasYank };
            const std::string& rawText{ useLocal ? cursors[i].m_yankText : state.m_clipboard.m_text };
            const bool linewise{ useLocal ? cursors[i].m_yankLinewise : state.m_clipboard.m_linewise };

            if(rawText.empty()) continue;

            const size_t curTotal{ buf->m_data.logicalSize() };
            size_t insertPos{ std::min(cursors[i].m_offset, curTotal) };
            std::string payload{};
            payload.reserve(rawText.size() * reps + 2ULL);

            if(linewise)
            {
                if(pasteAfter)
                {
                    const size_t lineEnd{ findLineEndByte(buf->m_data, insertPos) };
                    if(lineEnd == curTotal && (curTotal == 0ULL || buf->m_data[curTotal - 1ULL] != '\n'))
                    {
                        insertPos = lineEnd;
                        payload.push_back('\n');
                        for(uint32_t r{ 0U }; r < reps; ++r) payload.append(rawText);
                        if(!payload.empty() && payload.back() == '\n') payload.pop_back();

                        cursors[i].m_offset = insertPos + 1ULL;
                    }
                    else
                    {
                        insertPos = (lineEnd < curTotal) ? (lineEnd + 1ULL) : curTotal;
                        for(uint32_t r{ 0U }; r < reps; ++r) payload.append(rawText);
                        cursors[i].m_offset = insertPos;
                    }
                }
                else
                {
                    insertPos = findLineStartByte(buf->m_data, insertPos);
                    for(uint32_t r{ 0U }; r < reps; ++r) payload.append(rawText);
                    if(!payload.empty() && payload.back() != '\n') payload.push_back('\n');

                    cursors[i].m_offset = insertPos;
                }
            }
            else
            {
                if(pasteAfter && insertPos < curTotal && buf->m_data[insertPos] != '\n')
                {
                    insertPos = buf->m_data.nextCodepointOffset(insertPos);
                }

                for(uint32_t r{ 0U }; r < reps; ++r) payload.append(rawText);
                cursors[i].m_offset = insertPos + (payload.empty() ? 0ULL : buf->m_data.prevCodepointOffset(payload.size()));
                if(!payload.empty())
                {
                    cursors[i].m_offset = insertPos + payload.size() - 1ULL;
                }
            }

            const size_t beforeSz{ buf->m_data.logicalSize() };
            undoDeltas.push_back(replaceBufferByteSpan(*buf, insertPos, insertPos, payload));
            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
        }

        if(undoDeltas.empty()) return false;

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

        BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
        tl.m_undoStack.push_back(UndoCommitRecord{ cursorBefore, win->m_cursorIndex, undoDeltas, secondariesBefore, snapshotSecondaryCursorOffsets(*win) });
        tl.m_redoStack.clear();

        queueBufferUndoAndAstUpdate(ws, *buf, outboxes, cursorBefore, win->m_cursorIndex, std::move(undoDeltas), true);

        return true;
    }

    void beginInsertSession(EditorState& state, const char modeTag)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !buf) return;

        win->clearSelection();
        const size_t cursorBefore{ win->m_cursorIndex };
        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };

        if(modeTag == 'a' || modeTag == 'I')
        {
            std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
            for (EditCursor& c : cursors)
            {
                if(modeTag == 'a')
                {
                    c.m_offset = motionRight(buf->m_data, c.m_offset, 1U);
                }
                else
                {
                    c.m_offset = findLineStartByte(buf->m_data, c.m_offset);
                }
            }
            deduplicateAndStoreEditCursors(*buf, *win, cursors, true);
        }

        state.m_insertSession.m_active = true;
        state.m_insertSession.m_workspaceId = ws.m_id;
        state.m_insertSession.m_bufferId = buf->m_id;
        state.m_insertSession.m_modeTag = modeTag;

        state.m_insertSession.m_cursorBefore = cursorBefore;
        state.m_insertSession.m_secondaryCursorsBefore = secondariesBefore;
        state.m_insertSession.m_deltas.clear();
    }

    bool applyInsertNewlineBelowAndBegin(EditorState& state)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isTerminal) return false;

        win->clearSelection();
        const size_t cursorBefore{ win->m_cursorIndex };
        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };

        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        for (EditCursor& c : cursors)
        {
            c.m_offset = findLineEndByte(buf->m_data, c.m_offset);
        }

        deduplicateAndStoreEditCursors(*buf, *win, cursors, false);
        cursors = collectWindowEditCursors(*buf, *win);

        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        std::vector<UndoSpanDelta> undoDeltas{};

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            const std::string indented{ buildAutoIndentString(buf->m_data, cursors[i].m_offset, false) };
            const size_t beforeSz{ buf->m_data.logicalSize() };
            undoDeltas.push_back(replaceBufferByteSpan(*buf, cursors[i].m_offset, cursors[i].m_offset, indented));

            cursors[i].m_offset += indented.size();
            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
        }

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

        state.m_insertSession.m_active = true;
        state.m_insertSession.m_workspaceId = ws.m_id;
        state.m_insertSession.m_bufferId = buf->m_id;
        state.m_insertSession.m_modeTag = 'A';

        state.m_insertSession.m_cursorBefore = cursorBefore;
        state.m_insertSession.m_secondaryCursorsBefore = secondariesBefore;
        state.m_insertSession.m_deltas = std::move(undoDeltas);
        return true;
    }

    bool applyInsertStreamText(
        EditorState& state,
        OutboxSet& outboxes,
        const std::string_view utf8Text,
        const bool autoIndentNewline)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isTerminal) return false;

        if(!autoIndentNewline && utf8Text.empty()) return false;

        if(!state.m_insertSession.m_active || state.m_insertSession.m_bufferId != buf->m_id)
        {
            state.m_insertSession.m_active = true;
            state.m_insertSession.m_workspaceId = ws.m_id;
            state.m_insertSession.m_bufferId = buf->m_id;
            state.m_insertSession.m_cursorBefore = win->m_cursorIndex;

            state.m_insertSession.m_secondaryCursorsBefore = snapshotSecondaryCursorOffsets(*win);

            state.m_insertSession.m_deltas.clear();
        }

        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        const size_t pendingBefore{ buf->m_pendingDeltas.size() };

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            const std::string autoNl{
                autoIndentNewline
                    ? buildAutoIndentString(buf->m_data, cursors[i].m_offset, state.m_inBracketedPaste)
                    : std::string{}
            };
            const std::string_view payload{ autoIndentNewline ? std::string_view{ autoNl } : utf8Text };

            const size_t beforeSz{ buf->m_data.logicalSize() };
            state.m_insertSession.m_deltas.push_back(replaceBufferByteSpan(
                *buf,
                cursors[i].m_offset,
                cursors[i].m_offset,
                payload));
            cursors[i].m_offset += payload.size();

            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
        }

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

        if(buf->m_pendingDeltas.size() > pendingBefore)
        {
            std::vector<BufferEditDelta> streamDeltas(buf->m_pendingDeltas.begin() + static_cast<ptrdiff_t>(pendingBefore), buf->m_pendingDeltas.end());
            outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_language = buf->m_language, .m_filePath = buf->m_filePath, .m_deltas = std::move(streamDeltas) });
        }

        return true;
    }

    bool applyInsertStreamErase(EditorState& state, OutboxSet& outboxes, const uint32_t count, const bool backspace)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isTerminal) return false;

        if(!state.m_insertSession.m_active || state.m_insertSession.m_bufferId != buf->m_id)
        {
            state.m_insertSession.m_active = true;
            state.m_insertSession.m_workspaceId = ws.m_id;
            state.m_insertSession.m_bufferId = buf->m_id;
            state.m_insertSession.m_cursorBefore = win->m_cursorIndex;

            state.m_insertSession.m_secondaryCursorsBefore = snapshotSecondaryCursorOffsets(*win);

            state.m_insertSession.m_deltas.clear();
        }

        const uint32_t reps{ std::max(1U, count) };
        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        const size_t pendingBefore{ buf->m_pendingDeltas.size() };

        bool anyErased{ false };

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            size_t from{ cursors[i].m_offset };
            size_t to{ cursors[i].m_offset };

            if(backspace)
            {
                for(uint32_t r{ 0U }; r < reps && from > 0ULL; ++r)
                {
                    from = buf->m_data.prevCodepointOffset(from);
                }
            }
            else
            {
                for(uint32_t r{ 0U }; r < reps && to < buf->m_data.logicalSize(); ++r)
                {
                    to = buf->m_data.nextCodepointOffset(to);
                }
            }

            if(from >= to) continue;

            anyErased = true;
            const size_t beforeSz{ buf->m_data.logicalSize() };
            state.m_insertSession.m_deltas.push_back(replaceBufferByteSpan(*buf, from, to, {}));
            cursors[i].m_offset = from;

            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
        }

        if(!anyErased) return false;

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), false);
        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

        if(buf->m_pendingDeltas.size() > pendingBefore)
        {
            std::vector<BufferEditDelta> streamDeltas(buf->m_pendingDeltas.begin() + static_cast<ptrdiff_t>(pendingBefore), buf->m_pendingDeltas.end());
            outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_language = buf->m_language, .m_filePath = buf->m_filePath, .m_deltas = std::move(streamDeltas) });
        }

        return true;
    }

    void commitInsertSessionOnEscape(EditorState& state, OutboxSet& outboxes)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf)
        {
            state.m_insertSession.reset();
            return;
        }

        // Vim convention: step cursor back 1 codepoint on current line when leaving Insert mode
        if(win->m_cursorIndex > 0ULL)
        {
            const size_t prev{ buf->m_data.prevCodepointOffset(win->m_cursorIndex) };
            if(prev < buf->m_data.logicalSize() && buf->m_data[prev] != '\n')
            {
                win->m_cursorIndex = prev;
            }
        }

        for (SecondaryCursor& sc : win->m_secondaryCursors)
        {
            if(sc.m_offset > 0ULL)
            {
                const size_t prev{ buf->m_data.prevCodepointOffset(sc.m_offset) };
                if(prev < buf->m_data.logicalSize() && buf->m_data[prev] != '\n')
                {
                    sc.m_offset = prev;
                }
            }
        }
        win->normalizeCursors(*buf, true);

        win->m_preferredColumn = computeVisualColumn(buf->m_data, win->m_cursorIndex);
        win->snapScrollOffset(*buf, win->m_cursorIndex);

        if(state.m_insertSession.m_active
            && state.m_insertSession.m_bufferId == buf->m_id
            && !state.m_insertSession.m_deltas.empty())
        {
            BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
            tl.m_undoStack.push_back(UndoCommitRecord{ state.m_insertSession.m_cursorBefore, win->m_cursorIndex, state.m_insertSession.m_deltas, std::move(state.m_insertSession.m_secondaryCursorsBefore), snapshotSecondaryCursorOffsets(*win) });
            tl.m_redoStack.clear();

            queueBufferUndoAndAstUpdate(
                ws,
                *buf,
                outboxes,
                state.m_insertSession.m_cursorBefore,
                win->m_cursorIndex,
                std::move(state.m_insertSession.m_deltas),
                true);

            // Queue non-blocking Tree-sitter formatting pass on commit
            if(buf->m_language != Language::None && !buf->m_isTerminal)
            {
                std::vector<size_t> cursorOffsets{};
                cursorOffsets.reserve(1ULL + win->m_secondaryCursors.size());
                cursorOffsets.push_back(win->m_cursorIndex);
                for (const SecondaryCursor& sc : win->m_secondaryCursors)
                {
                    cursorOffsets.push_back(sc.m_offset);
                }

                outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::FormatBufferOnCommit, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_language = buf->m_language, .m_filePath = buf->m_filePath, .m_sourceSnapshot = buf->m_data.toString(), .m_cursorOffsets = std::move(cursorOffsets) });
            }
        }

        state.m_insertSession.reset();
    }

    bool applyVisualSelectionInnerContext(Workspace& ws)
    {
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        const Buffer* doc{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
        if(!win || !doc || !win->m_selectionActive) return false;

        const ByteSpan primarySpan{ computeInnerContextSpan(doc->m_data, win->m_cursorIndex) };
        if(primarySpan.m_begin < primarySpan.m_end)
        {
            win->m_visualAnchor = primarySpan.m_begin;
            size_t endInc{ primarySpan.m_end };
            if(primarySpan.m_linewise && endInc > primarySpan.m_begin && doc->m_data[endInc - 1ULL] == '\n')
            {
                --endInc;
            }

            win->m_cursorIndex = (endInc > primarySpan.m_begin)
                ? doc->m_data.prevCodepointOffset(endInc)
                : primarySpan.m_begin;
            win->m_selectionLinewise = primarySpan.m_linewise;
        }

        for (SecondaryCursor& sc : win->m_secondaryCursors)
        {
            const ByteSpan sSpan{ computeInnerContextSpan(doc->m_data, sc.m_offset) };
            if(sSpan.m_begin >= sSpan.m_end) continue;

            sc.m_visualAnchor = sSpan.m_begin;
            size_t endInc{ sSpan.m_end };
            if(sSpan.m_linewise && endInc > sSpan.m_begin && doc->m_data[endInc - 1ULL] == '\n')
            {
                --endInc;
            }

            sc.m_offset = (endInc > sSpan.m_begin)
                ? doc->m_data.prevCodepointOffset(endInc)
                : sSpan.m_begin;
        }

        win->normalizeCursors(*doc, true);
        win->m_preferredColumn = computeVisualColumn(doc->m_data, win->m_cursorIndex);
        win->snapScrollOffset(*doc, win->m_cursorIndex);
        return true;
    }

    bool applyVisualSelectionOperation(
        EditorState& state,
        OutboxSet& outboxes,
        const OperatorKind op,
        const bool isPaste,
        const uint32_t pasteCount,
        bool& outEnterInsert)
    {
        outEnterInsert = false;
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };

        if(!win || !buf || !win->m_selectionActive) return false;

        if(buf->m_isTerminal && op != OperatorKind::Yank) return false;

        const bool linewise{ win->m_selectionLinewise };
        const bool isMulti{ win->hasMultipleCursors() };
        const bool isChange{ op == OperatorKind::ChangeForward || op == OperatorKind::ChangeBackward };
        const size_t cursorBefore{ win->m_cursorIndex };

        const std::vector<size_t> secondariesBefore{ snapshotSecondaryCursorOffsets(*win) };

        const uint32_t reps{ std::max(1U, pasteCount) };

        std::vector<EditCursor> cursors{ collectWindowEditCursors(*buf, *win) };
        for (EditCursor& c : cursors)
        {
            const VisualRange vr{ win->computeVisualRange(*buf, c.m_visualAnchor, c.m_offset, linewise) };
            c.m_spanBegin = vr.m_begin;
            c.m_spanEnd = vr.m_end;
        }
        std::sort(cursors.begin(), cursors.end(), &compareEditCursorBySpan);

        std::vector<std::pair<std::string, bool>> pastePayloads{};
        if(isPaste)
        {
            pastePayloads.reserve(cursors.size());
            for (const EditCursor& c : cursors)
            {
                const bool useLocal{ isMulti && c.m_hasYank };
                pastePayloads.emplace_back(useLocal ? c.m_yankText : state.m_clipboard.m_text, useLocal ? c.m_yankLinewise : state.m_clipboard.m_linewise);
            }
        }

        for (EditCursor& c : cursors)
        {
            recordYankForCursor(
                state.m_clipboard,
                *win,
                c,
                extractGapByteSlice(buf->m_data, c.m_spanBegin, c.m_spanEnd),
                linewise,
                isMulti);
        }

        win->clearSelection();

        if(op == OperatorKind::Yank)
        {
            const size_t total{ buf->m_data.logicalSize() };
            for (EditCursor& c : cursors)
            {
                c.m_offset = std::min(c.m_spanBegin, total);
                c.m_visualAnchor = c.m_offset;
            }
            deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

            return true;
        }

        std::vector<ptrdiff_t> deltas(cursors.size(), 0);
        std::vector<UndoSpanDelta> undoDeltas{};
        size_t minEditedStart{ buf->m_data.logicalSize() };

        for(size_t rev{ cursors.size() }; rev > 0ULL; --rev)
        {
            const size_t i{ rev - 1ULL };
            const size_t from{ cursors[i].m_spanBegin };
            size_t to{ std::min(cursors[i].m_spanEnd, minEditedStart) };
            if(isChange && linewise && to > from && to <= buf->m_data.logicalSize() && buf->m_data[to - 1ULL] == '\n')
            {
                --to;
            }

            std::string insertStr{};
            if(isPaste && !pastePayloads[i].first.empty())
            {
                for(uint32_t r{ 0U }; r < reps; ++r) insertStr.append(pastePayloads[i].first);
                if((linewise || pastePayloads[i].second) && !insertStr.empty() && insertStr.back() != '\n')
                {
                    insertStr.push_back('\n');
                }
            }

            cursors[i].m_offset = std::min(from, buf->m_data.logicalSize());
            if(from >= to && insertStr.empty()) continue;

            const size_t beforeSz{ buf->m_data.logicalSize() };
            undoDeltas.push_back(replaceBufferByteSpan(*buf, from, to, insertStr));
            deltas[i] = static_cast<ptrdiff_t>(buf->m_data.logicalSize()) - static_cast<ptrdiff_t>(beforeSz);
            minEditedStart = from;
        }

        shiftSortedEditCursors(cursors, deltas, buf->m_data.logicalSize(), true);
        deduplicateAndStoreEditCursors(*buf, *win, cursors, true);

        if(isChange)
        {
            outEnterInsert = true;
            state.m_insertSession.m_active = true;
            state.m_insertSession.m_workspaceId = ws.m_id;
            state.m_insertSession.m_bufferId = buf->m_id;

            state.m_insertSession.m_modeTag = 'c';
            state.m_insertSession.m_cursorBefore = cursorBefore;
            state.m_insertSession.m_secondaryCursorsBefore = secondariesBefore;
            state.m_insertSession.m_deltas = std::move(undoDeltas);

            return true;
        }

        if(!undoDeltas.empty())
        {
            BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
            tl.m_undoStack.push_back(UndoCommitRecord{ cursorBefore, win->m_cursorIndex, undoDeltas, secondariesBefore, snapshotSecondaryCursorOffsets(*win) });
            tl.m_redoStack.clear();

            queueBufferUndoAndAstUpdate(
                ws,
                *buf,
                outboxes,
                cursorBefore,
                win->m_cursorIndex,
                std::move(undoDeltas),
                true);
        }

        return true;
    }

    bool applyUndoOrRedoOperation(EditorState& state, OutboxSet& outboxes, const uint32_t count, const bool isRedo)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf || buf->m_isTerminal) return false;

        BufferUndoTimeline& tl{ getOrCreateUndoTimeline(state, ws.m_id, buf->m_id) };
        std::vector<UndoCommitRecord>& srcStack{ isRedo ? tl.m_redoStack : tl.m_undoStack };
        std::vector<UndoCommitRecord>& dstStack{ isRedo ? tl.m_undoStack : tl.m_redoStack };

        const uint32_t steps{ std::max(1U, count) };
        if(srcStack.empty())
        {
            outboxes.m_storage.push_back(StorageRequest{ .m_kind = isRedo ? StorageRequestKind::RequestRedoStep : StorageRequestKind::RequestUndoStep, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_stepCount = steps, .m_filePath = buf->m_filePath });
            return false;
        }

        const size_t pendingBefore{ buf->m_pendingDeltas.size() };
        bool anyApplied{ false };

        for(uint32_t s{ 0U }; s < steps && !srcStack.empty(); ++s)
        {
            UndoCommitRecord rec{ std::move(srcStack.back()) };
            srcStack.pop_back();

            // Undo replays recorded spans in reverse; Redo replays them forward
            if(!isRedo)
            {
                for(size_t rev{ rec.m_deltas.size() }; rev > 0ULL; --rev)
                {
                    const UndoSpanDelta& d{ rec.m_deltas[rev - 1ULL] };
                    (void)replaceBufferByteSpan(
                        *buf,
                        d.m_offset,
                        d.m_offset + d.m_insertedText.size(),
                        d.m_erasedText);
                }
                win->m_cursorIndex = std::min(rec.m_cursorBefore, buf->m_data.logicalSize());

                restoreSecondaryCursorOffsets(*buf, *win, rec.m_secondaryCursorsBefore);
            }
            else
            {
                for (const UndoSpanDelta& d : rec.m_deltas)
                {
                    (void)replaceBufferByteSpan(
                        *buf,
                        d.m_offset,
                        d.m_offset + d.m_erasedText.size(),
                        d.m_insertedText);
                }
                win->m_cursorIndex = std::min(rec.m_cursorAfter, buf->m_data.logicalSize());

                restoreSecondaryCursorOffsets(*buf, *win, rec.m_secondaryCursorsAfter);
            }

            dstStack.push_back(std::move(rec));
            anyApplied = true;
        }

        if(!anyApplied) return false;

        win->normalizeCursors(*buf, true);
        win->m_preferredColumn = computeVisualColumn(buf->m_data, win->m_cursorIndex);
        win->snapScrollOffset(*buf, win->m_cursorIndex);

        if(buf->m_pendingDeltas.size() > pendingBefore)
        {
            std::vector<BufferEditDelta> recentDeltas(buf->m_pendingDeltas.begin() + static_cast<ptrdiff_t>(pendingBefore), buf->m_pendingDeltas.end());
            outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_language = buf->m_language, .m_filePath = buf->m_filePath, .m_deltas = std::move(recentDeltas) });
        }

        if(!buf->m_filePath.empty() && buf->m_filePath != kHelpBufferPath && buf->m_filePath[0] != '[')
        {
            outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::SaveBuffer, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_revision = buf->m_revision, .m_filePath = buf->m_filePath, .m_payload = buf->m_data.toString() });
        }

        return true;
    }

    bool applyBookmarkTagToggle(EditorState& state, const bool untagOnly)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        Buffer* buf{ win ? findWorkspaceBuffer(ws, win->m_bufferId) : nullptr };
        if(!win || !buf) return false;

        const uint32_t line{ buf->lineNumberAtOffset(win->m_cursorIndex) };
        const bool currentlyTagged{ buf->isLineTagged(line) };
        if(untagOnly && !currentlyTagged) return false;

        const bool nextTagged{ untagOnly ? false : !currentlyTagged };
        buf->setLineTagged(line, nextTagged);

        std::vector<BookmarkTag>& tags{ state.m_workspaces.m_tags };
        for(size_t i{ 0ULL }; i < tags.size(); ++i)
        {
            if((tags[i].m_bufferId == buf->m_id && tags[i].m_workspaceId == ws.m_id && tags[i].m_line == line) || (!buf->m_filePath.empty() && tags[i].m_filePath == buf->m_filePath && tags[i].m_line == line))
            {
                if(!nextTagged)
                {
                    tags.erase(tags.begin() + static_cast<ptrdiff_t>(i));
                }
                else
                {
                    tags[i].m_byteOffset = win->m_cursorIndex;
                }

                return true;
            }
        }

        if(nextTagged)
        {
            tags.push_back(BookmarkTag{ .m_filePath = buf->m_filePath, .m_workspaceId = ws.m_id, .m_bufferId = buf->m_id, .m_byteOffset = win->m_cursorIndex, .m_line = line });
        }

        return true;
    }

    bool applyJumpToBookmarkSlot(EditorState& state, const uint32_t oneBasedSlot)
    {
        if(oneBasedSlot == 0U || oneBasedSlot > state.m_workspaces.m_tags.size())
        {
            return false;
        }

        const BookmarkTag tag{ state.m_workspaces.m_tags[static_cast<size_t>(oneBasedSlot - 1U)] };
        if(tag.m_workspaceId != kInvalidId)
        {
            for(size_t wsIdx{ 0ULL }; wsIdx < state.m_workspaces.m_workspaces.size(); ++wsIdx)
            {
                if(state.m_workspaces.m_workspaces[wsIdx].m_id == tag.m_workspaceId)
                {
                    (void)switchActiveWorkspace(state.m_workspaces, wsIdx);
                    break;
                }
            }
        }

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        if(!win) return false;

        Buffer* targetBuf{ findWorkspaceBuffer(ws, tag.m_bufferId) };
        if(!targetBuf && !tag.m_filePath.empty())
        {
            targetBuf = &createOrReuseBuffer(ws, tag.m_filePath, true);
        }

        if(!targetBuf) return false;

        (void)hydrateBufferFromDisk(*targetBuf, ws.m_activeDirectory);
        if(Buffer* prevBuf{ findWorkspaceBuffer(ws, win->m_bufferId) })
        {
            win->bindBuffer(*prevBuf, *targetBuf);
        }

        const size_t total{ targetBuf->m_data.logicalSize() };
        size_t idx{ 0ULL };
        uint32_t curLine{ 1U };
        while(idx < total && curLine < tag.m_line)
        {
            if(targetBuf->m_data[idx] == '\n') ++curLine;

            ++idx;
        }
        win->m_cursorIndex = clampCodepointOffset(*targetBuf, idx);

        win->m_preferredColumn = computeVisualColumn(targetBuf->m_data, win->m_cursorIndex);
        win->centerScrollOffset(*targetBuf, win->m_cursorIndex);
        return true;
    }
}