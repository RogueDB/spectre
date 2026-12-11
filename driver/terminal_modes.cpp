#include "driver/terminal_modes.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "document/appearance.h"
#include "driver/boot_modes.h"

namespace rogue
{
    void updateTerminalPromptForCdCommand(LiveTerminalSession& session, std::string_view rawCommand)
    {
        while(!rawCommand.empty() && (rawCommand.front() == ' ' || rawCommand.front() == '\t'))
        {
            rawCommand.remove_prefix(1ULL);
        }

        while(!rawCommand.empty() && (rawCommand.back() == ' ' || rawCommand.back() == '\t'))
        {
            rawCommand.remove_suffix(1ULL);
        }

        if(rawCommand != "cd" && !rawCommand.starts_with("cd ")) return;

        std::string_view arg{ (rawCommand.size() > 2ULL) ? rawCommand.substr(2ULL) : std::string_view{} };
        while(!arg.empty() && (arg.front() == ' ' || arg.front() == '\t')) arg.remove_prefix(1ULL);

        std::error_code ec{};
        std::filesystem::path nextDir{};
        if(arg.empty() || arg == "~")
        {
#ifdef _WIN32
            if(const char* home{ std::getenv("USERPROFILE") }) nextDir = home;
#else
            if(const char* home{ std::getenv("HOME") }) nextDir = home;
#endif
        }
        else
        {
            const std::filesystem::path base{
                (session.m_workingDir.empty() || session.m_workingDir == ".")
                    ? std::filesystem::current_path(ec)
                    : std::filesystem::path{ session.m_workingDir }
            };
            const std::filesystem::path target{ arg };

            nextDir = target.is_absolute() ? target : (base / target);
        }

        if(!nextDir.empty())
        {
            const std::filesystem::path canon{ std::filesystem::weakly_canonical(nextDir, ec) };
            if(!ec && std::filesystem::is_directory(canon, ec) && !ec)
            {
                session.m_workingDir = canon.string();
                session.m_screen.setPrompt(formatTerminalPrompt(session.m_workingDir));
            }
        }
    }

    StepOutcome stepCreateTerminal(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
        if(!win) return StepOutcome{};

        const std::string termName{ std::to_string(state.m_terminals.size() + 1ULL) };
        Buffer& created{ ws.m_buffers.emplace_back() };
        created.m_id = ws.m_nextBufferId++;
        created.setTerminalName(termName);

        created.m_isColdEvicted = false;
        const BufferId termBufId{ created.m_id };

        uint32_t rows{ 24U };
        uint32_t cols{ 80U };
        const uint32_t hRows{ win->m_showHeader ? 1U : 0U };
        if(win->m_height > (hRows + 2U) && win->m_width > (win->m_gutterWidth + 10U))
        {
            rows = win->m_height - hRows;
            cols = win->m_width - win->m_gutterWidth;
        }

        LiveTerminalSession& session{ state.m_terminals.emplace_back() };
        session.m_workspaceId = ws.m_id;
        session.m_bufferId = termBufId;
        session.m_workingDir = ws.m_activeDirectory;

        session.m_screen = TerminalScreen{ rows, cols, kDefaultMaxTerminalLines };
        session.m_screen.setPrompt(formatTerminalPrompt(session.m_workingDir));

        if(!session.m_process.start(ws.m_activeDirectory, rows, cols))
        {
            session.m_screen.feed("\033[1;31m[Failed to start shell process]\033[0m\n");
            session.m_exitNotified = true;
        }

        Buffer* prevBuf{ findWorkspaceBuffer(ws, win->m_bufferId) };
        Buffer* termBuf{ findWorkspaceBuffer(ws, termBufId) };
        if(prevBuf && termBuf)
        {
            win->bindBuffer(*prevBuf, *termBuf);
        }

        syncTerminalSessionToBuffer(state, session, true);

        return StepOutcome{
            .m_hotSwapMode = &kTerminalInsertMode,
            .m_damage = DamageFull,
            .m_quit = false
        };
    }

    StepOutcome stepTermExitToNormal(EditorState&, OutboxSet&, const CommandArgs&)
    {
        return StepOutcome{
            .m_hotSwapMode = &kNormalMode,
            .m_damage = DamageStatusBar | DamageCursor,
            .m_quit = false
        };
    }

