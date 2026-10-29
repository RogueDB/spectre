#include "replace_workflow.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "command_utilities.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] Buffer* resolveTargetBuffer(Workspace& ws, const std::string& targetPath)
        {
            if (targetPath.empty() || targetPath == "[No Name]")
            {
                return &ws.getActiveWindow().getDocument();
            }
            if (Buffer* openBuf{ ws.findBufferByPath(targetPath) })
            {
                return openBuf;
            }
            if (targetPath == ws.getDefaultBuffer().m_filePath)
            {
                return &ws.getDefaultBuffer();
            }
            return nullptr;
        }

        void updateReplaceMenuPreview(Compositor& compositor, Buffer& scratchPreview)
        {
            if (refreshReplacePreview(compositor, scratchPreview)) return;

            MenuModel& model{ compositor.getActiveMenu().m_model };
            const MenuOption* sel{ model.selectedOption() };
            if (sel && !sel->m_targetPath.empty())
            {
                previewTargetPath(compositor.getActiveWorkspace(), model, sel->m_targetPath, scratchPreview);
                return;
            }
            model.m_previewBuffer = nullptr;
        }
    } // namespace

    bool isReplaceMenuSource(const MenuSession& session) noexcept
    {
        return std::holds_alternative<ReplaceInBufferSource>(session.m_source) ||
               std::holds_alternative<ReplaceInBuffersSource>(session.m_source) ||
               std::holds_alternative<ReplaceInFilesSource>(session.m_source);
    }

    void openReplaceMenu(
        Compositor& compositor,
        User& user,
        MenuSession& session,
        ActiveMenuSource source,
        Buffer& scratchPreview)
    {
        compositor.closeGraphMenu();
        session.close();
        session.m_source = std::move(source);
        session.m_model.configureDualInput("Source", "Target");
        session.refresh();
        updateReplaceMenuPreview(compositor, scratchPreview);
        user.m_mode = Mode::Menu;
    }

    void toggleReplaceSelection(MenuSession& session)
    {
        if (session.m_model.toggleOptionAtSelection())
        {
            session.refresh();
        }
    }

    void applyReplacementsToText(
        std::string& text,
        const std::vector<const ReplaceMatchItem*>& enabledItems,
        const std::string_view replacement)
    {
        if (enabledItems.empty()) return;

        std::vector<const ReplaceMatchItem*> sorted{ enabledItems };
        std::sort(sorted.begin(), sorted.end(), [](const ReplaceMatchItem* a, const ReplaceMatchItem* b) {
            return a->m_byteOffset > b->m_byteOffset;
        });

        for (const ReplaceMatchItem* item : sorted)
        {
            if (item->m_byteOffset <= text.size())
            {
                const size_t len{ std::min(item->m_matchLength, text.size() - item->m_byteOffset) };
                text.replace(item->m_byteOffset, len, replacement);
            }
        }
    }

    void executeReplaceWorkflow(Compositor& compositor, MenuSession& session, Workspace& ws, User& user)
    {
        compositor;
        MenuModel& model{ session.m_model };
        const std::string_view source{ model.sourceValue() };
        const std::string_view target{ model.targetValue() };
        if (source.empty() || model.m_replaceMatches.empty()) return;

        std::vector<std::string> orderedTargets{};
        for (const ReplaceMatchItem& item : model.m_replaceMatches)
        {
            if (item.m_enabled &&
                std::find(orderedTargets.begin(), orderedTargets.end(), item.m_targetPath) == orderedTargets.end())
            {
                orderedTargets.push_back(item.m_targetPath);
            }
        }

        const bool isFilesReplace{ std::holds_alternative<ReplaceInFilesSource>(session.m_source) };

        for (const std::string& targetPath : orderedTargets)
        {
            std::vector<const ReplaceMatchItem*> targetItems{};
            for (const ReplaceMatchItem& item : model.m_replaceMatches)
            {
                if (item.m_enabled && item.m_targetPath == targetPath)
                {
                    targetItems.push_back(&item);
                }
            }
            if (targetItems.empty()) continue;

            Buffer* openBuf{ resolveTargetBuffer(ws, targetPath) };
            if (openBuf)
            {
                const std::string beforeText{ openBuf->m_data.toString() };
                std::string text{ beforeText };
                applyReplacementsToText(text, targetItems, target);

                const size_t clampedCursor{ std::min(openBuf->m_data.prefix().size(), text.size()) };
                openBuf->replaceText(text);
                openBuf->m_data.moveCursor(clampedCursor);
                ws.commitBufferChange(*openBuf, beforeText, { 'r', 'p' });

                Window& activeWin{ ws.getActiveWindow() };
                if (&activeWin.getDocument() == openBuf && activeWin.m_cursorIndex > text.size())
                {
                    activeWin.m_cursorIndex = text.size();
                    finalizeCursorAndScroll(*openBuf, activeWin);
                }

                if (isFilesReplace && !targetPath.empty() && targetPath != "[No Name]")
                {
                    writeTextToDisk(targetPath, text);
                    openBuf->m_modified = false;
                }
            }
            else if (isFilesReplace)
            {
                Buffer diskBuf{};
                loadFileIntoBuffer(diskBuf, targetPath);
                std::string text{ diskBuf.m_data.toString() };
                applyReplacementsToText(text, targetItems, target);
                writeTextToDisk(targetPath, text);
            }
        }

        user.syncTagsWithBuffers(ws.m_openBuffers, &ws.getDefaultBuffer());
    }

    bool refreshReplacePreview(Compositor& compositor, Buffer& scratchPreview)
    {
        MenuSession& session{ compositor.getActiveMenu() };
        MenuModel& model{ session.m_model };
        if (!isReplaceMenuSource(session) || !model.m_focusInOptions || model.m_selectedIndex < 1ULL)
        {
            return false;
        }

        const size_t matchIdx{ model.m_selectedIndex - 1ULL };
        if (matchIdx >= model.m_replaceMatches.size()) return false;

        const ReplaceMatchItem& selectedMatch{ model.m_replaceMatches[matchIdx] };
        Workspace& ws{ compositor.getActiveWorkspace() };
        ensureDefaultHelpPopulated(ws);

        std::string previewText{};
        if (Buffer* sourceBuf{ resolveTargetBuffer(ws, selectedMatch.m_targetPath) })
        {
            previewText = sourceBuf->m_data.toString();
        }
        else if (!selectedMatch.m_targetPath.empty())
        {
            Buffer diskBuf{};
            loadFileIntoBuffer(diskBuf, selectedMatch.m_targetPath);
            previewText = diskBuf.m_data.toString();
        }

        std::vector<const ReplaceMatchItem*> previewItems{};
        for (const ReplaceMatchItem& item : model.m_replaceMatches)
        {
            if (item.m_targetPath == selectedMatch.m_targetPath &&
                (item.m_enabled || item.m_byteOffset == selectedMatch.m_byteOffset))
            {
                previewItems.push_back(&item);
            }
        }

        const std::string_view replacement{ model.targetValue() };
        applyReplacementsToText(previewText, previewItems, replacement);

        int64_t deltaBeforeSelected{ 0LL };
        for (const ReplaceMatchItem* item : previewItems)
        {
            if (item->m_byteOffset < selectedMatch.m_byteOffset)
            {
                deltaBeforeSelected += static_cast<int64_t>(replacement.size()) - static_cast<int64_t>(item->m_matchLength);
            }
        }

        scratchPreview.clear();
        scratchPreview.setFilePath(
            selectedMatch.m_targetPath.empty() ? "[No Name]" : selectedMatch.m_targetPath);
        scratchPreview.m_data.insert(previewText);

        const int64_t shifted{ static_cast<int64_t>(selectedMatch.m_byteOffset) + deltaBeforeSelected };
        const size_t clamped{
            std::min(shifted > 0LL ? static_cast<size_t>(shifted) : size_t{ 0 }, scratchPreview.m_data.logicalSize())
        };
        scratchPreview.m_data.moveCursor(clamped);
        scratchPreview.m_isDirty = false;
        ws.highlightBuffer(scratchPreview);
        scratchPreview.m_modified = false;

        model.m_previewBuffer = &scratchPreview;
        model.m_highlightTargetLineBg = true;
        model.m_showPreview = true;
        return true;
    }

    void handleReplaceMenuCommand(
        Compositor& compositor,
        const MultiCommand& cmd,
        Buffer& scratchPreview)
    {
        User& user{ compositor.getUser() };
        MenuSession& session{ compositor.getActiveMenu() };
        MenuModel& model{ session.m_model };

        auto closeMenu = [&]()
        {
            session.close();
            user.m_mode = Mode::Normal;
            scratchPreview.clear();
        };

        if (stepMenuSelection(model, cmd.m_action))
        {
            updateReplaceMenuPreview(compositor, scratchPreview);
            return;
        }

        if (cmd.m_action == Action::Escape)
        {
            if (model.retreatDualInputFocus())
            {
                session.refresh();
                updateReplaceMenuPreview(compositor, scratchPreview);
            }
            else
            {
                closeMenu();
            }
            return;
        }

        if (cmd.m_action == Action::Enter || cmd.m_action == Action::InsertNewline)
        {
            if (model.advanceDualInputFocus())
            {
                session.refresh();
                updateReplaceMenuPreview(compositor, scratchPreview);
            }
            else
            {
                executeReplaceWorkflow(compositor, session, compositor.getActiveWorkspace(), user);
                closeMenu();
            }
            return;
        }

        if (cmd.m_action == Action::InsertModeNewLine)
        {
            if (model.insertActiveInputNewline())
            {
                session.refresh();
                updateReplaceMenuPreview(compositor, scratchPreview);
            }
            return;
        }

        if (model.m_focusInOptions || model.m_mode == InputMode::Normal)
        {
            if (cmd.m_action == Action::DeleteAtCursor)
            {
                toggleReplaceSelection(session);
                updateReplaceMenuPreview(compositor, scratchPreview);
            }
            else if (cmd.m_action == Action::Quit)
            {
                closeMenu();
            }
            return;
        }

        const bool modified{
            (cmd.m_action == Action::InsertChar && model.appendActiveInputChar(cmd.m_targetChar)) ||
            (cmd.m_action == Action::InsertBackspace && model.backspaceActiveInputChar())
        };
        if (modified)
        {
            model.m_selectedIndex = 0ULL;
            session.refresh();
            updateReplaceMenuPreview(compositor, scratchPreview);
        }
    }
}
