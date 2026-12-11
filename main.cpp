#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "actor/input.h"
#include "commands/editor_commands.h"
#include "commands/menu_dispatch.h"
#include "compositor/compositor.h"
#include "compositor/session.h"
#include "platform/terminal.h"

namespace
{
    constexpr std::chrono::milliseconds kAnalysisIdleDelay{ 750 };

    [[nodiscard]] constexpr bool canExecuteWithoutUserLease(const rogue::Action action) noexcept
    {
        return action == rogue::Action::Quit ||
               action == rogue::Action::RequestLease ||
               action == rogue::Action::AgentTerminate ||
               action == rogue::Action::AgentConfirm ||
               action == rogue::Action::AgentDeny ||
               action == rogue::Action::AgentReviewPanel ||
               action == rogue::Action::AgentSettings;
    }

    void ensureWorkspaceIndexed(rogue::Workspace& ws)
    {
        if (ws.backgroundIndexer().workspaceRoot().empty())
        {
            ws.startSymbolIndexing(ws.activeDirectory());
        }
    }

    [[nodiscard]] bool hasAnyTerminalBuffer(const rogue::Compositor& compositor) noexcept
    {
        for (const auto& wsPtr : compositor.m_workspaces)
        {
            if (!wsPtr) continue;
            for (const rogue::Buffer* buf : wsPtr->m_openBuffers)
            {
                if (buf && buf->isTerminalBuffer()) return true;
            }
        }
        return false;
    }

    void bulkInsertPasteChunk(rogue::Compositor& compositor, const std::string_view rawChunk)
    {
        if (rawChunk.empty()) return;

        rogue::Workspace& ws{ compositor.getActiveWorkspace() };
        if (!ws.getLease().canUserEdit())
        {
            ws.requestUserControl();
            return;
        }

        rogue::Window& win{ ws.getActiveWindow() };
        rogue::Buffer& buf{ win.getDocument() };
        if (buf.isTerminalBuffer())
        {
            (void)ws.sendTerminalText(buf, rawChunk);
            return;
        }

        if (ws.isCompletionPopupActive()) ws.dismissCompletionPopup();
        if (!ws.m_pendingEdit.m_active || ws.m_pendingEdit.m_buffer != &buf)
        {
            ws.beginEditCapture(buf, static_cast<uint32_t>(win.m_cursorIndex), { 'i' });
        }

        std::string normalized;
        normalized.reserve(rawChunk.size());
        for (size_t i{ 0ULL }; i < rawChunk.size(); ++i)
        {
            const unsigned char ch{ static_cast<unsigned char>(rawChunk[i]) };
            if (ch == '\r')
            {
                normalized.push_back('\n');
                if ((i + 1ULL) < rawChunk.size() && rawChunk[i + 1ULL] == '\n') ++i;
            }
            else if (ch == '\n' || ch == '\t' || ch >= 0x20U)
            {
                if (ch != 0x7FU) normalized.push_back(static_cast<char>(ch));
            }
        }

        if (normalized.empty()) return;

        const size_t pos{ std::min(win.m_cursorIndex, buf.m_data.logicalSize()) };
        buf.m_data.moveCursor(pos);
        buf.m_data.insert(normalized);
        win.m_cursorIndex = pos + normalized.size();
        buf.m_data.moveCursor(win.m_cursorIndex);
        buf.recordEditDelta(pos, 0ULL, normalized.size());
        buf.markModified();
    }
}