    StepOutcome stepTermAppendChar(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s || args.m_char == 0) return StepOutcome{};

        s->m_screen.appendPendingInput(args.m_char);
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermCommitLine(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        const std::string rawCmd{ s->m_screen.pendingInput() };
        const std::string payload{ s->m_screen.commitPendingInputLine(s->m_process.isPosixShell()) };
        (void)s->m_process.writeInput(payload);
        updateTerminalPromptForCdCommand(*s, rawCmd);

        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermBackspace(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.backspacePendingInput();
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermDelete(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.deletePendingInput();
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermCursorLeft(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.movePendingCursorLeft();
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermCursorRight(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.movePendingCursorRight();
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermCursorHome(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.movePendingCursorHome();
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermCursorEnd(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.movePendingCursorEnd();
        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermHistoryUp(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s || !s->m_screen.historyPrevious()) return StepOutcome{};

        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermHistoryDown(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s || !s->m_screen.historyNext()) return StepOutcome{};

        syncTerminalSessionToBuffer(state, *s, true);
        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    StepOutcome stepTermInterrupt(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
        LiveTerminalSession* s{ win ? findTerminalSession(state, ws.m_id, win->m_bufferId) : nullptr };
        if(!s) return StepOutcome{};

        s->m_screen.clearPendingInput();
        s->m_screen.feed("^C\n");
        (void)s->m_process.sendInterrupt();
        syncTerminalSessionToBuffer(state, *s, true);

        return StepOutcome{ nullptr, DamageViewport | DamageCursor, false };
    }

    static constexpr std::array<StepFn, 1> kRTermEsc{{ &stepTermExitToNormal }};
    static constexpr std::array<StepFn, 1> kRTermChar{{ &stepTermAppendChar }};
    static constexpr std::array<StepFn, 1> kRTermEnter{{ &stepTermCommitLine }};
    static constexpr std::array<StepFn, 1> kRTermBs{{ &stepTermBackspace }};

    static constexpr std::array<StepFn, 1> kRTermDel{{ &stepTermDelete }};
    static constexpr std::array<StepFn, 1> kRTermLeft{{ &stepTermCursorLeft }};
    static constexpr std::array<StepFn, 1> kRTermRight{{ &stepTermCursorRight }};
    static constexpr std::array<StepFn, 1> kRTermHome{{ &stepTermCursorHome }};

    static constexpr std::array<StepFn, 1> kRTermEnd{{ &stepTermCursorEnd }};
    static constexpr std::array<StepFn, 1> kRTermHistU{{ &stepTermHistoryUp }};
    static constexpr std::array<StepFn, 1> kRTermHistD{{ &stepTermHistoryDown }};
    static constexpr std::array<StepFn, 1> kRTermIntr{{ &stepTermInterrupt }};

    static constexpr std::array<StepFn, 1> kRTermFocL{{ &stepFocusLeft }};
    static constexpr std::array<StepFn, 1> kRTermFocR{{ &stepFocusRight }};
    static constexpr std::array<StepFn, 1> kRTermFocU{{ &stepFocusUp }};
    static constexpr std::array<StepFn, 1> kRTermFocD{{ &stepFocusDown }};

    static constexpr std::array<KeyEntry, 15> kTerminalInsertDirect{{
        { KeyEscape,         kRTermEsc },
        { KeyEnter,          kRTermEnter },
        { KeyBackspace,      kRTermBs },
        { KeyDelete,         kRTermDel },
        { KeyLeft,           kRTermLeft },
        { KeyRight,          kRTermRight },
        { KeyHome,           kRTermHome },
        { KeyEnd,            kRTermEnd },
        { KeyUp,             kRTermHistU },
        { KeyDown,           kRTermHistD },
        { U'c' | KeyModCtrl, kRTermIntr },
        { U'h' | KeyModCtrl, kRTermFocL },
        { U'l' | KeyModCtrl, kRTermFocR },
        { U'k' | KeyModCtrl, kRTermFocU },
        { U'j' | KeyModCtrl, kRTermFocD },
    }};

    const Mode kTerminalInsertMode{
        .m_name = "TERMINAL-INSERT",
        .m_cursorStyle = 1U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeDirectStream,
        .m_map = ChordMap{
            .m_onUnmappedPrintable = kRTermChar,
            .m_direct = kTerminalInsertDirect
        }
    };
}