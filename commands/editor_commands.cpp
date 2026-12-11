#include "editor_commands.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "actor/movement.h"
#include "algorithms/search.h"
#include "command_utilities.h"
#include "menu_dispatch.h"
#include "replace_workflow.h"
#include "ai_workflow.h"
#include "compositor/session.h"
#include "document/formatter.h"

namespace rogue
{
    namespace
    {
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

        enum CharClassBit : uint8_t
        {
            kCharHorizSpace = 1U << 0U,
            kCharBlankLine  = 1U << 1U,
            kCharInnerWord  = 1U << 2U
        };

        constexpr std::array<uint8_t, 256> kCharClassTable = []() constexpr {
            std::array<uint8_t, 256> t{};
            t[static_cast<uint8_t>(' ')]  = kCharHorizSpace | kCharBlankLine;
            t[static_cast<uint8_t>('\t')] = kCharHorizSpace | kCharBlankLine;
            t[static_cast<uint8_t>('\r')] = kCharBlankLine;
            t[static_cast<uint8_t>('_')]  = kCharInnerWord;
            for (size_t c{ 'a' }; c <= 'z'; ++c) t[c] = kCharInnerWord;
            for (size_t c{ 'A' }; c <= 'Z'; ++c) t[c] = kCharInnerWord;
            for (size_t c{ '0' }; c <= '9'; ++c) t[c] = kCharInnerWord;
            for (size_t c{ 0x80U }; c < 256ULL; ++c) t[c] = kCharInnerWord;
            return t;
        }();

        [[nodiscard]] constexpr bool hasCharClass(const char ch, const uint8_t mask) noexcept
        {
            return (kCharClassTable[static_cast<uint8_t>(ch)] & mask) != 0U;
        }

        [[nodiscard]] constexpr bool isHorizontalSpace(const char ch) noexcept { return hasCharClass(ch, kCharHorizSpace); }
        [[nodiscard]] constexpr bool isInnerWordChar(const char ch) noexcept   { return hasCharClass(ch, kCharInnerWord); }

        template <size_t N>
        [[nodiscard]] bool actionInSet(const Action action, const std::array<Action, N>& list) noexcept
        {
            return std::find(list.begin(), list.end(), action) != list.end();
        }

        constexpr std::array<Action, 5> kInclusiveChangeMotions{
            Action::FindCharForward, Action::FindCharBackward,
            Action::WordEndNext, Action::WordStartPrevious,
            Action::BlockEnd
        };

        constexpr std::array<Action, 4> kVisualDeleteActions{
            Action::VisualDelete, Action::DeleteAtCursor,
            Action::DeleteBehindCursor, Action::InsertDelete
        };

        [[nodiscard]] constexpr uint32_t effectiveCount(const uint32_t count) noexcept
        {
            return std::max(1U, count);
        }

        [[nodiscard]] constexpr size_t clampSignedOffset(const ptrdiff_t value, const size_t maxVal) noexcept
        {
            return std::min(static_cast<size_t>(std::max<ptrdiff_t>(0, value)), maxVal);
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

        [[nodiscard]] bool isBlankSpan(const Buffer& buf, const size_t from, const size_t to, const uint8_t mask) noexcept
        {
            for (size_t i{ from }; i < to; ++i)
            {
                if (!hasCharClass(buf.m_data[i], mask)) return false;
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
                const size_t sStart{ std::max(clampedFrom, pfx.size()) - pfx.size() };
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
                lineEnd += static_cast<size_t>(lineEnd < totalBytes);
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
            const size_t totalBytes{ buf.m_data.logicalSize() };
            if (skipIndent || totalBytes == 0ULL) return out;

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
                return std::tie(a.m_offset, b.m_isPrimary) < std::tie(b.m_offset, a.m_isPrimary);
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
                    continue;
                }
                win.m_secondaryCursors.push_back(SecondaryCursor{
                    c.m_offset, c.m_preferredColumn, c.m_hasYank,
                    std::move(c.m_yankText), c.m_yankLinewise, c.m_visualAnchor
                });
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
                if (cursors[i].m_offset != cursors[outIdx].m_offset)
                {
                    if (++outIdx != i) cursors[outIdx] = std::move(cursors[i]);
                    continue;
                }
                cursors[outIdx].m_isPrimary = cursors[outIdx].m_isPrimary || cursors[i].m_isPrimary;
                if (!cursors[outIdx].m_hasYank && cursors[i].m_hasYank)
                {
                    cursors[outIdx].m_hasYank = true;
                    cursors[outIdx].m_yankText = std::move(cursors[i].m_yankText);
                    cursors[outIdx].m_yankLinewise = cursors[i].m_yankLinewise;
                }
                cursors[outIdx].m_origBegin = std::min(cursors[outIdx].m_origBegin, cursors[i].m_origBegin);
                cursors[outIdx].m_origEnd = std::max(cursors[outIdx].m_origEnd, cursors[i].m_origEnd);
            }
            cursors.resize(outIdx + 1ULL);

            if (cursors.size() != initialCount) win.invalidateCursorUndoBatches();
        }

        void storeCursorYank(
            User& user,
            Window& win,
            ActiveCursorState& c,
            std::string text,
            const bool linewise,
            const bool multiCursor)
        {
            if (multiCursor)
            {
                c.m_hasYank = true;
                c.m_yankLinewise = linewise;
                if (c.m_isPrimary && !text.empty()) user.yankSpan(text, linewise);
                c.m_yankText = std::move(text);
                return;
            }
            win.clearPerCursorYanks();
            if (!text.empty()) user.yankSpan(text, linewise);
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
                size_t clamped{ clampSignedOffset(static_cast<ptrdiff_t>(cursors[i].m_offset) + cumulative, finalSize) };
                if (i > 0ULL) clamped = std::max(clamped, prevOffset);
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
                cumulative += deltas[i];

                sp.m_curBegin = clampSignedOffset(newBegin, finalSize);
                if (newEnd >= static_cast<ptrdiff_t>(sp.m_curBegin))
                {
                    sp.m_curEnd = std::min(static_cast<size_t>(newEnd), finalSize);
                    continue;
                }

                const size_t underflow{ static_cast<size_t>(static_cast<ptrdiff_t>(sp.m_curBegin) - newEnd) };
                sp.m_origBegin -= std::min(sp.m_origBegin, underflow);
                sp.m_origEnd = std::min(sp.m_origEnd, beforeSize);
                sp.m_curBegin -= std::min(sp.m_curBegin, underflow);
                sp.m_curEnd = sp.m_curBegin;
            }
        }

        [[nodiscard]] std::vector<CursorEditSpan> makeEditSpans(
            const std::vector<ActiveCursorState>& cursors,
            const bool useOrigBounds)
        {
            std::vector<CursorEditSpan> spans{};
            spans.reserve(std::max<size_t>(cursors.size(), 1ULL));
            for (const ActiveCursorState& c : cursors)
            {
                const size_t oBegin{ useOrigBounds ? c.m_origBegin : c.m_offset };
                const size_t oEnd{ useOrigBounds ? c.m_origEnd : c.m_offset };
                spans.push_back(CursorEditSpan{ oBegin, oEnd, c.m_offset, c.m_offset });
            }
            if (spans.empty() && useOrigBounds) spans.push_back(CursorEditSpan{});
            return spans;
        }

        void recordSingleUndoIfTracked(Window& win)
        {
            if (!win.m_undoBatchSizes.empty() || !win.m_redoBatchSizes.empty())
            {
                win.recordUndoBatch(1U);
            }
        }

        void finalizeCursorCommit(
            Buffer& buf,
            Window& win,
            std::vector<ActiveCursorState>& cursors,
            const uint32_t committedCount,
            const bool multiCursor)
        {
            const size_t preDedupCount{ cursors.size() };
            deduplicateActiveCursors(win, cursors);
            storeActiveCursors(win, cursors);

            if (committedCount > 0U)
            {
                if (!multiCursor) recordSingleUndoIfTracked(win);
                else if (cursors.size() == preDedupCount) win.recordUndoBatch(committedCount);
            }
            finalizeCursorAndScroll(buf, win);
        }

        template <typename Fn>
        void runCursorCommit(
            Buffer& buf,
            Window& win,
            Workspace* ws,
            const std::vector<char>& mnemonic,
            std::vector<ActiveCursorState>& cursors,
            const bool multiCursor,
            Fn&& mutateOne)
        {
            const std::string beforeText{ ws ? buf.m_data.toString() : std::string{} };
            std::vector<ptrdiff_t> deltas(cursors.size(), 0);
            bool anyMutated{ false };

            for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
            {
                const size_t i{ idx - 1ULL };
                const size_t sizeBefore{ buf.m_data.logicalSize() };
                if (!mutateOne(i)) continue;

                anyMutated = true;
                deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
            }

            applyCursorDeltas(cursors, deltas, buf.m_data.logicalSize());
            if (anyMutated) buf.syncTaggedLinesWithText();

            const uint32_t committedCount{
                static_cast<uint32_t>(anyMutated && ws && ws->commitBufferChange(buf, beforeText, mnemonic).has_value())
            };
            finalizeCursorCommit(buf, win, cursors, committedCount, multiCursor);
        }

