#include "command_utilities.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <utf8proc.h>

#include "actor/movement.h"

namespace rogue
{
    namespace
    {
        struct ActionMeta
        {
            Action m_action;
            std::string_view m_name;
            std::string_view m_mnemonic;
        };

        constexpr std::array<ActionMeta, 55> kActionMeta{{
            { Action::MoveLeft,            "MoveLeft",            "h"  },
            { Action::MoveRight,           "MoveRight",           "l"  },
            { Action::MoveUp,              "MoveUp",              "k"  },
            { Action::MoveDown,            "MoveDown",            "j"  },
            { Action::WordStartNext,       "WordStartNext",       "w"  },
            { Action::WordStartPrevious,   "WordStartPrevious",   "W"  },
            { Action::WordEndNext,         "WordEndNext",         "e"  },
            { Action::WordEndPrevious,     "WordEndPrevious",     "E"  },
            { Action::LineStart,           "LineStart",           "0"  },
            { Action::LineEnd,             "LineEnd",             "$"  },
            { Action::TopFile,             "TopFile",             ""   },
            { Action::BottomFile,          "BottomFile",          ""   },
            { Action::BlockEnd,            "BlockEnd",            "%"  },
            { Action::FindCharForward,     "FindCharForward",     "f"  },
            { Action::FindCharBackward,    "FindCharBackward",    "F"  },
            { Action::InsertMode,          "InsertMode",          "i"  },
            { Action::InsertModeAppend,    "InsertModeAppend",    "a"  },
            { Action::InsertModeLineStart, "InsertModeLineStart", "I"  },
            { Action::InsertModeNewLine,   "InsertModeNewLine",   "A"  },
            { Action::VisualMode,          "VisualMode",          ""   },
            { Action::VisualLineMode,      "VisualLineMode",      "V"  },
            { Action::VisualDelete,        "VisualDelete",        "d"  },
            { Action::VisualYank,          "VisualYank",          "y"  },
            { Action::VisualChange,        "VisualChange",        "c"  },
            { Action::VisualSwapAnchor,    "VisualSwapAnchor",    "o"  },
            { Action::MultiCursorMode,     "MultiCursorMode",     "b"  },
            { Action::ToggleCursor,        "ToggleCursor",        "g"  },
            { Action::AddCursorLeft,       "AddCursorLeft",       "H"  },
            { Action::AddCursorDown,       "AddCursorDown",       "J"  },
            { Action::AddCursorUp,         "AddCursorUp",         "K"  },
            { Action::AddCursorRight,      "AddCursorRight",      "L"  },
            { Action::InsertChar,          "InsertChar",          ""   },
            { Action::InsertNewline,       "InsertNewline",       ""   },
            { Action::InsertBackspace,     "InsertBackspace",     ""   },
            { Action::InsertDelete,        "InsertDelete",        "x"  },
            { Action::DeleteAtCursor,      "DeleteAtCursor",      "x"  },
            { Action::DeleteBehindCursor,  "DeleteBehindCursor",  "X"  },
            { Action::DeleteLine,          "DeleteLine",          "dd" },
            { Action::YankLine,            "YankLine",            ""   },
            { Action::PasteAfter,          "PasteAfter",          "p"  },
            { Action::PasteBefore,         "PasteBefore",         "P"  },
            { Action::Undo,                "Undo",                ""   },
            { Action::Redo,                "Redo",                ""   },
            { Action::ToggleTag,           "ToggleTag",           ""   },
            { Action::UntagLine,           "UntagLine",           ""   },
            { Action::JumpToTag,           "JumpToTag",           ""   },
            { Action::Escape,              "Escape",              ""   },
            { Action::Enter,               "Enter",               ""   },
            { Action::WorkspaceCreate,         "WorkspaceCreate",         ""   },
            { Action::WorkspaceDelete,         "WorkspaceDelete",         ""   },
            { Action::WorkspaceRename,         "WorkspaceRename",         ""   },
            { Action::WorkspaceSwitchNumber,   "WorkspaceSwitchNumber",   ""   },
            { Action::WorkspaceTogglePrevious, "WorkspaceTogglePrevious", ""   },
            { Action::WorkspacePrevious,       "WorkspacePrevious",       ""   },
            { Action::WorkspaceNext,           "WorkspaceNext",           ""   }
        }};

