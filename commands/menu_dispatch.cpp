#include "menu_dispatch.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <variant>

#include "actor/movement.h"
#include "command_utilities.h"
#include "editor_commands.h"
#include "menus/analysis_menu.h"
#include "menus/graph_menu.h"
#include "replace_workflow.h"
#include "ai_workflow.h"
#include "compositor/session.h"

namespace rogue
{
    namespace
    {
        struct GraphKeyEntry
        {
            Action m_action;
            char m_key;
        };

        constexpr std::array<GraphKeyEntry, 11> kGraphKeyTable{{
            { Action::MoveDown,           'j'  },
            { Action::MoveUp,             'k'  },
            { Action::Enter,              '\n' },
            { Action::InsertNewline,      '\n' },
            { Action::DeleteAtCursor,     ' '  }, // 'x' toggles mark [*]
            { Action::DeleteBehindCursor, 'c'  }, // 'X' clears marks & pins
            { Action::InsertModeAppend,   'a'  }, // 'a' pins Anchor A
            { Action::GraphPinB,          'b'  }, // 'b' pins Anchor B
            { Action::GraphReplay,        'r'  }, // 'r' replays onto Anchor A
            { Action::GraphMerge,         'm'  }, // 'm' merges A + B/cursor
            { Action::GraphSplit,         's'  }  // 's' splits A..B/cursor
        }};

        [[nodiscard]] char mapGraphMenuAction(const Action action) noexcept
        {
            if (action == Action::VisualMode) return 'd'; // 'v' toggles diff/snapshot
            for (const GraphKeyEntry& entry : kGraphKeyTable)
            {
                if (entry.m_action == action) return entry.m_key;
            }
            return '\0';
        }

        [[nodiscard]] bool resolveMacroSlot(const MenuOption& sel, uint32_t& outSlot) noexcept
        {
            if (sel.m_targetLine < MacroBank::kSlotCount)
            {
                outSlot = static_cast<uint32_t>(sel.m_targetLine);
                return true;
            }
            if (sel.m_label.starts_with("Macro @") && sel.m_label.size() > 7ULL)
            {
                const char digit{ sel.m_label[7] };
                if (digit >= '0' && digit <= '9')
                {
                    outSlot = static_cast<uint32_t>(digit - '0');
                    return true;
                }
            }
            return false;
        }

        bool completeNewFileQuery(MenuSession& session)
        {
            MenuModel& model{ session.m_model };
            if (model.m_options.empty()) return false;

            std::string lcp{ model.m_options.front().m_label };
            for (size_t i{ 1ULL }; i < model.m_options.size() && !lcp.empty(); ++i)
            {
                const std::string& label{ model.m_options[i].m_label };
                size_t common{ 0ULL };
                const size_t limit{ std::min(lcp.size(), label.size()) };
                while (common < limit && lcp[common] == label[common]) ++common;
                lcp.resize(common);
            }

            std::string nextQuery{};
            if (lcp.size() > model.m_query.size())
            {
                nextQuery = std::move(lcp);
            }
            else if (const MenuOption* sel{ model.selectedOption() })
            {
                nextQuery = sel->m_label;
            }
            else
            {
                return false;
            }

            if (nextQuery == model.m_query) return false;
            model.m_query = std::move(nextQuery);
            model.m_selectedIndex = 0ULL;
            session.setQuery(model.m_query);
            return true;
        }

