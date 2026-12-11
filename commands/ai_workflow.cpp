#include "commands/ai_workflow.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "commands/command_utilities.h"
#include "commands/menu_dispatch.h"
#include "compositor/session.h"

namespace rogue
{
    namespace
    {
        void setScratchText(Buffer& scratch, std::string_view title, std::string_view text)
        {
            scratch.clear();
            scratch.setFilePath(title);
            if (!text.empty())
            {
                scratch.m_data.insert(text);
            }
            scratch.m_data.moveCursor(0ULL);
            scratch.m_language = Language::None;
            scratch.m_isDirty = false;
            scratch.m_modified = false;
        }

        [[nodiscard]] std::vector<std::string> splitWarningLines(
            const std::string_view text,
            const std::string_view prefix = {},
            const size_t maxWidth = 76ULL)
        {
            std::vector<std::string> lines{};
            size_t start{ 0ULL };
            bool firstLine{ true };

            while (start <= text.size())
            {
                const size_t nl{ text.find('\n', start) };
                std::string_view raw{
                    (nl == std::string_view::npos) ? text.substr(start) : text.substr(start, nl - start)
                };
                if (!raw.empty() && raw.back() == '\r')
                {
                    raw.remove_suffix(1ULL);
                }
                if (!raw.empty())
                {
                    std::string full{
                        (firstLine && !prefix.empty())
                            ? (std::string{ prefix } + std::string{ raw })
                            : std::string{ raw }
                    };
                    firstLine = false;

                    for (size_t pos{ 0ULL }; pos < full.size(); )
                    {
                        if (full.size() - pos <= maxWidth)
                        {
                            lines.emplace_back(full.substr(pos));
                            break;
                        }
                        size_t cut{ full.rfind(' ', pos + maxWidth) };
                        if (cut == std::string::npos || cut <= pos)
                        {
                            cut = pos + maxWidth;
                        }
                        lines.emplace_back(full.substr(pos, cut - pos));
                        pos = (cut < full.size() && full[cut] == ' ') ? (cut + 1ULL) : cut;
                    }
                }
                if (nl == std::string_view::npos) break;
                start = nl + 1ULL;
            }

            if (lines.empty())
            {
                lines.emplace_back(
                    prefix.empty() ? std::string{ "LLM operation failed" }
                                   : (std::string{ prefix } + "LLM operation failed"));
            }
            return lines;
        }

        void openAiMenu(
            Compositor& compositor,
            User& user,
            ActiveMenuSource source,
            const InputMode inputMode,
            const bool showPreview,
            Buffer& scratchPreview)
        {
            Workspace& ws{ compositor.getActiveWorkspace() };
            ws.dismissCompletionPopup();
            compositor.closeGraphMenu();

            MenuSession& s{ compositor.getActiveMenu() };
            s.close();
            s.m_source = std::move(source);
            s.m_model.m_mode = inputMode;
            s.refresh();
            if (showPreview)
            {
                s.m_model.m_showPreview = true;
                refreshPreviewForMenu(compositor, scratchPreview);
            }
            user.m_mode = Mode::Menu;
        }

        void openAiSettingsMenu(
            Compositor& compositor,
            Workspace& ws,
            User& user,
            Buffer& scratchPreview,
            std::string statusNote = {},
            const size_t restoreIndex = 0ULL)
        {
            AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
            openAiMenu(
                compositor,
                user,
                AiSettingsSource{ mgr.config(), std::move(statusNote), compositor.getLlmClient().isReady() },
                InputMode::Normal,
                true,
                scratchPreview);

            MenuSession& s{ compositor.getActiveMenu() };
            s.m_model.m_selectedIndex = restoreIndex;
            s.m_model.clampSelection();
            refreshPreviewForMenu(compositor, scratchPreview);
        }

        void handleLlmInitFailure(
            Compositor& compositor,
            Workspace& ws,
            User& user,
            Buffer& scratchPreview,
            const std::string& initErr)
        {
            AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
            if (mgr.config().m_llm.m_modelPath.empty())
            {
                openAiSettingsMenu(compositor, ws, user, scratchPreview, initErr, 0ULL);
            }
            else
            {
                Session::presentWarningsPopup(
                    compositor,
                    splitWarningLines(initErr, "LLM load failed: "));
            }
        }

        [[nodiscard]] bool llmEngineConfigChanged(
            const LlmEngineConfig& a,
            const LlmEngineConfig& b) noexcept
        {
            return a.m_modelPath != b.m_modelPath ||
                   a.m_maxContextTokens != b.m_maxContextTokens ||
                   a.m_threads != b.m_threads ||
                   a.m_gpuLayers != b.m_gpuLayers;
        }

        [[nodiscard]] std::vector<GraphRagSymbol> collectGraphRagSymbols(const Workspace& ws)
        {
            std::vector<GraphRagSymbol> out{};
            const std::vector<IndexedSymbol> syms{ ws.symbolIndex().getAllSymbols() };
            out.reserve(syms.size());
            for (const IndexedSymbol& s : syms)
            {
                out.push_back(GraphRagSymbol{
                    s.m_name,
                    formatSymbolLookupPreview(s),
                    s.m_filePath,
                    static_cast<uint32_t>(s.m_lineNumber)
                });
            }
            return out;
        }