        void ensureInsertCaptureStarted(
            Buffer& buf,
            Window& win,
            Workspace* ws,
            const std::vector<ActiveCursorState>& cursors,
            const bool multiCursor,
            const std::string_view recordedCmds)
        {
            if (!ws) return;
            const bool activeForBuf{ ws->m_pendingEdit.m_active && ws->m_pendingEdit.m_buffer == &buf };
            const bool spanMismatch{ multiCursor && ws->m_pendingEdit.m_spans.size() != cursors.size() };
            if (!activeForBuf || spanMismatch)
            {
                if (multiCursor) ws->beginMultiCursorEditCapture(buf, buf.m_data.toString(), makeEditSpans(cursors, false), { 'i' });
                if (!multiCursor) ws->beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'i' });
            }
            for (const char ch : recordedCmds) ws->appendEditCommand(ch);
        }

        void expandSpanForCursorMove(Workspace* ws, const size_t spanIdx, const size_t pos) noexcept
        {
            if (!ws || spanIdx >= ws->m_pendingEdit.m_spans.size()) return;
            CursorEditSpan& sp{ ws->m_pendingEdit.m_spans[spanIdx] };
            if (pos < sp.m_curBegin)
            {
                const size_t diff{ sp.m_curBegin - pos };
                sp.m_origBegin -= std::min(sp.m_origBegin, diff);
                sp.m_curBegin = pos;
                return;
            }
            if (pos > sp.m_curEnd)
            {
                sp.m_origEnd = std::min(sp.m_origEnd + (pos - sp.m_curEnd), ws->m_pendingEdit.m_beforeText.size());
                sp.m_curEnd = pos;
            }
        }

        template <typename Fn>
        void runInsertMutation(
            Buffer& buf,
            Window& win,
            Workspace* ws,
            std::vector<ActiveCursorState>& cursors,
            const bool multiCursor,
            const std::string_view recordedCmds,
            const bool deduplicateAfter,
            Fn&& mutateOne)
        {
            ensureInsertCaptureStarted(buf, win, ws, cursors, multiCursor, recordedCmds);

            std::vector<ptrdiff_t> deltas(cursors.size(), 0);
            for (size_t idx{ cursors.size() }; idx > 0ULL; --idx)
            {
                const size_t i{ idx - 1ULL };
                if (multiCursor) expandSpanForCursorMove(ws, i, cursors[i].m_offset);

                const size_t sizeBefore{ buf.m_data.logicalSize() };
                mutateOne(cursors[i]);
                deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
            }

            const size_t finalSize{ buf.m_data.logicalSize() };
            applyCursorDeltas(cursors, deltas, finalSize);
            if (multiCursor) applyMultiCursorSpanDeltas(ws, deltas, finalSize);
            buf.syncTaggedLinesWithText();
            if (multiCursor && deduplicateAfter) deduplicateActiveCursors(win, cursors);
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
            const bool multiCursor,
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

                if (from >= cursors[i].m_origEnd)
                {
                    cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());
                    continue;
                }

                const size_t sizeBefore{ buf.m_data.logicalSize() };
                deleteRange(buf, cursors[i].m_offset, from, cursors[i].m_origEnd, false);
                deltas[i] = static_cast<ptrdiff_t>(buf.m_data.logicalSize()) - static_cast<ptrdiff_t>(sizeBefore);
                minEditedStart = from;
            }

            applyCursorDeltas(cursors, deltas, buf.m_data.logicalSize(), syncVisualAnchors);
            buf.syncTaggedLinesWithText();
            if (syncVisualAnchors) win.exitVisualMode();
            deduplicateActiveCursors(win, cursors);

            if (ws)
            {
                std::vector<CursorEditSpan> spans{ multiCursor ? makeEditSpans(cursors, true) : std::vector<CursorEditSpan>{} };
                ws->beginMultiCursorEditCapture(buf, std::move(beforeText), std::move(spans), mnemonic);
            }

            storeActiveCursors(win, cursors);
            user.m_mode = Mode::Insert;
            finalizeCursorAndScroll(buf, win);
        }

        void insertTextAtOffset(
            Buffer& buf,
            size_t& cursorOffset,
            const std::string_view text,
            const uint32_t reps = 1U,
            const bool advanceCursor = true)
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
            if (user.m_mode != Mode::Visual) return;
            win.exitVisualMode();
            user.m_mode = Mode::Normal;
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
        void launchReplaceMenu(
            Compositor& compositor,
            Workspace& ws,
            User& user,
            Window& win,
            SourceT&& src,
            Buffer& scratchPreview)
        {
            ws.dismissCompletionPopup();
            exitSelectionModes(user, win);
            openReplaceMenu(compositor, user, compositor.getActiveMenu(), std::forward<SourceT>(src), scratchPreview);
        }

        void stepCursorBackOnLine(Buffer& buf, size_t& cursorOffset) noexcept
        {
            if (cursorOffset == 0ULL) return;
            const size_t prev{ buf.m_data.prevCodepointOffset(cursorOffset) };
            if (prev < buf.m_data.logicalSize() && buf.m_data[prev] != '\n') cursorOffset = prev;
        }

        void applyUndoOrRedo(
            Workspace& ws,
            Buffer& buf,
            Window& win,
            const Mode mode,
            const uint32_t count,
            const bool isRedo)
        {
            if (mode == Mode::MultiCursor || mode == Mode::Visual || buf.isTerminalBuffer()) return;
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
                    if (!isRedo) win.pushRedoBatch(done);
                }
            }
            finalizeCursorAndScroll(buf, win);
        }

        void applyTagCommand(User& user, Buffer& buf, Window& win, const bool untag)
        {
            auto applyOne = [&](const size_t off) {
                if (untag) user.untagLine(buf, off);
                if (!untag) user.toggleTag(buf, off);
            };

            if (user.m_mode == Mode::MultiCursor || !win.hasMultipleCursors())
            {
                applyOne(win.m_cursorIndex);
                return;
            }

            const auto cursors{ collectActiveCursors(win) };
            size_t prevLine{ SIZE_MAX };
            for (const ActiveCursorState& c : cursors)
            {
                const size_t ln{ lineIndexAtOffset(buf, c.m_offset) };
                if (ln != prevLine)
                {
                    applyOne(c.m_offset);
                    prevLine = ln;
                }
            }
        }

        [[nodiscard]] size_t findEnclosingBraceBackward(const Buffer& buf, const size_t startPos) noexcept
        {
            size_t depth{ 0ULL };
            for (size_t i{ startPos }; i > 0ULL; --i)
            {
                const char ch{ buf.m_data[i - 1ULL] };
                depth += static_cast<size_t>(ch == '}');
                if (ch == '{')
                {
                    if (depth == 0ULL) return i - 1ULL;
                    --depth;
                }
            }
            return SIZE_MAX;
        }

        [[nodiscard]] size_t findMatchingBraceForward(
            const Buffer& buf,
            const size_t openBrace,
            const size_t totalBytes) noexcept
        {
            size_t depth{ 0ULL };
            for (size_t i{ openBrace + 1ULL }; i < totalBytes; ++i)
            {
                const char ch{ buf.m_data[i] };
                depth += static_cast<size_t>(ch == '{');
                if (ch == '}')
                {
                    if (depth == 0ULL) return i;
                    --depth;
                }
            }
            return SIZE_MAX;
        }

        [[nodiscard]] InnerContextRange resolveBlankLineBraceRange(
            const Buffer& buf,
            const size_t lineStart,
            const size_t totalBytes) noexcept
        {
            const size_t openBrace{ findEnclosingBraceBackward(buf, lineStart) };
            if (openBrace == SIZE_MAX) return InnerContextRange{ 0ULL, totalBytes, true };

            const size_t closeBrace{ findMatchingBraceForward(buf, openBrace, totalBytes) };
            if (closeBrace == SIZE_MAX) return InnerContextRange{ 0ULL, totalBytes, true };

            const size_t openLineStart{ findLineStart(buf.m_data, totalBytes, openBrace) };
            const bool onlySpaceBeforeOpen{ isBlankSpan(buf, openLineStart, openBrace, kCharHorizSpace) };
            const size_t blockStart{ onlySpaceBeforeOpen ? openLineStart : openBrace };

            size_t blockEnd{ closeBrace + 1ULL };
            const size_t closeLineEnd{ findLineEnd(buf.m_data, totalBytes, blockEnd) };
            const bool onlySpaceAfterClose{ isBlankSpan(buf, blockEnd, closeLineEnd, kCharBlankLine) };
            if (onlySpaceAfterClose && closeLineEnd < totalBytes) blockEnd = closeLineEnd + 1ULL;

            return InnerContextRange{ blockStart, blockEnd, onlySpaceBeforeOpen && onlySpaceAfterClose };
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

            if (isBlankSpan(buf, lineStart, lineEnd, kCharBlankLine))
            {
                return resolveBlankLineBraceRange(buf, lineStart, totalBytes);
            }

            if (buf.m_language != Language::None)
            {
                if (TreeSitterAdapter* adapter{ ws.getOrInitializeAdapter(buf.m_language) })
                {
                    const AstInnerRange r{ adapter->findInnerRange(const_cast<Buffer&>(buf), pos) };
                    const bool insideParens{
                        r.m_found && !r.m_linewise && r.m_begin > 0ULL && r.m_end < totalBytes &&
                        buf.m_data[r.m_begin - 1ULL] == '(' && buf.m_data[r.m_end] == ')' &&
                        pos >= r.m_begin && pos <= r.m_end
                    };
                    if (insideParens) return InnerContextRange{ r.m_begin, r.m_end, false };
                }
            }

            if (pos >= lineEnd || isHorizontalSpace(buf.m_data[pos]))
            {
                return InnerContextRange{ lineStart, lineEnd + static_cast<size_t>(lineEnd < totalBytes), true };
            }

            const bool matchWord{ isInnerWordChar(buf.m_data[pos]) };
            auto sameTokenClass = [matchWord](const char ch) noexcept {
                return !isHorizontalSpace(ch) && (isInnerWordChar(ch) == matchWord);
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
            if (!singleCursorWin)
            {
                uint32_t probeCol{ preferredCol };
                dispatchMotionOnlyAt(buf, endPos, probeCol, cmd);
            }

            const size_t totalBytes{ buf.m_data.logicalSize() };
            const size_t from{ std::min(cursorOffset, endPos) };
            size_t to{ std::min(std::max(cursorOffset, endPos), totalBytes) };

            // WordEndNext ('e') and FindCharForward ('f') are inclusive for all operators (d/c/y);
            // remaining motions in kInclusiveChangeMotions stay inclusive for Change
            const bool inclusiveEnd{
                (cmd.m_action == Action::WordEndNext && endPos >= cursorOffset) ||
                (cmd.m_action == Action::FindCharForward && endPos > cursorOffset) ||
                (entersInsert && endPos != cursorOffset && actionInSet(cmd.m_action, kInclusiveChangeMotions))
            };
            if (inclusiveEnd && to < totalBytes) to = advanceOneUtf8Char(buf, to);
            return InnerContextRange{ from, to, false };
        }

        [[nodiscard]] bool executeVisualOperation(
            User& user,
            Buffer& buf,
            Window& win,
            const MultiCommand& cmd,
            Workspace* ws)
        {
        	
            const bool isDelete{ actionInSet(cmd.m_action, kVisualDeleteActions) };
            const bool isYank{ cmd.m_action == Action::VisualYank };
            const bool isChange{ cmd.m_action == Action::VisualChange };
            const bool isPaste{ cmd.m_action == Action::PasteAfter || cmd.m_action == Action::PasteBefore };
	        
	        if (user.m_mode == Mode::MultiCursor) return false;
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
                return std::tie(a.m_origBegin, a.m_origEnd, b.m_isPrimary) <
                       std::tie(b.m_origBegin, b.m_origEnd, a.m_isPrimary);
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
                deleteRangesAndEnterInsert(user, buf, win, ws, cursors, mnemonic, multiCursor, linewise, true);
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
                cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());
                if (from < to) deleteRange(buf, cursors[i].m_offset, from, to, false);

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
                static_cast<uint32_t>(anyMutated && ws && ws->commitBufferChange(buf, beforeText, mnemonic).has_value())
            };

            win.exitVisualMode();
            user.m_mode = Mode::Normal;
            finalizeCursorCommit(buf, win, cursors, committedCount, multiCursor);
            recordIfRepeatable(user, cmd);
            return true;
        }

        void restoreCodeAnalysisSelection(MenuSession& session, const CodeAnalysisViewState& state)
    	{
    	    const auto* src{ std::get_if<CodeAnalysisSource>(&session.m_source) };
    	    if (!src) return;
	
    	    session.m_model.m_scrollOffset = state.m_scrollOffset;
	
    	    if (!state.m_selectedNodeKey.empty())
    	    {
    	        for (size_t i{ 0ULL }; i < src->m_visibleRows.size(); ++i)
    	        {
    	            if (src->m_visibleRows[i].m_nodeKey == state.m_selectedNodeKey)
    	            {
    	                session.m_model.m_selectedIndex = i;
    	                session.m_model.clampSelection();
    	                return;
    	            }
    	        }
    	    }
	
    	    session.m_model.m_selectedIndex = state.m_selectedIndex;
    	    session.m_model.clampSelection();
    	}

        void handlePostInsertCharCompletion(const Buffer& buf, const Window& win, Workspace& ws, const char32_t targetChar)
        {
            if (isCompletionDismissChar(targetChar))
            {
                ws.dismissCompletionPopup();
                return;
            }

            const size_t pos{ std::min(win.m_cursorIndex, buf.m_data.logicalSize()) };
            const size_t tailLen{ std::min<size_t>(pos, 2ULL) };
            char tail[2]{};
            for (size_t k{ 0ULL }; k < tailLen; ++k) tail[k] = buf.m_data[pos - tailLen + k];

            if (shouldAutoTriggerCompletion(targetChar, std::string_view{ tail, tailLen }, tailLen))
            {
                ws.triggerCompletionPopup(false);
                return;
            }
            if (ws.isCompletionPopupActive()) ws.dismissCompletionPopup();
        }

        struct MenuTagCtx
        {
            Compositor& m_comp;
            Workspace& m_ws;
            User& m_user;
            Buffer& m_buf;
            Window& m_win;
            const MultiCommand& m_cmd;
            Buffer& m_scratch;
            std::string m_rootDir;
        };

        struct WindowModeCtx
        {
            Compositor& m_comp;
            Workspace& m_ws;
            User& m_user;
            Buffer& m_buf;
            Window& m_win;
            const MultiCommand& m_cmd;
            bool& m_running;
        };

        struct MutationCtx
        {
            User& m_user;
            Buffer& m_buf;
            Window& m_win;
            const MultiCommand& m_cmd;
            Workspace* m_ws;
            bool m_multiCursor;
            std::vector<ActiveCursorState>& m_cursors;
            const std::vector<char>& m_mnemonic;
        };

        void handleFocusDirection(WindowModeCtx& ctx, const Direction dir)
        {
            exitSelectionModes(ctx.m_user, ctx.m_win);
            if (Window* next{ ctx.m_ws.findWindowInDirection(&ctx.m_win, ctx.m_win.m_x, ctx.m_win.m_y, dir) })
            {
                ctx.m_ws.setActiveWindow(*next);
                Buffer& nextBuf{ next->getDocument() };
                next->m_cursorIndex = std::min(next->m_cursorIndex, nextBuf.m_data.logicalSize());
                nextBuf.m_data.moveCursor(next->m_cursorIndex);
            }
            recordIfRepeatable(ctx.m_user, ctx.m_cmd);
        }

        void handleInsertModeEntry(WindowModeCtx& ctx, const char tag)
        {
            if (ctx.m_user.m_mode == Mode::MultiCursor) return;
            exitVisualModeIfActive(ctx.m_user, ctx.m_win);
            
            if (ctx.m_buf.isTerminalBuffer())
            {
                ctx.m_win.clearSecondaryCursors();
                ctx.m_win.m_cursorIndex = std::min(ctx.m_buf.m_savedCursorOffset, ctx.m_buf.m_data.logicalSize());
                ctx.m_buf.m_data.moveCursor(ctx.m_win.m_cursorIndex);
                ctx.m_win.snapScrollOffset(ctx.m_win.m_cursorIndex);
                ctx.m_user.m_mode = Mode::Insert;
                return;
            }

            const bool multiCursor{ ctx.m_win.hasMultipleCursors() };
            auto cursors{ collectActiveCursors(ctx.m_win) };
            if (tag != 'i')
            {
                for (ActiveCursorState& c : cursors)
                {
                    if (tag == 'a') moveRight(ctx.m_buf, c.m_offset, 1U);
                    if (tag == 'I') moveToLineStart(ctx.m_buf, c.m_offset);
                }
                deduplicateActiveCursors(ctx.m_win, cursors);
            }

            storeActiveCursors(ctx.m_win, cursors);
            if (tag != 'i') finalizeCursorAndScroll(ctx.m_buf, ctx.m_win);

            if (multiCursor) ctx.m_ws.beginMultiCursorEditCapture(ctx.m_buf, ctx.m_buf.m_data.toString(), makeEditSpans(cursors, false), { tag });
            if (!multiCursor) ctx.m_ws.beginEditCapture(ctx.m_buf, static_cast<uint32_t>(ctx.m_win.m_cursorIndex), { tag });

            ctx.m_user.m_mode = Mode::Insert;
            recordIfRepeatable(ctx.m_user, ctx.m_cmd);
        }

        void handleInsertModeNewLine(WindowModeCtx& ctx)
        {
            if (ctx.m_user.m_mode == Mode::MultiCursor) return;
            exitVisualModeIfActive(ctx.m_user, ctx.m_win);
            
            if (ctx.m_buf.isTerminalBuffer())
            {
                handleInsertModeEntry(ctx, 'i');
                return;
            }

            const bool multiCursor{ ctx.m_win.hasMultipleCursors() };
            auto cursors{ collectActiveCursors(ctx.m_win) };
            std::string beforeText{ ctx.m_buf.m_data.toString() };

            for (ActiveCursorState& c : cursors) c.m_offset = findLineEnd(beforeText, beforeText.size(), c.m_offset);
            deduplicateActiveCursors(ctx.m_win, cursors);

            std::vector<std::string> payloads{};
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
                ctx.m_buf.m_data.moveCursor(cursors[i].m_offset);
                ctx.m_buf.m_data.insert(payloads[i]);
            }
            ctx.m_buf.markModified();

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

            if (!multiCursor) spans.clear();
            ctx.m_ws.beginMultiCursorEditCapture(ctx.m_buf, std::move(beforeText), std::move(spans), { 'A' });
            storeActiveCursors(ctx.m_win, cursors);
            ctx.m_buf.m_data.moveCursor(ctx.m_win.m_cursorIndex);
            finalizeCursorAndScroll(ctx.m_buf, ctx.m_win);
            ctx.m_user.m_mode = Mode::Insert;
            recordIfRepeatable(ctx.m_user, ctx.m_cmd);
        }

        void handleEscapeAction(WindowModeCtx& ctx)
        {
            if (ctx.m_user.m_mode == Mode::MultiCursor)
            {
                ctx.m_win.m_isMultiCursorMode = false;
                ctx.m_win.snapToFirstCursor();
                ctx.m_user.m_mode = Mode::Normal;
                ctx.m_win.m_preferredColumn = getCursorVisualColumn(ctx.m_buf, ctx.m_win.m_cursorIndex);
                ctx.m_buf.m_data.moveCursor(ctx.m_win.m_cursorIndex);
                recordIfRepeatable(ctx.m_user, ctx.m_cmd);
                return;
            }

            if (ctx.m_user.m_mode == Mode::Visual)
            {
                ctx.m_win.exitVisualMode();
                ctx.m_user.m_mode = Mode::Normal;
                finalizeCursorAndScroll(ctx.m_buf, ctx.m_win);
                recordIfRepeatable(ctx.m_user, ctx.m_cmd);
                return;
            }

            if (ctx.m_user.m_mode == Mode::Insert)
            {
                if (ctx.m_ws.isCompletionPopupActive())
                {
                    ctx.m_ws.dismissCompletionPopup();
                    return;
                }

                const bool singleCursor{ !ctx.m_win.hasMultipleCursors() };
                
                if (ctx.m_buf.isTerminalBuffer())
                {
                    ctx.m_user.m_mode = Mode::Normal;
                    finalizeCursorAndScroll(ctx.m_buf, ctx.m_win);
                    return;
                }
                
                if (const TSLanguage* tsLang{ Workspace::resolveTreeSitterLanguage(ctx.m_buf.m_language) })
                {
                    std::vector<size_t> cursors{};
                    cursors.reserve(1ULL + ctx.m_win.m_secondaryCursors.size());
                    cursors.push_back(ctx.m_win.m_cursorIndex);
                    for (const SecondaryCursor& sc : ctx.m_win.m_secondaryCursors)
                    {
                        cursors.push_back(sc.m_offset);
                    }

                    const FormatResult fmt{ formatBuffer(ctx.m_buf, tsLang, cursors) };
                    if (fmt.m_changed)
                    {
                        ctx.m_buf.replaceText(fmt.m_formattedText);
                        ctx.m_buf.syncTaggedLinesWithText();
                        if (!fmt.m_mappedCursors.empty())
                        {
                            ctx.m_win.m_cursorIndex = fmt.m_mappedCursors[0];
                            for (size_t i{ 0ULL }; i < ctx.m_win.m_secondaryCursors.size() && (i + 1ULL) < fmt.m_mappedCursors.size(); ++i)
                            {
                                ctx.m_win.m_secondaryCursors[i].m_offset = fmt.m_mappedCursors[i + 1ULL];
                            }
                        }
                    }
                }
                
                ctx.m_ws.commitEditCapture(ctx.m_buf);
                ctx.m_ws.autoSaveBuffer(ctx.m_buf);
                reloadAiConfigIfNeeded(ctx.m_comp, ctx.m_ws, ctx.m_buf);
                
                if (singleCursor) recordSingleUndoIfTracked(ctx.m_win);

                stepCursorBackOnLine(ctx.m_buf, ctx.m_win.m_cursorIndex);
                for (SecondaryCursor& sc : ctx.m_win.m_secondaryCursors) stepCursorBackOnLine(ctx.m_buf, sc.m_offset);
                ctx.m_buf.m_data.moveCursor(ctx.m_win.m_cursorIndex);
            }
            if (ctx.m_user.m_mode == Mode::Normal) ctx.m_win.clearSecondaryCursors();

            if (ctx.m_buf.m_isDirty) ctx.m_ws.highlightBuffer(ctx.m_buf);
            finalizeCursorAndScroll(ctx.m_buf, ctx.m_win);
            ctx.m_user.m_mode = Mode::Normal;
            recordIfRepeatable(ctx.m_user, ctx.m_cmd);
        }
        
        [[nodiscard]] bool handleTerminalInsertCommand(
            User& user,
            Buffer& buf,
            Window& win,
            const MultiCommand& cmd,
            Workspace* ws)
        {
            if (!ws || user.m_mode != Mode::Insert || !buf.isTerminalBuffer()) return false;

            switch (cmd.m_action)
            {
                case Action::InsertChar:
                    (void)ws->sendTerminalChar(buf, cmd.m_targetChar);
                    return true;
                case Action::InsertNewline:
                case Action::Enter:
                    (void)ws->sendTerminalNewline(buf);
                    return true;
                case Action::InsertBackspace:
                    (void)ws->sendTerminalBackspace(buf);
                    return true;
                case Action::InsertDelete:
                    (void)ws->sendTerminalDelete(buf);
                    return true;
                case Action::MoveLeft:
                    (void)ws->sendTerminalMoveLeft(buf);
                    return true;
                case Action::MoveRight:
                    (void)ws->sendTerminalMoveRight(buf);
                    return true;
                case Action::LineStart:
                    (void)ws->sendTerminalLineStart(buf);
                    return true;
                case Action::LineEnd:
                    (void)ws->sendTerminalLineEnd(buf);
                    return true;
                case Action::YankLine: // Ctrl+C in Insert mode interrupts running foreground command
                    (void)ws->sendTerminalInterrupt(buf);
                    return true;
                default:
                    return true;
            }
        }

        [[nodiscard]] bool handleCompletionPopupKey(
            User& user,
            Buffer& buf,
            Window& win,
            const MultiCommand& cmd,
            Workspace* ws)
        {
            if (!ws || user.m_mode != Mode::Insert || !ws->isCompletionPopupActive()) return false;
            if (cmd.m_action == Action::MoveDown) { ws->moveCompletionPopupSelection(1); return true; }
            if (cmd.m_action == Action::MoveUp)   { ws->moveCompletionPopupSelection(-1); return true; }
            if (cmd.m_action != Action::InsertNewline && !(cmd.m_action == Action::InsertChar && cmd.m_targetChar == U'\t'))
            {
                return false;
            }

            if (!ws->m_pendingEdit.m_active || ws->m_pendingEdit.m_buffer != &buf)
            {
                ws->beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'i' });
            }
            if (!ws->acceptCompletionPopup()) return false;
            finalizeCursorAndScroll(buf, win);
            return true;
        }
        
        void prepareWorkspaceTransition(Compositor& comp, Workspace& ws, User& user, Buffer& buf, Window& win)
        {
            ws.dismissCompletionPopup();
            exitSelectionModes(user, win);
            ws.commitEditCapture(buf);
            ws.autoSaveAllBuffers();
            (void)Session::saveWorkspace(ws);
            comp.closeGraphMenu();
            comp.getActiveMenu().close();
        }

        void finalizeActiveWorkspaceLayout(Compositor& comp)
        {
            Workspace& nextWs{ comp.getActiveWorkspace() };
            ensureDefaultHelpPopulated(nextWs);
            nextWs.calculateLayout(0U, comp.contentTopRow(), comp.m_columns, comp.contentHeight());
        }
    } // namespace

    void executeOperatorSpanCommand(User& user, Buffer& buf, Window& win, const MultiCommand& cmd, Workspace* ws)
    {
    	if (handleTerminalInsertCommand(user, buf, win, cmd, ws)) return;
        if (user.m_mode == Mode::MultiCursor) return;
        if (buf.isTerminalBuffer() && cmd.m_operator != Operator::Yank) return;

        const bool multiCursor{ win.hasMultipleCursors() };
        const bool entersInsert{ cmd.m_operator == Operator::ChangeForward || cmd.m_operator == Operator::ChangeBackward };
        const std::vector<char> mnemonic{ encodeCommandMnemonic(cmd) };

        std::vector<ActiveCursorState> cursors{ collectActiveCursors(win) };
        bool anyNonEmpty{ false };
        for (ActiveCursorState& c : cursors)
        {
            const InnerContextRange r{
                computeOperatorTargetSpan(buf, multiCursor ? nullptr : &win, c.m_offset, c.m_preferredColumn, cmd, entersInsert, ws)
            };
            c.m_origBegin = r.m_begin;
            c.m_origEnd = r.m_end;
            if (r.m_begin < r.m_end)
            {
                anyNonEmpty = true;
                storeCursorYank(user, win, c, extractByteRange(buf, r.m_begin, r.m_end), r.m_linewise, multiCursor);
                continue;
            }
            if (multiCursor) storeCursorYank(user, win, c, {}, r.m_linewise, true);
        }

        if (cmd.m_operator == Operator::Yank || (!multiCursor && !anyNonEmpty))
        {
            storeActiveCursors(win, cursors);
            finalizeCursorAndScroll(buf, win);
            recordIfRepeatable(user, cmd);
            return;
        }

        if (entersInsert)
        {
            deleteRangesAndEnterInsert(user, buf, win, ws, cursors, mnemonic, multiCursor, false, false);
            recordIfRepeatable(user, cmd);
            return;
        }

        size_t minDeletedStart{ buf.m_data.logicalSize() };
        runCursorCommit(buf, win, ws, mnemonic, cursors, multiCursor, [&](const size_t i) {
            const size_t from{ cursors[i].m_origBegin };
            const size_t to{ std::min(cursors[i].m_origEnd, minDeletedStart) };
            if (from >= to)
            {
                cursors[i].m_offset = std::min(from, buf.m_data.logicalSize());
                return false;
            }
            deleteRange(buf, cursors[i].m_offset, from, to, false);
            minDeletedStart = from;
            return true;
        });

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
        using MacroHandler = std::function<void(Compositor&, const MultiCommand&, bool&, Buffer&)>;
        static const std::unordered_map<Action, MacroHandler> kHandlers{
            { Action::StartNumberedMacroRecord, [](Compositor& comp, const MultiCommand& c, bool&, Buffer&) {
                User& user{ comp.getUser() };
                user.m_macros.toggleRecording(c.m_count);
                if (!user.m_macros.m_isRecording && !user.m_macros.getSlot(user.m_macros.m_activeSlot).empty())
                {
                    user.m_macros.m_lastAction = MultiCommand{ Action::ExecuteMacro, Operator::None, 1U, 0 };
                }
            }},
            { Action::SelectMacro, [](Compositor& comp, const MultiCommand&, bool&, Buffer& scratch) {
                openStandardMenu(comp, comp.getUser(), SelectMacroSource{}, InputMode::Normal, true, scratch);
            }},
            { Action::ExecuteMacro, [](Compositor& comp, const MultiCommand& c, bool& run, Buffer& scratch) {
                User& user{ comp.getUser() };
                const uint32_t slot{ user.m_macros.m_activeSlot % static_cast<uint32_t>(MacroBank::kSlotCount) };
                user.m_macros.m_activeSlot = slot;
                replayMacroSteps(comp, user.m_macros.getSlot(slot), effectiveCount(c.m_count), run, scratch);
                user.m_macros.m_lastAction = MultiCommand{ Action::ExecuteMacro, Operator::None, 1U, 0 };
            }},
            { Action::RepeatLastAction, [](Compositor& comp, const MultiCommand& c, bool& run, Buffer& scratch) {
                User& user{ comp.getUser() };
                const MultiCommand last{ user.m_macros.m_lastAction };
                if (last.m_action == Action::None || isMacroControlAction(last.m_action)) return;

                const uint32_t repeatCount{ effectiveCount(c.m_count) };
                if (last.m_action == Action::ExecuteMacro)
                {
                    const uint32_t slot{ user.m_macros.m_activeSlot % static_cast<uint32_t>(MacroBank::kSlotCount) };
                    replayMacroSteps(comp, user.m_macros.getSlot(slot), repeatCount, run, scratch);
                }
                if (last.m_action != Action::ExecuteMacro)
                {
                    replayMacroSteps(comp, { last }, repeatCount, run, scratch);
                }
                user.m_macros.m_lastAction = last;
            }}
        };

        const auto it{ kHandlers.find(cmd.m_action) };
        if (it == kHandlers.end()) return false;
        it->second(compositor, cmd, running, scratchPreview);
        return true;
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
        using Handler = std::function<void(MenuTagCtx&)>;
        static const std::unordered_map<Action, Handler> kHandlers{
        	{ Action::TerminalCreate, [](MenuTagCtx& c) {
                c.m_ws.dismissCompletionPopup();
                exitSelectionModes(c.m_user, c.m_win);
                c.m_ws.commitEditCapture(c.m_buf);
                saveBufferViewport(c.m_buf, c.m_win);

                Buffer& termBuf{ c.m_ws.createTerminalBuffer() };
                c.m_win.m_cursorIndex = std::min(termBuf.m_savedCursorOffset, termBuf.m_data.logicalSize());
                termBuf.m_data.moveCursor(c.m_win.m_cursorIndex);
                c.m_win.snapScrollOffset(c.m_win.m_cursorIndex);
                c.m_user.m_mode = Mode::Insert;
            }},
            { Action::TerminalRename, [](MenuTagCtx& c) {
                if (!c.m_buf.isTerminalBuffer()) return;
                openStandardMenu(
                    c.m_comp, c.m_user,
                    RenameTerminalSource{ c.m_buf.terminalName() },
                    InputMode::Insert, false, c.m_scratch);
                MenuSession& s{ c.m_comp.getActiveMenu() };
                s.setQuery(c.m_buf.terminalName());
            }},
        	{ Action::WorkspaceCreate, [](MenuTagCtx& c) {
                c.m_ws.commitEditCapture(c.m_buf);
                c.m_ws.autoSaveAllBuffers();
                (void)Session::saveWorkspace(c.m_ws);

                std::vector<std::string> takenDirs{};
                takenDirs.reserve(c.m_comp.m_workspaces.size());
                for (const auto& wsPtr : c.m_comp.m_workspaces)
                {
                    if (wsPtr) takenDirs.push_back(wsPtr->activeDirectory());
                }

                openStandardMenu(
                    c.m_comp, c.m_user,
                    WorkspaceDirectorySource{ c.m_rootDir, std::move(takenDirs) },
                    InputMode::Normal, false, c.m_scratch);
            }},
            { Action::WorkspaceRename, [](MenuTagCtx& c) {
                openStandardMenu(
                    c.m_comp, c.m_user,
                    RenameWorkspaceSource{ c.m_ws.displayName() },
                    InputMode::Insert, false, c.m_scratch);
                MenuSession& s{ c.m_comp.getActiveMenu() };
                s.setQuery(c.m_ws.name());
            }},
            { Action::NewFile, [](MenuTagCtx& c) {
                openStandardMenu(c.m_comp, c.m_user, NewFileSource{ c.m_rootDir }, InputMode::Insert, false, c.m_scratch);
            }},
            { Action::HistoryMenu, [](MenuTagCtx& c) {
                c.m_ws.dismissCompletionPopup();
                exitSelectionModes(c.m_user, c.m_win);
                c.m_comp.getActiveMenu().close();
                openHistoryMenu(c.m_comp);
                c.m_user.m_mode = Mode::Menu;
            }},
            { Action::CodeAnalysis, [](MenuTagCtx& c) {
                if (!c.m_comp.getRepoAnalysis().m_valid || c.m_comp.getRepoAnalysis().m_dirty)
                {
                    c.m_comp.refreshRepoAnalysis();
                }
                openStandardMenu(
                    c.m_comp, c.m_user,
                    CodeAnalysisSource{ &c.m_comp.getRepoAnalysis(), c.m_rootDir, c.m_comp.m_analysisMenuState.m_expandedKeys },
                    InputMode::Normal, false, c.m_scratch);

                MenuSession& session{ c.m_comp.getActiveMenu() };
                if (!c.m_comp.m_analysisMenuState.m_query.empty()) session.setQuery(c.m_comp.m_analysisMenuState.m_query);
                restoreCodeAnalysisSelection(session, c.m_comp.m_analysisMenuState);
                session.m_model.m_showPreview = true;
                refreshPreviewForMenu(c.m_comp, c.m_scratch);
            }},
            { Action::Undo, [](MenuTagCtx& c) { applyUndoOrRedo(c.m_ws, c.m_buf, c.m_win, c.m_user.m_mode, c.m_cmd.m_count, false); }},
            { Action::Redo, [](MenuTagCtx& c) { applyUndoOrRedo(c.m_ws, c.m_buf, c.m_win, c.m_user.m_mode, c.m_cmd.m_count, true); }},
            { Action::FindFile, [](MenuTagCtx& c) {
                openStandardMenu(c.m_comp, c.m_user, FindFileSource{ getSearchableFiles(c.m_rootDir) }, InputMode::Insert, true, c.m_scratch);
            }},
            { Action::FindBuffer, [](MenuTagCtx& c) {
                openStandardMenu(c.m_comp, c.m_user, FindBufferSource{ c.m_ws.m_openBuffers }, InputMode::Insert, true, c.m_scratch);
            }},
            { Action::SearchBuffer, [](MenuTagCtx& c) {
                openStandardMenu(c.m_comp, c.m_user, SearchBufferSource{ &c.m_buf }, InputMode::Insert, true, c.m_scratch);
            }},
            { Action::FindContentFiles, [](MenuTagCtx& c) {
                openStandardMenu(c.m_comp, c.m_user, FindContentFilesSource{ c.m_rootDir, c.m_rootDir + "/.spectre/.spectreignore" }, InputMode::Insert, false, c.m_scratch);
            }},
            { Action::FindContentBuffers, [](MenuTagCtx& c) {
                openStandardMenu(c.m_comp, c.m_user, FindContentBuffersSource{ c.m_ws.m_openBuffers }, InputMode::Insert, false, c.m_scratch);
            }},
            { Action::ReplaceInBuffer, [](MenuTagCtx& c) {
                launchReplaceMenu(c.m_comp, c.m_ws, c.m_user, c.m_win, ReplaceInBufferSource{ &c.m_buf }, c.m_scratch);
            }},
            { Action::ReplaceInBuffers, [](MenuTagCtx& c) {
                launchReplaceMenu(c.m_comp, c.m_ws, c.m_user, c.m_win, ReplaceInBuffersSource{ c.m_ws.m_openBuffers }, c.m_scratch);
            }},
            { Action::ReplaceInFiles, [](MenuTagCtx& c) {
                launchReplaceMenu(c.m_comp, c.m_ws, c.m_user, c.m_win, ReplaceInFilesSource{ c.m_rootDir, c.m_rootDir + "/.rogueignore" }, c.m_scratch);
            }},
            { Action::SelectTag, [](MenuTagCtx& c) {
                c.m_user.syncTagsWithBuffers(c.m_ws.m_openBuffers, &c.m_ws.getDefaultBuffer());
                std::vector<TagRef> refs{};
                refs.reserve(c.m_user.m_tags.size());
                for (const Tag& t : c.m_user.m_tags) refs.push_back(TagRef{ t.m_buffer, t.m_filePath, t.m_byteOffset, t.m_line });
                openStandardMenu(c.m_comp, c.m_user, SelectTagSource{ std::move(refs) }, InputMode::Insert, true, c.m_scratch);
            }},
            { Action::ToggleTag, [](MenuTagCtx& c) { applyTagCommand(c.m_user, c.m_buf, c.m_win, false); recordIfRepeatable(c.m_user, c.m_cmd); }},
            { Action::UntagLine, [](MenuTagCtx& c) { applyTagCommand(c.m_user, c.m_buf, c.m_win, true); recordIfRepeatable(c.m_user, c.m_cmd); }},
            { Action::JumpToTag, [](MenuTagCtx& c) {
                if (const Tag* tag{ c.m_user.getTagSlot(c.m_cmd.m_count) })
                {
                    Buffer* targetBuf{ tag->m_buffer };
                    if (!targetBuf && tag->m_filePath == c.m_ws.getDefaultBuffer().m_filePath) targetBuf = &c.m_ws.getDefaultBuffer();
                    if (targetBuf == &c.m_ws.getDefaultBuffer()) ensureDefaultHelpPopulated(c.m_ws);
                    if (targetBuf)
                    {
                        exitSelectionModes(c.m_user, c.m_win);
                        c.m_ws.commitEditCapture(c.m_buf);
                        saveBufferViewport(c.m_buf, c.m_win);

                        c.m_win.setDocument(*targetBuf);
                        c.m_win.m_cursorIndex = std::min(tag->m_byteOffset, targetBuf->m_data.logicalSize());
                        targetBuf->m_data.moveCursor(c.m_win.m_cursorIndex);
                        finalizeCursorAndScroll(*targetBuf, c.m_win);
                    }
                }
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::ShowSymbolInfo, [](MenuTagCtx& c) {
                const std::string ident{ extractIdentifierFromBuffer(c.m_buf, c.m_win.m_cursorIndex) };
                std::vector<SymbolLookupMatch> matches{};
                if (!ident.empty()) matches = lookupSymbolDefinitions(c.m_ws.symbolIndex(), ident, c.m_ws.m_openBuffers, c.m_rootDir);
                openStandardMenu(
                    c.m_comp, c.m_user,
                    SymbolLookupSource{ ident, c.m_rootDir, &c.m_ws.symbolIndex(), c.m_ws.m_openBuffers, std::move(matches) },
                    InputMode::Insert, true, c.m_scratch);
            }}
        };

        const auto it{ kHandlers.find(cmd.m_action) };
        if (it == kHandlers.end()) return false;

        MenuTagCtx ctx{
            compositor, ws, user, buf, win, cmd, scratchPreview,
            ws.activeDirectory().empty() ? std::string{ "." } : ws.activeDirectory()
        };
        it->second(ctx);
        return true;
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
        using Handler = std::function<void(WindowModeCtx&)>;
        auto splitHandler = [](const SplitDirection dir) -> Handler {
            return [dir](WindowModeCtx& c) {
                exitSelectionModes(c.m_user, c.m_win);
                c.m_ws.splitActiveWindow(dir, c.m_buf);
                c.m_ws.calculateLayout(0U, c.m_comp.contentTopRow(), c.m_comp.m_columns, c.m_comp.contentHeight());
                recordIfRepeatable(c.m_user, c.m_cmd);
            };
        };
        auto visualHandler = [](const bool wantLine) -> Handler {
            return [wantLine](WindowModeCtx& c) {
                if (c.m_user.m_mode == Mode::MultiCursor) return;
                if (c.m_user.m_mode == Mode::Visual)
                {
                    if (c.m_win.m_isVisualLineMode == wantLine)
                    {
                        c.m_win.exitVisualMode();
                        c.m_user.m_mode = Mode::Normal;
                    }
                    if (c.m_user.m_mode == Mode::Visual) c.m_win.m_isVisualLineMode = wantLine;
                    recordIfRepeatable(c.m_user, c.m_cmd);
                    return;
                }
                c.m_win.enterVisualMode(wantLine);
                c.m_user.m_mode = Mode::Visual;
                recordIfRepeatable(c.m_user, c.m_cmd);
            };
        };
        auto addCursorHandler = [](WindowModeCtx& c) {
            applyAddCursorStep(c.m_buf, c.m_win, c.m_cmd.m_action, c.m_cmd.m_count, c.m_user.m_mode);
            recordIfRepeatable(c.m_user, c.m_cmd);
        };

        static const std::unordered_map<Action, Handler> kHandlers{
        	{ Action::WorkspaceDelete, [](WindowModeCtx& c) {
                if (c.m_comp.workspaceCount() <= 1ULL) return;
                prepareWorkspaceTransition(c.m_comp, c.m_ws, c.m_user, c.m_buf, c.m_win);
                if (c.m_comp.closeActiveWorkspace())
                {
                    finalizeActiveWorkspaceLayout(c.m_comp);
                }
            }},
            { Action::WorkspaceSwitchNumber, [](WindowModeCtx& c) {
                const size_t targetNum{ static_cast<size_t>(c.m_cmd.m_count) };
                if (targetNum == 0ULL || targetNum > c.m_comp.workspaceCount()) return;
                if ((targetNum - 1ULL) == c.m_comp.m_activeWorkspaceIndex) return;
                prepareWorkspaceTransition(c.m_comp, c.m_ws, c.m_user, c.m_buf, c.m_win);
                if (c.m_comp.switchToWorkspaceNumber(targetNum))
                {
                    finalizeActiveWorkspaceLayout(c.m_comp);
                }
            }},
            { Action::WorkspaceTogglePrevious, [](WindowModeCtx& c) {
                if (c.m_comp.workspaceCount() <= 1ULL) return;
                prepareWorkspaceTransition(c.m_comp, c.m_ws, c.m_user, c.m_buf, c.m_win);
                if (c.m_comp.togglePreviousWorkspace())
                {
                    finalizeActiveWorkspaceLayout(c.m_comp);
                }
            }},
            { Action::WorkspacePrevious, [](WindowModeCtx& c) {
                if (c.m_comp.workspaceCount() <= 1ULL) return;
                prepareWorkspaceTransition(c.m_comp, c.m_ws, c.m_user, c.m_buf, c.m_win);
                if (c.m_comp.cycleWorkspace(-1))
                {
                    finalizeActiveWorkspaceLayout(c.m_comp);
                }
            }},
            { Action::WorkspaceNext, [](WindowModeCtx& c) {
                if (c.m_comp.workspaceCount() <= 1ULL) return;
                prepareWorkspaceTransition(c.m_comp, c.m_ws, c.m_user, c.m_buf, c.m_win);
                if (c.m_comp.cycleWorkspace(1))
                {
                    finalizeActiveWorkspaceLayout(c.m_comp);
                }
            }},
            { Action::FocusWindowLeft,  [](WindowModeCtx& c) { handleFocusDirection(c, Direction::Left); }},
            { Action::FocusWindowRight, [](WindowModeCtx& c) { handleFocusDirection(c, Direction::Right); }},
            { Action::FocusWindowUp,    [](WindowModeCtx& c) { handleFocusDirection(c, Direction::Up); }},
            { Action::FocusWindowDown,  [](WindowModeCtx& c) { handleFocusDirection(c, Direction::Down); }},
            { Action::Quit, [](WindowModeCtx& c) {
                c.m_ws.dismissCompletionPopup();
                exitSelectionModes(c.m_user, c.m_win);
                c.m_ws.commitEditCapture(c.m_buf);
                c.m_user.m_macros.stopRecording();
                c.m_running = false;
            }},
            { Action::WindowSplitVertical,   splitHandler(SplitDirection::Vertical) },
            { Action::WindowSplitHorizontal, splitHandler(SplitDirection::Horizontal) },
            { Action::WindowClose, [](WindowModeCtx& c) {
                exitSelectionModes(c.m_user, c.m_win);
                c.m_ws.closeWindow(&c.m_win);
                c.m_ws.calculateLayout(0U, c.m_comp.contentTopRow(), c.m_comp.m_columns, c.m_comp.contentHeight());
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::BufferClose, [](WindowModeCtx& c) {
                exitSelectionModes(c.m_user, c.m_win);
                c.m_ws.commitEditCapture(c.m_buf);
                if (c.m_comp.m_graphMenuOpen && c.m_comp.m_graphMenu.m_fileKey == c.m_ws.historyKeyFor(c.m_buf))
                {
                    c.m_comp.closeGraphMenu();
                }
                c.m_ws.closeBuffer(&c.m_buf);
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::MultiCursorMode, [](WindowModeCtx& c) {
                if (c.m_user.m_mode != Mode::MultiCursor)
                {
                    exitVisualModeIfActive(c.m_user, c.m_win);
                    if (c.m_win.hasMultipleCursors())
                    {
                        const bool hadYank{ c.m_win.m_hasPrimaryYank };
                        std::string yankTxt{ c.m_win.m_primaryYankText };
                        const bool yankLw{ c.m_win.m_primaryYankLinewise };

                        c.m_win.addSecondaryCursor(c.m_win.m_cursorIndex, c.m_win.m_preferredColumn);
                        for (SecondaryCursor& sc : c.m_win.m_secondaryCursors)
                        {
                            if (sc.m_offset != c.m_win.m_cursorIndex) continue;
                            sc.m_hasYank = hadYank;
                            sc.m_yankText = std::move(yankTxt);
                            sc.m_yankLinewise = yankLw;
                            break;
                        }
                    }
                    c.m_win.m_isMultiCursorMode = true;
                    c.m_user.m_mode = Mode::MultiCursor;
                }
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::ToggleCursor, [](WindowModeCtx& c) {
                if (c.m_user.m_mode == Mode::MultiCursor)
                {
                    c.m_win.toggleSecondaryCursor(c.m_win.m_cursorIndex, c.m_win.m_preferredColumn);
                    finalizeCursorAndScroll(c.m_buf, c.m_win, false);
                    recordIfRepeatable(c.m_user, c.m_cmd);
                    return;
                }
                if (c.m_win.hasMultipleCursors())
                {
                    SecondaryCursor nextPrimary{ std::move(c.m_win.m_secondaryCursors.front()) };
                    c.m_win.m_secondaryCursors.erase(c.m_win.m_secondaryCursors.begin());
                    assignPrimaryCursor(c.m_win, nextPrimary);
                    c.m_win.invalidateCursorUndoBatches();
                    finalizeCursorAndScroll(c.m_buf, c.m_win, false);
                }
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::AddCursorLeft,       addCursorHandler },
            { Action::AddCursorRight,      addCursorHandler },
            { Action::AddCursorUp,         addCursorHandler },
            { Action::AddCursorDown,       addCursorHandler },
            { Action::InsertMode,          [](WindowModeCtx& c) { handleInsertModeEntry(c, 'i'); }},
            { Action::InsertModeAppend,    [](WindowModeCtx& c) { handleInsertModeEntry(c, 'a'); }},
            { Action::InsertModeLineStart, [](WindowModeCtx& c) { handleInsertModeEntry(c, 'I'); }},
            { Action::InsertModeNewLine,   handleInsertModeNewLine },
            { Action::VisualMode,          visualHandler(false) },
            { Action::VisualLineMode,      visualHandler(true) },
            { Action::VisualSwapAnchor, [](WindowModeCtx& c) {
                if (c.m_user.m_mode != Mode::Visual) return;
                c.m_win.swapVisualAnchors();
                finalizeCursorAndScroll(c.m_buf, c.m_win);
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::SelectInnerContext, [](WindowModeCtx& c) {
                if (c.m_user.m_mode != Mode::Visual) return;
                auto applyRange = [&](size_t& anchor, size_t& cursor) -> bool {
                    const InnerContextRange r{ resolveInnerContextRange(c.m_buf, cursor, c.m_ws) };
                    if (r.m_begin >= r.m_end) return false;
                    anchor = r.m_begin;
                    size_t endInc{ r.m_end };
                    if (r.m_linewise && endInc > r.m_begin && c.m_buf.m_data[endInc - 1ULL] == '\n') --endInc;
                    cursor = (endInc > r.m_begin) ? c.m_buf.m_data.prevCodepointOffset(endInc) : r.m_begin;
                    return r.m_linewise;
                };

                c.m_win.m_isVisualLineMode = applyRange(c.m_win.m_visualAnchor, c.m_win.m_cursorIndex);
                for (SecondaryCursor& sc : c.m_win.m_secondaryCursors)
                {
                    static_cast<void>(applyRange(sc.m_visualAnchor, sc.m_offset));
                }
                finalizeCursorAndScroll(c.m_buf, c.m_win);
                recordIfRepeatable(c.m_user, c.m_cmd);
            }},
            { Action::Escape, handleEscapeAction }
        };

        const auto it{ kHandlers.find(cmd.m_action) };
        if (it == kHandlers.end()) return false;

        WindowModeCtx ctx{ compositor, ws, user, buf, win, cmd, running };
        it->second(ctx);
        return true;
    }

    void executeMutationAndMotionCommand(User& user, Buffer& buf, Window& win, const MultiCommand& cmd, Workspace* ws)
    {
    	if (handleTerminalInsertCommand(user, buf, win, cmd, ws)) return;
        if (handleCompletionPopupKey(user, buf, win, cmd, ws)) return;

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
        
        if (buf.isTerminalBuffer())
        {
            if ((cmd.m_action == Action::PasteAfter || cmd.m_action == Action::PasteBefore) &&
                ws && !user.m_yankRegister.m_text.empty())
            {
                (void)ws->sendTerminalText(buf, user.m_yankRegister.m_text);
                return;
            }
            if (cmd.m_action != Action::YankLine) return;
        }

        const bool multiCursor{ win.hasMultipleCursors() };
        if (multiCursor && ws && ws->isCompletionPopupActive()) ws->dismissCompletionPopup();

        std::vector<ActiveCursorState> cursors{ collectActiveCursors(win) };
        const std::vector<char> mnemonic{ encodeCommandMnemonic(cmd) };

        using MutationHandler = std::function<bool(MutationCtx&)>;
        auto deleteAtHandler = [](MutationCtx& c) {
            runCursorCommit(c.m_buf, c.m_win, c.m_ws, c.m_mnemonic, c.m_cursors, c.m_multiCursor, [&](const size_t i) {
                deleteAtCursor(c.m_buf, c.m_cursors[i].m_offset, c.m_user.m_mode, c.m_cmd.m_count, false);
                return true;
            });
            return true;
        };
        auto pasteHandler = [](const bool after) -> MutationHandler {
            return [after](MutationCtx& c) {
                runCursorCommit(c.m_buf, c.m_win, c.m_ws, c.m_mnemonic, c.m_cursors, c.m_multiCursor, [&](const size_t i) {
                    const bool useCursorYank{ c.m_multiCursor && c.m_cursors[i].m_hasYank };
                    const std::string& text{ useCursorYank ? c.m_cursors[i].m_yankText : c.m_user.m_yankRegister.m_text };
                    const bool linewise{ useCursorYank ? c.m_cursors[i].m_yankLinewise : c.m_user.m_yankRegister.m_linewise };
                    if (text.empty()) return false;
                    if (after) pasteAfter(c.m_buf, c.m_cursors[i].m_offset, text, linewise, c.m_cmd.m_count, false);
                    if (!after) pasteBefore(c.m_buf, c.m_cursors[i].m_offset, text, linewise, c.m_cmd.m_count, false);
                    return true;
                });
                return true;
            };
        };

        static const std::unordered_map<Action, MutationHandler> kHandlers{
            { Action::InsertChar, [](MutationCtx& c) {
                if (!c.m_multiCursor && !c.m_user.m_input.isInBracketedPaste() && c.m_ws &&
                    c.m_user.m_mode == Mode::Insert && c.m_cmd.m_targetChar == U'\t' &&
                    c.m_ws->triggerCompletionPopup(false))
                {
                    return false;
                }

                const char32_t ch{ c.m_cmd.m_targetChar };
                const char recBuf[1]{ static_cast<char>(ch) };
                const std::string_view rec{ (ch >= 32U && ch < 127U) ? std::string_view{ recBuf, 1ULL } : std::string_view{} };
                runInsertMutation(c.m_buf, c.m_win, c.m_ws, c.m_cursors, c.m_multiCursor, rec, false, [&](ActiveCursorState& cur) {
                    insertChar(c.m_buf, cur.m_offset, ch, false);
                });

                if (!c.m_multiCursor && c.m_ws && c.m_user.m_mode == Mode::Insert)
                {
                    handlePostInsertCharCompletion(c.m_buf, c.m_win, *c.m_ws, ch);
                }
                return true;
            }},
            { Action::InsertNewline, [](MutationCtx& c) {
                if (c.m_ws && c.m_ws->isCompletionPopupActive()) c.m_ws->dismissCompletionPopup();
                const bool skipIndent{ c.m_user.m_input.isInBracketedPaste() };
                const std::string singlePayload{
                    c.m_multiCursor ? std::string{ "\n" } : buildIndentedNewline(c.m_buf, c.m_win.m_cursorIndex, c.m_win.m_cursorIndex, skipIndent)
                };
                runInsertMutation(c.m_buf, c.m_win, c.m_ws, c.m_cursors, c.m_multiCursor, singlePayload, false, [&](ActiveCursorState& cur) {
                    const std::string toInsert{
                        c.m_multiCursor ? buildIndentedNewline(c.m_buf, cur.m_offset, cur.m_offset, skipIndent) : singlePayload
                    };
                    insertTextAtOffset(c.m_buf, cur.m_offset, toInsert);
                });
                return true;
            }},
            { Action::InsertBackspace, [](MutationCtx& c) {
                runInsertMutation(c.m_buf, c.m_win, c.m_ws, c.m_cursors, c.m_multiCursor, "\b", true, [&](ActiveCursorState& cur) {
                    deleteBehindCursor(c.m_buf, cur.m_offset, 1U, false);
                });
                if (!c.m_multiCursor && c.m_ws && c.m_user.m_mode == Mode::Insert && c.m_ws->isCompletionPopupActive())
                {
                    c.m_ws->triggerCompletionPopup(false);
                }
                return true;
            }},
            { Action::InsertDelete, [deleteAtHandler](MutationCtx& c) {
                if (c.m_user.m_mode != Mode::Insert) return deleteAtHandler(c);
                runInsertMutation(c.m_buf, c.m_win, c.m_ws, c.m_cursors, c.m_multiCursor, {}, true, [&](ActiveCursorState& cur) {
                    deleteAtCursor(c.m_buf, cur.m_offset, c.m_user.m_mode, c.m_cmd.m_count, false);
                });
                if (!c.m_multiCursor && c.m_ws && c.m_ws->isCompletionPopupActive()) c.m_ws->triggerCompletionPopup(false);
                return true;
            }},
            { Action::DeleteAtCursor, deleteAtHandler },
            { Action::DeleteBehindCursor, [](MutationCtx& c) {
                runCursorCommit(c.m_buf, c.m_win, c.m_ws, c.m_mnemonic, c.m_cursors, c.m_multiCursor, [&](const size_t i) {
                    deleteBehindCursor(c.m_buf, c.m_cursors[i].m_offset, c.m_cmd.m_count, false);
                    return true;
                });
                return true;
            }},
            { Action::DeleteLine, [](MutationCtx& c) {
                const size_t totalBytes{ c.m_buf.m_data.logicalSize() };
                if (totalBytes == 0ULL) return true;

                std::vector<size_t> startLines(c.m_cursors.size());
                size_t scanPos{ 0ULL };
                size_t currentLine{ 0ULL };
                for (size_t i{ 0ULL }; i < c.m_cursors.size(); ++i)
                {
                    for (const size_t target{ std::min(c.m_cursors[i].m_offset, totalBytes) }; scanPos < target; ++scanPos)
                    {
                        currentLine += static_cast<size_t>(c.m_buf.m_data[scanPos] == '\n');
                    }
                    startLines[i] = currentLine;
                    storeCursorYank(c.m_user, c.m_win, c.m_cursors[i], extractLineSpanAt(c.m_buf, c.m_cursors[i].m_offset, c.m_cmd.m_count), true, c.m_multiCursor);
                }

                size_t lowestDeletedLine{ SIZE_MAX };
                size_t lastLandingOffset{ 0ULL };
                runCursorCommit(c.m_buf, c.m_win, c.m_ws, c.m_mnemonic, c.m_cursors, c.m_multiCursor, [&](const size_t i) {
                    if (startLines[i] >= lowestDeletedLine)
                    {
                        c.m_cursors[i].m_offset = std::min(lastLandingOffset, c.m_buf.m_data.logicalSize());
                        return false;
                    }
                    const uint32_t maxLines{
                        static_cast<uint32_t>(std::min<size_t>(c.m_cmd.m_count, lowestDeletedLine - startLines[i]))
                    };
                    deleteLines(c.m_buf, c.m_cursors[i].m_offset, maxLines, false);
                    lowestDeletedLine = startLines[i];
                    lastLandingOffset = c.m_cursors[i].m_offset;
                    return true;
                });
                return true;
            }},
            { Action::YankLine, [](MutationCtx& c) {
                if (c.m_buf.m_data.logicalSize() == 0ULL) return false;
                for (ActiveCursorState& cur : c.m_cursors)
                {
                    storeCursorYank(c.m_user, c.m_win, cur, extractLineSpanAt(c.m_buf, cur.m_offset, c.m_cmd.m_count), true, c.m_multiCursor);
                }
                if (c.m_multiCursor) storeActiveCursors(c.m_win, c.m_cursors);
                return c.m_user.m_mode != Mode::Insert;
            }},
            { Action::PasteAfter,  pasteHandler(true) },
            { Action::PasteBefore, pasteHandler(false) }
        };

        const auto it{ kHandlers.find(cmd.m_action) };
        if (it == kHandlers.end()) return;

        MutationCtx ctx{ user, buf, win, cmd, ws, multiCursor, cursors, mnemonic };
        if (it->second(ctx)) recordIfRepeatable(user, cmd);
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
        if (executeAiEditorCommand(compositor, ws, user, buf, win, cmd, scratchPreview)) return;
        if (executeWindowAndModeCommand(compositor, ws, user, buf, win, cmd, running)) return;

        executeMutationAndMotionCommand(user, buf, win, cmd, &ws);
    }
}