        void acceptNewFileMenu(Compositor& compositor, MenuSession& session, Buffer& scratchPreview)
        {
            MenuModel& model{ session.m_model };
            std::string relPath{ model.m_query };
            std::replace(relPath.begin(), relPath.end(), '\\', '/');
            while (!relPath.empty() && (relPath.front() == ' ' || relPath.front() == '\t')) relPath.erase(relPath.begin());
            while (!relPath.empty() && (relPath.back() == ' ' || relPath.back() == '\t')) relPath.pop_back();

            // If user navigated to a directory/file in Normal mode or hit Enter with an empty query, use selection
            if (relPath.empty() || model.m_mode == InputMode::Normal)
            {
                if (const MenuOption* sel{ model.selectedOption() }; sel && !sel->m_label.empty())
                {
                    relPath = sel->m_label;
                }
            }

            if (relPath.empty())
            {
                session.close();
                compositor.getUser().m_mode = Mode::Normal;
                scratchPreview.clear();
                return;
            }

            Workspace& ws{ compositor.getActiveWorkspace() };
            const auto& src{ std::get<NewFileSource>(session.m_source) };
            const std::filesystem::path baseDir{ src.m_rootDir.empty() ? "." : src.m_rootDir };
            const std::filesystem::path fullPath{ (baseDir / relPath).lexically_normal() };

            // Descend into directory if the typed/selected path is a directory
            std::error_code ec{};
            if (relPath.back() == '/' || (std::filesystem::is_directory(fullPath, ec) && !ec))
            {
                if (relPath.back() != '/') relPath.push_back('/');
                model.m_query = std::move(relPath);
                model.m_selectedIndex = 0ULL;
                model.m_mode = InputMode::Insert;
                session.setQuery(model.m_query);
                return;
            }

            session.close();
            compositor.getUser().m_mode = Mode::Normal;
            scratchPreview.clear();

            Window& win{ ws.getActiveWindow() };
            Buffer& oldBuf{ win.getDocument() };
            ws.commitEditCapture(oldBuf);
            saveBufferViewport(oldBuf, win);

            const std::string targetPath{ fullPath.string() };
            Buffer* buf{ ws.findBufferByPath(targetPath) };
            if (!buf)
            {
                buf = &ws.createBuffer(targetPath);
                if (std::filesystem::is_regular_file(fullPath, ec) && !ec)
                {
                    loadFileIntoBuffer(*buf, targetPath);
                }
                else
                {
                    if (fullPath.has_parent_path())
                    {
                        std::filesystem::create_directories(fullPath.parent_path(), ec);
                    }
                    std::ofstream createOut{ fullPath, std::ios::binary | std::ios::trunc };
                    buf->m_data.moveCursor(0ULL);
                    buf->m_modified = !createOut.is_open();
                }
                ws.anchorBufferHistory(*buf, true);
            }

            if (buf->m_isDirty) ws.highlightBuffer(*buf);
            compositor.getUser().syncTagsWithBuffers(ws.m_openBuffers, &ws.getDefaultBuffer());
            win.setDocument(*buf);
            win.m_cursorIndex = std::min(buf->m_savedCursorOffset, buf->m_data.logicalSize());
            buf->m_data.moveCursor(win.m_cursorIndex);
            win.m_scrollOffset = buf->m_savedScrollOffset;
            win.m_preferredColumn = buf->m_savedPreferredColumn;
            win.snapScrollOffset(win.m_cursorIndex);
        }

        void closeSelectedFindBuffer(
            Compositor& compositor,
            MenuSession& session,
            Buffer& scratchPreview)
        {
            auto* findBufSrc{ std::get_if<FindBufferSource>(&session.m_source) };
            if (!findBufSrc) return;

            MenuModel& model{ session.m_model };
            const MenuOption* sel{ model.selectedOption() };
            if (!sel || sel->m_targetPath.empty()) return;

            Workspace& ws{ compositor.getActiveWorkspace() };
            Buffer* targetBuf{ ws.findBufferByPath(sel->m_targetPath) };
            if (!targetBuf) return;

            const size_t prevIndex{ model.m_selectedIndex };

            // Clear preview pointer before destroying targetBuf in case it points directly to it
            model.m_previewBuffer = nullptr;
            ws.commitEditCapture(*targetBuf);
            ws.closeBuffer(targetBuf);
            compositor.getUser().syncTagsWithBuffers(ws.m_openBuffers, &ws.getDefaultBuffer());

            findBufSrc->m_openBuffers = ws.m_openBuffers;
            session.refresh();
            model.m_selectedIndex = prevIndex;
            model.clampSelection();
            refreshPreviewForMenu(compositor, scratchPreview);
        }
        
