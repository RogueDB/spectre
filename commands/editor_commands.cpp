#include "editor_commands.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "actor/movement.h"
#include "algorithms/search.h"
#include "command_utilities.h"
#include "menu_dispatch.h"
#include "replace_workflow.h"

namespace rogue
{
    namespace
    {
        struct FocusEntry
        {
            Action m_action;
            Direction m_dir;
        };

        constexpr std::array<FocusEntry, 4> kFocusTable{{
            { Action::FocusWindowLeft,  Direction::Left  },
            { Action::FocusWindowRight, Direction::Right },
            { Action::FocusWindowUp,    Direction::Up    },
            { Action::FocusWindowDown,  Direction::Down  }
        }};

        struct ActiveCursorState
        {
            size_t m_offset{ 0ULL };
            uint32_t m_preferredColumn{ 0U };
            bool m_isPrimary{ false };
            bool m_hasYank{ false };
            std::string m_yankText{};
            bool m_yankLinewise{ false };
            size_t m_visualAnchor{ 0ULL };
            size_t m_origBegin{ 0ULL };
            size_t m_origEnd{ 0ULL };
        };

        struct InnerContextRange
        {
            size_t m_begin{ 0ULL };
            size_t m_end{ 0ULL };
            bool m_linewise{ false };
        };

        [[nodiscard]] constexpr bool isHorizontalSpace(const char ch) noexcept
        {
            return ch == ' ' || ch == '\t';
        }

        [[nodiscard]] constexpr bool isBlankLineChar(const char ch) noexcept
        {
            return ch == ' ' || ch == '\t' || ch == '\r';
        }

        [[nodiscard]] bool isInnerWordChar(const char ch) noexcept
        {
            const unsigned char u{ static_cast<unsigned char>(ch) };
            return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
                   (u >= '0' && u <= '9') || u == '_' || u >= 0x80U;
        }

        [[nodiscard]] constexpr bool isInclusiveChangeMotion(const Action action) noexcept
        {
            return action == Action::FindCharForward ||
                   action == Action::FindCharBackward ||
                   action == Action::WordEndNext ||
                   action == Action::WordStartPrevious;
        }

        [[nodiscard]] constexpr uint32_t effectiveCount(const uint32_t count) noexcept
        {
            return (count == 0U) ? 1U : count;
        }

        template <typename Seq>
        [[nodiscard]] size_t findLineStart(const Seq& data, const size_t totalBytes, const size_t offset) noexcept
        {
            size_t pos{ std::min(offset, totalBytes) };
            while (pos > 0ULL && data[pos - 1ULL] != '\n') --pos;
            return pos;
        }

        template <typename Seq>
        [[nodiscard]] size_t findLineEnd(const Seq& data, const size_t totalBytes, const size_t offset) noexcept
        {
            size_t pos{ std::min(offset, totalBytes) };
            while (pos < totalBytes && data[pos] != '\n') ++pos;
            return pos;
        }

        [[nodiscard]] bool isBlankSpan(const Buffer& buf, const size_t from, const size_t to, const bool allowCr) noexcept
        {
            for (size_t i{ from }; i < to; ++i)
            {
                const char ch{ buf.m_data[i] };
                if (!(allowCr ? isBlankLineChar(ch) : isHorizontalSpace(ch))) return false;
            }
            return true;
        }

        [[nodiscard]] size_t advanceOneUtf8Char(const Buffer& buf, size_t offset) noexcept
        {
            const size_t totalBytes{ buf.m_data.logicalSize() };
            if (offset >= totalBytes) return totalBytes;
            ++offset;
            while (offset < totalBytes && (static_cast<unsigned char>(buf.m_data[offset]) & 0xC0U) == 0x80U)
            {
                ++offset;
            }
            return offset;
        }

        [[nodiscard]] std::string extractByteRange(const Buffer& buf, const size_t from, const size_t to)
        {
            const size_t totalBytes{ buf.m_data.logicalSize() };
            const size_t clampedFrom{ std::min(from, totalBytes) };
            const size_t clampedTo{ std::min(to, totalBytes) };
            if (clampedFrom >= clampedTo) return {};

            std::string out{};
            out.reserve(clampedTo - clampedFrom);
            const std::string_view pfx{ buf.m_data.prefix() };
            const std::string_view sfx{ buf.m_data.suffix() };

            if (clampedFrom < pfx.size())
            {
                out.append(pfx.substr(clampedFrom, std::min(clampedTo, pfx.size()) - clampedFrom));
            }
            if (clampedTo > pfx.size())
            {
                const size_t sStart{ (clampedFrom > pfx.size()) ? (clampedFrom - pfx.size()) : 0ULL };
                out.append(sfx.substr(sStart, (clampedTo - pfx.size()) - sStart));
            }
            return out;
        }

        [[nodiscard]] std::string extractLineSpanAt(const Buffer& buf, const size_t cursorOffset, const uint32_t lineCount)
        {
            const size_t totalBytes{ buf.m_data.logicalSize() };
            if (totalBytes == 0ULL) return {};

            const size_t lineStart{ findLineStart(buf.m_data, totalBytes, cursorOffset) };
            size_t lineEnd{ lineStart };
            const uint32_t count{ effectiveCount(lineCount) };
            for (uint32_t i{ 0U }; i < count && lineEnd < totalBytes; ++i)
            {
                lineEnd = findLineEnd(buf.m_data, totalBytes, lineEnd);
                if (lineEnd < totalBytes) ++lineEnd;
            }
            return extractByteRange(buf, lineStart, lineEnd);
        }

        [[nodiscard]] std::string buildIndentedNewline(
            const Buffer& buf,
            const size_t cursorOffset,
            const size_t maxIndentOffset = SIZE_MAX,
            const bool skipIndent = false)
        {
            std::string out{ "\n" };
            if (skipIndent) return out;

            const size_t totalBytes{ buf.m_data.logicalSize() };
            if (totalBytes == 0ULL) return out;

            const size_t lineStart{ findLineStart(buf.m_data, totalBytes, cursorOffset) };
            const size_t cap{ std::min(maxIndentOffset, totalBytes) };
            size_t indentEnd{ lineStart };
            while (indentEnd < cap && isHorizontalSpace(buf.m_data[indentEnd])) ++indentEnd;

            out.append(extractByteRange(buf, lineStart, indentEnd));
            return out;
        }

        [[nodiscard]] size_t lineIndexAtOffset(const Buffer& buf, const size_t targetOffset) noexcept
        {
            const std::string_view pfx{ buf.m_data.prefix() };
            const std::string_view sfx{ buf.m_data.suffix() };
            const size_t pCount{ std::min(targetOffset, pfx.size()) };
            size_t line{ static_cast<size_t>(std::count(pfx.begin(), pfx.begin() + static_cast<ptrdiff_t>(pCount), '\n')) };
            if (targetOffset > pfx.size())
            {
                const size_t sCount{ std::min(targetOffset - pfx.size(), sfx.size()) };
                line += static_cast<size_t>(std::count(sfx.begin(), sfx.begin() + static_cast<ptrdiff_t>(sCount), '\n'));
            }
            return line;
        }

        void sortCursorsByOffset(std::vector<ActiveCursorState>& cursors) noexcept
        {
            std::sort(cursors.begin(), cursors.end(), [](const ActiveCursorState& a, const ActiveCursorState& b) noexcept {
                return (a.m_offset != b.m_offset) ? (a.m_offset < b.m_offset) : (a.m_isPrimary && !b.m_isPrimary);
            });
        }

        template <typename CursorT>
        void assignPrimaryCursor(Window& win, CursorT& src) noexcept
        {
            win.m_cursorIndex = src.m_offset;
            win.m_preferredColumn = src.m_preferredColumn;
            win.m_hasPrimaryYank = src.m_hasYank;
            win.m_primaryYankText = std::move(src.m_yankText);
            win.m_primaryYankLinewise = src.m_yankLinewise;
            win.m_visualAnchor = src.m_visualAnchor;
        }

        [[nodiscard]] std::vector<ActiveCursorState> collectActiveCursors(Window& win)
        {
            win.normalizeCursors(true);

            std::vector<ActiveCursorState> cursors{};
            cursors.reserve(1ULL + win.m_secondaryCursors.size());
            cursors.push_back(ActiveCursorState{
                win.m_cursorIndex, win.m_preferredColumn, true,
                win.m_hasPrimaryYank, win.m_primaryYankText, win.m_primaryYankLinewise,
                win.m_visualAnchor, 0ULL, 0ULL
            });

            for (const SecondaryCursor& sc : win.m_secondaryCursors)
            {
                cursors.push_back(ActiveCursorState{
                    sc.m_offset, sc.m_preferredColumn, false,
                    sc.m_hasYank, sc.m_yankText, sc.m_yankLinewise,
                    sc.m_visualAnchor, 0ULL, 0ULL
                });
            }

            sortCursorsByOffset(cursors);
            return cursors;
        }