        [[nodiscard]] GraphRagPacket buildCursorGraphRagPacket(
            Compositor& compositor,
            Workspace& ws,
            const Buffer& buf,
            const Window& win)
        {
            AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
            const std::string sourceText{ buf.m_data.toString() };
            const std::vector<GraphRagSymbol> symbols{ collectGraphRagSymbols(ws) };
            const TSLanguage* tsLang{ Workspace::resolveTreeSitterLanguage(buf.m_language) };
            const std::string rootDir{ ws.activeDirectory().empty() ? "." : ws.activeDirectory() };

            std::optional<GraphRagFileMetrics> liveMetrics{};
            const RepoAnalysisState& repoState{ compositor.getRepoAnalysis() };
            if (repoState.m_valid && !buf.m_filePath.empty())
            {
                if (const FileAnalysisResult* cached{ repoState.findFile(buf.m_filePath) })
                {
                    liveMetrics = buildGraphRagFileMetrics(*cached, repoState.m_result.m_violations, rootDir);
                }
            }

            // Fallback: analyze the active buffer on demand if repo analysis hasn't indexed it yet
            if (!liveMetrics.has_value() && tsLang && !sourceText.empty())
            {
                std::vector<FileAnalysisResult> single{};
                single.push_back(analyzeSource(buf.m_filePath, sourceText, tsLang, repoState.m_config));
                const RepoAnalysisResult agg{ aggregateRepoAnalysis(std::move(single), repoState.m_config) };
                if (!agg.m_files.empty())
                {
                    liveMetrics = buildGraphRagFileMetrics(agg.m_files.front(), agg.m_violations, rootDir);
                }
            }

            GraphRagRequest req{};
            req.m_source = sourceText;
            req.m_filePath = buf.m_filePath;
            req.m_cursorOffset = win.m_cursorIndex;
            req.m_tsLanguage = tsLang;
            req.m_contextConfig = mgr.config().m_context;
            req.m_fileMetrics = liveMetrics.has_value() ? &(*liveMetrics) : nullptr;
            req.m_symbols = &symbols;
            req.m_maxTokens = std::max(512U, mgr.config().m_llm.m_maxContextTokens / 4U);
            return buildGraphRagContext(req);
        }

        void showAiResponseBuffer(
            Compositor& compositor,
            Workspace& ws,
            const std::string_view title,
            const std::string_view content)
        {
            Buffer* respBuf{ ws.findBufferByPath(title) };
            if (!respBuf)
            {
                respBuf = &ws.createBuffer(title);
            }
            respBuf->replaceText(content);
            respBuf->m_modified = false;
            respBuf->m_language = Language::None;

            Window& activeWin{ ws.getActiveWindow() };
            if (&activeWin.getDocument() != respBuf)
            {
                Window* splitWin{ ws.splitActiveWindow(SplitDirection::Vertical, *respBuf) };
                if (splitWin)
                {
                    ws.calculateLayout(0U, compositor.contentTopRow(), compositor.m_columns, compositor.contentHeight());
                    ws.setActiveWindow(*splitWin);
                }
                else
                {
                    activeWin.setDocument(*respBuf);
                }
            }

            Window& targetWin{ ws.getActiveWindow() };
            targetWin.m_cursorIndex = 0ULL;
            respBuf->m_data.moveCursor(0ULL);
            targetWin.m_scrollOffset = 0U;
        }

        [[nodiscard]] std::string formatAiSettingPreview(
            const AiSettingsSource& src,
            const AiSettingRowMeta& row)
        {
            std::ostringstream out{};
            out << "Engine: " << (src.m_engineReady ? "READY" : "NOT LOADED") << "\n";
            if (!src.m_statusNote.empty())
            {
                out << "Status: " << src.m_statusNote << "\n";
            }
            out << "\n";

            switch (row.m_kind)
            {
                case AiSettingKind::ModelPath:
                    out << "Path to a GGUF model file.\n"
                        << "Current: " << (src.m_config.m_llm.m_modelPath.empty() ? "(unset)" : src.m_config.m_llm.m_modelPath) << "\n\n"
                        << "Press Enter to browse the filesystem.";
                    break;
                case AiSettingKind::MaxContextTokens:
                    out << "Context window size in tokens (min: 256).\n"
                        << "Lower values (e.g. 4096-8192) reduce KV cache VRAM usage.\n\n"
                        << "Press Enter to edit.";
                    break;
                case AiSettingKind::MaxOutputTokens:
                    out << "Default maximum tokens generated per request (min: 16).\n"
                        << "Press Enter to edit.";
                    break;
                case AiSettingKind::FimWindowBytes:
                    out << "Number of bytes before and after the cursor sent as prefix/suffix for FIM completion (m + c, min: 128).\n"
                        << "Press Enter to edit.";
                    break;
                case AiSettingKind::FimMaxTokens:
                    out << "Maximum tokens generated by a single FIM code completion (m + c, min: 16).\n"
                        << "Press Enter to edit.";
                    break;
                case AiSettingKind::GpuLayers:
                    out << "Number of model layers offloaded to GPU:\n"
                        << "  -1 = offload all layers to GPU\n"
                        << "   0 = CPU only\n"
                        << "   N = offload N layers to GPU (rest spill to RAM)\n\n"
                        << "Press Enter to edit.";
                    break;
                case AiSettingKind::Threads:
                    out << "CPU thread count override (0 = auto).\nPress Enter to edit.";
                    break;
                case AiSettingKind::Temperature:
                    out << "Sampling temperature in [0.0, 2.0]. 0.0 = greedy deterministic.\nPress Enter to edit.";
                    break;
                case AiSettingKind::BaseSystemPrompt:
                    out << "Base system prompt prepended to all Ask, Completion, and Agent sessions.\n\n"
                        << src.m_config.m_baseSystemPrompt << "\n\nPress Enter to edit.";
                    break;
                case AiSettingKind::ContextEnabled:
                case AiSettingKind::ContextAst:
                case AiSettingKind::ContextComplexity:
                case AiSettingKind::ContextDuplicate:
                case AiSettingKind::ContextFunctionDepth:
                case AiSettingKind::ViolationDirectedDiamond:
                case AiSettingKind::ViolationDuplicateCall:
                case AiSettingKind::ViolationPureLinearChain:
                case AiSettingKind::ViolationShortFunction:
                    out << "Opt-in by default; toggle [OFF] to exclude from Spectre-supplied GraphRAG context "
                        << "and static analysis gates.\n\nPress Enter to toggle.";
                    break;
                case AiSettingKind::CommandEntry:
                {
                    const auto it{ src.m_config.m_commands.find(row.m_key) };
                    out << "Named command [" << row.m_key << "] available to roles via allowed_commands.\n"
                        << "Shell line: " << (it != src.m_config.m_commands.end() ? it->second : "") << "\n\n"
                        << "Press Enter to edit.";
                    break;
                }
                case AiSettingKind::RoleInfo:
                {
                    if (const AgentRole* role{ src.m_config.findRole(row.m_key) })
                    {
                        out << "Role: " << role->m_name << "\n"
                            << "System Prompt: " << (role->m_systemPrompt.empty() ? "(base only)" : role->m_systemPrompt) << "\n"
                            << "write_dirs: " << formatTomlStringArray(role->m_writeDirs) << "\n"
                            << "read_dirs:  " << formatTomlStringArray(role->m_readDirs) << "\n"
                            << "deny_dirs:  " << formatTomlStringArray(role->m_denyDirs) << "\n"
                            << "commands:   " << formatTomlStringArray(role->m_allowedCommands) << "\n\n"
                            << "Press Enter to open .spectre/ai.toml in the editor.";
                    }
                    break;
                }
                case AiSettingKind::EditTomlFile:
                    out << "Opens .spectre/ai.toml in a normal editor buffer.\n"
                        << "Changes are validated and hot-reloaded automatically when you save (Esc).";
                    break;
            }
            return out.str();
        }