        [[nodiscard]] bool handleMenuPreviewNavigation(
            Compositor& compositor,
            MenuSession& session,
            User& user,
            const MultiCommand& cmd,
            Buffer& scratchPreview)
        {
            MenuModel& model{ session.m_model };
            const int32_t step{ static_cast<int32_t>(std::max(1U, cmd.m_count)) };

            if (cmd.m_action == Action::FocusWindowRight)
            {
                model.focusPreview();
                return true;
            }
            if (cmd.m_action == Action::FocusWindowLeft)
            {
                model.focusList();
                return true;
            }

            if (!model.m_focusInPreview) return false;

            if (cmd.m_action == Action::Escape)
            {
                model.focusList();
                return true;
            }
            if (cmd.m_action == Action::Quit)
            {
                model.focusList();
                saveCodeAnalysisViewState(session, compositor.m_analysisMenuState);
                session.close();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();
                return true;
            }
            if (cmd.m_action == Action::MoveDown || cmd.m_action == Action::FocusWindowDown)
            {
                model.scrollPreviewVertical(step);
                return true;
            }
            if (cmd.m_action == Action::MoveUp || cmd.m_action == Action::FocusWindowUp)
            {
                model.scrollPreviewVertical(-step);
                return true;
            }
            if (cmd.m_action == Action::MoveRight)
            {
                model.scrollPreviewHorizontal(step);
                return true;
            }
            if (cmd.m_action == Action::MoveLeft)
            {
                model.scrollPreviewHorizontal(-step);
                return true;
            }
            if (cmd.m_action == Action::TopFile)
            {
                model.m_previewScrollOffset = 0U;
                model.m_previewScrollManual = true;
                return true;
            }
            if (cmd.m_action == Action::BottomFile)
            {
                model.scrollPreviewVertical(1000000);
                return true;
            }
            return true;
        }
        
        [[nodiscard]] bool handleGraphMenuPreviewNavigation(
            Compositor& compositor,
            GraphMenuModel& menu,
            User& user,
            const MultiCommand& cmd,
            Buffer& scratchPreview)
        {
            const int32_t step{ static_cast<int32_t>(std::max(1U, cmd.m_count)) };

            if (cmd.m_action == Action::FocusWindowRight)
            {
                menu.focusPreview();
                return true;
            }
            if (cmd.m_action == Action::FocusWindowLeft)
            {
                menu.focusList();
                return true;
            }

            if (!menu.m_focusInPreview) return false;

            if (cmd.m_action == Action::Escape)
            {
                menu.focusList();
                return true;
            }
            if (cmd.m_action == Action::Quit)
            {
                menu.focusList();
                compositor.closeGraphMenu();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();
                return true;
            }
            if (cmd.m_action == Action::MoveDown || cmd.m_action == Action::FocusWindowDown)
            {
                menu.scrollPreviewVertical(step);
                return true;
            }
            if (cmd.m_action == Action::MoveUp || cmd.m_action == Action::FocusWindowUp)
            {
                menu.scrollPreviewVertical(-step);
                return true;
            }
            if (cmd.m_action == Action::MoveRight)
            {
                menu.scrollPreviewHorizontal(step);
                return true;
            }
            if (cmd.m_action == Action::MoveLeft)
            {
                menu.scrollPreviewHorizontal(-step);
                return true;
            }
            if (cmd.m_action == Action::TopFile)
            {
                menu.m_previewScrollManual = true;
                menu.m_previewScrollOffset = 0U;
                return true;
            }
            if (cmd.m_action == Action::BottomFile)
            {
                menu.scrollPreviewVertical(1000000);
                return true;
            }
            return true;
        }
        