        void storeActiveCursors(Window& win, std::vector<ActiveCursorState>& cursors)
        {
            if (cursors.empty()) return;

            bool foundPrimary{ false };
            win.m_secondaryCursors.clear();
            win.m_secondaryCursors.reserve(cursors.size() - 1ULL);

            for (ActiveCursorState& c : cursors)
            {
                if (c.m_isPrimary && !foundPrimary)
                {
                    foundPrimary = true;
                    assignPrimaryCursor(win, c);
                }
                else
                {
                    win.m_secondaryCursors.push_back(SecondaryCursor{
                        c.m_offset, c.m_preferredColumn, c.m_hasYank,
                        std::move(c.m_yankText), c.m_yankLinewise, c.m_visualAnchor
                    });
                }
            }

            if (!foundPrimary && !win.m_secondaryCursors.empty())
            {
                SecondaryCursor first{ std::move(win.m_secondaryCursors.front()) };
                win.m_secondaryCursors.erase(win.m_secondaryCursors.begin());
                assignPrimaryCursor(win, first);
            }
        }

        void deduplicateActiveCursors(Window& win, std::vector<ActiveCursorState>& cursors)
        {
            if (cursors.size() < 2ULL) return;

            const size_t initialCount{ cursors.size() };
            sortCursorsByOffset(cursors);

            size_t outIdx{ 0ULL };
            for (size_t i{ 1ULL }; i < cursors.size(); ++i)
            {
                if (cursors[i].m_offset == cursors[outIdx].m_offset)
                {
                    if (cursors[i].m_isPrimary) cursors[outIdx].m_isPrimary = true;
                    if (!cursors[outIdx].m_hasYank && cursors[i].m_hasYank)
                    {
                        cursors[outIdx].m_hasYank = true;
                        cursors[outIdx].m_yankText = std::move(cursors[i].m_yankText);
                        cursors[outIdx].m_yankLinewise = cursors[i].m_yankLinewise;
                    }
                    cursors[outIdx].m_origBegin = std::min(cursors[outIdx].m_origBegin, cursors[i].m_origBegin);
                    cursors[outIdx].m_origEnd = std::max(cursors[outIdx].m_origEnd, cursors[i].m_origEnd);
                }
                else if (++outIdx != i)
                {
                    cursors[outIdx] = std::move(cursors[i]);
                }
            }
            cursors.resize(outIdx + 1ULL);

            if (cursors.size() != initialCount) win.invalidateCursorUndoBatches();
        }

        void storeCursorYank(User& user, Window& win, ActiveCursorState& c, std::string text, const bool linewise, const bool multiCursor)
        {
            if (multiCursor)
            {
                c.m_hasYank = true;
                c.m_yankLinewise = linewise;
                if (c.m_isPrimary && !text.empty()) user.yankSpan(text, linewise);
                c.m_yankText = std::move(text);
            }
            else
            {
                win.clearPerCursorYanks();
                if (!text.empty()) user.yankSpan(text, linewise);
            }
        }

        void applyCursorDeltas(
            std::vector<ActiveCursorState>& cursors,
            const std::vector<ptrdiff_t>& deltas,
            const size_t finalSize,
            const bool syncVisualAnchor = false) noexcept
        {
            ptrdiff_t cumulative{ 0 };
            size_t prevOffset{ 0ULL };
            for (size_t i{ 0ULL }; i < cursors.size(); ++i)
            {
                const ptrdiff_t shifted{ static_cast<ptrdiff_t>(cursors[i].m_offset) + cumulative };
                size_t clamped{ (shifted < 0) ? 0ULL : std::min(static_cast<size_t>(shifted), finalSize) };
                if (i > 0ULL && clamped < prevOffset) clamped = prevOffset;
                cursors[i].m_offset = clamped;
                if (syncVisualAnchor) cursors[i].m_visualAnchor = clamped;
                prevOffset = clamped;
                cumulative += deltas[i];
            }
        }

        void applyMultiCursorSpanDeltas(
            Workspace* ws,
            const std::vector<ptrdiff_t>& deltas,
            const size_t finalSize) noexcept
        {
            if (!ws || ws->m_pendingEdit.m_spans.size() != deltas.size()) return;
            auto& spans = ws->m_pendingEdit.m_spans;
            const size_t beforeSize{ ws->m_pendingEdit.m_beforeText.size() };

            ptrdiff_t cumulative{ 0 };
            for (size_t i{ 0ULL }; i < spans.size(); ++i)
            {
                CursorEditSpan& sp{ spans[i] };
                const ptrdiff_t newBegin{ static_cast<ptrdiff_t>(sp.m_curBegin) + cumulative };
                const ptrdiff_t newEnd{ static_cast<ptrdiff_t>(sp.m_curEnd) + cumulative + deltas[i] };

                sp.m_curBegin = (newBegin < 0) ? 0ULL : std::min(static_cast<size_t>(newBegin), finalSize);
                if (newEnd < static_cast<ptrdiff_t>(sp.m_curBegin))
                {
                    const size_t underflow{ static_cast<size_t>(static_cast<ptrdiff_t>(sp.m_curBegin) - newEnd) };
                    sp.m_origBegin = (sp.m_origBegin > underflow) ? (sp.m_origBegin - underflow) : 0ULL;
                    sp.m_origEnd = std::min(sp.m_origEnd, beforeSize);
                    sp.m_curBegin = (sp.m_curBegin > underflow) ? (sp.m_curBegin - underflow) : 0ULL;
                    sp.m_curEnd = sp.m_curBegin;
                }
                else
                {
                    sp.m_curEnd = std::min(static_cast<size_t>(newEnd), finalSize);
                }

                cumulative += deltas[i];
            }
        }

        [[nodiscard]] std::vector<CursorEditSpan> makeEditSpans(const std::vector<ActiveCursorState>& cursors, const bool useOrigBounds)
        {
            std::vector<CursorEditSpan> spans{};
            spans.reserve(std::max<size_t>(cursors.size(), 1ULL));
            for (const ActiveCursorState& c : cursors)
            {
                spans.push_back(useOrigBounds
                    ? CursorEditSpan{ c.m_origBegin, c.m_origEnd, c.m_offset, c.m_offset }
                    : CursorEditSpan{ c.m_offset, c.m_offset, c.m_offset, c.m_offset });
            }
            if (spans.empty() && useOrigBounds)
            {
                spans.push_back(CursorEditSpan{ 0ULL, 0ULL, 0ULL, 0ULL });
            }
            return spans;
        }

        void recordSingleUndoIfTracked(Window& win)
        {
            if (!win.m_undoBatchSizes.empty() || !win.m_redoBatchSizes.empty())
            {
                win.recordUndoBatch(1U);
            }
        }

        void finalizeMultiCursorCommit(
            Buffer& buf,
            Window& win,
            std::vector<ActiveCursorState>& cursors,
            const uint32_t committedCount,
            const bool multiCursor = true)
        {
            const size_t preDedupCount{ cursors.size() };
            deduplicateActiveCursors(win, cursors);
            storeActiveCursors(win, cursors);

            if (committedCount > 0U)
            {
                if (multiCursor)
                {
                    if (cursors.size() == preDedupCount) win.recordUndoBatch(committedCount);
                }
                else
                {
                    recordSingleUndoIfTracked(win);
                }
            }
            finalizeCursorAndScroll(buf, win);
        }

        template <typename Fn>
        void runMultiCursorCommit(
            Buffer& buf,
            Window& win,
            Workspace* ws,
            const std::vector<char>& mnemonic,
            std::vector<ActiveCursorState>& cursors,
            Fn&& mutateOne)
        {
            const std::string beforeText{ ws ? buf.m_data.toString() : std::string{} };
            std::vector<ptrdiff_t> deltas(cursors.size(), 0);
            bool anyMutated{ false };

            for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
            {
                const size_t i{ idx - 1ULL };
                const size_t sizeBefore{ buf.m_data.logicalSize() };
                size_t floorOffset{ cursors[i].m_offset };
                if (!mutateOne(i, floorOffset)) continue;

                anyMutated = true;
                deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
            }

            applyCursorDeltas(cursors, deltas, buf.m_data.logicalSize());
            if (anyMutated) buf.syncTaggedLinesWithText();

            const uint32_t committedCount{
                (anyMutated && ws && ws->commitBufferChange(buf, beforeText, mnemonic).has_value()) ? 1U : 0U
            };
            finalizeMultiCursorCommit(buf, win, cursors, committedCount);
        }

        template <typename Fn>
        void runMultiInsertMutation(
            Buffer& buf,
            Window& win,
            Workspace* ws,
            std::vector<ActiveCursorState>& cursors,
            const char recordedCmd,
            const bool deduplicateAfter,
            Fn&& mutateOne)
        {
            if (ws && (!ws->m_pendingEdit.m_active ||
                       ws->m_pendingEdit.m_buffer != &buf ||
                       ws->m_pendingEdit.m_spans.size() != cursors.size()))
            {
                ws->beginMultiCursorEditCapture(buf, buf.m_data.toString(), makeEditSpans(cursors, false), { 'i' });
            }
            if (ws && recordedCmd != '\0') ws->appendEditCommand(recordedCmd);

            std::vector<ptrdiff_t> deltas(cursors.size(), 0);
            for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
            {
                const size_t i{ idx - 1ULL };
                if (ws && i < ws->m_pendingEdit.m_spans.size())
                {
                    CursorEditSpan& sp{ ws->m_pendingEdit.m_spans[i] };
                    const size_t pos{ cursors[i].m_offset };
                    if (pos < sp.m_curBegin)
                    {
                        const size_t diff{ sp.m_curBegin - pos };
                        sp.m_origBegin = (sp.m_origBegin > diff) ? (sp.m_origBegin - diff) : 0ULL;
                        sp.m_curBegin = pos;
                    }
                    else if (pos > sp.m_curEnd)
                    {
                        sp.m_origEnd = std::min(sp.m_origEnd + (pos - sp.m_curEnd), ws->m_pendingEdit.m_beforeText.size());
                        sp.m_curEnd = pos;
                    }
                }

                const size_t sizeBefore{ buf.m_data.logicalSize() };
                mutateOne(cursors[i]);
                deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
            }

            const size_t finalSize{ buf.m_data.logicalSize() };
            applyCursorDeltas(cursors, deltas, finalSize);
            applyMultiCursorSpanDeltas(ws, deltas, finalSize);
            buf.syncTaggedLinesWithText();
            if (deduplicateAfter) deduplicateActiveCursors(win, cursors);
            storeActiveCursors(win, cursors);
            buf.m_data.moveCursor(win.m_cursorIndex);
            finalizeCursorAndScroll(buf, win);
        }

