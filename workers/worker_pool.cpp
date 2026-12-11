#include "workers/worker_pool.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <system_error>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <poll.h>
#endif

#include "config/external_deps.h"
#include "completion/completion_engine.h"
#include "indexing/ast_context.h"
#include "indexing/symbol_extractor.h"
#include "search/fuzzy_match.h"
#include "search/search.h"
#include "workspace/session.h"

namespace rogue
{
	static bool matchSymbolQuery(const std::string_view q, const IndexedSymbol& s, int32_t& outScore)
    {
        if(q.empty()) return true;

        if(matchQueryAgainstLine(q, s.m_name, outScore))
        {
            return true;
        }

        if(!s.m_ownerType.empty())
        {
            const std::string qualified{ s.m_ownerType + "::" + s.m_name };
            if(matchQueryAgainstLine(q, qualified, outScore))
            {
                return true;
            }
        }

        return false;
    }
    
	bool extractFileSymbolsForIndex(
	    const std::filesystem::path& fullPath,
	    const std::string_view relativePath,
	    const rogue::Language langHint,
	    const int64_t mtimeNs,
	    const uint64_t fileSize,
	    rogue::FileSymbols& outSymbols)
    {
        rogue::TSParserPtr parser{ ts_parser_new() };
        if(!parser) return false;

        rogue::FileSymbols extracted{};
        if(!rogue::extractSymbolsFromDiskFile(parser.get(), fullPath, relativePath, langHint, extracted))
        {
            return false;
        }

        extracted.m_mtimeNs = mtimeNs;
        extracted.m_fileSize = fileSize;
        outSymbols = std::move(extracted);
        return true;
    }
    
	static void encodeAnalysisStyleRle(
	    const std::vector<uint32_t>& perByte,
	    std::vector<uint32_t>& outOffsets,
	    std::vector<uint32_t>& outValues)
    {
        outOffsets.clear();
        outValues.clear();
        if(perByte.empty()) return;

        outOffsets.push_back(0U);
        outValues.push_back(perByte[0]);
        for(size_t i{ 1ULL }; i < perByte.size(); ++i)
        {
            if(perByte[i] != outValues.back())
            {
                outOffsets.push_back(static_cast<uint32_t>(i));
                outValues.push_back(perByte[i]);
            }
        }
    }
    
    static bool buildHighlightedFunctionPreview(
        const RepoAnalysisState& repoState,
        TSParser* parser,
        SyntaxHighlighter& highlighter,
        const std::string_view filePath,
        const uint32_t targetLine,
        AnalysisCompletion& out)
    {
        constexpr uint32_t kDuplicateLineBg{ 0x3D3214U };
        constexpr uint32_t kComplexityTokenBg{ ACCENT_RED };
        constexpr uint32_t kComplexityTokenFg{ BACKGROUND };

        const FileAnalysisResult* file{ repoState.findFile(filePath) };
        if(!file || targetLine == 0U) return false;

        const FunctionMetrics* fn{ nullptr };
        for(const FunctionMetrics& cand : file->m_functions)
        {
            if(cand.m_startLine == targetLine)
            {
                fn = &cand;
                break;
            }
        }
        if(!fn) fn = repoState.findEnclosingFunction(filePath, targetLine);

        if(!fn) return false;

        std::string header{};
        header += "Function: " + fn->m_name
                + " (" + file->m_filePath + ":" + std::to_string(fn->m_startLine)
                + "-" + std::to_string(fn->m_endLine) + ")\n";

        header += "CC: " + std::to_string(fn->m_cyclomaticComplexity)
                + " | Depth: " + formatCallDepth(fn->m_maxCallDepth)
                + " | Stmts: " + std::to_string(fn->m_logicalStatements)
                + " | [Red: Cyclomatic] [Yellow: Duplicate]\n";

        if(fn->m_callDepthTrace.empty())
        {
            header += "Trace: (entry point)\n";
        }
        else
        {
            header += "Trace: ";
            for(size_t i{ 0ULL }; i < fn->m_callDepthTrace.size(); ++i)
            {
                if(i > 0ULL) header += " -> ";

                header += fn->m_callDepthTrace[i];
            }
            header += "\n";
        }

        header += "------------------------------------------------------------------------\n";

        const std::filesystem::path fullPath{
            std::filesystem::path{ file->m_filePath }.is_absolute()
                ? std::filesystem::path{ file->m_filePath }
                : (std::filesystem::path{ repoState.m_rootDirectory } / file->m_filePath)
        };
        std::string source{};

        if(!readNormalizedHistoryDiskFile(fullPath.string(), source) || source.empty())
        {
            out.m_previewText = header + "(source unavailable)\n";
            return true;
        }

        // Locate byte range [fnStartByte, fnEndByte) for [fn->m_startLine, fn->m_endLine]
        size_t fnStartByte{ 0ULL };
        size_t fnEndByte{ source.size() };
        uint32_t curLine{ 1U };
        bool foundStart{ fn->m_startLine == 1U };

        for(size_t i{ 0ULL }; i < source.size(); ++i)
        {
            if(source[i] == '\n')
            {
                if(curLine == fn->m_endLine)
                {
                    fnEndByte = i + 1ULL;
                    break;
                }

                ++curLine;
                if(curLine == fn->m_startLine)
                {
                    fnStartByte = i + 1ULL;
                    foundStart = true;
                }
            }
        }

        if(!foundStart || fnStartByte >= fnEndByte)
        {
            out.m_previewText = header + "(line range unavailable)\n";
            return true;
        }

        const std::string_view codeSlice{ source.data() + fnStartByte, fnEndByte - fnStartByte };
        const size_t headerLen{ header.size() };
        const size_t codeLen{ codeSlice.size() };
        const size_t totalLen{ headerLen + codeLen };

        std::vector<uint32_t> fg(totalLen, FOREGROUND);
        std::vector<uint32_t> bg(totalLen, BACKGROUND);

        // Header foreground: ACCENT_BLUE on line 1, MUTED_FOREGROUND on remaining header lines
        for(size_t i{ 0ULL }; i < headerLen; ++i) fg[i] = MUTED_FOREGROUND;
        if(const size_t firstNl{ header.find('\n') }; firstNl != std::string::npos)
        {
            for(size_t i{ 0ULL }; i < firstNl; ++i) fg[i] = ACCENT_BLUE;
        }

        // 1. Tree-Sitter syntax foreground on the extracted function slice
        const Language lang{ detectIndexLanguageFromPath(file->m_filePath) };
        if(parser && isTsLanguageSupported(lang))
        {
            const TSTreePtr tree{ parseSourceOnce(parser, lang, codeSlice) };
            if(tree)
            {
                const SyntaxStyleLayer hl{ highlighter.computeStyles(lang, tree.get(), codeLen) };
                size_t runIdx{ 0ULL };
                uint32_t curFg{ FOREGROUND };
                for(size_t i{ 0ULL }; i < codeLen; ++i)
                {
                    while((runIdx + 1ULL) < hl.m_foregroundOffset.size() && hl.m_foregroundOffset[runIdx + 1ULL] <= static_cast<uint32_t>(i))
                    {
                        ++runIdx;
                    }

                    if(runIdx < hl.m_foreground.size() && hl.m_foregroundOffset[runIdx] <= static_cast<uint32_t>(i))
                    {
                        curFg = hl.m_foreground[runIdx];
                    }

                    fg[headerLen + i] = (curFg == 0U) ? FOREGROUND : curFg;
                }
            }
        }

        // 2. Yellow background on duplicated lines
        uint32_t lineNum{ fn->m_startLine };
        size_t lineStart{ 0ULL };
        for(size_t i{ 0ULL }; i <= codeLen; ++i)
        {
            if(i == codeLen || codeSlice[i] == '\n')
            {
                if(std::binary_search(file->m_duplicatedLines.begin(), file->m_duplicatedLines.end(), lineNum))
                {
                    for(size_t k{ lineStart }; k < i; ++k)
                    {
                        bg[headerLen + k] = kDuplicateLineBg;
                    }
                }

                lineStart = i + 1ULL;
                ++lineNum;
            }
        }

        // 3. Vivid red background + dark foreground + bold on cyclomatic tokens
        for(const MetricSpan& sp : file->m_complexitySpans)
        {
            if(sp.m_startByte < fnStartByte || sp.m_startByte >= fnEndByte) continue;

            const size_t relStart{ sp.m_startByte - fnStartByte };
            const size_t relEnd{ std::min(static_cast<size_t>(sp.m_endByte), fnEndByte) - fnStartByte };
            if(relStart >= relEnd) continue;

            for(size_t k{ relStart }; k < relEnd; ++k)
            {
                bg[headerLen + k] = kComplexityTokenBg;
                fg[headerLen + k] = kComplexityTokenFg;
            }
            out.m_boldSpans.emplace_back(static_cast<uint32_t>(headerLen + relStart), static_cast<uint32_t>(headerLen + relEnd));
        }

        out.m_previewText = header + std::string{ codeSlice };
        encodeAnalysisStyleRle(fg, out.m_highlight.m_foregroundOffset, out.m_highlight.m_foreground);
        out.m_hasHighlight = true;
        encodeAnalysisStyleRle(bg, out.m_backgroundOffset, out.m_background);

        out.m_hasBackgroundOverlay = true;
        return true;
    }

    static constexpr uint64_t packWorkspaceBufferKey(const WorkspaceId wsId, const BufferId bufId) noexcept
    {
        return (static_cast<uint64_t>(wsId) << 32ULL) | static_cast<uint64_t>(bufId);
    }
    
    static constexpr std::string_view violationKindDisplayName(const ViolationKind kind) noexcept
    {
        switch(kind)
        {
        case ViolationKind::DirectedDiamond:
            return "Directed Diamonds";
        case ViolationKind::DuplicateCall:
            return "Duplicate Calls";

        case ViolationKind::PureLinearChain:
            return "Pure Linear Chains";
        case ViolationKind::ShortFunction:
            return "Short Functions";

        default:
            return "Other Violations";
        }
    }
    