        [[nodiscard]] std::string canonicalizeWorkspaceKey(const std::string_view dir)
        {
            std::error_code ec{};
            std::filesystem::path p{ dir.empty() ? std::filesystem::current_path(ec) : std::filesystem::path{ dir } };
            if (p.is_relative())
            {
                const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
                if (!ec) p = cwd / p;
            }
            const std::filesystem::path canon{ std::filesystem::weakly_canonical(p, ec) };
            std::string out{ (!ec && !canon.empty() ? canon : p.lexically_normal()).generic_string() };
#ifdef _WIN32
            for (char& ch : out)
            {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
#endif
            return out;
        }

        void acceptWorkspaceDirectoryMenu(Compositor& compositor, MenuSession& session, Buffer& scratchPreview)
        {
            auto* dirSrc{ std::get_if<WorkspaceDirectorySource>(&session.m_source) };
            if (!dirSrc) return;

            MenuModel& model{ session.m_model };
            std::string chosenDir{};
            if (dirSrc->activateRow(model.m_selectedIndex, chosenDir))
            {
                // Descended into a subdirectory or climbed via "../" — keep menu open and clear filter
                model.m_query.clear();
                model.m_selectedIndex = 0ULL;
                model.m_scrollOffset = 0ULL;
                session.refresh();
                return;
            }

            if (chosenDir.empty())
        	{
        	    if (model.m_selectedIndex < dirSrc->m_isDisabled.size() && dirSrc->m_isDisabled[model.m_selectedIndex])
        	    {
        	        return; // Keep menu open; directory already belongs to an open workspace
        	    }
        	    session.close();
        	    compositor.getUser().m_mode = Mode::Normal;
        	    scratchPreview.clear();
        	    return;
        	}

            session.close();
            compositor.getUser().m_mode = Mode::Normal;
            scratchPreview.clear();

            // Persist outgoing workspace before switching
            Workspace& prevWs{ compositor.getActiveWorkspace() };
            prevWs.autoSaveAllBuffers();
            (void)Session::saveWorkspace(prevWs);

            // Deduplicate: if an open workspace already points to this canonical directory, switch to it
            const std::string targetKey{ canonicalizeWorkspaceKey(chosenDir) };
            for (size_t i{ 0ULL }; i < compositor.m_workspaces.size(); ++i)
            {
                if (!compositor.m_workspaces[i]) continue;
                if (canonicalizeWorkspaceKey(compositor.m_workspaces[i]->activeDirectory()) == targetKey)
                {
                    if (compositor.setActiveWorkspace(i))
                    {
                        Workspace& activeWs{ compositor.getActiveWorkspace() };
                        ensureDefaultHelpPopulated(activeWs);
                        activeWs.calculateLayout(0U, compositor.contentTopRow(), compositor.m_columns, compositor.contentHeight());
                    }
                    return;
                }
            }

            // Create new workspace, load its per-directory .spectre/spectre.conf if present, and start indexing
            Workspace& newWs{ compositor.addWorkspace(chosenDir) };
            const size_t newIndex{ compositor.m_workspaces.size() - 1ULL };
            const SessionLoadResult loadRes{ Session::loadWorkspace(newWs) };
            ensureDefaultHelpPopulated(newWs);
            (void)newWs.startSymbolIndexing();

            if (compositor.setActiveWorkspace(newIndex))
            {
                newWs.calculateLayout(0U, compositor.contentTopRow(), compositor.m_columns, compositor.contentHeight());
            }

            if (!loadRes.m_warnings.empty())
            {
                Session::presentWarningsPopup(compositor, loadRes.m_warnings);
            }
        }
        
        void acceptRenameTerminalMenu(Compositor& compositor, MenuSession& session, Buffer& scratchPreview)
        {
            const std::string nextName{ session.m_model.m_query };
            session.close();
            compositor.getUser().m_mode = Mode::Normal;
            scratchPreview.clear();

            Workspace& ws{ compositor.getActiveWorkspace() };
            Buffer& activeBuf{ ws.getActiveWindow().getDocument() };
            (void)ws.renameTerminalBuffer(activeBuf, nextName);
        }

        void acceptRenameWorkspaceMenu(Compositor& compositor, MenuSession& session, Buffer& scratchPreview)
        {
            const std::string nextName{ session.m_model.m_query };
            session.close();
            compositor.getUser().m_mode = Mode::Normal;
            scratchPreview.clear();

            if (compositor.renameActiveWorkspace(nextName))
            {
                (void)Session::saveWorkspace(compositor.getActiveWorkspace());
            }
        }
    } // namespace

    void refreshGraphMenuPreview(Compositor& compositor)
    {
        Workspace& ws{ compositor.getActiveWorkspace() };
        GraphMenuModel& menu{ compositor.m_graphMenu };
        Buffer& preview{ compositor.m_graphPreviewBuffer };

        if (menu.m_backend == GraphBackend::Jujutsu)
        {
            if (const GraphRow* row{ menu.cursorRow() })
            {
                const std::string diffText{ ws.m_jjClient.getDiff(row->m_revisionId).value_or("(no diff)") };
                preview.replaceText(diffText);
                preview.m_modified = false;
                preview.m_language = Language::None;
                menu.m_previewBuffer = &preview;
            }
            return;
        }

        const std::string previewText{ buildHistoryPreviewText(menu, ws.m_history) };
        preview.replaceText(previewText);
        preview.m_modified = false;

        const GraphRow* cur{ menu.cursorRow() };
        preview.m_language = (menu.m_showDiffPreview || !cur)
            ? Language::None
            : Buffer::detectLanguage(cur->m_fileKey);
        ws.highlightBuffer(preview);
        menu.m_previewBuffer = &preview;

        size_t focusLine{ 0ULL };
        if (cur && !cur->m_isRoot && cur->m_nodeId < ws.m_history.m_nodes.size())
        {
            const size_t changeBegin{ std::min<size_t>(ws.m_history.m_nodes[cur->m_nodeId].m_begin, previewText.size()) };
            size_t lineCount{ 1ULL };
            for (size_t i{ 0ULL }; i < changeBegin; ++i)
            {
                if (previewText[i] == '\n') ++lineCount;
            }
            focusLine = lineCount;
        }
        menu.m_focusLine = focusLine;
    }

