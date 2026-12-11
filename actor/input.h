#ifndef INPUT_H
#define INPUT_H

#include <cstdint>
#include <string_view>

namespace rogue
{
    enum class Mode : uint8_t
    {
        Normal = 0,
        Insert,
        Visual,
        Menu,
        MultiCursor
    };

    enum class Operator : uint8_t
    {
        None = 0,
        Delete,         // 'd'
        ChangeForward,  // 'c'
        ChangeBackward, // 'C' (Shift + c)
        Yank            // 'y'
    };

    enum class Action : uint32_t
    {
        None = 0,
        Enter, // enter

        // Global (Space + ; + ...)
        Quit,           // Space + ; + q
        NewFile,        // Space + ; + n
        CodeAnalysis,   // Space + ; + a
        RequestLease,   // Space + ; + r
        ReleaseLease,   // Space + ; + R
        TerminalCreate, // Space + ; + t
        TerminalRename, // Space + ; + T

        // Window and Workspace Management (Space + w + ... / # + Space + w)
        WindowSplitVertical,     // Space + w + v
        WindowSplitHorizontal,   // Space + w + h
        WindowClose,             // Space + w + c
        BufferClose,             // Space + w + b
        WorkspaceCreate,         // Space + w + n
        WorkspaceDelete,         // Space + w + N
        WorkspaceRename,         // Space + w + r
        WorkspaceSwitchNumber,   // # + Space + w
        WorkspaceTogglePrevious, // Space + w + w
        WorkspacePrevious,       // Space + w + [
        WorkspaceNext,           // Space + w + ]

        FocusWindowLeft,  // Ctrl + h (or Alt + h)
        FocusWindowRight, // Ctrl + l (or Alt + l)
        FocusWindowUp,    // Ctrl + k (or Alt + k)
        FocusWindowDown,  // Ctrl + j (or Alt + j)

        // Mode Transitions
        InsertMode,          // 'i'
        InsertModeAppend,    // 'a'
        InsertModeLineStart, // 'I' (Shift + i)
        InsertModeNewLine,   // 'A' (Shift + a): inserts new line below and enters Insert mode
        VisualMode,          // 'v'
        VisualLineMode,      // 'V' (Shift + v)
        MultiCursorMode,     // 'b'

        // Visual Mode Operations
        VisualDelete,     // 'd' in Mode::Visual
        VisualYank,       // 'y' in Mode::Visual
        VisualChange,     // 'c' or 'C' in Mode::Visual
        VisualSwapAnchor, // 'o' in Mode::Visual

        // Multi-Cursor Controls
        ToggleCursor,   // 'g'
        AddCursorLeft,  // 'H' (Shift + h)
        AddCursorDown,  // 'J' (Shift + j)
        AddCursorUp,    // 'K' (Shift + k)
        AddCursorRight, // 'L' (Shift + l)

        // Text Mutations & Modifications
        InsertChar,         // internal use
        InsertNewline,      // enter
        InsertBackspace,    // backspace
        InsertDelete,       // Physical Delete key in Insert/Normal/Visual
        DeleteAtCursor,     // 'x' and #x
        DeleteBehindCursor, // 'X' (Shift + x) and #X
        DeleteLine,         // 'dd' and #dd
        YankLine,           // 'yy' and #yy
        PasteAfter,         // 'p' and #p
        PasteBefore,        // 'P' (Shift + p) and #P
        Undo,               // 'u'
        Redo,               // 'U' (Shift + u)

        // Basic Movement
        MoveLeft,  // 'h'
        MoveDown,  // 'j'
        MoveUp,    // 'k'
        MoveRight, // 'l'

        // Word Navigation
        WordStartNext,     // 'w'
        WordStartPrevious, // 'W'
        WordEndNext,       // 'e'
        WordEndPrevious,   // 'E'

        // Line & Block Navigation
        LineStart,          // '0'
        LineEnd,            // '$'
        TopFile,            // g
        BottomFile,         // G
        BlockEnd,           // '%'
        SelectInnerContext, // 'i' after d/c/y or in Visual mode (di, ci, yi, vi)

        // Character Search Nav
        FindCharForward,  // f + [char]
        FindCharBackward, // F + [char]

        // Modal Controls & Escape
        Escape, // escape

        // Repeat & Macros
        RepeatLastAction,         // '.'
        ExecuteMacro,             // Replay selected macro register
        StartNumberedMacroRecord, // # + Shift + . ('#>')
        SelectMacro,              // Space + .

        // Search, Replace & Menus
        SearchBuffer,       // s + s or '/'
        FindFile,           // s + f
        FindBuffer,         // s + b
        FindContentFiles,   // s + a
        FindContentBuffers, // s + c
        ReplaceInFiles,     // r + a
        ReplaceInBuffers,   // r + c
        ReplaceInBuffer,    // r + s
        HistoryMenu,        // Space + u
        ShowSymbolInfo,     // Space + h
        ShowDiagnostics,    // Space + H

        // Graph Menu Controls (Mode::Menu)
        GraphPinB,   // 'b'
        GraphReplay, // 'r'
        GraphMerge,  // 'm'
        GraphSplit,  // 's'

        // Bookmarks / Tags
        ToggleTag, // 't'
        UntagLine, // 'T'
        JumpToTag, // # + t
        SelectTag, // Space + t

        // Agents (m + ...)
        AgentAsk,         // m + a
        AgentComplete,    // m + c
        AgentSpawn,       // m + g
        AgentTerminate,   // m + t
        AgentConfirm,     // m + y
        AgentDeny,        // m + n
        AgentReviewPanel, // m + r
        AgentSettings 	  // m + s
    };

    enum class InputState : uint8_t
    {
        Idle,
        PendingOperator,
        PendingLeader,
        PendingLeaderAgent,
        PendingLeaderWindow,
        PendingLeaderSearch,
        PendingLeaderReplace,
        PendingLeaderGlobal,
        PendingFindCharFwd,
        PendingFindCharBwd
    };

    struct MultiCommand
    {
        Action m_action{ Action::None };
        Operator m_operator{ Operator::None };
        uint32_t m_count{ 1U };
        char32_t m_targetChar{ 0 };

        constexpr bool operator==(const MultiCommand& other) const noexcept = default;
    };

    struct KittyKey
    {
        uint32_t codepoint{ 0U };
        uint32_t modifiers{ 1U };
    };

    class Input
    {
    public:
        MultiCommand parse(std::string_view& sequence, Mode mode) noexcept;
        void resetState() noexcept;
        [[nodiscard]] InputState getState() const noexcept { return m_state; }
        [[nodiscard]] bool isInBracketedPaste() const noexcept { return m_inBracketedPaste; }

    private:
        InputState m_state{ InputState::Idle };
        Operator m_pendingOperator{ Operator::None };
        uint32_t m_operatorCount{ 0U };
        uint32_t m_numericPrefix{ 0U };
        bool m_hasNumericPrefix{ false };
        bool m_inBracketedPaste{ false };

        [[nodiscard]] MultiCommand finalizeCommand(Action action, char32_t targetChar) noexcept;
    };
}

#endif // INPUT_H