    static bool buildHighlightedViolationPreview(
        const RepoAnalysisState& repoState,
        TSParser* parser,
        SyntaxHighlighter& highlighter,
        const std::string_view selectionKey,
        AnalysisCompletion& out)
    {
        if(!repoState.m_valid || !selectionKey.starts_with("viol:")) return false;

        const RepoAnalysisResult& res{ repoState.m_result };
        const std::string numStr{ selectionKey.substr(5ULL) };
        char* endPtr{ nullptr };
        const unsigned long long parsed{ std::strtoull(numStr.c_str(), &endPtr, 10) };

        if(numStr.empty() || endPtr != (numStr.c_str() + numStr.size()) || parsed >= res.m_violations.size())
        {
            return false;
        }

        const AnalysisViolation& v{ res.m_violations[static_cast<size_t>(parsed)] };
        std::string header{};
        header += "Type: " + std::string{ violationKindDisplayName(v.m_kind) } + "\n";
        header += "File: " + v.m_filePath + ":" + std::to_string(v.m_line) + "\n";

        header += "Function: " + v.m_functionName + "\n\n";
        header += v.m_detail + "\n";

        const std::filesystem::path fullPath{
            std::filesystem::path{ v.m_filePath }.is_absolute()
                ? std::filesystem::path{ v.m_filePath }
                : (std::filesystem::path{ repoState.m_rootDirectory } / v.m_filePath)
        };

        std::string diskText{};
        if(!readNormalizedHistoryDiskFile(fullPath.string(), diskText) || diskText.empty())
        {
            out.m_previewText = std::move(header);
            return true;
        }

        header += "\n--- Code Context ---\n";

        // Parse full file so Tree-Sitter has complete syntax context
        SyntaxStyleLayer hl{};
        const Language lang{ detectIndexLanguageFromPath(v.m_filePath) };
        if(parser && isTsLanguageSupported(lang))
        {
            if(const TSTreePtr tree{ parseSourceOnce(parser, lang, diskText) })
            {
                hl = highlighter.computeStyles(lang, tree.get(), diskText.size());
            }
        }

        std::string text{ header };
        std::vector<uint32_t> fg(header.size(), MUTED_FOREGROUND);
        std::vector<uint32_t> bg(header.size(), BACKGROUND);

        if(const size_t firstNl{ header.find('\n') }; firstNl != std::string::npos)
        {
            for(size_t i{ 0ULL }; i < firstNl; ++i) fg[i] = ACCENT_BLUE;
        }

        const uint32_t startLine{ (v.m_line > 5U) ? (v.m_line - 5U) : 1U };
        const uint32_t endLine{ v.m_line + 10U };
        size_t pos{ 0ULL };
        uint32_t lineNum{ 1U };

        size_t runIdx{ 0ULL };
        uint32_t curFg{ FOREGROUND };

        while(pos <= diskText.size() && lineNum <= endLine)
        {
            const size_t nl{ diskText.find('\n', pos) };
            const size_t lineEnd{ (nl == std::string::npos) ? diskText.size() : nl };

            if(lineNum >= startLine)
            {
                const bool isTargetLine{ lineNum == v.m_line };
                const uint32_t lineBg{ isTargetLine ? PREVIEW_HIGHLIGHT_BACKGROUND : BACKGROUND };

                std::ostringstream gutterSs{};
                gutterSs << (isTargetLine ? "> " : "  ") << std::setw(4) << lineNum << " | ";
                const std::string gutter{ gutterSs.str() };

                text += gutter;
                fg.insert(fg.end(), gutter.size(), isTargetLine ? ACCENT_RED : GUTTER_FOREGROUND);
                bg.insert(bg.end(), gutter.size(), lineBg);

                for(size_t i{ pos }; i < lineEnd; ++i)
                {
                    while((runIdx + 1ULL) < hl.m_foregroundOffset.size() && hl.m_foregroundOffset[runIdx + 1ULL] <= static_cast<uint32_t>(i))
                    {
                        ++runIdx;
                    }

                    if(runIdx < hl.m_foreground.size() && hl.m_foregroundOffset[runIdx] <= static_cast<uint32_t>(i))
                    {
                        curFg = hl.m_foreground[runIdx];
                    }

                    text.push_back(diskText[i]);
                    fg.push_back((curFg == 0U) ? FOREGROUND : curFg);
                    bg.push_back(lineBg);
                }

                text.push_back('\n');
                fg.push_back(FOREGROUND);
                bg.push_back(BACKGROUND);
            }

            if(nl == std::string::npos) break;

            pos = nl + 1ULL;
            ++lineNum;
        }

        out.m_previewText = std::move(text);
        encodeAnalysisStyleRle(fg, out.m_highlight.m_foregroundOffset, out.m_highlight.m_foreground);
        out.m_hasHighlight = true;
        encodeAnalysisStyleRle(bg, out.m_backgroundOffset, out.m_background);

        out.m_hasBackgroundOverlay = true;
        return true;
    }

    bool onWorkerLlmStreamToken(const std::string_view tokenUtf8, void* userData)
    {
        auto* ctx{ static_cast<AiStreamCallbackCtx*>(userData) };
        if(!ctx || !ctx->m_inboxes) return false;

        if(!ctx->m_wake || tokenUtf8.empty()) return true;

        ctx->m_inboxes->pushAi(AiCompletion{ .m_kind = AiRequestKind::AskStream, .m_workspaceId = ctx->m_workspaceId, .m_bufferId = ctx->m_bufferId, .m_engineReady = true, .m_finished = false, .m_text = std::string{ tokenUtf8 } }, *ctx->m_wake);
        return true;
    }

    void enrichAndCoalesceOutboxes(const EditorState& state, OutboxSet& outboxes)
    {
		if(state.m_workspaces.m_workspaces.empty()) return;

        const Workspace& activeWs{ activeWorkspaceConst(state.m_workspaces) };
        const Window* activeWin{ findWorkspaceWindowConst(activeWs, activeWs.m_activeWindowId) };
        // 1. Hydrate missing rootDir & buffer text payloads on StorageRequests
        for (StorageRequest& req : outboxes.m_storage)
        {
            if(req.m_rootDir.empty()) req.m_rootDir = activeWs.m_activeDirectory;

            const bool needsBufferText{
                (req.m_kind == StorageRequestKind::AppendUndoCommit ||
                 req.m_kind == StorageRequestKind::RequestUndoStep ||
                 req.m_kind == StorageRequestKind::RequestRedoStep ||
                 req.m_kind == StorageRequestKind::QueryGraphRows ||
                 req.m_kind == StorageRequestKind::QueryGraphPreview ||
                 req.m_kind == StorageRequestKind::ExecuteGraphOp) &&
                req.m_payload.empty() &&
                req.m_bufferId != kInvalidId
            };
            if(!needsBufferText) continue;

            for (const Workspace& ws : state.m_workspaces.m_workspaces)
            {
                if(ws.m_id != req.m_workspaceId) continue;

                if(const Buffer* buf{ findWorkspaceBufferConst(ws, req.m_bufferId) })
                {
                    if(!buf->m_isColdEvicted) req.m_payload = buf->m_data.toString();

                    if(req.m_filePath.empty()) req.m_filePath = buf->m_filePath;
                }

                break;
            }
        }

        // 2. Coalesce rapid ParseBufferDelta bursts per (workspaceId, bufferId) and attach latest snapshot
        std::vector<AnalysisRequest> coalescedAnalysis{};
        coalescedAnalysis.reserve(outboxes.m_analysis.size());

        for(size_t i{ 0ULL }; i < outboxes.m_analysis.size(); ++i)
        {
            AnalysisRequest& req{ outboxes.m_analysis[i] };
            if(req.m_kind == AnalysisRequestKind::ParseBufferDelta)
            {
                bool superseded{ false };
                for(size_t j{ i + 1ULL }; j < outboxes.m_analysis.size(); ++j)
                {
                    if(outboxes.m_analysis[j].m_kind == AnalysisRequestKind::ParseBufferDelta
                        && outboxes.m_analysis[j].m_workspaceId == req.m_workspaceId
                        && outboxes.m_analysis[j].m_bufferId == req.m_bufferId)
                    {
                        superseded = true;
                        break;
                    }
                }
                if(superseded) continue;

                for (const Workspace& ws : state.m_workspaces.m_workspaces)
                {
                    if(ws.m_id != req.m_workspaceId) continue;

                    if(req.m_rootDir.empty()) req.m_rootDir = ws.m_activeDirectory;

                    if(const Buffer* buf{ findWorkspaceBufferConst(ws, req.m_bufferId) })
                    {
                        if(req.m_sourceSnapshot.empty() && !buf->m_isColdEvicted)
                        {
                            req.m_sourceSnapshot = buf->m_data.toString();
                        }

                        if(activeWin && activeWin->m_bufferId == buf->m_id)
                        {
                            req.m_cursorLineOneBased = buf->lineNumberAtOffset(activeWin->m_cursorIndex);
                        }
                    }

                    break;
                }
            }

            coalescedAnalysis.push_back(std::move(req));
        }
        outboxes.m_analysis = std::move(coalescedAnalysis);

        // 3. Attach cursor & source context + serialized ai.toml onto AiRequests
        for (AiRequest& req : outboxes.m_ai)
        {
            if(req.m_rootDir.empty()) req.m_rootDir = activeWs.m_activeDirectory;

            if(req.m_kind == AiRequestKind::ReloadConfig && req.m_serializedConfigToml.empty())
            {
                AiConfig cfg{ loadOrCreateAiConfig(req.m_rootDir) };
                if(!state.m_aiConfig.m_modelPath.empty())
                {
                    cfg.m_llm.m_modelPath = state.m_aiConfig.m_modelPath;
                }

                cfg.m_llm.m_maxContextTokens = state.m_aiConfig.m_maxContextTokens;
                cfg.m_llm.m_maxOutputTokens = state.m_aiConfig.m_maxOutputTokens;
                cfg.m_llm.m_fimWindowBytes = state.m_aiConfig.m_fimWindowBytes;
                cfg.m_llm.m_fimMaxTokens = state.m_aiConfig.m_fimMaxTokens;

                cfg.m_llm.m_gpuLayers = state.m_aiConfig.m_gpuLayers;
                cfg.m_llm.m_threads = state.m_aiConfig.m_threads;
                cfg.m_llm.m_temperature = state.m_aiConfig.m_temperature;
                cfg.m_context.m_enabled = state.m_aiConfig.m_contextEnabled;

                cfg.m_context.m_includeAst = state.m_aiConfig.m_contextAst;
                cfg.m_context.m_includeCodeComplexity = state.m_aiConfig.m_contextComplexity;
                cfg.m_context.m_includeDuplicateCode = state.m_aiConfig.m_contextDuplicate;
                cfg.m_context.m_includeFunctionDepth = state.m_aiConfig.m_contextFunctionDepth;

                cfg.m_context.m_violationDirectedDiamond = state.m_aiConfig.m_violationDiamond;
                cfg.m_context.m_violationDuplicateCall = state.m_aiConfig.m_violationDuplicateCall;
                cfg.m_context.m_violationPureLinearChain = state.m_aiConfig.m_violationLinearChain;
                cfg.m_context.m_violationShortFunction = state.m_aiConfig.m_violationShortFunction;

                req.m_serializedConfigToml = serializeAiConfig(cfg);
            }
            else if((req.m_kind == AiRequestKind::AskStream || req.m_kind == AiRequestKind::CompleteFim)
                && req.m_sourceSnapshot.empty()
                && activeWin)
            {
                if(const Buffer* buf{ findWorkspaceBufferConst(activeWs, activeWin->m_bufferId) })
                {
                    if(!buf->m_isColdEvicted && !buf->m_isTerminal && buf->m_filePath != "[AI Response]")
                    {
                        req.m_filePath = buf->m_filePath;
                        req.m_language = buf->m_language;
                        req.m_cursorOffset = activeWin->m_cursorIndex;
                        req.m_sourceSnapshot = buf->m_data.toString();
                    }
                }
            }
        }
    }