        void deleteRangesAndEnterInsert(
            User& user,
            Buffer& buf,
            Window& win,
            Workspace* ws,
            std::vector<ActiveCursorState>& cursors,
            const std::vector<char>& mnemonic,
            const bool trimLinewiseNewline,
            const bool syncVisualAnchors)
        {
            std::string beforeText{ ws ? buf.m_data.toString() : std::string{} };
            std::vector<ptrdiff_t> deltas(cursors.size(), 0);
            size_t minEditedStart{ buf.m_data.logicalSize() };

            for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
            {
                const size_t i{ idx - 1ULL };
                const size_t from{ cursors[i].m_origBegin };
                size_t to{ std::min(cursors[i].m_origEnd, minEditedStart) };
                if (trimLinewiseNewline && to > from && to <= buf.m_data.logicalSize() && buf.m_data[to - 1ULL] == '\n')
                {
                    --to;
                }
                cursors[i].m_origEnd = std::max(from, to);

                if (from < cursors[i].m_origEnd)
                {
                    const size_t sizeBefore{ buf.m_data.logicalSize() };
                    deleteRange(buf, cursors[i].m_offset, from, cursors[i].m_origEnd, false);
                    deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
                    minEditedStart = from;
                }
                else
                {
                    cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());
                }
            }

            applyCursorDeltas(cursors, deltas, buf.m_data.logicalSize(), syncVisualAnchors);
            buf.syncTaggedLinesWithText();
            if (syncVisualAnchors) win.exitVisualMode();
            deduplicateActiveCursors(win, cursors);

            if (ws)
            {
                ws->beginMultiCursorEditCapture(buf, std::move(beforeText), makeEditSpans(cursors, true), mnemonic);
            }

            storeActiveCursors(win, cursors);
            user.m_mode = Mode::Insert;
            finalizeCursorAndScroll(buf, win);
        }

        template <typename Fn>
        void runCommittedMutation(Buffer& buf, Window& win, const MultiCommand& cmd, Workspace* ws, Fn&& mutate)
        {
            const std::string beforeText{ ws ? buf.m_data.toString() : std::string{} };
            mutate();
            if (ws && ws->commitBufferChange(buf, beforeText, encodeCommandMnemonic(cmd)).has_value())
            {
                recordSingleUndoIfTracked(win);
            }
            finalizeCursorAndScroll(buf, win);
        }

        void insertTextAtOffset(Buffer& buf, size_t& cursorOffset, const std::string_view text, const uint32_t reps = 1U, const bool advanceCursor = true)
        {
            const size_t insertPos{ cursorOffset };
            buf.m_data.moveCursor(insertPos);
            for (uint32_t r{ 0U }; r < reps; ++r) buf.m_data.insert(text);
            const size_t insertedBytes{ text.size() * reps };
            if (advanceCursor) cursorOffset = insertPos + insertedBytes;
            buf.m_data.moveCursor(cursorOffset);
            buf.recordEditDelta(insertPos, 0ULL, insertedBytes);
            buf.markModified();
        }

        void exitVisualModeIfActive(User& user, Window& win) noexcept
        {
            if (user.m_mode == Mode::Visual)
            {
                win.exitVisualMode();
                user.m_mode = Mode::Normal;
            }
        }

        void exitSelectionModes(User& user, Window& win) noexcept
        {
            if (user.m_mode == Mode::MultiCursor)
            {
                win.m_isMultiCursorMode = false;
                win.snapToFirstCursor();
                user.m_mode = Mode::Normal;
            }
            exitVisualModeIfActive(user, win);
        }

        void openStandardMenu(
            Compositor& compositor,
            User& user,
            ActiveMenuSource source,
            const InputMode inputMode,
            const bool updatePreview,
            Buffer& scratchPreview)
        {
            Workspace& ws{ compositor.getActiveWorkspace() };
            ws.dismissCompletionPopup();
            exitSelectionModes(user, ws.getActiveWindow());

            compositor.closeGraphMenu();
            MenuSession& s{ compositor.getActiveMenu() };
            s.close();
            s.m_source = std::move(source);
            s.m_model.m_mode = inputMode;
            s.refresh();
            if (updatePreview)
            {
                s.m_model.m_showPreview = true;
                refreshPreviewForMenu(compositor, scratchPreview);
            }
            user.m_mode = Mode::Menu;
        }

        template <typename SourceT>
        void launchReplaceMenu(Compositor& compositor, Workspace& ws, User& user, Window& win, SourceT&& src, Buffer& scratchPreview)
        {
            ws.dismissCompletionPopup();
            exitSelectionModes(user, win);
            openReplaceMenu(compositor, user, compositor.getActiveMenu(), std::forward<SourceT>(src), scratchPreview);
        }

        void stepCursorBackOnLine(Buffer& buf, size_t& cursorOffset) noexcept
        {
            if (cursorOffset > 0ULL)
            {
                const size_t prev{ buf.m_data.prevCodepointOffset(cursorOffset) };
                if (prev < buf.m_data.logicalSize() && buf.m_data[prev] != '\n') cursorOffset = prev;
            }
        }

        void applyUndoOrRedo(
            Workspace& ws,
            Buffer& buf,
            Window& win,
            const Mode mode,
            const uint32_t count,
            const bool isRedo)
        {
            if (mode == Mode::MultiCursor || mode == Mode::Visual) return;
            const bool trackBatches{
                win.hasMultipleCursors() || !win.m_undoBatchSizes.empty() || !win.m_redoBatchSizes.empty()
            };
            for (uint32_t r{ 0U }; r < count; ++r)
            {
                const uint32_t batchSize{ isRedo ? win.consumeRedoBatchSize() : win.consumeUndoBatchSize() };
                uint32_t done{ 0U };
                for (uint32_t b{ 0U }; b < batchSize && (isRedo ? ws.redoActiveBuffer() : ws.undoActiveBuffer()); ++b)
                {
                    ++done;
                }
                if (done == 0U) break;
                if (trackBatches || done > 1U)
                {
                    if (isRedo) win.pushUndoBatchFromRedo(done);
                    else win.pushRedoBatch(done);
                }
            }
            finalizeCursorAndScroll(buf, win);
        }

        void applyTagCommand(User& user, Buffer& buf, Window& win, const bool untag)
        {
            auto applyOne = [&](const size_t off) {
                if (untag) user.untagLine(buf, off);
                else user.toggleTag(buf, off);
            };

            if (user.m_mode != Mode::MultiCursor && win.hasMultipleCursors())
            {
                win.normalizeCursors(true);
                std::vector<size_t> offsets{};
                offsets.reserve(1ULL + win.m_secondaryCursors.size());
                offsets.push_back(win.m_cursorIndex);
                for (const SecondaryCursor& sc : win.m_secondaryCursors) offsets.push_back(sc.m_offset);
                std::sort(offsets.begin(), offsets.end());

                size_t prevLine{ SIZE_MAX };
                for (const size_t off : offsets)
                {
                    const size_t ln{ lineIndexAtOffset(buf, off) };
                    if (ln != prevLine)
                    {
                        applyOne(off);
                        prevLine = ln;
                    }
                }
            }
            else
            {
                applyOne(win.m_cursorIndex);
            }
        }

        [[nodiscard]] size_t findEnclosingBraceBackward(const Buffer& buf, const size_t startPos) noexcept
        {
            size_t depth{ 0ULL };
            for (size_t i{ startPos }; i > 0ULL; --i)
            {
                const char ch{ buf.m_data[i - 1ULL] };
                if (ch == '}') ++depth;
                else if (ch == '{')
                {
                    if (depth == 0ULL) return i - 1ULL;
                    --depth;
                }
            }
            return SIZE_MAX;
        }

        [[nodiscard]] size_t findMatchingBraceForward(const Buffer& buf, const size_t openBrace, const size_t totalBytes) noexcept
        {
            size_t depth{ 0ULL };
            for (size_t i{ openBrace + 1ULL }; i < totalBytes; ++i)
            {
                const char ch{ buf.m_data[i] };
                if (ch == '{') ++depth;
                else if (ch == '}')
                {
                    if (depth == 0ULL) return i;
                    --depth;
                }
            }
            return SIZE_MAX;
        }