int main(int argc, char* argv[])
{
    std::optional<bool> cliSwapCaps{ std::nullopt };
    for (int i{ 1 }; i < argc; ++i)
    {
        const std::string_view arg{ argv[i] };
        if (arg == "--swap-caps")
        {
            cliSwapCaps = true;
        }
        else if (arg == "--no-swap")
        {
            cliSwapCaps = false;
        }
    }

    rogue::TerminalGuard termGuard;
    termGuard.enable();

    rogue::Compositor compositor{};
    rogue::Buffer scratchPreview{};
    compositor.getActiveWorkspace().populateDefaultHelpBuffer();

    rogue::Session session{ rogue::Session::kDefaultFileName };
    const rogue::SessionLoadResult loadResult{ session.load(compositor) };

    if (cliSwapCaps.has_value())
    {
        session.m_swapCapsEsc = *cliSwapCaps;
    }
    if (session.m_swapCapsEsc)
    {
        termGuard.enableCapsEscSwap();
    }

    rogue::Workspace& initWs{ compositor.getActiveWorkspace() };
    if (initWs.getDefaultBuffer().m_data.empty())
    {
        initWs.populateDefaultHelpBuffer();
    }
    compositor.getUser().syncTagsWithBuffers(initWs.m_openBuffers, &initWs.getDefaultBuffer());

    for (const auto& wsPtr : compositor.m_workspaces)
    {
        if (wsPtr)
        {
            ensureWorkspaceIndexed(*wsPtr);
        }
    }

    compositor.startAsyncRepoAnalysis();

    if (!loadResult.m_warnings.empty())
    {
        rogue::Session::presentWarningsPopup(compositor, loadResult.m_warnings);
    }

    rogue::TerminalSize size{ rogue::queryTerminalSize() };
    compositor.resize(size.rows, size.cols);
    compositor.getActiveWorkspace().calculateLayout(
        0U, compositor.contentTopRow(), compositor.m_columns, compositor.contentHeight());
    compositor.getActiveWorkspace().renderWindows();
    compositor.compositeAndPresent();

    bool needsRender{ false };
    bool running{ true };
    std::array<char, 4096> inputBuffer{};
    std::string pendingInput{};
    auto lastInputTime{ std::chrono::steady_clock::now() };

    while (running)
    {
        if (rogue::consumeWindowResized())
        {
            const rogue::TerminalSize currentSize{ rogue::queryTerminalSize() };
            if (currentSize.rows != size.rows || currentSize.cols != size.cols)
            {
                size = currentSize;
                compositor.resize(size.rows, size.cols);
                needsRender = true;
            }
        }

        const int readTimeoutMs{
            (!needsRender &&
             !compositor.getUser().m_input.isInBracketedPaste() &&
             !compositor.getRepoAnalysis().m_dirty &&
             !compositor.isRepoAnalysisRunning() &&
             !hasAnyTerminalBuffer(compositor) &&
             !(compositor.getActiveWorkspace().getLease().canAgentEdit() && compositor.getActiveWorkspace().getAgent()))
                ? 250
                : 16
        };

        const size_t bytesRead{ rogue::readTerminalBytes(inputBuffer.data(), inputBuffer.size(), readTimeoutMs) };
        if (bytesRead > 0ULL)
        {
            lastInputTime = std::chrono::steady_clock::now();
            pendingInput.append(inputBuffer.data(), bytesRead);
            std::string_view sequence{ pendingInput };
            rogue::User& user{ compositor.getUser() };

            while (!sequence.empty() && running)
            {
                if (sequence.size() < 6ULL && sequence[0] == '\x1B')
                {
                    constexpr std::string_view kPasteStart{ "\033[200~" };
                    constexpr std::string_view kPasteEnd{ "\033[201~" };
                    if (kPasteStart.starts_with(sequence) || kPasteEnd.starts_with(sequence))
                    {
                        break;
                    }
                }

                if (user.m_input.isInBracketedPaste() &&
                    user.m_mode == rogue::Mode::Insert &&
                    !compositor.getActiveWorkspace().getActiveWindow().hasMultipleCursors())
                {
                    constexpr std::string_view kPasteEnd{ "\033[201~" };
                    const size_t endPos{ sequence.find(kPasteEnd) };
                    if (endPos != std::string_view::npos)
                    {
                        if (endPos > 0ULL)
                        {
                            bulkInsertPasteChunk(compositor, sequence.substr(0ULL, endPos));
                            sequence.remove_prefix(endPos);
                            needsRender = true;
                        }
                    }
                    else
                    {
                        size_t safeLen{ sequence.size() };
                        const size_t tailCheck{ std::min<size_t>(sequence.size(), kPasteEnd.size() - 1ULL) };
                        for (size_t k{ tailCheck }; k > 0ULL; --k)
                        {
                            if (kPasteEnd.starts_with(sequence.substr(sequence.size() - k)))
                            {
                                safeLen = sequence.size() - k;
                                break;
                            }
                        }

                        if (safeLen > 0ULL)
                        {
                            bulkInsertPasteChunk(compositor, sequence.substr(0ULL, safeLen));
                            sequence.remove_prefix(safeLen);
                            needsRender = true;
                        }
                        break;
                    }
                }

                rogue::Mode effectiveMode{ user.m_mode };
                if (user.m_mode == rogue::Mode::Menu)
                {
                    if (compositor.m_graphMenuOpen)
                    {
                        effectiveMode = compositor.m_graphMenu.m_filterMode ? rogue::Mode::Insert : rogue::Mode::Menu;
                    }
                    else
                    {
                        effectiveMode = (compositor.getActiveMenu().m_model.m_mode == rogue::InputMode::Insert)
                            ? rogue::Mode::Insert
                            : rogue::Mode::Normal;
                    }
                }

                const size_t prevSize{ sequence.size() };
                const rogue::MultiCommand command{ user.m_input.parse(sequence, effectiveMode) };

                if (command.m_action == rogue::Action::Quit)
                {
                    user.m_macros.stopRecording();
                    needsRender = true;
                }

                if (command.m_action != rogue::Action::None)
                {
                    needsRender = true;
                    if (user.m_mode == rogue::Mode::Menu)
                    {
                        rogue::handleMenuCommand(compositor, command, scratchPreview);
                    }
                    else
                    {
                        rogue::Workspace& ws{ compositor.getActiveWorkspace() };
                        if (ws.getLease().canUserEdit() || canExecuteWithoutUserLease(command.m_action))
                        {
                            rogue::executeEditorCommand(compositor, command, running, scratchPreview);
                        }
                        else
                        {
                            ws.requestUserControl();
                        }
                    }
                }

                if (sequence.size() == prevSize)
                {
                    sequence.remove_prefix(1ULL);
                }
            }

            pendingInput.assign(sequence.data(), sequence.size());
        }

        // Re-fetch active workspace after input handling (commands may have created/closed/switched workspaces)
        rogue::Workspace& activeWorkspace{ compositor.getActiveWorkspace() };
        ensureWorkspaceIndexed(activeWorkspace);

        if (activeWorkspace.getLease().canAgentEdit() && activeWorkspace.getAgent())
        {
            rogue::Agent* agent{ activeWorkspace.getAgent() };
            if (activeWorkspace.getLease().isReturnRequested() || !agent->hasPendingWork())
            {
                activeWorkspace.completeAgentHandBack();
            }
            else
            {
                agent->stepOneEdit();
            }
            needsRender = true;
        }

        if (!compositor.getUser().m_input.isInBracketedPaste())
        {
            for (auto& wsPtr : compositor.m_workspaces)
            {
                if (wsPtr && wsPtr->pollTerminals())
                {
                    needsRender = true;
                }
            }

            if (compositor.pollAsyncRepoAnalysis())
            {
                needsRender = true;
            }

            if (bytesRead == 0ULL &&
                compositor.getRepoAnalysis().m_dirty &&
                !compositor.isRepoAnalysisRunning())
            {
                const auto now{ std::chrono::steady_clock::now() };
                if ((now - lastInputTime) >= kAnalysisIdleDelay)
                {
                    compositor.startAsyncRepoAnalysis();
                }
            }

            session.tickAutosave(compositor);
            if (needsRender)
            {
                compositor.getActiveWorkspace().renderWindows();
                compositor.compositeAndPresent();
                needsRender = false;
            }
        }
    }

    for (const auto& wsPtr : compositor.m_workspaces)
    {
        if (!wsPtr) continue;
        if (wsPtr->m_pendingEdit.m_active && wsPtr->m_pendingEdit.m_buffer)
        {
            wsPtr->commitEditCapture(*wsPtr->m_pendingEdit.m_buffer);
        }
        wsPtr->autoSaveAllBuffers();
        (void)rogue::Session::saveWorkspace(*wsPtr);
    }

    (void)session.save(compositor);
    return 0;
}