    void openHistoryMenu(Compositor& compositor)
    {
        Workspace& ws{ compositor.getActiveWorkspace() };
        Buffer& buf{ ws.getActiveWindow().getDocument() };
        if (ws.m_pendingEdit.m_active && ws.m_pendingEdit.m_buffer == &buf)
        {
            ws.commitEditCapture(buf);
        }

        const std::string fileKey{ ws.historyKeyFor(buf) };
        const std::string currentText{ buf.m_data.toString() };
        if (!ws.m_history.subtreeFor(fileKey))
        {
            ws.anchorBufferHistory(buf, true);
        }
        else if (!buf.m_filePath.empty() && buf.m_filePath[0] != '[')
        {
            ws.m_history.verifyOrDiscardExternalChanges(fileKey, currentText, std::filesystem::path{ buf.m_filePath });
        }
        else
        {
            ws.m_history.verifyOrDiscardExternalChanges(fileKey, currentText);
        }

        GraphMenuModel& menu{ compositor.m_graphMenu };
        if (menu.m_fileKey != fileKey)
        {
            menu.m_rows.clear();
            menu.m_cursor = 0ULL;
            menu.m_anchorA.reset();
            menu.m_anchorB.reset();
            menu.m_statusMessage.clear();
        }

        menu.m_filterMode = false;
        menu.m_fileFilterQuery.clear();
        populateFromHistoryGraph(menu, ws.m_history, fileKey);
        refreshGraphMenuPreview(compositor);
        compositor.m_graphMenuOpen = true;
    }

    void openJjDiffMenu(Compositor& compositor)
    {
        Workspace& ws{ compositor.getActiveWorkspace() };
        ws.autoSaveAllBuffers();

        GraphMenuModel& menu{ compositor.m_graphMenu };
        Buffer& preview{ compositor.m_graphPreviewBuffer };
        menu.m_backend = GraphBackend::Jujutsu;
        menu.m_title = "jj diff (@)";
        menu.m_filterMode = false;
        menu.m_fileFilterQuery.clear();
        menu.m_rows.clear();
        menu.m_statusMessage = "Showing working-copy diff against jj parent commit.";

        preview.replaceText(ws.m_jjClient.getDiff("@").value_or("(no jj diff available)"));
        preview.m_modified = false;
        preview.m_language = Language::None;
        menu.m_previewBuffer = &preview;
        compositor.m_graphMenuOpen = true;
    }

    void openJjLogMenu(Compositor& compositor)
    {
        Workspace& ws{ compositor.getActiveWorkspace() };
        ws.autoSaveAllBuffers();

        const auto entries{ ws.m_jjClient.getRevisionLog(64ULL) };
        populateFromJujutsu(compositor.m_graphMenu, entries, ws.activeDirectory());
        compositor.m_graphMenu.m_filterMode = false;
        compositor.m_graphMenu.m_fileFilterQuery.clear();
        refreshGraphMenuPreview(compositor);
        compositor.m_graphMenuOpen = true;
    }