    void buildAnalysisTreeMenuRows(
        const RepoAnalysisState& repoState,
        const std::string_view queryFilter,
        const std::vector<std::string>& expandedKeys,
        std::vector<AsyncMenuRow>& outRows)
    {
        outRows.clear();
        if(!repoState.m_valid) return;

        const RepoAnalysisResult& res{ repoState.m_result };
        const std::unordered_set<std::string> expanded(expandedKeys.begin(), expandedKeys.end());
        const bool hasQuery{ !queryFilter.empty() };

        // 1. Top-level: Architectural Violations (with nested violation types -> items)
        if(!res.m_violations.empty())
        {
            const bool violOpen{ hasQuery || expanded.contains("violations") };
            outRows.push_back(AsyncMenuRow{ .m_label = std::string{ violOpen ? "[-] " : "[+] " } + "Architectural Violations (" + std::to_string(res.m_violations.size()) + ")", .m_detail = "Grouped by violation type", .m_targetPath = "violations", .m_expandable = true });

            if(violOpen)
            {
                std::map<uint32_t, std::vector<size_t>> groupedIndices{};
                for(size_t vIdx{ 0ULL }; vIdx < res.m_violations.size(); ++vIdx)
                {
                    groupedIndices[static_cast<uint32_t>(res.m_violations[vIdx].m_kind)].push_back(vIdx);
                }

                for(const auto& [kindRaw, indices] : groupedIndices)
                {
                    const ViolationKind kind{ static_cast<ViolationKind>(kindRaw) };
                    const std::string_view typeName{ violationKindDisplayName(kind) };
                    const std::string typeKey{ "violtype:" + std::to_string(kindRaw) };
                    const bool typeOpen{ hasQuery || expanded.contains(typeKey) };

                    bool typeNameMatches{ false };
                    if(hasQuery)
                    {
                        int32_t sc{ 0 };
                        typeNameMatches = matchQueryAgainstLine(queryFilter, typeName, sc);
                    }

                    std::vector<AsyncMenuRow> itemRows{};
                    for(const size_t vIdx : indices)
                    {
                        const AnalysisViolation& v{ res.m_violations[vIdx] };
                        if(hasQuery && !typeNameMatches)
                        {
                            int32_t sc{ 0 };
                            if(!matchQueryAgainstLine(
                                queryFilter,
                                v.m_summary,
                                sc) && !matchQueryAgainstLine(
                                queryFilter,
                                v.m_filePath,
                                sc))
                            {
                                continue;
                            }
                        }

                        itemRows.push_back(AsyncMenuRow{ .m_label = " ! " + v.m_summary, .m_detail = v.m_filePath + ":" + std::to_string(v.m_line), .m_targetPath = "viol:" + std::to_string(vIdx), .m_targetLine = v.m_line });
                    }

                    if(hasQuery && itemRows.empty()) continue;

                    outRows.push_back(AsyncMenuRow{ .m_label = std::string{ typeOpen ? " [-] " : " [+] " } + std::string{ typeName } + " (" + std::to_string(indices.size()) + ")", .m_detail = std::to_string(indices.size()) + " violation(s)", .m_targetPath = typeKey, .m_expandable = true });

                    if(typeOpen)
                    {
                        for(AsyncMenuRow& r : itemRows) outRows.push_back(std::move(r));
                    }
                }
            }
        }

        // 2. Top-level: Repository Summary (with nested files -> functions)
        std::ostringstream repoDetail{};
        repoDetail << "files=" << res.m_files.size()
                   << " | code=" << res.m_totalCodeLines
                   << "L | cyc=" << res.m_totalComplexity
                   << " | dup=" << std::fixed << std::setprecision(1) << (res.duplicationRatio() * 100.0) << "%"
                   << " | depth=" << formatCallDepth(res.m_maxCallDepth)
                   << " | violations=" << res.m_violations.size();

        const bool repoOpen{ hasQuery || expanded.contains("repo") };
        outRows.push_back(AsyncMenuRow{ .m_label = std::string{ repoOpen ? "[-] " : "[+] " } + "Repository Summary", .m_detail = repoDetail.str(), .m_targetPath = "repo", .m_expandable = true });
        if(!repoOpen) return;

        // Per-file & per-function metrics
        for(const FileAnalysisResult& f : res.m_files)
        {
            const std::string fileKey{ "file:" + f.m_filePath };
            const bool fileOpen{ hasQuery || expanded.contains(fileKey) };

            bool fileMatches{ !hasQuery };
            if(hasQuery)
            {
                int32_t sc{ 0 };
                fileMatches = matchQueryAgainstLine(queryFilter, f.m_filePath, sc);
            }

            std::vector<AsyncMenuRow> fnRows{};
            for(const FunctionMetrics& fn : f.m_functions)
            {
                if(hasQuery && !fileMatches)
                {
                    int32_t sc{ 0 };
                    if(!matchQueryAgainstLine(queryFilter, fn.m_name, sc)) continue;
                }

                fnRows.push_back(AsyncMenuRow{ .m_label = " fn " + fn.m_name + " (L" + std::to_string(fn.m_startLine) + ")", .m_detail = "cyc=" + std::to_string(fn.m_cyclomaticComplexity) + " | depth=" + formatCallDepth(fn.m_maxCallDepth), .m_targetPath = f.m_filePath, .m_targetLine = fn.m_startLine });
            }

            if(hasQuery && !fileMatches && fnRows.empty()) continue;

            std::ostringstream fDetail{};
            fDetail << "code=" << f.m_codeLines << "L | cyc=" << f.m_totalComplexity
                    << " | dup=" << std::fixed << std::setprecision(1) << (f.duplicationRatio() * 100.0) << "%";

            outRows.push_back(AsyncMenuRow{ .m_label = std::string{ fileOpen ? " [-] " : " [+] " } + f.m_filePath, .m_detail = fDetail.str(), .m_targetPath = fileKey, .m_expandable = true });

            if(fileOpen)
            {
                for(AsyncMenuRow& r : fnRows) outRows.push_back(std::move(r));
            }
        }
    }

    std::string buildAnalysisSelectionPreview(const RepoAnalysisState& repoState, const std::string_view selectionKey)
    {
        if(!repoState.m_valid) return "(static code analysis pending...)";

        const RepoAnalysisResult& res{ repoState.m_result };

        if(selectionKey == "violations")
        {
            std::map<uint32_t, size_t> countsByKind{};
            for(const AnalysisViolation& v : res.m_violations)
            {
                ++countsByKind[static_cast<uint32_t>(v.m_kind)];
            }

            std::ostringstream ss{};
            ss << "=== Architectural Violations Summary ===\n\n"
               << "Total Violations: " << res.m_violations.size() << "\n\n";
            if(res.m_violations.empty())
            {
                ss << "No architectural violations detected.\n";
                return ss.str();
            }

            ss << "Breakdown by Type:\n";
            for(const auto& [kindRaw, count] : countsByKind)
            {
                ss << "  - " << violationKindDisplayName(static_cast<ViolationKind>(kindRaw))
                   << ": " << count << "\n";
            }
            return ss.str();
        }

        if(selectionKey.starts_with("violtype:"))
        {
            const std::string numStr{ selectionKey.substr(9ULL) };
            char* endPtr{ nullptr };
            const unsigned long long parsed{ std::strtoull(numStr.c_str(), &endPtr, 10) };
            if(!numStr.empty() && endPtr == (numStr.c_str() + numStr.size()))
            {
                const ViolationKind kind{ static_cast<ViolationKind>(parsed) };
                std::ostringstream ss{};
                ss << "=== " << violationKindDisplayName(kind) << " ===\n\n";

                size_t count{ 0ULL };
                for(const AnalysisViolation& v : res.m_violations)
                {
                    if(v.m_kind != kind) continue;

                    ++count;
                    ss << "  " << count << ". " << v.m_filePath << ":" << v.m_line
                       << " (" << v.m_functionName << ")\n"
                       << "     " << v.m_summary << "\n";
                }

                if(count == 0ULL) ss << "No violations of this type.\n";

                return ss.str();
            }
        }

        if(selectionKey.starts_with("viol:"))
        {
            const std::string numStr{ selectionKey.substr(5ULL) };
            char* endPtr{ nullptr };
            const unsigned long long parsed{ std::strtoull(numStr.c_str(), &endPtr, 10) };
            if(!numStr.empty() && endPtr == (numStr.c_str() + numStr.size()) && parsed < res.m_violations.size())
            {
                const AnalysisViolation& v{ res.m_violations[static_cast<size_t>(parsed)] };
                std::ostringstream ss{};
                ss << "Type: " << violationKindDisplayName(v.m_kind) << "\n"
                   << "File: " << v.m_filePath << ":" << v.m_line << "\n"
                   << "Function: " << v.m_functionName << "\n\n"
                   << v.m_detail << "\n";

                std::string diskText{};
                const std::filesystem::path fullPath{
                    std::filesystem::path{ v.m_filePath }.is_absolute()
                        ? std::filesystem::path{ v.m_filePath }
                        : (std::filesystem::path{ repoState.m_rootDirectory } / v.m_filePath)
                };
                if(readNormalizedHistoryDiskFile(fullPath.string(), diskText) && !diskText.empty())
                {
                    ss << "\n--- Code Context ---\n";
                    const uint32_t startLine{ (v.m_line > 5U) ? (v.m_line - 5U) : 1U };
                    const uint32_t endLine{ v.m_line + 10U };
                    size_t pos{ 0ULL };

                    uint32_t lineNum{ 1U };
                    while(pos <= diskText.size() && lineNum <= endLine)
                    {
                        const size_t nl{ diskText.find('\n', pos) };
                        if(lineNum >= startLine)
                        {
                            const std::string_view lineView{
                                (nl == std::string::npos)
                                    ? std::string_view{ diskText }.substr(pos)
                                    : std::string_view{ diskText }.substr(pos, nl - pos)
                            };
                            ss << (lineNum == v.m_line ? "> " : "  ")
                               << std::setw(4) << lineNum << " | " << lineView << "\n";
                        }

                        if(nl == std::string::npos) break;

                        pos = nl + 1ULL;
                        ++lineNum;
                    }
                }

                return ss.str();
            }
        }

        if(selectionKey.starts_with("file:"))
        {
            const std::string_view path{ selectionKey.substr(5ULL) };
            if(const FileAnalysisResult* f{ repoState.findFile(path) })
            {
                std::ostringstream ss{};
                ss << "File: " << f->m_filePath << "\n"
                   << "Code Lines: " << f->m_codeLines << " | Comments: " << f->m_commentLines
                   << " | Blank: " << f->m_blankLines << "\n"
                   << "Total Cyclomatic Complexity: " << f->m_totalComplexity << "\n"
                   << "Duplication: " << std::fixed << std::setprecision(1) << (f->duplicationRatio() * 100.0) << "%\n\n"
                   << "Functions (" << f->m_functions.size() << "):\n";
                for(const FunctionMetrics& fn : f->m_functions)
                {
                    ss << "  L" << fn.m_startLine << "-L" << fn.m_endLine << "  " << fn.m_name
                       << "  [cyc=" << fn.m_cyclomaticComplexity
                       << ", depth=" << formatCallDepth(fn.m_maxCallDepth) << "]\n";
                }
                return ss.str();
            }
        }

        std::ostringstream overview{};
        overview << "=== Repository Static Code Analysis ===\n\n"
                 << "Analyzed Files:        " << res.m_files.size() << "\n"
                 << "Code / Comment / Blank: " << res.m_totalCodeLines << " / "
                 << res.m_totalCommentLines << " / " << res.m_totalBlankLines << "\n"
                 << "Logical Statements:    " << res.m_totalStatements << "\n"
                 << "Total Complexity:      " << res.m_totalComplexity << "\n"
                 << "Max Call Depth:        " << formatCallDepth(res.m_maxCallDepth) << "\n"
                 << "Structural Duplication: " << std::fixed << std::setprecision(1)
                 << (res.duplicationRatio() * 100.0) << "% (" << res.m_cloneGroups.size() << " clone groups)\n"
                 << "Violations Detected:   " << res.m_violations.size() << "\n";
        return overview.str();
    }