        constexpr std::array<char, 5> kOperatorMnemonic{ '\0', 'd', 'c', 'C', 'y' };
        constexpr std::array<std::string_view, 5> kOperatorPrefix{ "", "d + ", "c + ", "C + ", "y + " };

        [[nodiscard]] const ActionMeta* findActionMeta(const Action action) noexcept
        {
            for (const ActionMeta& meta : kActionMeta)
            {
                if (meta.m_action == action) return &meta;
            }
            return nullptr;
        }

        using MotionFn = void(*)(Buffer&, size_t&, uint32_t&, const MultiCommand&) noexcept;

        struct MotionEntry
        {
            Action m_action;
            MotionFn m_fn;
            bool m_updatePreferredCol;
        };

        constexpr std::array<MotionEntry, 15> kMotionTable{{
            { Action::MoveLeft,          [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { moveLeft(b, off, c.m_count); }, true },
            { Action::MoveRight,         [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { moveRight(b, off, c.m_count); }, true },
            { Action::MoveUp,            [](Buffer& b, size_t& off, uint32_t& col, const MultiCommand& c) noexcept { moveUp(b, off, col, c.m_count); }, false },
            { Action::MoveDown,          [](Buffer& b, size_t& off, uint32_t& col, const MultiCommand& c) noexcept { moveDown(b, off, col, c.m_count); }, false },
            { Action::WordStartNext,     [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { moveWordStartNext(b, off, c.m_count); }, true },
            { Action::WordStartPrevious, [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { moveWordStartPrevious(b, off, c.m_count); }, true },
            { Action::WordEndNext,       [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { moveWordEndNext(b, off, c.m_count); }, true },
            { Action::WordEndPrevious,   [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { moveWordEndPrevious(b, off, c.m_count); }, true },
            { Action::LineStart,         [](Buffer& b, size_t& off, uint32_t&, const MultiCommand&) noexcept      { moveToLineStart(b, off); }, true },
            { Action::LineEnd,           [](Buffer& b, size_t& off, uint32_t&, const MultiCommand&) noexcept      { moveToLineEnd(b, off); }, true },
            { Action::TopFile,           [](Buffer& b, size_t& off, uint32_t&, const MultiCommand&) noexcept      { moveToTop(b, off); }, true },
            { Action::BottomFile,        [](Buffer& b, size_t& off, uint32_t&, const MultiCommand&) noexcept      { moveToBottom(b, off); }, true },
            { Action::BlockEnd,          [](Buffer& b, size_t& off, uint32_t&, const MultiCommand&) noexcept      { moveToMatchingNodeBoundary(b, off, nullptr); }, true },
            { Action::FindCharForward,   [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { findCharForward(b, off, c.m_targetChar, c.m_count); }, true },
            { Action::FindCharBackward,  [](Buffer& b, size_t& off, uint32_t&, const MultiCommand& c) noexcept    { findCharBackward(b, off, c.m_targetChar, c.m_count); }, true }
        }};

        [[nodiscard]] bool isMovementAction(const Action action) noexcept
        {
            if (action == Action::Enter) return true;
            for (const MotionEntry& entry : kMotionTable)
            {
                if (entry.m_action == action) return true;
            }
            return false;
        }
    } // namespace

    std::vector<char> encodeCommandMnemonic(const MultiCommand& cmd)
    {
        std::vector<char> out{};
        if (cmd.m_count > 1U)
        {
            const std::string countStr{ std::to_string(cmd.m_count) };
            out.insert(out.end(), countStr.begin(), countStr.end());
        }

        const size_t opIdx{ static_cast<size_t>(cmd.m_operator) };
        if (opIdx < kOperatorMnemonic.size() && kOperatorMnemonic[opIdx] != '\0')
        {
            out.push_back(kOperatorMnemonic[opIdx]);
        }

        if (const ActionMeta* meta{ findActionMeta(cmd.m_action) }; meta && !meta->m_mnemonic.empty())
        {
            out.insert(out.end(), meta->m_mnemonic.begin(), meta->m_mnemonic.end());
        }

        if (cmd.m_targetChar >= 32U && cmd.m_targetChar < 127U)
        {
            out.push_back(static_cast<char>(cmd.m_targetChar));
        }
        return out;
    }

    std::string formatMacroCommand(const MultiCommand& cmd)
    {
        std::string line{};
        if (cmd.m_count > 1U)
        {
            line += std::to_string(cmd.m_count) + "x ";
        }

        const size_t opIdx{ static_cast<size_t>(cmd.m_operator) };
        if (opIdx < kOperatorPrefix.size() &&
            cmd.m_action != Action::DeleteLine &&
            cmd.m_action != Action::YankLine)
        {
            line += kOperatorPrefix[opIdx];
        }

        if (const ActionMeta* meta{ findActionMeta(cmd.m_action) })
        {
            line += meta->m_name;
        }
        else
        {
            line += "Command(" + std::to_string(static_cast<uint32_t>(cmd.m_action)) + ")";
        }

        if (cmd.m_targetChar != 0 && cmd.m_targetChar < 128U)
        {
            line += " '";
            line += static_cast<char>(cmd.m_targetChar);
            line += "'";
        }

        return line;
    }

    bool isMacroControlAction(const Action action) noexcept
    {
        return action == Action::None ||
               action == Action::RepeatLastAction ||
               action == Action::StartNumberedMacroRecord ||
               action == Action::SelectMacro ||
               action == Action::WorkspaceCreate ||
               action == Action::WorkspaceDelete ||
               action == Action::WorkspaceRename ||
               action == Action::WorkspaceSwitchNumber ||
               action == Action::WorkspaceTogglePrevious ||
               action == Action::WorkspacePrevious ||
               action == Action::WorkspaceNext;
    }

    void ensureDefaultHelpPopulated(Workspace& ws)
    {
        if (ws.getDefaultBuffer().m_data.empty())
        {
            ws.populateDefaultHelpBuffer();
        }
    }

    void saveBufferViewport(Buffer& buf, const Window& win) noexcept
    {
        buf.m_savedCursorOffset = std::min(win.m_cursorIndex, buf.m_data.logicalSize());
        buf.m_savedScrollOffset = win.m_scrollOffset;
        buf.m_savedPreferredColumn = win.m_preferredColumn;
    }

    void finalizeCursorAndScroll(Buffer& buf, Window& win, const bool updatePreferredCol)
    {
        if (!win.m_isMultiCursorMode)
        {
            win.normalizeCursors(true);
            if (updatePreferredCol)
            {
                for (SecondaryCursor& sc : win.m_secondaryCursors)
                {
                    sc.m_preferredColumn = getCursorVisualColumn(buf, sc.m_offset);
                }
            }
        }
        else
        {
            win.normalizeCursors(false);
        }

        if (updatePreferredCol)
        {
            win.m_preferredColumn = getCursorVisualColumn(buf, win.m_cursorIndex);
        }
        win.snapScrollOffset(win.m_cursorIndex);
    }

    void recordIfRepeatable(User& user, const MultiCommand& cmd)
    {
        if (isMacroControlAction(cmd.m_action)) return;

        const bool isUncountedPureMovement{
            cmd.m_operator == Operator::None &&
            cmd.m_count <= 1U &&
            isMovementAction(cmd.m_action)
        };

        if (!isUncountedPureMovement)
        {
            user.m_macros.m_lastAction = cmd;
        }

        user.m_macros.recordCommand(cmd);
    }

    bool tryDispatchMotionAt(
        Buffer& buf,
        size_t& cursorOffset,
        uint32_t& preferredCol,
        const MultiCommand& cmd,
        const bool allowEnterAsDown,
        bool& outUpdatePreferredCol) noexcept
    {
        const Action lookup{ (allowEnterAsDown && cmd.m_action == Action::Enter) ? Action::MoveDown : cmd.m_action };
        for (const MotionEntry& entry : kMotionTable)
        {
            if (entry.m_action == lookup)
            {
                entry.m_fn(buf, cursorOffset, preferredCol, cmd);
                outUpdatePreferredCol = entry.m_updatePreferredCol;
                return true;
            }
        }
        return false;
    }

    void dispatchMotionOnlyAt(
        Buffer& buf,
        size_t& cursorOffset,
        uint32_t& preferredCol,
        const MultiCommand& cmd) noexcept
    {
        bool ignoredUpdateCol{ true };
        tryDispatchMotionAt(buf, cursorOffset, preferredCol, cmd, false, ignoredUpdateCol);
    }

    bool tryDispatchMotion(
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        const bool allowEnterAsDown,
        bool& outUpdatePreferredCol) noexcept
    {
        return tryDispatchMotionAt(
            buf, win.m_cursorIndex, win.m_preferredColumn, cmd, allowEnterAsDown, outUpdatePreferredCol);
    }

    bool tryDispatchMotionForMode(
        Buffer& buf,
        Window& win,
        const Mode mode,
        const MultiCommand& cmd,
        const bool allowEnterAsDown,
        bool& outUpdatePreferredCol) noexcept
    {
        if (!tryDispatchMotionAt(
                buf, win.m_cursorIndex, win.m_preferredColumn, cmd, allowEnterAsDown, outUpdatePreferredCol))
        {
            return false;
        }

        if (mode != Mode::MultiCursor)
        {
            for (SecondaryCursor& sc : win.m_secondaryCursors)
            {
                bool dummyUpdate{ false };
                tryDispatchMotionAt(buf, sc.m_offset, sc.m_preferredColumn, cmd, allowEnterAsDown, dummyUpdate);
            }
        }
        return true;
    }

    void dispatchMotionOnly(Buffer& buf, Window& win, const MultiCommand& cmd) noexcept
    {
        dispatchMotionOnlyAt(buf, win.m_cursorIndex, win.m_preferredColumn, cmd);
    }

    bool applyAddCursorStep(
        Buffer& buf,
        Window& win,
        const Action dirAction,
        const uint32_t count,
        const Mode mode)
    {
        if (dirAction != Action::AddCursorLeft &&
            dirAction != Action::AddCursorRight &&
            dirAction != Action::AddCursorUp &&
            dirAction != Action::AddCursorDown)
        {
            return false;
        }

        const uint32_t steps{ (count == 0U) ? 1U : count };
        for (uint32_t i{ 0U }; i < steps; ++i)
        {
            const size_t src{ win.m_cursorIndex };
            const uint32_t srcPrefCol{ win.m_preferredColumn };

            size_t dst{ src };
            uint32_t dstPrefCol{ srcPrefCol };
            switch (dirAction)
            {
                case Action::AddCursorLeft:
                    moveLeft(buf, dst, 1U);
                    dstPrefCol = getCursorVisualColumn(buf, dst);
                    break;
                case Action::AddCursorRight:
                    moveRight(buf, dst, 1U);
                    dstPrefCol = getCursorVisualColumn(buf, dst);
                    break;
                case Action::AddCursorUp:
                    moveUp(buf, dst, dstPrefCol, 1U);
                    break;
                case Action::AddCursorDown:
                    moveDown(buf, dst, dstPrefCol, 1U);
                    break;
                default:
                    return false;
            }

            if (dst == src) break;

            if (mode == Mode::MultiCursor)
            {
                if (win.hasSecondaryCursorAt(dst))
                {
                    win.removeSecondaryCursorAt(src);
                    win.m_cursorIndex = dst;
                    win.m_preferredColumn = dstPrefCol;
                }
                else
                {
                    win.addSecondaryCursor(src, srcPrefCol);
                    win.addSecondaryCursor(dst, dstPrefCol);
                    win.m_cursorIndex = dst;
                    win.m_preferredColumn = dstPrefCol;
                }
            }
            else
            {
                if (win.hasSecondaryCursorAt(dst))
                {
                    win.removeSecondaryCursorAt(src);
                    win.removeSecondaryCursorAt(dst);
                    win.m_cursorIndex = dst;
                    win.m_preferredColumn = dstPrefCol;
                }
                else
                {
                    win.addSecondaryCursor(src, srcPrefCol);
                    win.m_cursorIndex = dst;
                    win.m_preferredColumn = dstPrefCol;
                }
            }
        }

        win.snapScrollOffset(win.m_cursorIndex);
        return true;
    }

    bool stepMenuSelection(MenuModel& model, const Action action) noexcept
    {
        if (action == Action::MoveDown &&
            !model.m_options.empty() &&
            (model.m_selectedIndex + 1ULL) < model.m_options.size())
        {
            ++model.m_selectedIndex;
            return true;
        }
        if (action == Action::MoveUp && model.m_selectedIndex > 0ULL)
        {
            --model.m_selectedIndex;
            return true;
        }
        return false;
    }

    void appendQueryCodepoint(std::string& targetQuery, const char32_t cp)
    {
        if (cp == 0U || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) return;
        utf8proc_uint8_t utf8Buf[4];
        const auto len{ utf8proc_encode_char(static_cast<utf8proc_int32_t>(cp), utf8Buf) };
        if (len > 0)
        {
            targetQuery.append(reinterpret_cast<const char*>(utf8Buf), static_cast<size_t>(len));
        }
    }

    void backspaceQueryCodepoint(std::string& targetQuery) noexcept
    {
        if (targetQuery.empty()) return;
        while (!targetQuery.empty() && (static_cast<uint8_t>(targetQuery.back()) & 0xC0U) == 0x80U)
        {
            targetQuery.pop_back();
        }
        if (!targetQuery.empty()) targetQuery.pop_back();
    }

    void loadFileIntoBuffer(Buffer& buf, const std::string& path)
    {
        buf.clear();
        buf.setFilePath(path);

        std::ifstream file{ path, std::ios::binary };
        if (!file.is_open()) return;

        std::array<char, 65536> readBuf{};
        while (file)
        {
            file.read(readBuf.data(), static_cast<std::streamsize>(readBuf.size()));
            const size_t bytesRead{ static_cast<size_t>(file.gcount()) };
            if (bytesRead == 0ULL) break;

            size_t spanStart{ 0ULL };
            for (size_t i{ 0ULL }; i < bytesRead; ++i)
            {
                if (readBuf[i] == '\r')
                {
                    if (i > spanStart)
                    {
                        buf.m_data.insert(std::string_view{ readBuf.data() + spanStart, i - spanStart });
                    }
                    spanStart = i + 1ULL;
                }
            }
            if (bytesRead > spanStart)
            {
                buf.m_data.insert(std::string_view{ readBuf.data() + spanStart, bytesRead - spanStart });
            }
        }

        buf.m_data.moveCursor(0ULL);
        buf.m_modified = false;
    }

    void writeTextToDisk(const std::string& path, const std::string_view text)
    {
        if (path.empty() || path == "[No Name]") return;
        std::ofstream out{ path, std::ios::binary | std::ios::trunc };
        if (out.is_open())
        {
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
    }

    void previewTargetPath(
        Workspace& ws,
        MenuModel& model,
        const std::string& targetPath,
        Buffer& scratchPreview)
    {
        ensureDefaultHelpPopulated(ws);

        if (Buffer* existing{ ws.findBufferByPath(targetPath) }; existing != nullptr)
        {
            if (existing->m_isDirty) ws.highlightBuffer(*existing);
            model.m_previewBuffer = existing;
            return;
        }

        if (targetPath == ws.getDefaultBuffer().m_filePath)
        {
            if (ws.getDefaultBuffer().m_isDirty) ws.highlightBuffer(ws.getDefaultBuffer());
            model.m_previewBuffer = &ws.getDefaultBuffer();
            return;
        }

        loadFileIntoBuffer(scratchPreview, targetPath);
        ws.highlightBuffer(scratchPreview);
        model.m_previewBuffer = &scratchPreview;
    }
}