    void refreshPreviewForMenu(Compositor& compositor, Buffer& scratchPreview)
    {
        MenuSession& session{ compositor.getActiveMenu() };
        MenuModel& model{ session.m_model };
        model.resetPreviewScroll();
        
        const MenuOption* sel{ model.selectedOption() };
        if (!sel)
        {
            model.m_previewBuffer = nullptr;
            return;
        }

        if (refreshReplacePreview(compositor, scratchPreview)) return;
        if (refreshAiMenuPreview(compositor, scratchPreview)) return;

        if (std::holds_alternative<CodeAnalysisSource>(session.m_source))
        {
            refreshCodeAnalysisPreview(compositor.getActiveWorkspace(), session, scratchPreview);
            return;
        }

        if (sel->m_targetPath.empty())
        {
            uint32_t slot{ 0U };
            if (!resolveMacroSlot(*sel, slot))
            {
                model.m_previewBuffer = nullptr;
                return;
            }

            const auto& steps{ compositor.getUser().m_macros.getSlot(slot) };
            std::string text{ "Commands in @" + std::to_string(slot) + ":\n\n" };
            if (steps.empty())
            {
                text += "  (empty register)\n";
            }
            else
            {
                for (size_t i{ 0ULL }; i < steps.size(); ++i)
                {
                    text += "  " + std::to_string(i + 1ULL) + ". " + formatMacroCommand(steps[i]) + "\n";
                }
            }

            scratchPreview.clear();
            scratchPreview.setFilePath("[Macro @" + std::to_string(slot) + "]");
            scratchPreview.m_data.insert(text);
            scratchPreview.m_data.moveCursor(0ULL);
            scratchPreview.m_isDirty = false;
            scratchPreview.m_modified = false;
            model.m_previewBuffer = &scratchPreview;
            model.m_showPreview = true;
            return;
        }

        previewTargetPath(compositor.getActiveWorkspace(), model, sel->m_targetPath, scratchPreview);
    }

    void acceptActiveMenu(Compositor& compositor, Buffer& scratchPreview)
    {
        User& user{ compositor.getUser() };
        Workspace& ws{ compositor.getActiveWorkspace() };
        ensureDefaultHelpPopulated(ws);

        MenuSession& session{ compositor.getActiveMenu() };
        if (isReplaceMenuSource(session))
        {
            executeReplaceWorkflow(compositor, session, ws, user);
            session.close();
            user.m_mode = Mode::Normal;
            scratchPreview.clear();
            return;
        }

        if (std::holds_alternative<NewFileSource>(session.m_source))
        {
            acceptNewFileMenu(compositor, session, scratchPreview);
            return;
        }

        if (std::holds_alternative<WorkspaceDirectorySource>(session.m_source))
        {
            acceptWorkspaceDirectoryMenu(compositor, session, scratchPreview);
            return;
        }

        if (std::holds_alternative<RenameWorkspaceSource>(session.m_source))
        {
            acceptRenameWorkspaceMenu(compositor, session, scratchPreview);
            return;
        }
        
        if (std::holds_alternative<RenameTerminalSource>(session.m_source))
        {
            acceptRenameTerminalMenu(compositor, session, scratchPreview);
            return;
        }
        if (isAiMenuSource(session))
        {
            acceptAiMenu(compositor, scratchPreview);
            return;
        }

        std::string overrideTargetPath{};
        size_t overrideTargetLine{ 0ULL };
        if (auto* analysisSrc{ std::get_if<CodeAnalysisSource>(&session.m_source) })
        {
            if (analysisSrc->toggleExpandAt(session.m_model.m_selectedIndex))
            {
                const size_t keepIdx{ session.m_model.m_selectedIndex };
                session.refresh();
                if (!session.m_model.m_options.empty())
                {
                    session.m_model.m_selectedIndex = std::min(keepIdx, session.m_model.m_options.size() - 1UL);
                }
                saveCodeAnalysisViewState(session, compositor.m_analysisMenuState);
                refreshPreviewForMenu(compositor, scratchPreview);
                return;
            }

            saveCodeAnalysisViewState(session, compositor.m_analysisMenuState);
            static_cast<void>(analysisSrc->resolveJumpTarget(
                session.m_model.m_selectedIndex, overrideTargetPath, overrideTargetLine));
        }

        const MenuOption* sel{ session.m_model.selectedOption() };
        const std::string targetPath{ !overrideTargetPath.empty() ? overrideTargetPath : (sel ? sel->m_targetPath : std::string{}) };
        const size_t targetLine{ !overrideTargetPath.empty() ? overrideTargetLine : (sel ? sel->m_targetLine : 0ULL) };

        const bool isMacroSelection{
            sel != nullptr && targetPath.empty() && targetLine < MacroBank::kSlotCount
        };
        const uint32_t selectedSlot{
            isMacroSelection ? static_cast<uint32_t>(targetLine) : user.m_macros.m_activeSlot
        };

        session.close();
        user.m_mode = Mode::Normal;
        scratchPreview.clear();

        if (isMacroSelection)
        {
            user.m_macros.m_activeSlot = selectedSlot;
            const MultiCommand macroCmd{ Action::ExecuteMacro, Operator::None, 1U, 0 };
            user.m_macros.m_lastAction = macroCmd;
            bool ignoredRunning{ true };
            executeEditorCommand(compositor, macroCmd, ignoredRunning, scratchPreview);
            return;
        }

        if (targetPath.empty()) return;

        Window& win{ ws.getActiveWindow() };
        Buffer& oldBuf{ win.getDocument() };
        ws.commitEditCapture(oldBuf);
        saveBufferViewport(oldBuf, win);

        Buffer* buf{ ws.findBufferByPath(targetPath) };
        if (!buf)
        {
            if (targetPath == ws.getDefaultBuffer().m_filePath)
            {
                buf = &ws.getDefaultBuffer();
            }
            else
            {
                buf = &ws.createBuffer(targetPath);
                loadFileIntoBuffer(*buf, targetPath);
                ws.anchorBufferHistory(*buf, true);
            }
        }
        if (buf->m_isDirty) ws.highlightBuffer(*buf);

        user.syncTagsWithBuffers(ws.m_openBuffers, &ws.getDefaultBuffer());
        win.setDocument(*buf);

        if (targetLine > 0ULL)
        {
            uint32_t curLine{ 1U };
            size_t idx{ 0ULL };
            const size_t total{ buf->m_data.logicalSize() };
            while (idx < total && curLine < targetLine)
            {
                if (buf->m_data[idx] == '\n') ++curLine;
                ++idx;
            }
            win.m_cursorIndex = idx;
            buf->m_data.moveCursor(idx);
            win.m_preferredColumn = getCursorVisualColumn(*buf, win.m_cursorIndex);

            if (win.m_height > 0U)
            {
                uint32_t totalLines{ curLine };
                for (size_t i{ idx }; i < total; ++i)
                {
                    if (buf->m_data[i] == '\n') ++totalLines;
                }

                const uint32_t visibleRows{ (win.m_height > 1U) ? (win.m_height - 1U) : 1U };
                const uint32_t targetRow{ curLine - 1U };
                const uint32_t halfRows{ visibleRows / 2U };
                const uint32_t centered{ (targetRow > halfRows) ? (targetRow - halfRows) : 0U };
                const uint32_t maxScroll{ (totalLines > visibleRows) ? (totalLines - visibleRows) : 0U };
                win.m_scrollOffset = std::min(centered, maxScroll);
                return;
            }
        }

        win.snapScrollOffset(win.m_cursorIndex);
    }