    WorkerPool::WorkerPool(InboxSet& inboxes, WakeSignal& wake, const std::string_view initialRootDir)
        : m_inboxes(inboxes)
        , m_wake(wake)
        , m_initialRootDir(initialRootDir.empty() ? "." : std::string{ initialRootDir })
        , m_backgroundIndexer(m_symbolIndex)
        , m_storageJj(m_initialRootDir)
        , m_formatParser(ts_parser_new())
        , m_aiJj(m_initialRootDir)
        , m_aiAstParser(ts_parser_new())
    {
        AiConfig initialCfg{ loadOrCreateAiConfig(m_initialRootDir) };
        m_agentManager = std::make_unique<AgentManager>(
            m_initialRootDir,
            std::move(initialCfg),
            &m_llmClient,
            &m_aiJj);
    }

    WorkerPool::~WorkerPool()
    {
        stop();
    }

    void WorkerPool::start()
    {
        if(m_started) return;

        m_stopRequested.store(false, std::memory_order_release);
        m_started = true;

        (void)m_backgroundIndexer.startIndexing(m_initialRootDir);

        m_searchThread = std::thread(&WorkerPool::searchThreadEntry, this);
        m_storageThread = std::thread(&WorkerPool::storageThreadEntry, this);
        m_analysisThread = std::thread(&WorkerPool::analysisThreadEntry, this);
        m_aiThread = std::thread(&WorkerPool::aiThreadEntry, this);

        m_termWatchThread = std::thread(&WorkerPool::terminalWatchThreadEntry, this);
    }

    void WorkerPool::stop()
    {
        if(!m_started) return;

        m_stopRequested.store(true, std::memory_order_release);
        m_aiCancelCurrent.store(true, std::memory_order_release);

        m_backgroundIndexer.stop();
        if(m_backgroundIndexer.isCacheDirty() || m_symbolIndex.hasPendingCompaction())
        {
            m_symbolIndex.compact();
            (void)m_backgroundIndexer.saveCache();
        }

        m_searchCv.notify_all();
        m_storageCv.notify_all();
        m_analysisCv.notify_all();
        m_aiCv.notify_all();

        m_termPipeCv.notify_all();

        if(m_searchThread.joinable()) m_searchThread.join();

        if(m_storageThread.joinable()) m_storageThread.join();

        if(m_analysisThread.joinable()) m_analysisThread.join();

        if(m_aiThread.joinable()) m_aiThread.join();

        if(m_termWatchThread.joinable()) m_termWatchThread.join();

        m_started = false;
    }

    void WorkerPool::submitOutboxes(OutboxSet& outboxes)
    {
        if(!outboxes.m_search.empty())
        {
            {
                std::lock_guard<std::mutex> lock{ m_searchMutex };
                for (SearchRequest& r : outboxes.m_search)
                {
                    m_latestSearchGen.store(r.m_menuGeneration, std::memory_order_release);
                    m_latestSearchRev.store(r.m_queryRevision, std::memory_order_release);
                    m_searchQueue.push_back(std::move(r));
                }
            }
            outboxes.m_search.clear();

            m_searchCv.notify_one();
        }

        if(!outboxes.m_storage.empty())
        {
            {
                std::lock_guard<std::mutex> lock{ m_storageMutex };
                for (StorageRequest& r : outboxes.m_storage) m_storageQueue.push_back(std::move(r));
            }

            outboxes.m_storage.clear();
            m_storageCv.notify_one();
        }

        if(!outboxes.m_analysis.empty())
        {
            {
                std::lock_guard<std::mutex> lock{ m_analysisMutex };
                for (AnalysisRequest& r : outboxes.m_analysis) m_analysisQueue.push_back(std::move(r));
            }

            outboxes.m_analysis.clear();
            m_analysisCv.notify_one();
        }

        if(!outboxes.m_ai.empty())
        {
            {
                std::lock_guard<std::mutex> lock{ m_aiMutex };
                for (AiRequest& r : outboxes.m_ai)
                {
                    if(r.m_kind == AiRequestKind::AskStream || r.m_kind == AiRequestKind::CompleteFim)
                    {
                        m_aiCancelCurrent.store(true, std::memory_order_release);
                    }

                    m_aiQueue.push_back(std::move(r));
                }
            }
            outboxes.m_ai.clear();

            m_aiCv.notify_one();
        }
    }

    void WorkerPool::syncWatchedTerminalPipes(const EditorState& state)
    {
        std::vector<WatchedTerminalPipe> next{};
        for (const LiveTerminalSession& s : state.m_terminals)
        {
            if(!s.m_process.isStarted() || s.m_exitNotified) continue;

#ifdef _WIN32
            if(s.m_process.stdoutNativeHandle() != nullptr)
            {
                next.push_back(WatchedTerminalPipe{ s.m_bufferId, s.m_process.stdoutNativeHandle() });
            }
#else
            if(s.m_process.stdoutNativeFd() >= 0)
            {
                next.push_back(WatchedTerminalPipe{ s.m_bufferId, s.m_process.stdoutNativeFd() });
            }
#endif
        }

        {
            std::lock_guard<std::mutex> lock{ m_termPipeMutex };
            m_watchedPipes = std::move(next);
        }

        m_termPipeCv.notify_one();
    }

    void WorkerPool::searchThreadEntry(WorkerPool* self) noexcept
    {
        for(;;)
        {
            std::vector<SearchRequest> batch{};
            {
                std::unique_lock<std::mutex> lock{ self->m_searchMutex };
                while(!self->m_stopRequested.load(std::memory_order_acquire) && self->m_searchQueue.empty())
                {
                    self->m_searchCv.wait(lock);
                }

                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                batch.swap(self->m_searchQueue);
            }

            for (const SearchRequest& req : batch)
            {
                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                uint64_t latestGen{ 0ULL };
                uint64_t latestRev{ 0ULL };
                {
                    std::lock_guard<std::mutex> lock{ self->m_searchMutex };
                    latestGen = self->m_latestSearchGen.load(std::memory_order_relaxed);
                    latestRev = self->m_latestSearchRev.load(std::memory_order_relaxed);
                }

                if(req.m_menuGeneration != latestGen || req.m_queryRevision != latestRev)
                {
                    continue; // Superseded by newer keystroke
                }

                self->executeSearchJob(req);
            }
        }
    }

    void WorkerPool::storageThreadEntry(WorkerPool* self) noexcept
    {
        for(;;)
        {
            std::vector<StorageRequest> batch{};
            {
                std::unique_lock<std::mutex> lock{ self->m_storageMutex };
                while(!self->m_stopRequested.load(std::memory_order_acquire) && self->m_storageQueue.empty())
                {
                    self->m_storageCv.wait(lock);
                }

                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                batch.swap(self->m_storageQueue);
            }

            for (StorageRequest& req : batch)
            {
                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                self->executeStorageJob(req);
            }
        }
    }

    void WorkerPool::analysisThreadEntry(WorkerPool* self) noexcept
    {
        for(;;)
        {
            std::vector<AnalysisRequest> batch{};
            {
                std::unique_lock<std::mutex> lock{ self->m_analysisMutex };
                while(!self->m_stopRequested.load(std::memory_order_acquire) && self->m_analysisQueue.empty())
                {
                    self->m_analysisCv.wait(lock);
                }

                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                batch.swap(self->m_analysisQueue);
            }

            for (AnalysisRequest& req : batch)
            {
                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                self->executeAnalysisJob(req);
            }
            (void)self->m_backgroundIndexer.tickCompaction(std::chrono::seconds{ 5 });
        }
    }

    void WorkerPool::aiThreadEntry(WorkerPool* self) noexcept
    {
        // Push initial AI config role list & readiness snapshot on startup
        {
            AiCompletion initMsg{};
            initMsg.m_kind = AiRequestKind::ReloadConfig;
            initMsg.m_engineReady = self->m_llmClient.isReady();
            for (const auto& [rName, role] : self->m_agentManager->config().m_roles)
            {
                (void)role;
                initMsg.m_roleNames.push_back(rName);
            }
            self->m_inboxes.pushAi(std::move(initMsg), self->m_wake);
        }

        for(;;)
        {
            std::vector<AiRequest> batch{};
            {
                std::unique_lock<std::mutex> lock{ self->m_aiMutex };
                while(!self->m_stopRequested.load(std::memory_order_acquire) && self->m_aiQueue.empty())
                {
                    self->m_aiCv.wait(lock);
                }

                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

                batch.swap(self->m_aiQueue);
            }

            for (AiRequest& req : batch)
			{
			    self->m_aiCancelCurrent.store(false, std::memory_order_release);
			    if(self->m_stopRequested.load(std::memory_order_acquire)) return;
			
			    self->executeAiJob(req);
			}
        }
    }