        [[nodiscard]] bool applyScalarSettingEdit(
            AiConfig& cfg,
            const AiSettingEditSource& src,
            const std::string_view rawValue,
            std::string& outError)
        {
            const std::string_view trimmed{ trimConfigLine(rawValue) };

            auto parseU32 = [&](uint32_t& out, const uint32_t minVal) -> bool
            {
                uint32_t v{ 0U };
                const auto res{ std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), v) };
                if (res.ec != std::errc{} || res.ptr != trimmed.data() + trimmed.size() || v < minVal)
                {
                    outError = "Expected integer >= " + std::to_string(minVal);
                    return false;
                }
                out = v;
                return true;
            };

            switch (src.m_kind)
            {
                case AiSettingKind::MaxContextTokens:
                    return parseU32(cfg.m_llm.m_maxContextTokens, 256U);
                case AiSettingKind::MaxOutputTokens:
                    return parseU32(cfg.m_llm.m_maxOutputTokens, 16U);
                case AiSettingKind::FimWindowBytes:
                    return parseU32(cfg.m_llm.m_fimWindowBytes, 128U);
                case AiSettingKind::FimMaxTokens:
                    return parseU32(cfg.m_llm.m_fimMaxTokens, 16U);
                case AiSettingKind::Threads:
                    return parseU32(cfg.m_llm.m_threads, 0U);
                case AiSettingKind::GpuLayers:
                {
                    int32_t v{ 0 };
                    const auto res{ std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), v) };
                    if (res.ec != std::errc{} || res.ptr != trimmed.data() + trimmed.size() || v < -1)
                    {
                        outError = "Expected integer >= -1 (-1=all GPU, 0=CPU, N=GPU layers)";
                        return false;
                    }
                    cfg.m_llm.m_gpuLayers = v;
                    return true;
                }
                case AiSettingKind::Temperature:
                {
                    const std::string s{ trimmed };
                    char* endPtr{ nullptr };
                    const float v{ std::strtof(s.c_str(), &endPtr) };
                    if (!endPtr || *endPtr != '\0' || v < 0.0f || v > 2.0f)
                    {
                        outError = "Expected float in [0.0, 2.0]";
                        return false;
                    }
                    cfg.m_llm.m_temperature = v;
                    return true;
                }
                case AiSettingKind::BaseSystemPrompt:
                    cfg.m_baseSystemPrompt = std::string{ trimmed };
                    return true;
                case AiSettingKind::CommandEntry:
                    if (!src.m_key.empty()) cfg.m_commands[src.m_key] = std::string{ trimmed };
                    return true;
                default:
                    return false;
            }
        }

        void runAnalysisGateForAgentIfNeeded(
            Compositor& compositor,
            Workspace& ws,
            AgentManager& mgr,
            const uint32_t agentId)
        {
            const AgentSession* session{ mgr.findAgent(agentId) };
            if (!session || session->m_agent.m_modifiedFiles.empty()) return;

            const RepoAnalysisState& repoState{ compositor.getRepoAnalysis() };
            const std::string rootDir{ ws.activeDirectory().empty() ? "." : ws.activeDirectory() };

            GraphRagFileMetrics combinedBefore{};
            GraphRagFileMetrics combinedAfter{};
            bool hasBefore{ false };

            for (const std::string& relPath : session->m_agent.m_modifiedFiles)
            {
                const TSLanguage* lang{ Workspace::resolveTreeSitterLanguageForPath(relPath) };
                if (!lang) continue;

                const std::filesystem::path fullPath{ session->m_agent.m_workspacePath / relPath };
                std::ifstream in{ fullPath, std::ios::binary };
                if (!in.is_open()) continue;
                std::ostringstream ss{};
                ss << in.rdbuf();

                std::vector<FileAnalysisResult> single{};
                single.push_back(analyzeSource(relPath, ss.str(), lang, repoState.m_config));
                const RepoAnalysisResult agg{ aggregateRepoAnalysis(std::move(single), repoState.m_config) };
                if (!agg.m_files.empty())
                {
                    const GraphRagFileMetrics fm{ buildGraphRagFileMetrics(agg.m_files.front(), agg.m_violations, rootDir) };
                    combinedAfter.m_totalComplexity += fm.m_totalComplexity;
                    combinedAfter.m_duplicationPercent = std::max(combinedAfter.m_duplicationPercent, fm.m_duplicationPercent);
                    combinedAfter.m_violations.insert(
                        combinedAfter.m_violations.end(), fm.m_violations.begin(), fm.m_violations.end());
                }

                if (repoState.m_valid)
                {
                    if (const FileAnalysisResult* baseFile{ repoState.findFile(relPath) })
                    {
                        hasBefore = true;
                        const GraphRagFileMetrics baseFm{
                            buildGraphRagFileMetrics(*baseFile, repoState.m_result.m_violations, rootDir)
                        };
                        combinedBefore.m_totalComplexity += baseFm.m_totalComplexity;
                        combinedBefore.m_duplicationPercent = std::max(combinedBefore.m_duplicationPercent, baseFm.m_duplicationPercent);
                        combinedBefore.m_violations.insert(
                            combinedBefore.m_violations.end(), baseFm.m_violations.begin(), baseFm.m_violations.end());
                    }
                }
            }

            (void)mgr.recordAnalysisGate(agentId, hasBefore ? &combinedBefore : nullptr, combinedAfter);
        }
    } // namespace

    bool isAiMenuSource(const MenuSession& session) noexcept
    {
        return std::holds_alternative<AgentAskSource>(session.m_source) ||
               std::holds_alternative<AgentSpawnSource>(session.m_source) ||
               std::holds_alternative<AgentReviewSource>(session.m_source) ||
               std::holds_alternative<AiSettingsSource>(session.m_source) ||
               std::holds_alternative<AiModelPickerSource>(session.m_source) ||
               std::holds_alternative<AiSettingEditSource>(session.m_source);
    }

    bool refreshAiMenuPreview(Compositor& compositor, Buffer& scratchPreview)
    {
        MenuSession& session{ compositor.getActiveMenu() };
        if (!isAiMenuSource(session)) return false;

        MenuModel& model{ session.m_model };
        if (const auto* askSrc{ std::get_if<AgentAskSource>(&session.m_source) })
        {
            const std::string previewText{
                askSrc->m_context.m_promptBlock.empty()
                    ? "(Spectre context disabled or empty)"
                    : askSrc->m_context.m_promptBlock
            };
            setScratchText(scratchPreview, "[GraphRAG Context]", previewText);
            model.m_previewBuffer = &scratchPreview;
            model.m_showPreview = true;
            return true;
        }

        if (const auto* spawnSrc{ std::get_if<AgentSpawnSource>(&session.m_source) })
        {
            std::ostringstream out{};
            if (model.m_selectedIndex < spawnSrc->m_roleKeys.size())
            {
                const std::string& roleKey{ spawnSrc->m_roleKeys[model.m_selectedIndex] };
                if (roleKey.empty())
                {
                    out << "Role: [custom] Default Read-Only\n"
                        << "write_dirs: []\nread_dirs: [\".\"]\nallowed_commands: []\n";
                }
                else if (const AgentRole* role{ spawnSrc->m_config.findRole(roleKey) })
                {
                    out << "Role: " << role->m_name << "\n"
                        << "System Prompt: " << (role->m_systemPrompt.empty() ? "(base only)" : role->m_systemPrompt) << "\n"
                        << "write_dirs: " << formatTomlStringArray(role->m_writeDirs) << "\n"
                        << "read_dirs:  " << formatTomlStringArray(role->m_readDirs) << "\n"
                        << "deny_dirs:  " << formatTomlStringArray(role->m_denyDirs) << "\n"
                        << "commands:   " << formatTomlStringArray(role->m_allowedCommands) << "\n";
                }
            }
            if (!model.m_query.empty())
            {
                out << "\n[Per-Agent Prompt Override]\n" << model.m_query << "\n";
            }
            setScratchText(scratchPreview, "[Role Preview]", out.str());
            model.m_previewBuffer = &scratchPreview;
            model.m_showPreview = true;
            return true;
        }

        if (const auto* reviewSrc{ std::get_if<AgentReviewSource>(&session.m_source) })
        {
            if (reviewSrc->m_agentManager && model.m_selectedIndex < reviewSrc->m_agentIds.size())
            {
                const uint32_t id{ reviewSrc->m_agentIds[model.m_selectedIndex] };
                setScratchText(scratchPreview, "[Agent Review]", reviewSrc->m_agentManager->buildReviewReport(id));
                model.m_previewBuffer = &scratchPreview;
                model.m_showPreview = true;
            }
            else
            {
                model.m_previewBuffer = nullptr;
            }
            return true;
        }

        if (const auto* settingsSrc{ std::get_if<AiSettingsSource>(&session.m_source) })
        {
            if (model.m_selectedIndex < settingsSrc->m_rows.size())
            {
                setScratchText(
                    scratchPreview,
                    "[AI Setting]",
                    formatAiSettingPreview(*settingsSrc, settingsSrc->m_rows[model.m_selectedIndex]));
                model.m_previewBuffer = &scratchPreview;
                model.m_showPreview = true;
            }
            else
            {
                model.m_previewBuffer = nullptr;
            }
            return true;
        }

        model.m_previewBuffer = nullptr;
        return true;
    }

    bool acceptAiMenu(Compositor& compositor, Buffer& scratchPreview)
    {
        MenuSession& session{ compositor.getActiveMenu() };
        if (!isAiMenuSource(session)) return false;

        User& user{ compositor.getUser() };
        Workspace& ws{ compositor.getActiveWorkspace() };
        AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };

        // 1. Ask Agent (m + a)
        if (auto* askSrc{ std::get_if<AgentAskSource>(&session.m_source) })
        {
            const std::string prompt{ trimConfigLine(session.m_model.m_query) };
            const GraphRagPacket ctx{ askSrc->m_context };
            session.close();
            user.m_mode = Mode::Normal;
            scratchPreview.clear();

            if (prompt.empty()) return true;

            const LlmGenerateResult res{ mgr.ask(prompt, ctx) };
            if (!res.m_success)
            {
                Session::presentWarningsPopup(
                    compositor,
                    splitWarningLines(res.m_error, "AI Ask failed: "));
                return true;
            }
            showAiResponseBuffer(compositor, ws, "[AI Response]", res.m_text);
            return true;
        }

        // 2. Spawn Agent (m + g)
        if (auto* spawnSrc{ std::get_if<AgentSpawnSource>(&session.m_source) })
        {
            const size_t idx{ session.m_model.m_selectedIndex };
            if (idx >= spawnSrc->m_roleKeys.size()) return true;

            AgentSpawnRequest req{};
            req.m_roleName = spawnSrc->m_roleKeys[idx];
            req.m_name = req.m_roleName.empty() ? "custom" : req.m_roleName;
            req.m_systemPromptOverride = std::string{ trimConfigLine(session.m_model.m_query) };
            req.m_createJjWorkspace = true;

            session.close();
            user.m_mode = Mode::Normal;
            scratchPreview.clear();

            std::string err{};
            if (AgentSession* created{ mgr.spawnAgent(req, &err) })
            {
                ws.attachAgent(&created->m_agent);
                openAiMenu(compositor, user, AgentReviewSource{ &mgr }, InputMode::Normal, true, scratchPreview);
            }
            else if (!err.empty())
            {
                Session::presentWarningsPopup(compositor, splitWarningLines(err));
            }
            return true;
        }

        // 3. Agent Review Panel (m + r) -> Enter merges selected agent
        if (auto* reviewSrc{ std::get_if<AgentReviewSource>(&session.m_source) })
        {
            const size_t idx{ session.m_model.m_selectedIndex };
            if (reviewSrc->m_agentManager && idx < reviewSrc->m_agentIds.size())
            {
                const uint32_t id{ reviewSrc->m_agentIds[idx] };
                std::string err{};
                runAnalysisGateForAgentIfNeeded(compositor, ws, mgr, id);
                if (!mgr.mergeAgentChanges(id, &err) && !err.empty())
                {
                    setScratchText(scratchPreview, "[Merge Blocked]", err + "\n\n" + mgr.buildReviewReport(id));
                    session.m_model.m_previewBuffer = &scratchPreview;
                    return true;
                }
                session.refresh();
                refreshPreviewForMenu(compositor, scratchPreview);
            }
            return true;
        }

        // 4. AI Model Picker -> select .gguf file
        if (auto* pickerSrc{ std::get_if<AiModelPickerSource>(&session.m_source) })
        {
            std::string chosenPath{};
            if (pickerSrc->activateRow(session.m_model.m_selectedIndex, chosenPath))
            {
                session.m_model.m_query.clear();
                session.m_model.m_selectedIndex = 0ULL;
                session.m_model.m_scrollOffset = 0ULL;
                session.refresh();
                return true;
            }
            if (chosenPath.empty()) return true;

            AiConfig nextCfg{ mgr.config() };
            nextCfg.m_llm.m_modelPath = chosenPath;
            mgr.setConfig(nextCfg);
            (void)saveAiConfig(ws.activeDirectory(), nextCfg);

            if (compositor.getLlmClient().initialize(nextCfg.m_llm))
            {
                openAiSettingsMenu(compositor, ws, user, scratchPreview, "Loaded model: " + chosenPath, 0ULL);
            }
            else
            {
                const std::string loadErr{ compositor.getLlmClient().lastError() };
                compositor.getLlmClient().shutdown();
                Session::presentWarningsPopup(
                    compositor,
                    splitWarningLines(loadErr, "Model load failed: "));
            }
            return true;
        }

        // 5. AI Scalar / String Setting Editor
        if (auto* editSrc{ std::get_if<AiSettingEditSource>(&session.m_source) })
        {
            const AiSettingEditSource copiedSrc{ *editSrc };
            const std::string typed{ session.m_model.m_query };

            AiConfig nextCfg{ mgr.config() };
            const LlmEngineConfig prevLlm{ nextCfg.m_llm };
            std::string err{};
            if (!applyScalarSettingEdit(nextCfg, copiedSrc, typed, err))
            {
                openAiSettingsMenu(compositor, ws, user, scratchPreview, "Invalid value: " + err, 0ULL);
                return true;
            }

            mgr.setConfig(nextCfg);
            (void)saveAiConfig(ws.activeDirectory(), nextCfg);

            if (llmEngineConfigChanged(prevLlm, nextCfg.m_llm) && !nextCfg.m_llm.m_modelPath.empty())
            {
                if (!compositor.getLlmClient().initialize(nextCfg.m_llm))
                {
                    const std::string reloadErr{ compositor.getLlmClient().lastError() };
                    compositor.getLlmClient().shutdown();
                    Session::presentWarningsPopup(
                        compositor,
                        splitWarningLines(reloadErr, "Saved, but engine reload failed: "));
                    return true;
                }
            }
            openAiSettingsMenu(compositor, ws, user, scratchPreview, "Saved " + copiedSrc.m_label, 0ULL);
            return true;
        }

        // 6. AI Settings Menu (m + s)
        if (auto* settingsSrc{ std::get_if<AiSettingsSource>(&session.m_source) })
        {
            const size_t idx{ session.m_model.m_selectedIndex };
            if (idx >= settingsSrc->m_rows.size()) return true;

            const AiSettingRowMeta row{ settingsSrc->m_rows[idx] };
            AiConfig cfg{ mgr.config() };

            if (row.m_kind == AiSettingKind::ModelPath)
            {
                std::string startDir{ ws.activeDirectory().empty() ? "." : ws.activeDirectory() };
                if (!cfg.m_llm.m_modelPath.empty())
                {
                    const std::filesystem::path p{ cfg.m_llm.m_modelPath };
                    std::error_code ec{};
                    if (std::filesystem::is_directory(p, ec) && !ec) startDir = p.string();
                    else if (p.has_parent_path() && std::filesystem::is_directory(p.parent_path(), ec) && !ec) startDir = p.parent_path().string();
                }
                openAiMenu(compositor, user, AiModelPickerSource{ std::move(startDir) }, InputMode::Normal, false, scratchPreview);
                return true;
            }

            if (row.m_kind == AiSettingKind::EditTomlFile || row.m_kind == AiSettingKind::RoleInfo)
            {
                const std::filesystem::path tomlPath{ resolveAiConfigPath(ws.activeDirectory()) };
                (void)saveAiConfig(ws.activeDirectory(), cfg);

                session.close();
                user.m_mode = Mode::Normal;
                scratchPreview.clear();

                Window& win{ ws.getActiveWindow() };
                Buffer& oldBuf{ win.getDocument() };
                ws.commitEditCapture(oldBuf);
                saveBufferViewport(oldBuf, win);

                const std::string targetPath{ tomlPath.string() };
                Buffer* buf{ ws.findBufferByPath(targetPath) };
                if (!buf)
                {
                    buf = &ws.createBuffer(targetPath);
                    loadFileIntoBuffer(*buf, targetPath);
                    ws.anchorBufferHistory(*buf, true);
                }
                win.setDocument(*buf);
                win.m_cursorIndex = 0ULL;
                buf->m_data.moveCursor(0ULL);
                return true;
            }

            // Boolean toggles update in place
            bool toggled{ true };
            switch (row.m_kind)
            {
                case AiSettingKind::ContextEnabled:           cfg.m_context.m_enabled = !cfg.m_context.m_enabled; break;
                case AiSettingKind::ContextAst:               cfg.m_context.m_includeAst = !cfg.m_context.m_includeAst; break;
                case AiSettingKind::ContextComplexity:        cfg.m_context.m_includeCodeComplexity = !cfg.m_context.m_includeCodeComplexity; break;
                case AiSettingKind::ContextDuplicate:         cfg.m_context.m_includeDuplicateCode = !cfg.m_context.m_includeDuplicateCode; break;
                case AiSettingKind::ContextFunctionDepth:     cfg.m_context.m_includeFunctionDepth = !cfg.m_context.m_includeFunctionDepth; break;
                case AiSettingKind::ViolationDirectedDiamond: cfg.m_context.m_violationDirectedDiamond = !cfg.m_context.m_violationDirectedDiamond; break;
                case AiSettingKind::ViolationDuplicateCall:   cfg.m_context.m_violationDuplicateCall = !cfg.m_context.m_violationDuplicateCall; break;
                case AiSettingKind::ViolationPureLinearChain: cfg.m_context.m_violationPureLinearChain = !cfg.m_context.m_violationPureLinearChain; break;
                case AiSettingKind::ViolationShortFunction:   cfg.m_context.m_violationShortFunction = !cfg.m_context.m_violationShortFunction; break;
                default:                                      toggled = false; break;
            }

            if (toggled)
            {
                mgr.setConfig(cfg);
                (void)saveAiConfig(ws.activeDirectory(), cfg);
                openAiSettingsMenu(compositor, ws, user, scratchPreview, "Updated " + row.m_key, idx);
                return true;
            }

            // Scalar/string editor prompt
            AiSettingEditSource editSrc{};
            editSrc.m_kind = row.m_kind;
            editSrc.m_key = row.m_key;
            if (row.m_kind == AiSettingKind::MaxContextTokens)
            {
                editSrc.m_label = "Max Context Tokens";
                editSrc.m_currentValue = std::to_string(cfg.m_llm.m_maxContextTokens);
                editSrc.m_validationHint = "integer >= 256";
            }
            else if (row.m_kind == AiSettingKind::MaxOutputTokens)
            {
                editSrc.m_label = "Max Output Tokens";
                editSrc.m_currentValue = std::to_string(cfg.m_llm.m_maxOutputTokens);
                editSrc.m_validationHint = "integer >= 16";
            }
            else if (row.m_kind == AiSettingKind::FimWindowBytes)
            {
                editSrc.m_label = "FIM Window Bytes";
                editSrc.m_currentValue = std::to_string(cfg.m_llm.m_fimWindowBytes);
                editSrc.m_validationHint = "integer >= 128";
            }
            else if (row.m_kind == AiSettingKind::FimMaxTokens)
            {
                editSrc.m_label = "FIM Max Completion Tokens";
                editSrc.m_currentValue = std::to_string(cfg.m_llm.m_fimMaxTokens);
                editSrc.m_validationHint = "integer >= 16";
            }
            else if (row.m_kind == AiSettingKind::GpuLayers)
            {
                editSrc.m_label = "GPU Layers";
                editSrc.m_currentValue = std::to_string(cfg.m_llm.m_gpuLayers);
                editSrc.m_validationHint = "integer >= -1 (-1=all GPU, 0=CPU, N=layers)";
            }
            else if (row.m_kind == AiSettingKind::Threads)
            {
                editSrc.m_label = "CPU Threads";
                editSrc.m_currentValue = std::to_string(cfg.m_llm.m_threads);
                editSrc.m_validationHint = "integer >= 0 (0=auto)";
            }
            else if (row.m_kind == AiSettingKind::Temperature)
            {
                std::ostringstream ss{};
                ss << std::fixed << std::setprecision(2) << cfg.m_llm.m_temperature;
                editSrc.m_label = "Temperature";
                editSrc.m_currentValue = ss.str();
                editSrc.m_validationHint = "float in [0.0, 2.0]";
            }
            else if (row.m_kind == AiSettingKind::BaseSystemPrompt)
            {
                editSrc.m_label = "Base System Prompt";
                editSrc.m_currentValue = cfg.m_baseSystemPrompt;
                editSrc.m_validationHint = "plain text prompt";
            }
            else if (row.m_kind == AiSettingKind::CommandEntry)
            {
                editSrc.m_label = "Command [" + row.m_key + "]";
                const auto it{ cfg.m_commands.find(row.m_key) };
                editSrc.m_currentValue = (it != cfg.m_commands.end()) ? it->second : "";
                editSrc.m_validationHint = "shell command line";
            }

            const std::string prefill{ editSrc.m_currentValue };
            openAiMenu(compositor, user, std::move(editSrc), InputMode::Insert, false, scratchPreview);
            compositor.getActiveMenu().setQuery(prefill);
            return true;
        }

        return false;
    }

    bool handleAiMenuAction(
        Compositor& compositor,
        const MultiCommand& cmd,
        Buffer& scratchPreview)
    {
        MenuSession& session{ compositor.getActiveMenu() };
        auto* reviewSrc{ std::get_if<AgentReviewSource>(&session.m_source) };
        if (!reviewSrc || !reviewSrc->m_agentManager) return false;

        if (cmd.m_action == Action::DeleteAtCursor &&
            session.m_model.m_selectedIndex < reviewSrc->m_agentIds.size())
        {
            Workspace& ws{ compositor.getActiveWorkspace() };
            AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
            const uint32_t id{ reviewSrc->m_agentIds[session.m_model.m_selectedIndex] };
            if (ws.getAgent() && ws.getAgent()->m_id == id)
            {
                ws.requestUserControl();
                ws.completeAgentHandBack();
                ws.attachAgent(nullptr);
            }
            (void)mgr.terminateAgent(id, true);
            session.refresh();
            refreshPreviewForMenu(compositor, scratchPreview);
            return true;
        }
        return false;
    }

    bool executeAiEditorCommand(
        Compositor& compositor,
        Workspace& ws,
        User& user,
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        Buffer& scratchPreview)
    {
        switch (cmd.m_action)
        {
            case Action::RequestLease:
            {
                ws.requestUserControl();
                ws.completeAgentHandBack();
                return true;
            }
            case Action::ReleaseLease:
            {
                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                if (AgentSession* active{ mgr.activeAgent() })
                {
                    ws.attachAgent(&active->m_agent);
                    ws.handOffToAgent();
                }
                return true;
            }
            case Action::AgentSettings:
            {
                openAiSettingsMenu(compositor, ws, user, scratchPreview);
                return true;
            }
            case Action::AgentAsk:
            {
                std::string initErr{};
                if (!compositor.ensureLlmInitialized(ws, &initErr))
                {
                    handleLlmInitFailure(compositor, ws, user, scratchPreview, initErr);
                    return true;
                }
                const GraphRagPacket pkt{ buildCursorGraphRagPacket(compositor, ws, buf, win) };
                const std::string targetLabel{
                    pkt.m_scopeName.empty() ? std::string{ formatContextScopeLabel(pkt.m_scope) } : pkt.m_scopeName
                };
                openAiMenu(compositor, user, AgentAskSource{ pkt, targetLabel }, InputMode::Insert, true, scratchPreview);
                return true;
            }
            case Action::AgentComplete:
            {
                if (buf.isTerminalBuffer()) return true;
                std::string initErr{};
                if (!compositor.ensureLlmInitialized(ws, &initErr))
                {
                    handleLlmInitFailure(compositor, ws, user, scratchPreview, initErr);
                    return true;
                }

                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                const LlmEngineConfig& llmCfg{ mgr.config().m_llm };
                const size_t windowBytes{ std::max<size_t>(128ULL, llmCfg.m_fimWindowBytes) };
                const uint32_t fimMaxTokens{ std::max<uint32_t>(16U, llmCfg.m_fimMaxTokens) };

                const GraphRagPacket pkt{ buildCursorGraphRagPacket(compositor, ws, buf, win) };
                const std::string fullText{ buf.m_data.toString() };
                const size_t pos{ std::min(win.m_cursorIndex, fullText.size()) };

                size_t prefixStart{ (pos > windowBytes) ? (pos - windowBytes) : 0ULL };
                while (prefixStart < pos && (static_cast<unsigned char>(fullText[prefixStart]) & 0xC0U) == 0x80U)
                {
                    ++prefixStart;
                }

                size_t suffixEnd{ std::min(fullText.size(), pos + windowBytes) };
                while (suffixEnd > pos && suffixEnd < fullText.size() &&
                       (static_cast<unsigned char>(fullText[suffixEnd]) & 0xC0U) == 0x80U)
                {
                    --suffixEnd;
                }

                const std::string_view prefix{ fullText.data() + prefixStart, pos - prefixStart };
                const std::string_view suffix{ fullText.data() + pos, suffixEnd - pos };

                const LlmGenerateResult res{ mgr.completeCode(prefix, suffix, pkt, fimMaxTokens) };
                if (res.m_success && !res.m_text.empty())
                {
                    buf.m_data.moveCursor(pos);
                    buf.m_data.insert(res.m_text);
                    win.m_cursorIndex = pos + res.m_text.size();
                    buf.m_data.moveCursor(win.m_cursorIndex);
                    buf.recordEditDelta(pos, 0ULL, res.m_text.size());
                    buf.syncTaggedLinesWithText();
                    buf.markModified();
                    (void)ws.commitBufferChange(buf, fullText, { 'm', 'c' });
                    finalizeCursorAndScroll(buf, win);
                }
                else if (!res.m_error.empty())
                {
                    Session::presentWarningsPopup(
                        compositor,
                        splitWarningLines(res.m_error, "Completion failed: "));
                }
                return true;
            }
            case Action::AgentSpawn:
            {
                std::string initErr{};
                if (!compositor.ensureLlmInitialized(ws, &initErr))
                {
                    handleLlmInitFailure(compositor, ws, user, scratchPreview, initErr);
                    return true;
                }
                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                openAiMenu(compositor, user, AgentSpawnSource{ mgr.config() }, InputMode::Normal, true, scratchPreview);
                return true;
            }
            case Action::AgentTerminate:
            {
                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                if (AgentSession* active{ mgr.activeAgent() })
                {
                    if (ws.getAgent() == &active->m_agent)
                    {
                        ws.requestUserControl();
                        ws.completeAgentHandBack();
                        ws.attachAgent(nullptr);
                    }
                    (void)mgr.terminateAgent(active->m_agent.m_id, true);
                }
                return true;
            }
            case Action::AgentConfirm:
            {
                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                if (AgentSession* active{ mgr.activeAgent() })
                {
                    std::string outMsg{};
                    (void)mgr.confirmNextAction(active->m_agent.m_id, &outMsg);
                }
                return true;
            }
            case Action::AgentDeny:
            {
                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                if (AgentSession* active{ mgr.activeAgent() })
                {
                    (void)mgr.denyNextAction(active->m_agent.m_id);
                }
                return true;
            }
            case Action::AgentReviewPanel:
            {
                AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
                openAiMenu(compositor, user, AgentReviewSource{ &mgr }, InputMode::Normal, true, scratchPreview);
                return true;
            }
            default:
                return false;
        }
    }

    void reloadAiConfigIfNeeded(
        Compositor& compositor,
        Workspace& ws,
        const Buffer& savedBuf)
    {
        if (savedBuf.m_filePath.empty()) return;

        std::error_code ec{};
        const std::filesystem::path expected{
            std::filesystem::weakly_canonical(resolveAiConfigPath(ws.activeDirectory()), ec)
        };
        const std::filesystem::path actual{
            std::filesystem::weakly_canonical(std::filesystem::path{ savedBuf.m_filePath }, ec)
        };
        if (expected != actual) return;

        AgentManager& mgr{ compositor.getOrCreateAgentManager(ws) };
        const LlmEngineConfig prevLlm{ mgr.config().m_llm };
        const AiConfig parsed{ parseAiConfig(savedBuf.m_data.toString()) };

        std::vector<std::string> warnings{};
        if (parsed.m_llm.m_maxContextTokens < 256U)
        {
            warnings.push_back("ai.toml: max_context_tokens must be >= 256");
        }
        if (parsed.m_llm.m_temperature < 0.0f || parsed.m_llm.m_temperature > 2.0f)
        {
            warnings.push_back("ai.toml: temperature should be in [0.0, 2.0]");
        }

        mgr.setConfig(parsed);

        if (llmEngineConfigChanged(prevLlm, parsed.m_llm) && !parsed.m_llm.m_modelPath.empty())
        {
            if (!compositor.getLlmClient().initialize(parsed.m_llm))
            {
                const std::string reloadErr{ compositor.getLlmClient().lastError() };
                compositor.getLlmClient().shutdown();
                const std::vector<std::string> errLines{
                    splitWarningLines(reloadErr, "LLM reload failed: ")
                };
                warnings.insert(warnings.end(), errLines.begin(), errLines.end());
            }
        }

        if (!warnings.empty())
        {
            Session::presentWarningsPopup(compositor, warnings);
        }
    }
}