    void handleMenuCommand(Compositor& compositor, const MultiCommand& cmd, Buffer& scratchPreview)
    {
        User& user{ compositor.getUser() };
        Workspace& ws{ compositor.getActiveWorkspace() };

        if (compositor.m_graphMenuOpen)
        {
            GraphMenuModel& menu{ compositor.m_graphMenu };

            if (menu.m_filterMode)
            {
                if (cmd.m_action == Action::Escape || cmd.m_action == Action::Enter || cmd.m_action == Action::InsertNewline)
                {
                    menu.m_filterMode = false;
                }
                else if (cmd.m_action == Action::InsertChar && cmd.m_targetChar != 0)
                {
                    appendQueryCodepoint(menu.m_fileFilterQuery, cmd.m_targetChar);
                    populateFromHistoryGraph(menu, ws.m_history, ws.historyKeyFor(ws.getActiveWindow().getDocument()));
                    refreshGraphMenuPreview(compositor);
                }
                else if (cmd.m_action == Action::InsertBackspace && !menu.m_fileFilterQuery.empty())
                {
                    backspaceQueryCodepoint(menu.m_fileFilterQuery);
                    populateFromHistoryGraph(menu, ws.m_history, ws.historyKeyFor(ws.getActiveWindow().getDocument()));
                    refreshGraphMenuPreview(compositor);
                }
                return;
            }
            
            if (handleGraphMenuPreviewNavigation(compositor, menu, user, cmd, scratchPreview))
            {
            	return;
           	}

            if (cmd.m_action == Action::SearchBuffer || cmd.m_action == Action::InsertMode)
            {
                menu.m_filterMode = true;
                return;
            }

            if (cmd.m_action == Action::Escape || cmd.m_action == Action::Quit)
            {
                compositor.closeGraphMenu();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();
                return;
            }

            const char mappedKey{ mapGraphMenuAction(cmd.m_action) };
            if (mappedKey == '\0') return;

            const GraphMenuActionRequest req{ handleGraphMenuKey(menu, mappedKey) };
            if (req.m_op == GraphOp::Close)
            {
                compositor.closeGraphMenu();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();
                return;
            }

            if (menu.m_backend == GraphBackend::LocalHistory &&
                req.m_op != GraphOp::None &&
                req.m_op != GraphOp::TogglePreviewMode)
            {
                const std::string& targetKey{ req.m_fileKey.empty() ? menu.m_fileKey : req.m_fileKey };
                Buffer* targetBuf{ ws.findBufferByPath(targetKey) };
                if (!targetBuf && targetKey == ws.getDefaultBuffer().m_filePath)
                {
                    targetBuf = &ws.getDefaultBuffer();
                }
                if (!targetBuf)
                {
                    targetBuf = &ws.getActiveWindow().getDocument();
                }

                const std::string currentText{ targetBuf->m_data.toString() };
                if (!targetBuf->m_filePath.empty() && targetBuf->m_filePath[0] != '[')
                {
                    ws.m_history.verifyOrDiscardExternalChanges(targetKey, currentText, std::filesystem::path{ targetBuf->m_filePath });
                }

                if (auto updated{ executeHistoryGraphAction(menu, ws.m_history, req, currentText) })
                {
                    targetBuf->replaceText(*updated);
                    ws.autoSaveBuffer(*targetBuf);
                    ws.reconcileCursors();
                    user.syncTagsWithBuffers(ws.m_openBuffers, &ws.getDefaultBuffer());
                }
            }

            refreshGraphMenuPreview(compositor);
            return;
        }

        MenuSession& session{ compositor.getActiveMenu() };
        if (handleMenuPreviewNavigation(compositor, session, user, cmd, scratchPreview))
        {
            return;
        }

        if (isReplaceMenuSource(session))
        {
            handleReplaceMenuCommand(compositor, cmd, scratchPreview);
            return;
        }

        MenuModel& model{ session.m_model };
        if (stepMenuSelection(model, cmd.m_action))
        {
            model.resetPreviewScroll();
            refreshPreviewForMenu(compositor, scratchPreview);
            return;
        }

        if (cmd.m_action == Action::Enter || cmd.m_action == Action::InsertNewline)
        {
            acceptActiveMenu(compositor, scratchPreview);
            return;
        }

        if (cmd.m_action == Action::Escape)
        {
            if (model.m_mode == InputMode::Insert)
            {
                model.m_mode = InputMode::Normal;
            }
            else
            {
                saveCodeAnalysisViewState(session, compositor.m_analysisMenuState);
                session.close();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();
            }
            return;
        }

        if (model.m_mode == InputMode::Normal)
        {
            if (cmd.m_action == Action::InsertMode ||
                cmd.m_action == Action::InsertModeAppend ||
                cmd.m_action == Action::SearchBuffer)
            {
                model.m_mode = InputMode::Insert;
            }
            else if (cmd.m_action == Action::DeleteAtCursor &&
                     std::holds_alternative<FindBufferSource>(session.m_source))
            {
                closeSelectedFindBuffer(compositor, session, scratchPreview);
            }
            else if (handleAiMenuAction(compositor, cmd, scratchPreview))
            {
                return;
            }
            else if (cmd.m_action == Action::Quit)
            {
                saveCodeAnalysisViewState(session, compositor.m_analysisMenuState);
                session.close();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();
            }
            return;
        }

        if (cmd.m_action == Action::InsertChar && cmd.m_targetChar == U'\t' &&
            std::holds_alternative<NewFileSource>(session.m_source))
        {
            completeNewFileQuery(session);
            return;
        }

        if (cmd.m_action == Action::InsertChar && cmd.m_targetChar != 0)
        {
            appendQueryCodepoint(model.m_query, cmd.m_targetChar);
            model.m_selectedIndex = 0ULL;
            model.m_scrollOffset = 0ULL;
            model.resetPreviewScroll();
            session.setQuery(model.m_query);
            refreshPreviewForMenu(compositor, scratchPreview);
        }
        else if (cmd.m_action == Action::InsertBackspace && !model.m_query.empty())
        {
            backspaceQueryCodepoint(model.m_query);
            model.m_selectedIndex = 0ULL;
            model.m_scrollOffset = 0ULL;
            model.resetPreviewScroll();
            session.setQuery(model.m_query);
            refreshPreviewForMenu(compositor, scratchPreview);
        }
    }
}