    void WorkerPool::terminalWatchThreadEntry(WorkerPool* self) noexcept
    {
        for(;;)
        {
            bool anyPipeReady{ false };
            {
                std::unique_lock<std::mutex> lock{ self->m_termPipeMutex };
                while(!self->m_stopRequested.load(std::memory_order_acquire) && self->m_watchedPipes.empty())
                {
                    self->m_termPipeCv.wait(lock); // 0% CPU when no terminal buffers are active
                }

                if(self->m_stopRequested.load(std::memory_order_acquire)) return;

#ifdef _WIN32
                for (const WatchedTerminalPipe& wp : self->m_watchedPipes)
                {
                    DWORD avail{ 0 };
                    if(!PeekNamedPipe(
                        static_cast<HANDLE>(wp.m_handle),
                        nullptr,
                        0,
                        nullptr,
                        &avail,
                        nullptr) || avail > 0)
                    {
                        anyPipeReady = true;
                        break;
                    }
                }
#else
                std::vector<pollfd> pfds{};
                pfds.reserve(self->m_watchedPipes.size());
                for (const WatchedTerminalPipe& wp : self->m_watchedPipes)
                {
                    pfds.push_back(pollfd{ wp.m_fd, POLLIN | POLLHUP | POLLERR, 0 });
                }
                if(!pfds.empty() && ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 0) > 0)
                {
                    anyPipeReady = true;
                }
#endif
                if(!anyPipeReady)
                {
                    self->m_termPipeCv.wait_for(lock, std::chrono::milliseconds{ 16 });
                }
            }

            if(anyPipeReady)
            {
                self->m_wake.notify();
                std::this_thread::sleep_for(std::chrono::milliseconds{ 16 });
            }
        }
    }

    void WorkerPool::executeSearchJob(const SearchRequest& req)
    {
        SearchCompletion out{};
        out.m_kind = req.m_kind;
        out.m_menuGeneration = req.m_menuGeneration;
        out.m_queryRevision = req.m_queryRevision;

        const std::string root{ req.m_rootDir.empty() ? "." : req.m_rootDir };

        if(req.m_kind == SearchRequestKind::ListWorkspaceFiles)
        {
            out.m_discoveredFiles = getSearchableFiles(root);
            const std::vector<SearchResult> matches{ fuzzySearchPaths(req.m_query, out.m_discoveredFiles) };
            out.m_rows.reserve(matches.size());
            for (const SearchResult& m : matches)
            {
                const auto [fn, dir]{ splitSearchPath(m.m_filePath) };
                out.m_rows.push_back(AsyncMenuRow{ .m_label = std::string{ fn }, .m_detail = std::string{ dir }, .m_targetPath = m.m_filePath });
            }
        }
        else if(req.m_kind == SearchRequestKind::GrepWorkspaceFiles)
        {
            const std::string fuzzyRegex{ buildFuzzyGrepRegex(req.m_query) };
            const std::vector<SearchResult> candidates{ ripgrepSearchDirectory(root, fuzzyRegex) };

            struct ScoredHit
            {
                int32_t m_score{ 0 };
                size_t m_index{ 0ULL };
            };

            std::vector<ScoredHit> scored{};
            scored.reserve(candidates.size());

            for(size_t i{ 0ULL }; i < candidates.size(); ++i)
            {
                int32_t score{ 0 };
                if(matchQueryAgainstLine(req.m_query, candidates[i].m_matchPreview, score))
                {
                    scored.push_back(ScoredHit{ score, i });
                }
            }

            std::sort(
                scored.begin(),
                scored.end(),
                [&candidates](const ScoredHit& a, const ScoredHit& b) noexcept
                {
                    if(a.m_score != b.m_score) return a.m_score > b.m_score;

                    const SearchResult& ma{ candidates[a.m_index] };
                    const SearchResult& mb{ candidates[b.m_index] };
                    if(ma.m_filePath != mb.m_filePath) return ma.m_filePath < mb.m_filePath;

                    return ma.m_lineNumber < mb.m_lineNumber;
                });

            constexpr size_t kMaxResults{ 500ULL };
            const size_t limit{ std::min(scored.size(), kMaxResults) };
            out.m_rows.reserve(limit);

            for(size_t i{ 0ULL }; i < limit; ++i)
            {
                const SearchResult& m{ candidates[scored[i].m_index] };
                const auto [fn, dir]{ splitSearchPath(m.m_filePath) };
                (void)dir;
                out.m_rows.push_back(AsyncMenuRow{ .m_label = std::string{ fn } + ":" + std::to_string(m.m_lineNumber), .m_detail = std::string{ trimHorizontalWhitespace(m.m_matchPreview) }, .m_targetPath = m.m_filePath, .m_targetLine = m.m_lineNumber });
            }
        }
        else if(req.m_kind == SearchRequestKind::ScanReplaceFiles)
        {
            out.m_isReplaceList = true;
            if(!req.m_query.empty())
            {
                const std::vector<std::string> files{ getSearchableFiles(root) };
                std::string fileText{};
                for (const std::string& path : files)
                {
                    if(!readNormalizedHistoryDiskFile(path, fileText)) continue;

                    if(fileText.size() > (2ULL * 1024ULL * 1024ULL) || fileText.find('\0') != std::string::npos)
                    {
                        continue;
                    }

                    size_t lineStart{ 0ULL };
                    size_t lineNum{ 1ULL };
                    while(lineStart <= fileText.size())
                    {
                        const size_t lineEnd{ fileText.find('\n', lineStart) };
                        const std::string_view lineView{
                            (lineEnd == std::string::npos)
                                ? std::string_view{ fileText }.substr(lineStart)
                                : std::string_view{ fileText }.substr(lineStart, lineEnd - lineStart)
                        };

                        size_t pos{ 0ULL };
                        while((pos = lineView.find(req.m_query, pos)) != std::string_view::npos)
                        {
                            out.m_rows.push_back(AsyncMenuRow{ .m_label = path + ":" + std::to_string(lineNum), .m_detail = std::string{ trimHorizontalWhitespace(lineView) }, .m_targetPath = path, .m_targetLine = lineNum, .m_targetByteOffset = lineStart + pos, .m_matchLength = req.m_query.size(), .m_toggleable = true, .m_checked = true });
                            pos += req.m_query.size();
                        }
                        if(lineEnd == std::string::npos) break;

                        lineStart = lineEnd + 1ULL;
                        ++lineNum;
                    }
                }
            }
        }
        else if(req.m_kind == SearchRequestKind::ListDirectoryEntries || req.m_kind == SearchRequestKind::ListModelEntries)
        {
            std::error_code ec{};
            const std::filesystem::path curDir{ std::filesystem::weakly_canonical(root, ec) };
            const std::filesystem::path validDir{ ec ? std::filesystem::path{ root } : curDir };
            const std::string curStr{ validDir.generic_string() };

            const bool isDirPicker{ req.m_kind == SearchRequestKind::ListDirectoryEntries };
            const bool isModelPicker{ req.m_kind == SearchRequestKind::ListModelEntries };

            std::vector<AsyncMenuRow> headerRows{};
            std::vector<AsyncMenuRow> entryRows{};

            if(isDirPicker)
            {
                const bool curTaken{
                    std::find(req.m_takenDirs.begin(), req.m_takenDirs.end(), curStr) != req.m_takenDirs.end()
                };
                headerRows.push_back(AsyncMenuRow{ .m_label = curTaken ? "[Select Current Directory] (already added)" : "[Select Current Directory]", .m_detail = curStr, .m_targetPath = curStr, .m_isDirectory = false, .m_isDisabled = curTaken });
            }

            if((isDirPicker || isModelPicker) && validDir.has_parent_path() && validDir.parent_path() != validDir)
            {
                const std::string parentStr{ validDir.parent_path().generic_string() };
                headerRows.push_back(AsyncMenuRow{ .m_label = "../", .m_detail = parentStr, .m_targetPath = parentStr, .m_isDirectory = true });
            }

            for(std::filesystem::directory_iterator it{ validDir, std::filesystem::directory_options::skip_permission_denied, ec };
                 !ec && it != std::filesystem::directory_iterator{};
                 it.increment(ec))
            {
                std::error_code typeEc{};
                const std::string name{ it->path().filename().string() };
                if(name.empty() || name == ".git" || name == ".jj" || name == ".spectre") continue;

                if(!req.m_query.empty())
                {
                    int32_t sc{ 0 };
                    if(!fuzzyMatchLine(req.m_query, name, sc)) continue;
                }

                const bool isDir{ it->is_directory(typeEc) && !typeEc };
                std::error_code canonEntryEc{};
                const std::filesystem::path canonEntry{ std::filesystem::weakly_canonical(it->path(), canonEntryEc) };
                const std::string fullStr{
                    (!canonEntryEc && !canonEntry.empty())
                        ? canonEntry.generic_string()
                        : it->path().lexically_normal().generic_string()
                };

                if(isDir)
                {
                    const bool taken{
                        isDirPicker &&
                        std::find(req.m_takenDirs.begin(), req.m_takenDirs.end(), fullStr) != req.m_takenDirs.end()
                    };

                    entryRows.push_back(AsyncMenuRow{ .m_label = name + "/", .m_detail = taken ? "[already added]" : "[dir]", .m_targetPath = fullStr, .m_isDirectory = true, .m_isDisabled = taken });
                }
                else if(isModelPicker && (name.ends_with(".gguf") || name.ends_with(".GGUF")))
                {
                    entryRows.push_back(AsyncMenuRow{ .m_label = name, .m_detail = "[gguf model]", .m_targetPath = fullStr, .m_isDirectory = false });
                }
            }

            std::sort(
                entryRows.begin(),
                entryRows.end(),
                [](const AsyncMenuRow& a, const AsyncMenuRow& b) noexcept
                {
                    if(a.m_isDirectory != b.m_isDirectory)
                    {
                        return a.m_isDirectory;
                    }

                    const size_t minLen{ std::min(a.m_label.size(), b.m_label.size()) };
                    for(size_t i{ 0ULL }; i < minLen; ++i)
                    {
                        const unsigned char ca{ static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a.m_label[i]))) };
                        const unsigned char cb{ static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b.m_label[i]))) };
                        if(ca != cb) return ca < cb;
                    }
                    return a.m_label.size() < b.m_label.size();
                });

            out.m_rows.reserve(headerRows.size() + entryRows.size());
            for(AsyncMenuRow& r : headerRows) out.m_rows.push_back(std::move(r));
            for(AsyncMenuRow& r : entryRows) out.m_rows.push_back(std::move(r));
        }
        else if(req.m_kind == SearchRequestKind::LookupSymbols)
        {
            const std::string_view q{ trimHorizontalWhitespace(req.m_query) };
            const std::vector<IndexedSymbol> syms{ m_symbolIndex.getAllSymbols() };
            for (const IndexedSymbol& s : syms)
            {
                int32_t sc{ 0 };
                if(!matchSymbolQuery(q, s, sc)) continue;

                std::filesystem::path fullTarget{ s.m_filePath };
                if(fullTarget.is_relative() && !root.empty() && root != ".")
                {
                    fullTarget = (std::filesystem::path{ root } / fullTarget).lexically_normal();
                }

                out.m_rows.push_back(AsyncMenuRow{ .m_label = formatSymbolLookupLabel(s), .m_detail = formatSymbolLookupPreview(s), .m_targetPath = fullTarget.generic_string(), .m_targetLine = s.m_lineNumber });
                if(out.m_rows.size() >= 256ULL) break;
            }

            if(out.m_rows.size() < 256ULL)
            {
                const std::vector<ExternalSymbolHit> extSyms{ m_externalRegistry.collectAllSymbols(root) };
                for (const ExternalSymbolHit& hit : extSyms)
                {
                    int32_t sc{ 0 };
                    if(!matchSymbolQuery(q, hit.m_symbol, sc)) continue;

                    out.m_rows.push_back(AsyncMenuRow{ .m_label = formatSymbolLookupLabel(hit.m_symbol), .m_detail = "[ext:" + hit.m_depName + "] " + formatSymbolLookupPreview(hit.m_symbol), .m_targetPath = hit.m_symbol.m_filePath, .m_targetLine = hit.m_symbol.m_lineNumber });
                    if(out.m_rows.size() >= 256ULL) break;
                }
            }
        }

        m_inboxes.pushSearch(std::move(out), m_wake);
    }

    void WorkerPool::executeStorageJob(StorageRequest& req)
    {
        const std::string root{ req.m_rootDir.empty() ? m_initialRootDir : req.m_rootDir };
        m_storageJj.setWorkingDirectory(root);

        if(req.m_kind == StorageRequestKind::LoadPreviewFile)
        {
            StorageCompletion out{};
            out.m_kind = StorageRequestKind::LoadPreviewFile;
            out.m_menuGeneration = req.m_menuGeneration;
            out.m_ticket = req.m_ticket;

            out.m_workspaceId = req.m_workspaceId;
            out.m_filePath = req.m_filePath;
            out.m_ok = readNormalizedHistoryDiskFile(req.m_filePath, out.m_text);
            m_inboxes.pushStorage(std::move(out), m_wake);

            return;
        }

        if(req.m_kind == StorageRequestKind::HydrateBuffer)
        {
            StorageCompletion out{};
            out.m_kind = StorageRequestKind::HydrateBuffer;
            out.m_workspaceId = req.m_workspaceId;
            out.m_bufferId = req.m_bufferId;

            out.m_filePath = req.m_filePath;
            out.m_ok = readNormalizedHistoryDiskFile(req.m_filePath, out.m_text);
            if(out.m_ok && !req.m_filePath.empty())
            {
                (void)m_history.loadFileHistory(root, req.m_filePath, out.m_text);
            }

            m_inboxes.pushStorage(std::move(out), m_wake);
            return;
        }

        if(req.m_kind == StorageRequestKind::SaveBuffer)
        {
            const bool ok{ writeFileAtomically(req.m_filePath, req.m_payload) };
            if(ok && !req.m_filePath.empty())
            {
                (void)m_history.saveFileHistory(root, req.m_filePath);
            }

            m_inboxes.pushStorage(StorageCompletion{ .m_kind = StorageRequestKind::SaveBuffer, .m_workspaceId = req.m_workspaceId, .m_bufferId = req.m_bufferId, .m_revision = req.m_revision, .m_ok = ok, .m_filePath = req.m_filePath }, m_wake);
            return;
        }

        if(req.m_kind == StorageRequestKind::CreateFileOnDisk)
        {
            std::error_code ec{};
            if(!std::filesystem::exists(req.m_filePath, ec))
            {
                (void)writeFileAtomically(req.m_filePath, "");
            }

            (void)m_history.registerFile(req.m_filePath, "");
            return;
        }

        if(req.m_kind == StorageRequestKind::ApplyFileReplacements)
        {
            std::unordered_map<std::string, std::vector<FileReplacementPatch>> byFile{};
            for (const FileReplacementPatch& p : req.m_patches)
            {
                byFile[p.m_filePath].push_back(p);
            }

            for (auto& [path, patches] : byFile)
            {
                std::string diskText{};
                if(!readNormalizedHistoryDiskFile(path, diskText)) continue;

                std::sort(patches.begin(), patches.end(), &compareFilePatchOffsetDesc);

                const std::string updated{ applyFileReplacementPatches(diskText, patches, req.m_replaceTarget) };

                (void)writeFileAtomically(path, updated);
            }
            return;
        }

        if(req.m_kind == StorageRequestKind::AppendUndoCommit)
        {
            if(!req.m_filePath.empty() && !req.m_undoDeltas.empty())
            {
                if(!m_history.subtreeFor(req.m_filePath))
                {
                    (void)m_history.loadFileHistory(root, req.m_filePath, req.m_payload);
                }

                (void)m_history.recordCommit(
                    req.m_filePath,
                    req.m_payload,
                    req.m_cursorBefore,
                    req.m_cursorAfter,
                    std::move(req.m_undoDeltas));
                (void)m_history.saveFileHistory(root, req.m_filePath);
            }

            return;
        }

        if(req.m_kind == StorageRequestKind::RequestUndoStep || req.m_kind == StorageRequestKind::RequestRedoStep)
        {
            const bool isRedo{ req.m_kind == StorageRequestKind::RequestRedoStep };
            if(!m_history.subtreeFor(req.m_filePath))
            {
                (void)m_history.loadFileHistory(root, req.m_filePath, req.m_payload);
            }

            std::string working{ req.m_payload };
            size_t restoredCursor{ 0ULL };
            bool anyApplied{ false };

            for(uint32_t s{ 0U }; s < std::max(1U, req.m_stepCount); ++s)
            {
                auto stepRes{
                    isRedo
                        ? m_history.redo(req.m_filePath, working, std::nullopt, &restoredCursor)
                        : m_history.undo(req.m_filePath, working, &restoredCursor)
                };
                if(!stepRes.has_value()) break;

                working = std::move(*stepRes);
                anyApplied = true;
            }

            if(anyApplied)
            {
                (void)writeFileAtomically(req.m_filePath, working);
                (void)m_history.saveFileHistory(root, req.m_filePath);
                m_inboxes.pushStorage(StorageCompletion{ .m_kind = req.m_kind, .m_workspaceId = req.m_workspaceId, .m_bufferId = req.m_bufferId, .m_bufferMutated = true, .m_filePath = req.m_filePath, .m_text = std::move(working), .m_restoredCursorOffset = restoredCursor }, m_wake);
            }

            return;
        }

        if(req.m_kind == StorageRequestKind::QueryGraphRows)
        {
            StorageCompletion out{};
            out.m_kind = StorageRequestKind::QueryGraphRows;
            out.m_graphBackend = req.m_graphBackend;
            out.m_menuGeneration = req.m_menuGeneration;

            out.m_ticket = req.m_ticket;
            out.m_workspaceId = req.m_workspaceId;
            out.m_bufferId = req.m_bufferId;

            if(req.m_graphBackend == GraphBackendKind::JujutsuDiff)
            {
                out.m_text = m_storageJj.getDiff("@").value_or("(no jj diff available)");
            }
            else if(req.m_graphBackend == GraphBackendKind::JujutsuLog)
            {
                DagProjectionOutput proj{ projectJujutsuLogRows(m_storageJj.getRevisionLog(64ULL)) };
                if(!proj.m_rows.empty())
                {
                    const size_t cIdx{ proj.m_hasPreferredCursor ? proj.m_preferredCursorIndex : 0ULL };
                    out.m_text = m_storageJj.getDiff(proj.m_rows[cIdx].m_revisionId).value_or("(no diff)");
                }

                out.m_graphRows = std::move(proj.m_rows);
                out.m_preferredCursorIndex = proj.m_preferredCursorIndex;
                out.m_hasPreferredCursor = proj.m_hasPreferredCursor;
            }
            else
            {
                if(!req.m_filePath.empty() && !m_history.subtreeFor(req.m_filePath))
                {
                    (void)m_history.loadFileHistory(root, req.m_filePath, req.m_payload);
                }

                DagProjectionOutput proj{ m_history.buildDagProjection(req.m_filePath, {}) };
                if(!proj.m_rows.empty())
                {
                    const size_t cIdx{ proj.m_hasPreferredCursor ? proj.m_preferredCursorIndex : 0ULL };
                    out.m_text = m_history.buildNodePreview(
                        proj.m_rows[cIdx].m_nodeId,
                        req.m_payload,
                        req.m_graphDiffView,
                        out.m_focusLine);
                }

                out.m_graphRows = std::move(proj.m_rows);
                out.m_preferredCursorIndex = proj.m_preferredCursorIndex;
                out.m_hasPreferredCursor = proj.m_hasPreferredCursor;
            }

            m_inboxes.pushStorage(std::move(out), m_wake);
            return;
        }

        if(req.m_kind == StorageRequestKind::QueryGraphPreview)
        {
            StorageCompletion out{};
            out.m_kind = StorageRequestKind::QueryGraphPreview;
            out.m_graphBackend = req.m_graphBackend;
            out.m_menuGeneration = req.m_menuGeneration;

            out.m_ticket = req.m_ticket;

            if(req.m_graphBackend == GraphBackendKind::JujutsuLog || req.m_graphBackend == GraphBackendKind::JujutsuDiff)
            {
                out.m_text = m_storageJj.getDiff(req.m_payload.empty() ? "@" : req.m_payload).value_or("(no diff)");
            }
            else
            {
                out.m_text = m_history.buildNodePreview(
                    req.m_cursorNodeId,
                    req.m_payload,
                    req.m_graphDiffView,
                    out.m_focusLine);
            }

            m_inboxes.pushStorage(std::move(out), m_wake);
            return;
        }

        if(req.m_kind == StorageRequestKind::ExecuteGraphOp)
        {
            if(!req.m_filePath.empty() && !m_history.subtreeFor(req.m_filePath))
            {
                (void)m_history.loadFileHistory(root, req.m_filePath, req.m_payload);
            }

            StorageCompletion out{};
            out.m_kind = StorageRequestKind::ExecuteGraphOp;
            out.m_menuGeneration = req.m_menuGeneration;
            out.m_workspaceId = req.m_workspaceId;

            out.m_bufferId = req.m_bufferId;
            out.m_filePath = req.m_filePath;

            const std::optional<uint64_t> ancA{ req.m_hasAnchorA ? std::optional<uint64_t>{ req.m_anchorA } : std::nullopt };
            const std::optional<uint64_t> ancB{ req.m_hasAnchorB ? std::optional<uint64_t>{ req.m_anchorB } : std::nullopt };

            auto updated{ m_history.executeDagOperation(
                req.m_graphOp,
                req.m_filePath,
                req.m_cursorNodeId,
                ancA,
                ancB,
                req.m_selectedNodeIds,
                req.m_payload,
                out.m_statusMessage,
                &out.m_restoredCursorOffset) };

            if(updated.has_value())
            {
                out.m_bufferMutated = true;
                out.m_text = std::move(*updated);
                (void)writeFileAtomically(req.m_filePath, out.m_text);
                (void)m_history.saveFileHistory(root, req.m_filePath);
            }

            DagProjectionOutput proj{ m_history.buildDagProjection(req.m_filePath, {}) };
            out.m_graphRows = std::move(proj.m_rows);
            out.m_preferredCursorIndex = proj.m_preferredCursorIndex;
            out.m_hasPreferredCursor = proj.m_hasPreferredCursor;

            m_inboxes.pushStorage(std::move(out), m_wake);
        }
    }

    void WorkerPool::refreshRepoAnalysisIfStale(const std::string& rootDir)
    {
        const std::string root{ rootDir.empty() ? m_initialRootDir : rootDir };
        if(m_repoAnalysis.m_valid && !m_repoAnalysis.m_dirty && m_repoAnalysis.m_rootDirectory == root)
        {
            return;
        }

        const std::vector<std::string> files{ getSearchableFiles(root) };
        std::vector<FileAnalysisResult> fileResults{};
        std::string diskText{};

        for (const std::string& path : files)
        {
            if(m_stopRequested.load(std::memory_order_acquire)) return;

            const Language lang{ detectIndexLanguageFromPath(path) };
            if(!isTsLanguageSupported(lang) || lang == Language::Markdown) continue;

            if(!readNormalizedHistoryDiskFile(path, diskText)) continue;

            const std::string relKey{ normalizeAnalysisPath(path, root) };
            fileResults.push_back(analyzeSourceWithParser(
                m_formatParser.get(),
                lang,
                relKey.empty() ? path : relKey,
                diskText,
                m_repoAnalysis.m_config));
        }

        RepoAnalysisResult aggregated{ aggregateRepoAnalysis(std::move(fileResults), m_repoAnalysis.m_config) };
        m_repoAnalysis.setResult(root, std::move(aggregated));
    }

    void WorkerPool::executeAnalysisJob(AnalysisRequest& req)
	{
	    if(req.m_kind == AnalysisRequestKind::SyncExternalIndex)
	    {
	        AnalysisCompletion done{};
	        done.m_kind = AnalysisRequestKind::SyncExternalIndex;
	        done.m_workspaceId = req.m_workspaceId;
	        done.m_externalStatuses = m_externalRegistry.syncWorkspaceRoots(
	            req.m_workspaceId,
	            req.m_rootDir,
	            req.m_externalRoots,
	            req.m_forceRebuildExternal,
	            kSymbolExtractorVersion,
	            &extractFileSymbolsForIndex);
	
	        m_inboxes.pushAnalysis(std::move(done), m_wake);
	        return;
	    }
	
	    if(req.m_kind == AnalysisRequestKind::RequestCompletions)
	    {
	        const uint64_t docKey{ packWorkspaceBufferKey(req.m_workspaceId, req.m_bufferId) };
	        AstDocument& doc{ m_astDocs[docKey] };
	
	        if(doc.tree() == nullptr || doc.language() != req.m_language || doc.revision() != req.m_revision)
	        {
	            (void)doc.resetFullSnapshot(req.m_language, req.m_revision, req.m_sourceSnapshot);
	        }
	
	        AnalysisCompletion out{};
	        out.m_kind = AnalysisRequestKind::RequestCompletions;
	        out.m_queryRevision = req.m_queryRevision;
	        out.m_workspaceId = req.m_workspaceId;
	
	        out.m_bufferId = req.m_bufferId;
	        out.m_revision = req.m_revision;
	
	        if(doc.tree() != nullptr)
	        {
	            CompletionResult res{ generateCompletionsFromTree(
	                doc.tree(),
	                doc.source(),
	                req.m_language,
	                req.m_cursorOffset,
	                &m_symbolIndex,
	                req.m_filePath) };
	
	            if(res.m_items.size() < 128ULL)
	            {
	                std::string inferredOwner{};
	                for (const CompletionItem& item : res.m_items)
	                {
	                    if(!item.m_ownerType.empty())
	                    {
	                        inferredOwner = item.m_ownerType;
	                        break;
	                    }
	                }
	
	                if(!inferredOwner.empty())
	                {
	                    const std::vector<ExternalMemberHit> extMembers{
	                        m_externalRegistry.queryMembersOfType(req.m_workspaceId, inferredOwner, true)
	                    };
	
	                    for (const ExternalMemberHit& hit : extMembers)
	                    {
	                        const IndexedSymbol& sym{ hit.m_match.m_symbol };
	                        if(sym.m_name.empty()) continue;
	
	                        if(!res.m_prefix.empty() && !sym.m_name.starts_with(res.m_prefix))
	                        {
	                            continue;
	                        }
	
	                        const bool duplicate{ std::any_of(
	                            res.m_items.begin(),
	                            res.m_items.end(),
	                            [&sym](const CompletionItem& existing)
	                            {
	                                return existing.m_label == sym.m_name && existing.m_ownerType == sym.m_ownerType;
	                            }) };
	                        if(duplicate) continue;
	
	                        CompletionItem extItem{};
	                        extItem.m_label = sym.m_name;
	                        extItem.m_insertText = sym.m_name;
	                        if(res.m_prefix.size() <= sym.m_name.size() && sym.m_name.starts_with(res.m_prefix))
	                        {
	                            extItem.m_ghostText = sym.m_name.substr(res.m_prefix.size());
	                        }
	
	                        extItem.m_detail = "[ext:" + hit.m_depName + "] "
	                            + (sym.m_signature.empty() ? sym.m_returnType : sym.m_signature);
	                        extItem.m_ownerType = sym.m_ownerType;
	                        extItem.m_filePath = sym.m_filePath;
	
	                        extItem.m_kind = static_cast<decltype(extItem.m_kind)>(sym.m_kind);
	                        extItem.m_score = -20;
	                        extItem.m_inheritanceDepth = hit.m_match.m_inheritanceDepth;
	                        extItem.m_fromLiveBuffer = false;
	
	                        res.m_items.push_back(std::move(extItem));
	                        if(res.m_items.size() >= 128ULL) break;
	                    }
	                }
	                else
	                {
	                    const std::vector<ExternalSymbolHit> extHits{
	                        m_externalRegistry.collectAllSymbols(req.m_rootDir)
	                    };
	
	                    for (const ExternalSymbolHit& hit : extHits)
	                    {
	                        const IndexedSymbol& sym{ hit.m_symbol };
	                        if(sym.m_name.empty()) continue;
	
	                        if(!res.m_prefix.empty() && !sym.m_name.starts_with(res.m_prefix))
	                        {
	                            continue;
	                        }
	
	                        const bool duplicate{ std::any_of(
	                            res.m_items.begin(),
	                            res.m_items.end(),
	                            [&sym](const CompletionItem& existing)
	                            {
	                                return existing.m_label == sym.m_name && existing.m_ownerType == sym.m_ownerType;
	                            }) };
	                        if(duplicate) continue;
	
	                        CompletionItem extItem{};
	                        extItem.m_label = sym.m_name;
	                        extItem.m_insertText = sym.m_name;
	                        if(res.m_prefix.size() <= sym.m_name.size() && sym.m_name.starts_with(res.m_prefix))
	                        {
	                            extItem.m_ghostText = sym.m_name.substr(res.m_prefix.size());
	                        }
	
	                        extItem.m_detail = "[ext:" + hit.m_depName + "] "
	                            + (sym.m_signature.empty() ? sym.m_returnType : sym.m_signature);
	                        extItem.m_ownerType = sym.m_ownerType;
	                        extItem.m_filePath = sym.m_filePath;
	
	                        extItem.m_kind = static_cast<decltype(extItem.m_kind)>(sym.m_kind);
	                        extItem.m_score = -20;
	                        extItem.m_inheritanceDepth = 0U;
	                        extItem.m_fromLiveBuffer = false;
	
	                        res.m_items.push_back(std::move(extItem));
	                        if(res.m_items.size() >= 128ULL) break;
	                    }
	                }
	            }
	
	            out.m_hasCompletions = !res.m_items.empty();
	            out.m_completions.m_triggerRaw = static_cast<uint8_t>(res.m_trigger);
	            out.m_completions.m_replaceStart = res.m_replaceStart;
	            out.m_completions.m_replaceEnd = res.m_replaceEnd;
	
	            out.m_completions.m_prefix = std::move(res.m_prefix);
	            out.m_completions.m_items.reserve(res.m_items.size());
	
	            for (CompletionItem& item : res.m_items)
	            {
	                out.m_completions.m_items.push_back(AsyncCompletionItem{ .m_label = std::move(item.m_label), .m_insertText = std::move(item.m_insertText), .m_ghostText = std::move(item.m_ghostText), .m_detail = std::move(item.m_detail), .m_ownerType = std::move(item.m_ownerType), .m_filePath = std::move(item.m_filePath), .m_kindRaw = static_cast<uint8_t>(item.m_kind), .m_tierRaw = static_cast<uint32_t>(item.m_tier), .m_score = item.m_score, .m_inheritanceDepth = item.m_inheritanceDepth, .m_fromLiveBuffer = item.m_fromLiveBuffer });
	            }
	        }
	
	        m_inboxes.pushAnalysis(std::move(out), m_wake);
	        return;
	    }
	
	    if(req.m_kind == AnalysisRequestKind::StartWorkspaceIndex)
	    {
	        if(!req.m_rootDir.empty())
	        {
	            (void)m_backgroundIndexer.startIndexing(req.m_rootDir);
	
	            const std::vector<ExternalDepRoot> tomlRoots{ loadExternalDepsToml(req.m_rootDir) };
	            if(!tomlRoots.empty() && req.m_workspaceId != kInvalidId)
	            {
	                AnalysisCompletion extDone{};
	                extDone.m_kind = AnalysisRequestKind::SyncExternalIndex;
	                extDone.m_workspaceId = req.m_workspaceId;
	                extDone.m_externalStatuses = m_externalRegistry.syncWorkspaceRoots(
	                    req.m_workspaceId,
	                    req.m_rootDir,
	                    tomlRoots,
	                    false,
	                    kSymbolExtractorVersion,
	                    &extractFileSymbolsForIndex);
	
	                m_inboxes.pushAnalysis(std::move(extDone), m_wake);
	            }
	        }
	
	        return;
	    }
	
	    if(req.m_kind == AnalysisRequestKind::FormatBufferOnCommit)
	    {
	        const FormatResult fmt{ formatSourceText(
	            m_formatParser.get(),
	            req.m_sourceSnapshot,
	            req.m_language,
	            req.m_cursorOffsets) };
	        if(fmt.m_changed)
	        {
	            m_inboxes.pushAnalysis(AnalysisCompletion{ .m_kind = AnalysisRequestKind::FormatBufferOnCommit, .m_workspaceId = req.m_workspaceId, .m_bufferId = req.m_bufferId, .m_revision = req.m_revision, .m_formattedChanged = true, .m_formattedText = fmt.m_formattedText, .m_mappedCursors = fmt.m_mappedCursors }, m_wake);
	        }
	
	        return;
	    }
	
	    if(req.m_kind == AnalysisRequestKind::ParseBufferDelta)
	    {
	        if(req.m_workspaceId != kInvalidId)
	        {
	            m_repoAnalysis.m_dirty = true;
	        }
	
	        const uint64_t docKey{ packWorkspaceBufferKey(req.m_workspaceId, req.m_bufferId) };
	        AstDocument& doc{ m_astDocs[docKey] };
	
	        AnalysisCompletion out{};
	        out.m_kind = AnalysisRequestKind::ParseBufferDelta;
	        out.m_workspaceId = req.m_workspaceId;
	        out.m_bufferId = req.m_bufferId;
	
	        out.m_revision = req.m_revision;
	
	        if(doc.resetFullSnapshot(req.m_language, req.m_revision, req.m_sourceSnapshot))
	        {
	            out.m_highlight = m_highlighter.computeStyles(req.m_language, doc.tree(), doc.source().size());
	            out.m_hasHighlight = true;
	
	            if(!req.m_filePath.empty() && req.m_filePath.front() != '[')
	            {
	                (void)m_backgroundIndexer.refreshFromParsedTree(
	                    doc.tree(),
	                    doc.source(),
	                    req.m_language,
	                    req.m_filePath);
	            }
	
	            const FileAnalysisResult singleMetrics{
	                analyzeSyntaxTree(req.m_filePath, doc.source(), doc.tree(), m_repoAnalysis.m_config)
	            };
	
	            const FileAnalysisResult* cachedRepoFile{ m_repoAnalysis.findFile(req.m_filePath) };
	
	            if(req.m_workspaceId == kInvalidId && !doc.source().empty())
	            {
	                const std::string_view src{ doc.source() };
	                std::vector<uint32_t> byteBg(src.size(), BACKGROUND);
	
	                // 1. Yellow background on duplicated lines
	                if(cachedRepoFile && !cachedRepoFile->m_duplicatedLines.empty())
	                {
	                    size_t lineStart{ 0ULL };
	                    uint32_t lineNum{ 1U };
	                    size_t dupIdx{ 0ULL };
	                    const auto& dupLines{ cachedRepoFile->m_duplicatedLines };
	
	                    while(lineStart < src.size() && dupIdx < dupLines.size())
	                    {
	                        const size_t nl{ src.find('\n', lineStart) };
	                        const size_t lineEnd{ (nl == std::string_view::npos) ? src.size() : nl };
	
	                        while(dupIdx < dupLines.size() && dupLines[dupIdx] < lineNum) ++dupIdx;
	                        if(dupIdx < dupLines.size() && dupLines[dupIdx] == lineNum)
	                        {
	                            std::fill(
	                                byteBg.begin() + static_cast<std::ptrdiff_t>(lineStart),
	                                byteBg.begin() + static_cast<std::ptrdiff_t>(lineEnd),
	                                ANALYSIS_DUPLICATE_BG);
	
	                            ++dupIdx;
	                        }
	
	                        if(nl == std::string_view::npos) break;
	
	                        lineStart = nl + 1ULL;
	                        ++lineNum;
	                    }
	                }
	
	                // 2. Red background on conditional/branch tokens (overrides yellow on overlap)
	                for(const MetricSpan& sp : singleMetrics.m_complexitySpans)
	                {
	                    const size_t s{ std::min(static_cast<size_t>(sp.m_startByte), src.size()) };
	                    const size_t e{ std::min(static_cast<size_t>(sp.m_endByte), src.size()) };
	                    if(s < e)
	                    {
	                        std::fill(
	                            byteBg.begin() + static_cast<std::ptrdiff_t>(s),
	                            byteBg.begin() + static_cast<std::ptrdiff_t>(e),
	                            ANALYSIS_CONDITIONAL_BG);
	                    }
	                }
	
	                // 3. Run-length encode into Buffer's (offset, color) format
	                uint32_t prevBg{ BACKGROUND };
	                for(size_t i{ 0ULL }; i < byteBg.size(); ++i)
	                {
	                    if(byteBg[i] != prevBg)
	                    {
	                        out.m_backgroundOffset.push_back(static_cast<uint32_t>(i));
	                        out.m_background.push_back(byteBg[i]);
	                        prevBg = byteBg[i];
	                    }
	                }
	                out.m_hasBackgroundOverlay = !out.m_backgroundOffset.empty();
	            }
	
	            WindowMetricsSnapshot snap{};
	            snap.m_fileComplexity = singleMetrics.m_totalComplexity;
	            if(cachedRepoFile)
	            {
	                snap.m_duplicatePercent = static_cast<float>(cachedRepoFile->duplicationRatio() * 100.0);
	            }
	
	            for (const FunctionMetrics& fn : singleMetrics.m_functions)
	            {
	                if(req.m_cursorLineOneBased >= fn.m_startLine && req.m_cursorLineOneBased <= fn.m_endLine)
	                {
	                    snap.m_inFunction = true;
	                    snap.m_functionName = fn.m_name;
	                    snap.m_functionComplexity = fn.m_cyclomaticComplexity;
	                    if(const FunctionMetrics* repoFn{ m_repoAnalysis.findEnclosingFunction(req.m_filePath, req.m_cursorLineOneBased) })
	                    {
	                        snap.m_functionCallDepth = repoFn->m_maxCallDepth;
	                        snap.m_functionCallDepthInfinite = repoFn->hasInfiniteCallDepth();
	                    }
	
	                    break;
	                }
	            }
	            out.m_windowMetrics = snap;
	
	            out.m_hasWindowMetrics = true;
	
	            {
	                std::lock_guard<std::mutex> cacheLock{ m_contextCacheMutex };
	                m_latestSourceByKey[docKey] = std::string{ doc.source() };
	                m_latestFileMetricsByKey[docKey] = buildGraphRagFileMetrics(
	                    singleMetrics,
	                    m_repoAnalysis.m_valid ? std::span<const AnalysisViolation>{ m_repoAnalysis.m_result.m_violations }
	                                           : std::span<const AnalysisViolation>{},
	                    req.m_rootDir);
	            }
	        }
	
	        m_inboxes.pushAnalysis(std::move(out), m_wake);
	        return;
	    }
	
	    if(req.m_kind == AnalysisRequestKind::QueryAnalysisMenuRows)
	    {
	        refreshRepoAnalysisIfStale(req.m_rootDir);
	        AnalysisCompletion out{};
	        out.m_kind = AnalysisRequestKind::QueryAnalysisMenuRows;
	        out.m_menuGeneration = req.m_menuGeneration;
	
	        out.m_queryRevision = req.m_queryRevision;
	        buildAnalysisTreeMenuRows(m_repoAnalysis, req.m_query, req.m_expandedKeys, out.m_rows);
	        m_inboxes.pushAnalysis(std::move(out), m_wake);
	        return;
	    }
	
	    if(req.m_kind == AnalysisRequestKind::QueryAnalysisPreview)
	    {
	        refreshRepoAnalysisIfStale(req.m_rootDir);
	        AnalysisCompletion out{};
	        out.m_kind = AnalysisRequestKind::QueryAnalysisPreview;
	        out.m_menuGeneration = req.m_menuGeneration;
	
	        out.m_queryRevision = req.m_queryRevision;
	
	        const std::string_view key{ req.m_query };
	        const bool isSummaryKey{
	            key.empty() ||
	            key == "repo" ||
	            key == "violations" ||
	            key.starts_with("violtype:") ||
	            key.starts_with("file:")
	        };
	
	        if(key.starts_with("viol:"))
	        {
	            if(!buildHighlightedViolationPreview(m_repoAnalysis, m_formatParser.get(), m_highlighter, key, out))
	            {
	                out.m_previewText = buildAnalysisSelectionPreview(m_repoAnalysis, req.m_query);
	            }
	        }
	        else if(isSummaryKey || !buildHighlightedFunctionPreview(
	            m_repoAnalysis,
	            m_formatParser.get(),
	            m_highlighter,
	            key,
	            req.m_cursorLineOneBased,
	            out))
	        {
	            out.m_previewText = buildAnalysisSelectionPreview(m_repoAnalysis, req.m_query);
	        }
	
	        m_inboxes.pushAnalysis(std::move(out), m_wake);
	    }
	}

    void WorkerPool::executeAiJob(AiRequest& req)
    {
        const std::string root{ req.m_rootDir.empty() ? m_initialRootDir : req.m_rootDir };
        m_aiJj.setWorkingDirectory(root);

        if(req.m_kind == AiRequestKind::ReloadConfig)
        {
            AiConfig nextCfg{
                req.m_serializedConfigToml.empty()
                    ? loadOrCreateAiConfig(root)
                    : parseAiConfig(req.m_serializedConfigToml)
            };
            const LlmEngineConfig prevLlm{ m_agentManager->config().m_llm };

            m_agentManager->setConfig(nextCfg);
            (void)saveAiConfig(root, nextCfg);

            if(!nextCfg.m_llm.m_modelPath.empty() && (!m_llmClient.isReady() || llmEngineConfigRequiresReload(prevLlm, nextCfg.m_llm)))
            {
                (void)m_llmClient.initialize(nextCfg.m_llm);
            }

            AiCompletion out{};
            out.m_kind = AiRequestKind::ReloadConfig;
            out.m_engineReady = m_llmClient.isReady();
            out.m_error = m_llmClient.lastError();

            for (const auto& [rName, role] : nextCfg.m_roles)
            {
                (void)role;
                out.m_roleNames.push_back(rName);
            }
            m_inboxes.pushAi(std::move(out), m_wake);

            return;
        }

        // Lazy engine initialization for Ask & FIM
        if((req.m_kind == AiRequestKind::AskStream || req.m_kind == AiRequestKind::CompleteFim) && !m_llmClient.isReady())
        {
            const LlmEngineConfig& llmCfg{ m_agentManager->config().m_llm };
            if(!llmCfg.m_modelPath.empty())
            {
                (void)m_llmClient.initialize(llmCfg);
            }
        }

        if(req.m_kind == AiRequestKind::AskStream || req.m_kind == AiRequestKind::CompleteFim)
        {
            TSTreePtr parsedTree{};
            if(!req.m_sourceSnapshot.empty() && isTsLanguageSupported(req.m_language))
            {
                parsedTree = parseSourceOnce(m_aiAstParser.get(), req.m_language, req.m_sourceSnapshot);
            }

            GraphRagFileMetrics singleMetrics{};
            bool hasMetrics{ false };
            if(parsedTree)
            {
                const FileAnalysisResult fa{
                    analyzeSyntaxTree(req.m_filePath, req.m_sourceSnapshot, parsedTree.get())
                };
                singleMetrics = buildGraphRagFileMetrics(fa, {}, root);

                hasMetrics = true;
            }

            GraphRagRequest ragReq{};
            ragReq.m_source = req.m_sourceSnapshot;
            ragReq.m_filePath = req.m_filePath;
            ragReq.m_language = req.m_language;

            ragReq.m_cursorOffset = req.m_cursorOffset;
            ragReq.m_tree = parsedTree.get();
            ragReq.m_symbolIndex = &m_symbolIndex;
            ragReq.m_fileMetrics = hasMetrics ? &singleMetrics : nullptr;

            ragReq.m_contextConfig = m_agentManager->config().m_context;
            ragReq.m_maxTokens = std::max(512U, m_agentManager->config().m_llm.m_maxContextTokens / 4U);

            const GraphRagPacket ragPkt{ buildGraphRagContext(ragReq) };

            if(req.m_kind == AiRequestKind::AskStream)
            {
                AiStreamCallbackCtx streamCtx{ &m_inboxes, &m_wake, req.m_workspaceId, req.m_bufferId };
                const LlmGenerateResult gen{ m_agentManager->askStream(
                    req.m_prompt,
                    ragPkt,
                    &onWorkerLlmStreamToken,
                    &streamCtx,
                    &m_aiCancelCurrent) };

                AiCompletion done{};
                done.m_kind = AiRequestKind::AskStream;
                done.m_workspaceId = req.m_workspaceId;
                done.m_bufferId = req.m_bufferId;

                done.m_engineReady = m_llmClient.isReady();
                done.m_finished = true;
                if(!gen.m_success && !gen.m_cancelled)
                {
                    done.m_text = "\n[AI Error: " + gen.m_error + "]\n";
                    done.m_error = gen.m_error;
                }

                m_inboxes.pushAi(std::move(done), m_wake);
            }
            else
            {
                const uint32_t maxFim{ std::max(16U, m_agentManager->config().m_llm.m_fimMaxTokens) };
                const LlmGenerateResult gen{ m_agentManager->completeCode(
                    req.m_fimPrefix,
                    req.m_fimSuffix,
                    ragPkt,
                    maxFim,
                    &m_aiCancelCurrent) };

                if(gen.m_success && !gen.m_text.empty())
                {
                    m_inboxes.pushAi(AiCompletion{ .m_kind = AiRequestKind::CompleteFim, .m_workspaceId = req.m_workspaceId, .m_bufferId = req.m_bufferId, .m_bufferRevision = req.m_bufferRevision, .m_engineReady = m_llmClient.isReady(), .m_finished = true, .m_text = gen.m_text }, m_wake);
                }
            }

            return;
        }

        if(req.m_kind == AiRequestKind::SpawnAgent)
        {
            AgentSpawnRequest spawnReq{};
            spawnReq.m_roleName = req.m_roleName;
            spawnReq.m_name = req.m_roleName.empty() ? "custom" : req.m_roleName;
            spawnReq.m_systemPromptOverride = req.m_prompt;

            spawnReq.m_createJjWorkspace = true;
            (void)m_agentManager->spawnAgent(spawnReq);
        }
        else if(req.m_kind == AiRequestKind::MergeAgent)
        {
            (void)m_agentManager->mergeAgentChanges(req.m_agentId);
        }
        else if(req.m_kind == AiRequestKind::TerminateAgent)
        {
            const uint32_t id{ req.m_agentId != 0U ? req.m_agentId : m_agentManager->activeAgentId() };
            if(id != 0U) (void)m_agentManager->terminateAgent(id, true);
        }
        else if(req.m_kind == AiRequestKind::ConfirmAgentAction)
        {
            const uint32_t id{ req.m_agentId != 0U ? req.m_agentId : m_agentManager->activeAgentId() };
            if(id != 0U) (void)m_agentManager->confirmNextAction(id);
        }
        else if(req.m_kind == AiRequestKind::DenyAgentAction)
        {
            const uint32_t id{ req.m_agentId != 0U ? req.m_agentId : m_agentManager->activeAgentId() };
            if(id != 0U) (void)m_agentManager->denyNextAction(id);
        }

        m_inboxes.pushAi(AiCompletion{ .m_kind = AiRequestKind::QueryActiveAgents, .m_menuGeneration = req.m_menuGeneration, .m_queryRevision = req.m_queryRevision, .m_workspaceId = req.m_workspaceId, .m_engineReady = m_llmClient.isReady(), .m_agentRows = m_agentManager->buildAgentReviewRows(req.m_prompt) }, m_wake);
    }
}