        [[nodiscard]] InnerContextRange resolveInnerContextRange(
            const Buffer& buf,
            const size_t cursorOffset,
            Workspace& ws) noexcept
        {
            const size_t totalBytes{ buf.m_data.logicalSize() };
            if (totalBytes == 0ULL) return {};

            const size_t pos{ std::min(cursorOffset, totalBytes) };
            const size_t lineStart{ findLineStart(buf.m_data, totalBytes, pos) };
            const size_t lineEnd{ findLineEnd(buf.m_data, totalBytes, pos) };
            const size_t lineEndWithNewline{ (lineEnd < totalBytes) ? (lineEnd + 1ULL) : lineEnd };
            const bool isWhitespaceOnlyLine{ isBlankSpan(buf, lineStart, lineEnd, true) };

            if (!isWhitespaceOnlyLine && buf.m_language != Language::None)
            {
                if (TreeSitterAdapter* adapter{ ws.getOrInitializeAdapter(buf.m_language) })
                {
                    const AstInnerRange astRange{ adapter->findInnerRange(const_cast<Buffer&>(buf), pos) };
                    if (astRange.m_found && !astRange.m_linewise &&
                        astRange.m_begin > 0ULL && astRange.m_begin <= totalBytes &&
                        buf.m_data[astRange.m_begin - 1ULL] == '(' &&
                        astRange.m_end < totalBytes && buf.m_data[astRange.m_end] == ')' &&
                        pos >= astRange.m_begin && pos <= astRange.m_end)
                    {
                        return InnerContextRange{ astRange.m_begin, astRange.m_end, false };
                    }
                }
            }

            if (isWhitespaceOnlyLine)
            {
                const size_t openBrace{ findEnclosingBraceBackward(buf, lineStart) };
                if (openBrace != SIZE_MAX)
                {
                    const size_t closeBrace{ findMatchingBraceForward(buf, openBrace, totalBytes) };
                    if (closeBrace != SIZE_MAX)
                    {
                        const size_t openLineStart{ findLineStart(buf.m_data, totalBytes, openBrace) };
                        const bool onlySpaceBeforeOpen{ isBlankSpan(buf, openLineStart, openBrace, false) };
                        const size_t blockStart{ onlySpaceBeforeOpen ? openLineStart : openBrace };

                        size_t blockEnd{ closeBrace + 1ULL };
                        const size_t closeLineEnd{ findLineEnd(buf.m_data, totalBytes, blockEnd) };
                        const bool onlySpaceAfterClose{ isBlankSpan(buf, blockEnd, closeLineEnd, true) };
                        if (onlySpaceAfterClose && closeLineEnd < totalBytes) blockEnd = closeLineEnd + 1ULL;

                        return InnerContextRange{ blockStart, blockEnd, onlySpaceBeforeOpen && onlySpaceAfterClose };
                    }
                }
                return InnerContextRange{ 0ULL, totalBytes, true };
            }

            if (pos >= lineEnd || isHorizontalSpace(buf.m_data[pos]))
            {
                return InnerContextRange{ lineStart, lineEndWithNewline, true };
            }

            const bool matchWord{ isInnerWordChar(buf.m_data[pos]) };
            auto sameTokenClass = [matchWord](const char ch) noexcept {
                return matchWord ? isInnerWordChar(ch) : (!isHorizontalSpace(ch) && !isInnerWordChar(ch));
            };

            size_t tokStart{ pos };
            while (tokStart > lineStart && sameTokenClass(buf.m_data[tokStart - 1ULL])) --tokStart;

            size_t tokEnd{ pos + 1ULL };
            while (tokEnd < lineEnd && sameTokenClass(buf.m_data[tokEnd])) ++tokEnd;

            return InnerContextRange{ tokStart, tokEnd, false };
        }

        [[nodiscard]] InnerContextRange computeOperatorTargetSpan(
            Buffer& buf,
            Window* singleCursorWin,
            const size_t cursorOffset,
            const uint32_t preferredCol,
            const MultiCommand& cmd,
            const bool entersInsert,
            Workspace* ws)
        {
            if (cmd.m_action == Action::SelectInnerContext)
            {
                InnerContextRange r{ resolveInnerContextRange(buf, cursorOffset, *ws) };
                if (entersInsert && r.m_linewise && r.m_end > r.m_begin && buf.m_data[r.m_end - 1ULL] == '\n')
                {
                    --r.m_end;
                }
                return r;
            }

            size_t endPos{ cursorOffset };
            if (singleCursorWin)
            {
                const size_t saved{ singleCursorWin->m_cursorIndex };
                dispatchMotionOnly(buf, *singleCursorWin, cmd);
                endPos = singleCursorWin->m_cursorIndex;
                singleCursorWin->m_cursorIndex = saved;
            }
            else
            {
                uint32_t probeCol{ preferredCol };
                dispatchMotionOnlyAt(buf, endPos, probeCol, cmd);
            }

            const size_t totalBytes{ buf.m_data.logicalSize() };
            const size_t from{ std::min(cursorOffset, endPos) };
            size_t to{ std::min(std::max(cursorOffset, endPos), totalBytes) };
            if (entersInsert && endPos != cursorOffset && isInclusiveChangeMotion(cmd.m_action))
            {
                to = advanceOneUtf8Char(buf, to);
            }
            return InnerContextRange{ from, to, false };
        }

        [[nodiscard]] bool executeVisualOperation(
            User& user,
            Buffer& buf,
            Window& win,
            const MultiCommand& cmd,
            Workspace* ws)
        {
            const bool isDelete{
                cmd.m_action == Action::VisualDelete || cmd.m_action == Action::DeleteAtCursor ||
                cmd.m_action == Action::DeleteBehindCursor || cmd.m_action == Action::InsertDelete
            };
            const bool isYank{ cmd.m_action == Action::VisualYank };
            const bool isChange{ cmd.m_action == Action::VisualChange };
            const bool isPaste{ cmd.m_action == Action::PasteAfter || cmd.m_action == Action::PasteBefore };
            if (!isDelete && !isYank && !isChange && !isPaste) return false;

            const bool linewise{ win.m_isVisualLineMode };
            const bool multiCursor{ win.hasMultipleCursors() };
            const std::vector<char> mnemonic{ encodeCommandMnemonic(cmd) };
            const size_t totalBytes{ buf.m_data.logicalSize() };

            std::vector<ActiveCursorState> cursors{ collectActiveCursors(win) };
            for (ActiveCursorState& c : cursors)
            {
                const VisualRange r{ win.computeVisualRange(c.m_visualAnchor, c.m_offset, linewise) };
                c.m_origBegin = r.m_begin;
                c.m_origEnd = r.m_end;
            }

            std::sort(cursors.begin(), cursors.end(), [](const ActiveCursorState& a, const ActiveCursorState& b) noexcept {
                if (a.m_origBegin != b.m_origBegin) return a.m_origBegin < b.m_origBegin;
                if (a.m_origEnd != b.m_origEnd) return a.m_origEnd < b.m_origEnd;
                return a.m_isPrimary && !b.m_isPrimary;
            });

            std::vector<std::pair<std::string, bool>> pastePayloads{};
            if (isPaste)
            {
                pastePayloads.reserve(cursors.size());
                for (const ActiveCursorState& c : cursors)
                {
                    pastePayloads.emplace_back(
                        c.m_hasYank ? c.m_yankText : user.m_yankRegister.m_text,
                        c.m_hasYank ? c.m_yankLinewise : user.m_yankRegister.m_linewise);
                }
            }

            for (ActiveCursorState& c : cursors)
            {
                storeCursorYank(user, win, c, extractByteRange(buf, c.m_origBegin, c.m_origEnd), linewise, multiCursor);
            }

            if (isYank)
            {
                for (ActiveCursorState& c : cursors)
                {
                    c.m_offset = std::min(c.m_origBegin, totalBytes);
                    c.m_visualAnchor = c.m_offset;
                }
                win.exitVisualMode();
                user.m_mode = Mode::Normal;
                deduplicateActiveCursors(win, cursors);
                storeActiveCursors(win, cursors);
                finalizeCursorAndScroll(buf, win);
                recordIfRepeatable(user, cmd);
                return true;
            }

            if (isChange)
            {
                deleteRangesAndEnterInsert(user, buf, win, ws, cursors, mnemonic, linewise, true);
                recordIfRepeatable(user, cmd);
                return true;
            }

            const std::string beforeText{ ws ? buf.m_data.toString() : std::string{} };
            std::vector<ptrdiff_t> deltas(cursors.size(), 0);
            bool anyMutated{ false };
            size_t minEditedStart{ totalBytes };

            for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
            {
                const size_t i{ idx - 1ULL };
                const size_t from{ cursors[i].m_origBegin };
                const size_t to{ std::min(cursors[i].m_origEnd, minEditedStart) };
                const bool hasPasteText{ isPaste && !pastePayloads[i].first.empty() };

                if ((isPaste && !hasPasteText) || (from >= to && !hasPasteText))
                {
                    cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());
                    continue;
                }

                const size_t sizeBefore{ buf.m_data.logicalSize() };
                if (from < to) deleteRange(buf, cursors[i].m_offset, from, to, false);
                else cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());

                if (hasPasteText)
                {
                    std::string toInsert{ pastePayloads[i].first };
                    if ((linewise || pastePayloads[i].second) && toInsert.back() != '\n') toInsert.push_back('\n');
                    insertTextAtOffset(buf, cursors[i].m_offset, toInsert, effectiveCount(cmd.m_count), false);
                }

                deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
                anyMutated = true;
                minEditedStart = from;
            }

            applyCursorDeltas(cursors, deltas, buf.m_data.logicalSize(), true);
            if (anyMutated) buf.syncTaggedLinesWithText();

            const uint32_t committedCount{
                (anyMutated && ws && ws->commitBufferChange(buf, beforeText, mnemonic).has_value()) ? 1U : 0U
            };

            win.exitVisualMode();
            user.m_mode = Mode::Normal;
            finalizeMultiCursorCommit(buf, win, cursors, committedCount, multiCursor);
            recordIfRepeatable(user, cmd);
            return true;
        }

        void restoreCodeAnalysisSelection(MenuSession& session, const CodeAnalysisViewState& state)
        {
            const auto* src{ std::get_if<CodeAnalysisSource>(&session.m_source) };
            if (!src) return;

            if (!state.m_selectedNodeKey.empty())
            {
                for (size_t i{ 0ULL }; i < src->m_visibleRows.size(); ++i)
                {
                    if (src->m_visibleRows[i].m_nodeKey == state.m_selectedNodeKey)
                    {
                        session.m_model.m_selectedIndex = i;
                        return;
                    }
                }
            }

            session.m_model.m_selectedIndex = state.m_selectedIndex;
            session.m_model.clampSelection();
        }
    } // namespace

    void executeOperatorSpanCommand(User& user, Buffer& buf, Window& win, const MultiCommand& cmd, Workspace* ws)
    {
        if (user.m_mode == Mode::MultiCursor) return;

        const bool entersInsert{ cmd.m_operator == Operator::ChangeForward || cmd.m_operator == Operator::ChangeBackward };
        const std::vector<char> mnemonic{ encodeCommandMnemonic(cmd) };

        if (!win.hasMultipleCursors())
        {
            const InnerContextRange r{
                computeOperatorTargetSpan(buf, &win, win.m_cursorIndex, win.m_preferredColumn, cmd, entersInsert, ws)
            };

            if (r.m_begin < r.m_end)
            {
                win.clearPerCursorYanks();
                user.yankSpan(extractByteRange(buf, r.m_begin, r.m_end), r.m_linewise);

                if (cmd.m_operator != Operator::Yank)
                {
                    std::string beforeText{};
                    if (ws)
                    {
                        if (entersInsert) ws->beginEditCapture(buf, static_cast<uint32_t>(r.m_begin), mnemonic);
                        else beforeText = buf.m_data.toString();
                    }

                    deleteRange(buf, win.m_cursorIndex, r.m_begin, r.m_end);

                    if (entersInsert) user.m_mode = Mode::Insert;
                    else if (ws && ws->commitBufferChange(buf, beforeText, mnemonic).has_value())
                    {
                        recordSingleUndoIfTracked(win);
                    }
                }
            }

            finalizeCursorAndScroll(buf, win);
            recordIfRepeatable(user, cmd);
            return;
        }

        std::vector<ActiveCursorState> cursors{ collectActiveCursors(win) };
        for (ActiveCursorState& c : cursors)
        {
            const InnerContextRange r{
                computeOperatorTargetSpan(buf, nullptr, c.m_offset, c.m_preferredColumn, cmd, entersInsert, ws)
            };
            c.m_origBegin = r.m_begin;
            c.m_origEnd = r.m_end;
            storeCursorYank(user, win, c, extractByteRange(buf, r.m_begin, r.m_end), r.m_linewise, true);
        }

        if (cmd.m_operator == Operator::Yank)
        {
            storeActiveCursors(win, cursors);
            finalizeCursorAndScroll(buf, win);
            recordIfRepeatable(user, cmd);
            return;
        }

        if (entersInsert)
        {
            deleteRangesAndEnterInsert(user, buf, win, ws, cursors, mnemonic, false, false);
        }
        else
        {
            size_t minDeletedStart{ buf.m_data.logicalSize() };
            runMultiCursorCommit(buf, win, ws, mnemonic, cursors, [&](const size_t i, size_t& floorOffset) {
                const size_t from{ cursors[i].m_origBegin };
                const size_t to{ std::min(cursors[i].m_origEnd, minDeletedStart) };
                if (from >= to)
                {
                    cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());
                    return false;
                }
                deleteRange(buf, cursors[i].m_offset, from, to, false);
                floorOffset = cursors[i].m_offset;
                minDeletedStart = from;
                return true;
            });
        }

        recordIfRepeatable(user, cmd);
    }

    void replayMacroSteps(
        Compositor& compositor,
        const std::vector<MultiCommand>& steps,
        const uint32_t repeatCount,
        bool& running,
        Buffer& scratchPreview)
    {
        if (steps.empty()) return;

        User& user{ compositor.getUser() };
        const bool wasRecording{ user.m_macros.m_isRecording };
        user.m_macros.m_isRecording = false;

        for (uint32_t r{ 0U }; r < repeatCount && running; ++r)
        {
            for (const MultiCommand& step : steps)
            {
                if (!running) break;
                executeEditorCommand(compositor, step, running, scratchPreview);
            }
        }
        user.m_macros.m_isRecording = wasRecording;
    }

    bool executeMacroAndRepeatCommand(
        Compositor& compositor,
        const MultiCommand& cmd,
        bool& running,
        Buffer& scratchPreview)
    {
        User& user{ compositor.getUser() };

        switch (cmd.m_action)
        {
            case Action::StartNumberedMacroRecord:
                user.m_macros.toggleRecording(cmd.m_count);
                if (!user.m_macros.m_isRecording && !user.m_macros.getSlot(user.m_macros.m_activeSlot).empty())
                {
                    user.m_macros.m_lastAction = MultiCommand{ Action::ExecuteMacro, Operator::None, 1U, 0 };
                }
                return true;

            case Action::SelectMacro:
                openStandardMenu(compositor, user, SelectMacroSource{}, InputMode::Normal, true, scratchPreview);
                return true;

            case Action::ExecuteMacro:
            {
                const uint32_t slot{ user.m_macros.m_activeSlot % static_cast<uint32_t>(MacroBank::kSlotCount) };
                user.m_macros.m_activeSlot = slot;
                replayMacroSteps(compositor, user.m_macros.getSlot(slot), effectiveCount(cmd.m_count), running, scratchPreview);
                user.m_macros.m_lastAction = MultiCommand{ Action::ExecuteMacro, Operator::None, 1U, 0 };
                return true;
            }

            case Action::RepeatLastAction:
            {
                const MultiCommand last{ user.m_macros.m_lastAction };
                if (last.m_action == Action::None || isMacroControlAction(last.m_action)) return true;

                const uint32_t repeatCount{ effectiveCount(cmd.m_count) };
                if (last.m_action == Action::ExecuteMacro)
                {
                    const uint32_t slot{ user.m_macros.m_activeSlot % static_cast<uint32_t>(MacroBank::kSlotCount) };
                    replayMacroSteps(compositor, user.m_macros.getSlot(slot), repeatCount, running, scratchPreview);
                }
                else
                {
                    replayMacroSteps(compositor, { last }, repeatCount, running, scratchPreview);
                }
                user.m_macros.m_lastAction = last;
                return true;
            }

            default:
                return false;
        }
    }

    bool executeMenuAndTagCommand(
        Compositor& compositor,
        Workspace& ws,
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        Buffer& scratchPreview)
    {
        const std::string rootDir{ ws.activeDirectory().empty() ? "." : ws.activeDirectory() };

        switch (cmd.m_action)
        {
            case Action::NewFile:
                openStandardMenu(compositor, user, NewFileSource{ rootDir }, InputMode::Insert, false, scratchPreview);
                return true;

            case Action::HistoryMenu:
                ws.dismissCompletionPopup();
                exitSelectionModes(user, win);
                compositor.getActiveMenu().close();
                openHistoryMenu(compositor);
                user.m_mode = Mode::Menu;
                return true;

            case Action::CodeAnalysis:
            {
                if (!compositor.getRepoAnalysis().m_valid || compositor.getRepoAnalysis().m_dirty)
                {
                    compositor.refreshRepoAnalysis();
                }

                openStandardMenu(
                    compositor, user,
                    CodeAnalysisSource{ &compositor.getRepoAnalysis(), rootDir, compositor.m_analysisMenuState.m_expandedKeys },
                    InputMode::Normal, false, scratchPreview);

                MenuSession& session{ compositor.getActiveMenu() };
                if (!compositor.m_analysisMenuState.m_query.empty())
                {
                    session.setQuery(compositor.m_analysisMenuState.m_query);
                }
                restoreCodeAnalysisSelection(session, compositor.m_analysisMenuState);
                session.m_model.m_showPreview = true;
                refreshPreviewForMenu(compositor, scratchPreview);
                return true;
            }

            case Action::Undo:
            case Action::Redo:
                applyUndoOrRedo(ws, buf, win, user.m_mode, cmd.m_count, cmd.m_action == Action::Redo);
                return true;

            case Action::FindFile:
                openStandardMenu(compositor, user, FindFileSource{ getSearchableFiles(rootDir) }, InputMode::Insert, true, scratchPreview);
                return true;

            case Action::FindBuffer:
                openStandardMenu(compositor, user, FindBufferSource{ ws.m_openBuffers }, InputMode::Insert, true, scratchPreview);
                return true;

            case Action::SearchBuffer:
                openStandardMenu(compositor, user, SearchBufferSource{ &buf }, InputMode::Insert, true, scratchPreview);
                return true;

            case Action::FindContentFiles:
                openStandardMenu(compositor, user, FindContentFilesSource{ rootDir, rootDir + "/.rogueignore" }, InputMode::Insert, false, scratchPreview);
                return true;

            case Action::FindContentBuffers:
                openStandardMenu(compositor, user, FindContentBuffersSource{ ws.m_openBuffers }, InputMode::Insert, false, scratchPreview);
                return true;

            case Action::ReplaceInBuffer:
                launchReplaceMenu(compositor, ws, user, win, ReplaceInBufferSource{ &buf }, scratchPreview);
                return true;

            case Action::ReplaceInBuffers:
                launchReplaceMenu(compositor, ws, user, win, ReplaceInBuffersSource{ ws.m_openBuffers }, scratchPreview);
                return true;

            case Action::ReplaceInFiles:
                launchReplaceMenu(compositor, ws, user, win, ReplaceInFilesSource{ rootDir, rootDir + "/.rogueignore" }, scratchPreview);
                return true;

            case Action::SelectTag:
            {
                user.syncTagsWithBuffers(ws.m_openBuffers, &ws.getDefaultBuffer());
                std::vector<TagRef> refs{};
                refs.reserve(user.m_tags.size());
                for (const Tag& t : user.m_tags) refs.push_back(TagRef{ t.m_buffer, t.m_filePath, t.m_byteOffset, t.m_line });
                openStandardMenu(compositor, user, SelectTagSource{ std::move(refs) }, InputMode::Insert, true, scratchPreview);
                return true;
            }

            case Action::ToggleTag:
            case Action::UntagLine:
                applyTagCommand(user, buf, win, cmd.m_action == Action::UntagLine);
                recordIfRepeatable(user, cmd);
                return true;

            case Action::JumpToTag:
                if (const Tag* tag{ user.getTagSlot(cmd.m_count) })
                {
                    Buffer* targetBuf{ tag->m_buffer };
                    if (!targetBuf && tag->m_filePath == ws.getDefaultBuffer().m_filePath) targetBuf = &ws.getDefaultBuffer();
                    if (targetBuf == &ws.getDefaultBuffer()) ensureDefaultHelpPopulated(ws);
                    if (targetBuf)
                    {
                        exitSelectionModes(user, win);
                        ws.commitEditCapture(buf);
                        saveBufferViewport(buf, win);

                        win.setDocument(*targetBuf);
                        win.m_cursorIndex = std::min(tag->m_byteOffset, targetBuf->m_data.logicalSize());
                        targetBuf->m_data.moveCursor(win.m_cursorIndex);
                        finalizeCursorAndScroll(*targetBuf, win);
                    }
                }
                recordIfRepeatable(user, cmd);
                return true;

            case Action::ShowSymbolInfo:
            {
                const std::string ident{ extractIdentifierFromBuffer(buf, win.m_cursorIndex) };
                std::vector<SymbolLookupMatch> matches{
                    ident.empty() ? std::vector<SymbolLookupMatch>{}
                                  : lookupSymbolDefinitions(ws.symbolIndex(), ident, ws.m_openBuffers, rootDir)
                };
                openStandardMenu(
                    compositor, user,
                    SymbolLookupSource{ ident, rootDir, &ws.symbolIndex(), ws.m_openBuffers, std::move(matches) },
                    InputMode::Insert, true, scratchPreview);
                return true;
            }

            default:
                return false;
        }
    }

    bool executeWindowAndModeCommand(
        Compositor& compositor,
        Workspace& ws,
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        bool& running)
    {
        for (const FocusEntry& entry : kFocusTable)
        {
            if (entry.m_action == cmd.m_action)
            {
                exitSelectionModes(user, win);
                if (Window* next{ ws.findWindowInDirection(&win, win.m_x, win.m_y, entry.m_dir) })
                {
                    ws.setActiveWindow(*next);
                    Buffer& nextBuf{ next->getDocument() };
                    next->m_cursorIndex = std::min(next->m_cursorIndex, nextBuf.m_data.logicalSize());
                    nextBuf.m_data.moveCursor(next->m_cursorIndex);
                }
                recordIfRepeatable(user, cmd);
                return true;
            }
        }

        switch (cmd.m_action)
        {
            case Action::Quit:
                ws.dismissCompletionPopup();
                exitSelectionModes(user, win);
                ws.commitEditCapture(buf);
                user.m_macros.stopRecording();
                running = false;
                return true;

            case Action::WindowSplitVertical:
            case Action::WindowSplitHorizontal:
                exitSelectionModes(user, win);
                ws.splitActiveWindow(
                    (cmd.m_action == Action::WindowSplitVertical) ? SplitDirection::Vertical : SplitDirection::Horizontal,
                    buf);
                ws.calculateLayout(0U, 0U, compositor.m_columns, compositor.m_rows);
                recordIfRepeatable(user, cmd);
                return true;

            case Action::WindowClose:
                exitSelectionModes(user, win);
                ws.closeWindow(&win);
                ws.calculateLayout(0U, 0U, compositor.m_columns, compositor.m_rows);
                recordIfRepeatable(user, cmd);
                return true;

            case Action::BufferClose:
                exitSelectionModes(user, win);
                ws.commitEditCapture(buf);
                if (compositor.m_graphMenuOpen && compositor.m_graphMenu.m_fileKey == ws.historyKeyFor(buf))
                {
                    compositor.closeGraphMenu();
                }
                ws.closeBuffer(&buf);
                recordIfRepeatable(user, cmd);
                return true;

            case Action::MultiCursorMode:
                if (user.m_mode != Mode::MultiCursor)
                {
                    exitVisualModeIfActive(user, win);
                    if (win.hasMultipleCursors())
                    {
                        const bool hadYank{ win.m_hasPrimaryYank };
                        std::string yankTxt{ win.m_primaryYankText };
                        const bool yankLw{ win.m_primaryYankLinewise };

                        win.addSecondaryCursor(win.m_cursorIndex, win.m_preferredColumn);
                        for (SecondaryCursor& sc : win.m_secondaryCursors)
                        {
                            if (sc.m_offset == win.m_cursorIndex)
                            {
                                sc.m_hasYank = hadYank;
                                sc.m_yankText = std::move(yankTxt);
                                sc.m_yankLinewise = yankLw;
                                break;
                            }
                        }
                    }
                    win.m_isMultiCursorMode = true;
                    user.m_mode = Mode::MultiCursor;
                }
                recordIfRepeatable(user, cmd);
                return true;

            case Action::ToggleCursor:
                if (user.m_mode == Mode::MultiCursor)
                {
                    win.toggleSecondaryCursor(win.m_cursorIndex, win.m_preferredColumn);
                    finalizeCursorAndScroll(buf, win, false);
                }
                else if (win.hasMultipleCursors())
                {
                    SecondaryCursor nextPrimary{ std::move(win.m_secondaryCursors.front()) };
                    win.m_secondaryCursors.erase(win.m_secondaryCursors.begin());
                    assignPrimaryCursor(win, nextPrimary);
                    win.invalidateCursorUndoBatches();
                    finalizeCursorAndScroll(buf, win, false);
                }
                recordIfRepeatable(user, cmd);
                return true;

            case Action::AddCursorLeft:
            case Action::AddCursorRight:
            case Action::AddCursorUp:
            case Action::AddCursorDown:
                applyAddCursorStep(buf, win, cmd.m_action, cmd.m_count, user.m_mode);
                recordIfRepeatable(user, cmd);
                return true;

            case Action::InsertMode:
            case Action::InsertModeAppend:
            case Action::InsertModeLineStart:
            {
                if (user.m_mode == Mode::MultiCursor) return true;
                exitVisualModeIfActive(user, win);

                const char tag{
                    (cmd.m_action == Action::InsertMode) ? 'i'
                        : ((cmd.m_action == Action::InsertModeAppend) ? 'a' : 'I')
                };
                auto applyEntryMotion = [&](size_t& offset) {
                    if (cmd.m_action == Action::InsertModeAppend) moveRight(buf, offset, 1U);
                    else if (cmd.m_action == Action::InsertModeLineStart) moveToLineStart(buf, offset);
                };

                if (!win.hasMultipleCursors())
                {
                    if (cmd.m_action != Action::InsertMode)
                    {
                        applyEntryMotion(win.m_cursorIndex);
                        finalizeCursorAndScroll(buf, win);
                    }
                    ws.beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { tag });
                }
                else
                {
                    auto cursors{ collectActiveCursors(win) };
                    if (cmd.m_action != Action::InsertMode)
                    {
                        for (ActiveCursorState& c : cursors) applyEntryMotion(c.m_offset);
                        deduplicateActiveCursors(win, cursors);
                    }
                    ws.beginMultiCursorEditCapture(buf, buf.m_data.toString(), makeEditSpans(cursors, false), { tag });
                    storeActiveCursors(win, cursors);
                    if (cmd.m_action != Action::InsertMode) finalizeCursorAndScroll(buf, win);
                }

                user.m_mode = Mode::Insert;
                recordIfRepeatable(user, cmd);
                return true;
            }

            case Action::InsertModeNewLine:
            {
                if (user.m_mode == Mode::MultiCursor) return true;
                exitVisualModeIfActive(user, win);

                if (!win.hasMultipleCursors())
                {
                    ws.beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'A' });
                    const std::string toInsert{ buildIndentedNewline(buf, win.m_cursorIndex) };
                    win.m_cursorIndex = findLineEnd(buf.m_data, buf.m_data.logicalSize(), win.m_cursorIndex);
                    buf.m_data.moveCursor(win.m_cursorIndex);
                    buf.m_data.insert(toInsert);
                    win.m_cursorIndex += toInsert.size();
                    buf.m_data.moveCursor(win.m_cursorIndex);
                    buf.markModified();
                }
                else
                {
                    auto cursors{ collectActiveCursors(win) };
                    std::string beforeText{ buf.m_data.toString() };

                    for (ActiveCursorState& c : cursors)
                    {
                        c.m_offset = findLineEnd(beforeText, beforeText.size(), c.m_offset);
                    }
                    deduplicateActiveCursors(win, cursors);

                    std::vector<std::string> payloads;
                    payloads.reserve(cursors.size());
                    for (const ActiveCursorState& c : cursors)
                    {
                        const size_t lineStart{ findLineStart(beforeText, beforeText.size(), c.m_offset) };
                        size_t indentEnd{ lineStart };
                        while (indentEnd < c.m_offset && isHorizontalSpace(beforeText[indentEnd])) ++indentEnd;
                        payloads.push_back("\n" + beforeText.substr(lineStart, indentEnd - lineStart));
                    }

                    for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
                    {
                        const size_t i{ idx - 1ULL };
                        buf.m_data.moveCursor(cursors[i].m_offset);
                        buf.m_data.insert(payloads[i]);
                    }
                    buf.markModified();

                    std::vector<CursorEditSpan> spans{};
                    spans.reserve(cursors.size());
                    size_t cumulativeInserted{ 0ULL };
                    for (size_t i{ 0ULL }; i < cursors.size(); ++i)
                    {
                        const size_t origPos{ cursors[i].m_offset };
                        const size_t curBegin{ origPos + cumulativeInserted };
                        const size_t curEnd{ curBegin + payloads[i].size() };
                        cursors[i].m_offset = curEnd;
                        spans.push_back(CursorEditSpan{ origPos, origPos, curBegin, curEnd });
                        cumulativeInserted += payloads[i].size();
                    }

                    ws.beginMultiCursorEditCapture(buf, std::move(beforeText), std::move(spans), { 'A' });
                    storeActiveCursors(win, cursors);
                    buf.m_data.moveCursor(win.m_cursorIndex);
                }

                finalizeCursorAndScroll(buf, win);
                user.m_mode = Mode::Insert;
                recordIfRepeatable(user, cmd);
                return true;
            }

            case Action::VisualMode:
            case Action::VisualLineMode:
            {
                if (user.m_mode == Mode::MultiCursor) return true;
                const bool wantLine{ cmd.m_action == Action::VisualLineMode };
                if (user.m_mode == Mode::Visual)
                {
                    if (win.m_isVisualLineMode != wantLine) win.m_isVisualLineMode = wantLine;
                    else { win.exitVisualMode(); user.m_mode = Mode::Normal; }
                }
                else
                {
                    win.enterVisualMode(wantLine);
                    user.m_mode = Mode::Visual;
                }
                recordIfRepeatable(user, cmd);
                return true;
            }

            case Action::VisualSwapAnchor:
                if (user.m_mode == Mode::Visual)
                {
                    win.swapVisualAnchors();
                    finalizeCursorAndScroll(buf, win);
                    recordIfRepeatable(user, cmd);
                }
                return true;

            case Action::SelectInnerContext:
                if (user.m_mode == Mode::Visual)
                {
                    auto applyRange = [&](size_t& anchor, size_t& cursor) -> bool
                    {
                        const InnerContextRange r{ resolveInnerContextRange(buf, cursor, ws) };
                        if (r.m_begin >= r.m_end) return false;
                        anchor = r.m_begin;
                        size_t endInclusive{ r.m_end };
                        if (r.m_linewise && endInclusive > r.m_begin && buf.m_data[endInclusive - 1ULL] == '\n')
                        {
                            --endInclusive;
                        }
                        cursor = (endInclusive > r.m_begin) ? buf.m_data.prevCodepointOffset(endInclusive) : r.m_begin;
                        return r.m_linewise;
                    };

                    const bool primaryLinewise{ applyRange(win.m_visualAnchor, win.m_cursorIndex) };
                    for (SecondaryCursor& sc : win.m_secondaryCursors)
                    {
                        static_cast<void>(applyRange(sc.m_visualAnchor, sc.m_offset));
                    }
                    win.m_isVisualLineMode = primaryLinewise;
                    finalizeCursorAndScroll(buf, win);
                    recordIfRepeatable(user, cmd);
                }
                return true;

            case Action::Escape:
                if (user.m_mode == Mode::MultiCursor)
                {
                    win.m_isMultiCursorMode = false;
                    win.snapToFirstCursor();
                    user.m_mode = Mode::Normal;
                    win.m_preferredColumn = getCursorVisualColumn(buf, win.m_cursorIndex);
                    buf.m_data.moveCursor(win.m_cursorIndex);
                    recordIfRepeatable(user, cmd);
                    return true;
                }

                if (user.m_mode == Mode::Visual)
                {
                    win.exitVisualMode();
                    user.m_mode = Mode::Normal;
                    finalizeCursorAndScroll(buf, win);
                    recordIfRepeatable(user, cmd);
                    return true;
                }

                if (user.m_mode == Mode::Insert)
                {
                    if (ws.isCompletionPopupActive())
                    {
                        ws.dismissCompletionPopup();
                        return true;
                    }

                    const bool singleCursor{ !win.hasMultipleCursors() };
                    ws.commitEditCapture(buf);
                    ws.autoSaveBuffer(buf);
                    if (singleCursor) recordSingleUndoIfTracked(win);

                    stepCursorBackOnLine(buf, win.m_cursorIndex);
                    for (SecondaryCursor& sc : win.m_secondaryCursors) stepCursorBackOnLine(buf, sc.m_offset);
                    buf.m_data.moveCursor(win.m_cursorIndex);
                }
                else if (user.m_mode == Mode::Normal)
                {
                    win.clearSecondaryCursors();
                }

                if (buf.m_isDirty) ws.highlightBuffer(buf);
                finalizeCursorAndScroll(buf, win);
                user.m_mode = Mode::Normal;
                recordIfRepeatable(user, cmd);
                return true;

            default:
                return false;
        }
    }

    void executeMutationAndMotionCommand(User& user, Buffer& buf, Window& win, const MultiCommand& cmd, Workspace* ws)
    {
        if (ws && user.m_mode == Mode::Insert && ws->isCompletionPopupActive())
        {
            if (cmd.m_action == Action::MoveDown) { ws->moveCompletionPopupSelection(1); return; }
            if (cmd.m_action == Action::MoveUp)   { ws->moveCompletionPopupSelection(-1); return; }
            if (cmd.m_action == Action::InsertNewline || (cmd.m_action == Action::InsertChar && cmd.m_targetChar == U'\t'))
            {
                if (!ws->m_pendingEdit.m_active || ws->m_pendingEdit.m_buffer != &buf)
                {
                    ws->beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'i' });
                }
                if (ws->acceptCompletionPopup())
                {
                    finalizeCursorAndScroll(buf, win);
                    return;
                }
            }
        }

        bool updatePreferredCol{ true };
        if (tryDispatchMotionForMode(buf, win, user.m_mode, cmd, true, updatePreferredCol))
        {
            if (ws && ws->isCompletionPopupActive()) ws->dismissCompletionPopup();
            finalizeCursorAndScroll(buf, win, updatePreferredCol);
            recordIfRepeatable(user, cmd);
            return;
        }

        if (user.m_mode == Mode::MultiCursor) return;
        if (user.m_mode == Mode::Visual)
        {
            static_cast<void>(executeVisualOperation(user, buf, win, cmd, ws));
            return;
        }

        if (!win.hasMultipleCursors())
        {
            auto ensureInsertCapture = [&]()
            {
                if (ws && (!ws->m_pendingEdit.m_active || ws->m_pendingEdit.m_buffer != &buf))
                {
                    ws->beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'i' });
                }
            };

            switch (cmd.m_action)
            {
                case Action::InsertChar:
                    if (!user.m_input.isInBracketedPaste() && ws && user.m_mode == Mode::Insert &&
                        cmd.m_targetChar == U'\t' && ws->triggerCompletionPopup(false))
                    {
                        return;
                    }

                    ensureInsertCapture();
                    if (ws && cmd.m_targetChar >= 32U && cmd.m_targetChar < 127U)
                    {
                        ws->appendEditCommand(static_cast<char>(cmd.m_targetChar));
                    }
                    insertChar(buf, win.m_cursorIndex, cmd.m_targetChar);
                    finalizeCursorAndScroll(buf, win);

                    if (ws && user.m_mode == Mode::Insert)
                    {
                        if (isCompletionDismissChar(cmd.m_targetChar))
                        {
                            ws->dismissCompletionPopup();
                        }
                        else
                        {
                            const size_t pos{ std::min(win.m_cursorIndex, buf.m_data.logicalSize()) };
                            const size_t tailLen{ std::min<size_t>(pos, 2ULL) };
                            char tail[2]{};
                            for (size_t k{ 0ULL }; k < tailLen; ++k) tail[k] = buf.m_data[pos - tailLen + k];
                            if (shouldAutoTriggerCompletion(cmd.m_targetChar, std::string_view{ tail, tailLen }, tailLen))
                            {
                                ws->triggerCompletionPopup(false);
                            }
                            else if (ws->isCompletionPopupActive())
                            {
                                ws->dismissCompletionPopup();
                            }
                        }
                    }
                    break;

                case Action::InsertNewline:
                {
                    if (ws && ws->isCompletionPopupActive()) ws->dismissCompletionPopup();
                    ensureInsertCapture();

                    const std::string toInsert{
                        buildIndentedNewline(buf, win.m_cursorIndex, win.m_cursorIndex, user.m_input.isInBracketedPaste())
                    };
                    if (ws)
                    {
                        for (const char ch : toInsert) ws->appendEditCommand(ch);
                    }
                    insertTextAtOffset(buf, win.m_cursorIndex, toInsert);
                    finalizeCursorAndScroll(buf, win);
                    break;
                }

                case Action::InsertBackspace:
                    ensureInsertCapture();
                    if (ws) ws->appendEditCommand('\b');
                    deleteBehindCursor(buf, win.m_cursorIndex, 1U);
                    finalizeCursorAndScroll(buf, win);
                    if (ws && user.m_mode == Mode::Insert && ws->isCompletionPopupActive()) ws->triggerCompletionPopup(false);
                    break;

                case Action::InsertDelete:
                    if (user.m_mode == Mode::Insert)
                    {
                        ensureInsertCapture();
                        deleteAtCursor(buf, win.m_cursorIndex, user.m_mode, cmd.m_count);
                        finalizeCursorAndScroll(buf, win);
                        if (ws && ws->isCompletionPopupActive()) ws->triggerCompletionPopup(false);
                        break;
                    }
                    [[fallthrough]];

                case Action::DeleteAtCursor:
                    runCommittedMutation(buf, win, cmd, ws, [&]() { deleteAtCursor(buf, win.m_cursorIndex, user.m_mode, cmd.m_count); });
                    break;

                case Action::DeleteBehindCursor:
                    runCommittedMutation(buf, win, cmd, ws, [&]() { deleteBehindCursor(buf, win.m_cursorIndex, cmd.m_count); });
                    break;

                case Action::DeleteLine:
                    runCommittedMutation(buf, win, cmd, ws, [&]() {
                        if (const std::string removed{ deleteLines(buf, win.m_cursorIndex, cmd.m_count) }; !removed.empty())
                        {
                            win.clearPerCursorYanks();
                            user.yankSpan(removed, true);
                        }
                    });
                    break;

                case Action::YankLine:
                    if (const std::string yanked{ extractLineSpanAt(buf, win.m_cursorIndex, cmd.m_count) }; !yanked.empty())
                    {
                        win.clearPerCursorYanks();
                        user.yankSpan(yanked, true);
                    }
                    if (user.m_mode == Mode::Insert) return;
                    break;

                case Action::PasteAfter:
                case Action::PasteBefore:
                    runCommittedMutation(buf, win, cmd, ws, [&]() {
                        if (cmd.m_action == Action::PasteAfter)
                            pasteAfter(buf, win.m_cursorIndex, user.m_yankRegister.m_text, user.m_yankRegister.m_linewise, cmd.m_count);
                        else
                            pasteBefore(buf, win.m_cursorIndex, user.m_yankRegister.m_text, user.m_yankRegister.m_linewise, cmd.m_count);
                    });
                    break;

                default:
                    return;
            }

            recordIfRepeatable(user, cmd);
            return;
        }

        // --- Multi-Cursor Mutations (Normal & Insert Modes) ---
        if (ws && ws->isCompletionPopupActive()) ws->dismissCompletionPopup();

        std::vector<ActiveCursorState> cursors{ collectActiveCursors(win) };
        const std::vector<char> mnemonic{ encodeCommandMnemonic(cmd) };

        switch (cmd.m_action)
        {
            case Action::InsertChar:
            {
                const char32_t ch{ cmd.m_targetChar };
                const char rec{ (ch >= 32U && ch < 127U) ? static_cast<char>(ch) : '\0' };
                runMultiInsertMutation(buf, win, ws, cursors, rec, false, [&](ActiveCursorState& c) {
                    insertChar(buf, c.m_offset, ch, false);
                });
                break;
            }

            case Action::InsertNewline:
                runMultiInsertMutation(buf, win, ws, cursors, '\n', false, [&](ActiveCursorState& c) {
                    const std::string toInsert{
                        buildIndentedNewline(buf, c.m_offset, c.m_offset, user.m_input.isInBracketedPaste())
                    };
                    insertTextAtOffset(buf, c.m_offset, toInsert);
                });
                break;

            case Action::InsertBackspace:
                runMultiInsertMutation(buf, win, ws, cursors, '\b', true, [&](ActiveCursorState& c) {
                    deleteBehindCursor(buf, c.m_offset, 1U, false);
                });
                break;

            case Action::InsertDelete:
                if (user.m_mode == Mode::Insert)
                {
                    runMultiInsertMutation(buf, win, ws, cursors, '\0', true, [&](ActiveCursorState& c) {
                        deleteAtCursor(buf, c.m_offset, user.m_mode, cmd.m_count, false);
                    });
                    break;
                }
                [[fallthrough]];

            case Action::DeleteAtCursor:
                runMultiCursorCommit(buf, win, ws, mnemonic, cursors, [&](const size_t i, size_t& floorOffset) {
                    deleteAtCursor(buf, cursors[i].m_offset, user.m_mode, cmd.m_count, false);
                    floorOffset = cursors[i].m_offset;
                    return true;
                });
                break;

            case Action::DeleteBehindCursor:
                runMultiCursorCommit(buf, win, ws, mnemonic, cursors, [&](const size_t i, size_t& floorOffset) {
                    deleteBehindCursor(buf, cursors[i].m_offset, cmd.m_count, false);
                    floorOffset = cursors[i].m_offset;
                    return true;
                });
                break;

            case Action::DeleteLine:
            {
                const size_t totalBytes{ buf.m_data.logicalSize() };
                if (totalBytes == 0ULL) break;

                std::vector<size_t> startLines(cursors.size());
                size_t scanPos{ 0ULL };
                size_t currentLine{ 0ULL };
                for (size_t i{ 0ULL }; i < cursors.size(); ++i)
                {
                    for (const size_t target{ std::min(cursors[i].m_offset, totalBytes) }; scanPos < target; ++scanPos)
                    {
                        if (buf.m_data[scanPos] == '\n') ++currentLine;
                    }
                    startLines[i] = currentLine;
                    storeCursorYank(user, win, cursors[i], extractLineSpanAt(buf, cursors[i].m_offset, cmd.m_count), true, true);
                }

                size_t lowestDeletedLine{ SIZE_MAX };
                size_t lastLandingOffset{ 0ULL };
                runMultiCursorCommit(buf, win, ws, mnemonic, cursors, [&](const size_t i, size_t& floorOffset) {
                    if (startLines[i] >= lowestDeletedLine)
                    {
                        cursors[i].m_offset = std::min(lastLandingOffset, buf.m_data.logicalSize());
                        return false;
                    }
                    const uint32_t maxLines{ static_cast<uint32_t>(std::min<size_t>(cmd.m_count, lowestDeletedLine - startLines[i])) };
                    deleteLines(buf, cursors[i].m_offset, maxLines, false);
                    lowestDeletedLine = startLines[i];
                    lastLandingOffset = cursors[i].m_offset;
                    floorOffset = cursors[i].m_offset;
                    return true;
                });
                break;
            }

            case Action::YankLine:
                if (buf.m_data.logicalSize() == 0ULL) return;
                for (ActiveCursorState& c : cursors)
                {
                    storeCursorYank(user, win, c, extractLineSpanAt(buf, c.m_offset, cmd.m_count), true, true);
                }
                storeActiveCursors(win, cursors);
                if (user.m_mode == Mode::Insert) return;
                break;

            case Action::PasteAfter:
            case Action::PasteBefore:
                runMultiCursorCommit(buf, win, ws, mnemonic, cursors, [&](const size_t i, size_t& floorOffset) {
                    const std::string& text{ cursors[i].m_hasYank ? cursors[i].m_yankText : user.m_yankRegister.m_text };
                    const bool linewise{ cursors[i].m_hasYank ? cursors[i].m_yankLinewise : user.m_yankRegister.m_linewise };
                    if (text.empty()) return false;
                    floorOffset = cursors[i].m_offset;
                    if (cmd.m_action == Action::PasteAfter) pasteAfter(buf, cursors[i].m_offset, text, linewise, cmd.m_count, false);
                    else pasteBefore(buf, cursors[i].m_offset, text, linewise, cmd.m_count, false);
                    return true;
                });
                break;

            default:
                return;
        }

        recordIfRepeatable(user, cmd);
    }

    void executeEditorCommand(Compositor& compositor, const MultiCommand& cmd, bool& running, Buffer& scratchPreview)
    {
        User& user{ compositor.getUser() };
        Workspace& ws{ compositor.getActiveWorkspace() };
        ensureDefaultHelpPopulated(ws);

        Window& win{ ws.getActiveWindow() };
        Buffer& buf{ win.getDocument() };

        if (cmd.m_operator != Operator::None &&
            cmd.m_action != Action::DeleteLine &&
            cmd.m_action != Action::YankLine)
        {
            executeOperatorSpanCommand(user, buf, win, cmd, &ws);
            return;
        }

        if (executeMacroAndRepeatCommand(compositor, cmd, running, scratchPreview)) return;
        if (executeMenuAndTagCommand(compositor, ws, user, buf, win, cmd, scratchPreview)) return;
        if (executeWindowAndModeCommand(compositor, ws, user, buf, win, cmd, running)) return;

        executeMutationAndMotionCommand(user, buf, win, cmd, &ws);
    }
}