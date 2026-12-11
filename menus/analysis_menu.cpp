#include "menus/analysis_menu.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "algorithms/metrics.h"
#include "document/appearance.h"
#include "menus/menu_sources.h"
#include "workspace/workspace.h"

namespace rogue
{
    namespace
    {
        // Tinted dark amber for duplicated lines so syntax foreground stays legible;
        // vivid ACCENT_RED + BACKGROUND foreground for exact cyclomatic tokens.
        constexpr uint32_t kDuplicateLineBg{ 0x3D3214U };
        constexpr uint32_t kComplexityTokenBg{ ACCENT_RED };
        constexpr uint32_t kComplexityTokenFg{ BACKGROUND };

        struct FolderTreeNode
        {
            std::string m_name{};
            std::string m_path{}; // e.g. "actor" or "actor/tests" ("" for repo root)
            std::map<std::string, FolderTreeNode> m_subdirs{};
            std::vector<size_t> m_fileIndices{};
        };

        struct FolderSummaryStats
        {
            size_t m_fileCount{ 0ULL };
            size_t m_functionCount{ 0ULL };
            uint64_t m_codeLines{ 0ULL };
            uint64_t m_commentLines{ 0ULL };
            uint64_t m_blankLines{ 0ULL };
            uint64_t m_styleLines{ 0ULL };
            uint64_t m_statements{ 0ULL };
            uint64_t m_complexity{ 0ULL };
            uint32_t m_maxCallDepth{ 0U };
            size_t m_totalAstTokens{ 0ULL };
            size_t m_duplicatedAstTokens{ 0ULL };

            [[nodiscard]] double duplicationPercent() const noexcept
            {
                return (m_totalAstTokens == 0ULL)
                    ? 0.0
                    : (static_cast<double>(m_duplicatedAstTokens) * 100.0) / static_cast<double>(m_totalAstTokens);
            }
        };

        [[nodiscard]] bool containsCaseInsensitive(const std::string_view haystack, const std::string_view needle) noexcept
        {
            if (needle.empty()) return true;
            if (needle.size() > haystack.size()) return false;

            const auto it{ std::search(
                haystack.begin(), haystack.end(),
                needle.begin(), needle.end(),
                [](const char a, const char b) noexcept
                {
                    return std::tolower(static_cast<unsigned char>(a)) ==
                           std::tolower(static_cast<unsigned char>(b));
                }) };
            return it != haystack.end();
        }

        [[nodiscard]] std::string formatPercent(const double ratio0to1)
        {
            char buf[32]{};
            std::snprintf(buf, sizeof(buf), "%.1f%%", ratio0to1 * 100.0);
            return std::string{ buf };
        }

        [[nodiscard]] std::string formatMetricsDetail(
            const uint64_t complexity,
            const double dupRatio,
            const uint32_t maxDepth)
        {
            return "CC " + std::to_string(complexity)
                 + " | Dup " + formatPercent(dupRatio)
                 + " | Depth " + formatCallDepth(maxDepth);
        }

        [[nodiscard]] std::string resolveTargetFilePath(const std::string_view rootDir, const std::string_view relPath)
        {
            if (relPath.empty()) return {};
            const std::filesystem::path p{ relPath };
            if (p.is_absolute() || rootDir.empty() || rootDir == ".")
            {
                return p.lexically_normal().string();
            }
            return (std::filesystem::path{ rootDir } / p).lexically_normal().string();
        }

        [[nodiscard]] uint32_t fileMaxCallDepth(const FileAnalysisResult& file) noexcept
        {
            uint32_t maxDepth{ 0U };
            for (const FunctionMetrics& fn : file.m_functions)
            {
                if (fn.m_maxCallDepth > maxDepth) maxDepth = fn.m_maxCallDepth;
            }
            return maxDepth;
        }

        [[nodiscard]] FolderTreeNode buildFolderTree(const RepoAnalysisResult& repo)
        {
            FolderTreeNode root{};
            for (size_t fIdx{ 0ULL }; fIdx < repo.m_files.size(); ++fIdx)
            {
                std::string path{ repo.m_files[fIdx].m_filePath };
                std::replace(path.begin(), path.end(), '\\', '/');

                FolderTreeNode* cur{ &root };
                size_t start{ 0ULL };
                while (true)
                {
                    const size_t slash{ path.find('/', start) };
                    if (slash == std::string::npos) break;

                    const std::string seg{ path.substr(start, slash - start) };
                    if (!seg.empty() && seg != ".")
                    {
                        FolderTreeNode& child{ cur->m_subdirs[seg] };
                        if (child.m_name.empty())
                        {
                            child.m_name = seg;
                            child.m_path = cur->m_path.empty() ? seg : (cur->m_path + "/" + seg);
                        }
                        cur = &child;
                    }
                    start = slash + 1ULL;
                }
                cur->m_fileIndices.push_back(fIdx);
            }

            // Sort files within each folder alphabetically
            auto sortFilesRecursive = [&](auto&& self, FolderTreeNode& node) -> void
            {
                std::sort(
                    node.m_fileIndices.begin(),
                    node.m_fileIndices.end(),
                    [&](const size_t a, const size_t b)
                    {
                        return repo.m_files[a].m_filePath < repo.m_files[b].m_filePath;
                    });
                for (auto& [_, sub] : node.m_subdirs) self(self, sub);
            };
            sortFilesRecursive(sortFilesRecursive, root);
            return root;
        }

        [[nodiscard]] FolderSummaryStats aggregateFolderStats(
            const RepoAnalysisResult& repo,
            const std::string_view folderPrefix) noexcept
        {
            FolderSummaryStats stats{};
            for (const FileAnalysisResult& f : repo.m_files)
            {
                if (!folderPrefix.empty() && !f.m_filePath.starts_with(folderPrefix)) continue;

                ++stats.m_fileCount;
                stats.m_functionCount += f.m_functions.size();
                stats.m_codeLines += f.m_codeLines;
                stats.m_commentLines += f.m_commentLines;
                stats.m_blankLines += f.m_blankLines;
                stats.m_styleLines += f.m_styleOnlyLines;
                stats.m_statements += f.m_logicalStatements;
                stats.m_complexity += f.m_totalComplexity;
                stats.m_totalAstTokens += f.m_totalAstTokens;
                stats.m_duplicatedAstTokens += f.m_duplicatedAstTokens;

                const uint32_t fd{ fileMaxCallDepth(f) };
                if (fd > stats.m_maxCallDepth) stats.m_maxCallDepth = fd;
            }
            return stats;
        }

        [[nodiscard]] bool fileMatchesQuery(const FileAnalysisResult& file, const std::string_view query) noexcept
        {
            if (query.empty()) return true;
            if (containsCaseInsensitive(file.m_filePath, query)) return true;
            for (const FunctionMetrics& fn : file.m_functions)
            {
                if (containsCaseInsensitive(fn.m_name, query)) return true;
            }
            return false;
        }

        [[nodiscard]] bool folderMatchesQuery(
            const FolderTreeNode& node,
            const RepoAnalysisResult& repo,
            const std::string_view query) noexcept
        {
            if (query.empty()) return true;
            if (containsCaseInsensitive(node.m_path, query)) return true;
            for (const size_t fIdx : node.m_fileIndices)
            {
                if (fileMatchesQuery(repo.m_files[fIdx], query)) return true;
            }
            for (const auto& [_, sub] : node.m_subdirs)
            {
                if (folderMatchesQuery(sub, repo, query)) return true;
            }
            return false;
        }

        void encodeStyleRle(
            const std::vector<uint32_t>& perByte,
            std::vector<uint32_t>& outOffsets,
            std::vector<uint32_t>& outValues)
        {
            outOffsets.clear();
            outValues.clear();
            if (perByte.empty()) return;

            outOffsets.push_back(0U);
            outValues.push_back(perByte[0]);
            for (size_t i{ 1ULL }; i < perByte.size(); ++i)
            {
                if (perByte[i] != outValues.back())
                {
                    outOffsets.push_back(static_cast<uint32_t>(i));
                    outValues.push_back(perByte[i]);
                }
            }
        }

        void setPlainPreview(Buffer& scratchPreview, const std::string_view title, const std::string_view text)
        {
            scratchPreview.clear();
            scratchPreview.setFilePath(title);
            scratchPreview.m_language = Language::None;
            scratchPreview.m_data.insert(text);
            scratchPreview.m_data.moveCursor(0ULL);
            scratchPreview.m_isDirty = false;
            scratchPreview.m_modified = false;
        }

        [[nodiscard]] std::string formatCallTrace(const std::vector<std::string>& trace)
        {
            if (trace.empty()) return "Trace: (entry point)";

            std::string out{ "Trace: " };
            for (size_t i{ 0ULL }; i < trace.size(); ++i)
            {
                if (i > 0ULL) out += " -> ";
                out += trace[i];
            }
            return out;
        }

        [[nodiscard]] std::string buildRepoOrFolderSummaryText(
            const std::string_view heading,
            const RepoAnalysisResult& repo,
            const std::string_view folderPrefix,
            const FolderSummaryStats& stats)
        {
            // Collect functions and physical line totals within scope
            struct FnEntry
            {
                std::string_view m_file;
                const FunctionMetrics* m_fn;
            };
            std::vector<FnEntry> fns{};
            size_t totalPhysicalLines{ 0ULL };
            for (const FileAnalysisResult& f : repo.m_files)
            {
                if (!folderPrefix.empty() && !f.m_filePath.starts_with(folderPrefix)) continue;
                totalPhysicalLines += f.m_totalLines;
                for (const FunctionMetrics& fn : f.m_functions)
                {
                    fns.push_back(FnEntry{ f.m_filePath, &fn });
                }
            }

            std::string out{};
            out += std::string{ heading } + "\n";
            out += std::string(heading.size(), '=') + "\n\n";

            out += "  Files:          " + std::to_string(stats.m_fileCount) + "\n";
            out += "  Functions:      " + std::to_string(stats.m_functionCount) + "\n";
            out += "  Statements:     " + std::to_string(stats.m_statements) + "\n";
            out += "  Complexity:     " + std::to_string(stats.m_complexity) + "\n";
            out += "  Max Call Depth: " + formatCallDepth(stats.m_maxCallDepth) + "\n";

            char dupBuf[64]{};
            std::snprintf(
                dupBuf, sizeof(dupBuf), "%.1f%% (%zu / %zu AST tokens)",
                stats.duplicationPercent(), stats.m_duplicatedAstTokens, stats.m_totalAstTokens);
            out += std::string{ "  Duplication:    " } + dupBuf + "\n\n";

            out += "Lines\n";
            out += "  Total:          " + std::to_string(totalPhysicalLines) + " (all physical lines)\n";
            out += "  Code:           " + std::to_string(stats.m_codeLines) + " (excl. blank, comment-only, style-only)\n";
            out += "  Comments:       " + std::to_string(stats.m_commentLines) + " (comment-only + inline comments)\n";
            out += "  Blank:          " + std::to_string(stats.m_blankLines) + "\n";
            out += "  Style-only:     " + std::to_string(stats.m_styleLines) + " (braces/punctuation only)\n\n";

            std::sort(fns.begin(), fns.end(), [](const FnEntry& a, const FnEntry& b) noexcept
            {
                return a.m_fn->m_cyclomaticComplexity > b.m_fn->m_cyclomaticComplexity;
            });

            if (!fns.empty())
            {
                out += "Top Cyclomatic Complexity\n";
                const size_t limit{ std::min<size_t>(fns.size(), 8ULL) };
                for (size_t i{ 0ULL }; i < limit; ++i)
                {
                    out += "  CC " + std::to_string(fns[i].m_fn->m_cyclomaticComplexity)
                         + " | Depth " + formatCallDepth(fns[i].m_fn->m_maxCallDepth)
                         + " | " + fns[i].m_fn->m_name
                         + " (" + std::string{ fns[i].m_file } + ":" + std::to_string(fns[i].m_fn->m_startLine) + ")\n";
                }
            }
            return out;
        }

     	[[nodiscard]] std::string buildFileSummaryText(const FileAnalysisResult& file)
        {
            std::string out{};
            out += "File: " + file.m_filePath + "\n";
            out += std::string(6ULL + file.m_filePath.size(), '=') + "\n\n";

            out += "  Statements:     " + std::to_string(file.m_logicalStatements) + "\n";
            out += "  Complexity:     " + std::to_string(file.m_totalComplexity) + "\n";
            out += "  Max Call Depth: " + formatCallDepth(fileMaxCallDepth(file)) + "\n";
            out += "  Duplication:    " + formatPercent(file.duplicationRatio())
                 + " (" + std::to_string(file.m_duplicatedAstTokens)
                 + " / " + std::to_string(file.m_totalAstTokens) + " AST tokens)\n\n";

            out += "Lines\n";
            out += "  Total:          " + std::to_string(file.m_totalLines) + " (all physical lines)\n";
            out += "  Code:           " + std::to_string(file.m_codeLines) + " (excl. blank, comment-only, style-only)\n";
            out += "  Comments:       " + std::to_string(file.m_commentLines) + " (comment-only + inline comments)\n";
            out += "  Blank:          " + std::to_string(file.m_blankLines) + "\n";
            out += "  Style-only:     " + std::to_string(file.m_styleOnlyLines) + " (braces/punctuation only)\n\n";

            if (file.m_functions.empty())
            {
                out += "Functions: (none)\n";
                return out;
            }

            out += "Functions (" + std::to_string(file.m_functions.size()) + ")\n";
            for (const FunctionMetrics& fn : file.m_functions)
            {
                out += "  " + fn.m_name
                     + " [L" + std::to_string(fn.m_startLine) + "-" + std::to_string(fn.m_endLine) + "]"
                     + " | CC " + std::to_string(fn.m_cyclomaticComplexity)
                     + " | Depth " + formatCallDepth(fn.m_maxCallDepth)
                     + " | Stmts " + std::to_string(fn.m_logicalStatements) + "\n";
            }
            return out;
        }
        
        [[nodiscard]] std::string_view violationKindLabel(const ViolationKind kind) noexcept
        {
            switch (kind)
            {
                case ViolationKind::DirectedDiamond: return "Directed Diamonds";
                case ViolationKind::DuplicateCall:   return "Duplicate Calls";
                case ViolationKind::PureLinearChain: return "Pure Linear Chains";
                case ViolationKind::ShortFunction:   return "Short Functions (3-4L)";
            }
            return "Violations";
        }

        [[nodiscard]] std::string buildViolationsRootSummaryText(const RepoAnalysisResult& repo)
        {
            size_t counts[4]{ 0ULL, 0ULL, 0ULL, 0ULL };
            for (const AnalysisViolation& v : repo.m_violations)
            {
                const size_t idx{ static_cast<size_t>(v.m_kind) };
                if (idx < 4ULL) ++counts[idx];
            }

            std::string out{ "Architectural & Call-Graph Violations\n" };
            out += "=====================================\n\n";
            out += "  Total:              " + std::to_string(repo.m_violations.size()) + "\n";
            out += "  Directed Diamonds:  " + std::to_string(counts[static_cast<size_t>(ViolationKind::DirectedDiamond)])
                 + " (A -> B -> C and A -> C)\n";
            out += "  Duplicate Calls:    " + std::to_string(counts[static_cast<size_t>(ViolationKind::DuplicateCall)])
                 + " (A -> B -> D & A -> C -> D, or repeated A -> D)\n";
            out += "  Pure Linear Chains: " + std::to_string(counts[static_cast<size_t>(ViolationKind::PureLinearChain)])
                 + " (A -> B -> C)\n";
            out += "  Short Functions:    " + std::to_string(counts[static_cast<size_t>(ViolationKind::ShortFunction)])
                 + " (3-4 line functions)\n";
            return out;
        }

        [[nodiscard]] std::string buildViolationCategorySummaryText(
            const RepoAnalysisResult& repo,
            const ViolationKind kind)
        {
            const std::string heading{ std::string{ violationKindLabel(kind) } };
            std::string out{ heading + "\n" + std::string(heading.size(), '=') + "\n\n" };

            size_t shown{ 0ULL };
            for (const AnalysisViolation& v : repo.m_violations)
            {
                if (v.m_kind != kind) continue;
                out += "  - " + v.m_summary + "\n";
                out += "    " + v.m_filePath + ":" + std::to_string(v.m_line) + "\n";
                ++shown;
            }
            if (shown == 0ULL) out += "  (none)\n";
            return out;
        }

        [[nodiscard]] std::string buildViolationDetailText(const AnalysisViolation& v)
        {
            std::string out{ v.m_summary + "\n" };
            out += std::string(v.m_summary.size(), '=') + "\n\n";
            out += "  Category: " + std::string{ violationKindLabel(v.m_kind) } + "\n";
            out += "  Location: " + v.m_filePath + ":" + std::to_string(v.m_line) + "\n";
            out += "  Function: " + v.m_functionName + "\n\n";
            out += v.m_detail + "\n";
            return out;
        }

	    [[nodiscard]] std::string loadFileSourceText(
	        Workspace& ws,
	        const std::string_view fullPath,
	        const std::string_view relPath)
	    {
	        if (Buffer* openBuf{ ws.findBufferByPath(fullPath) }) return openBuf->m_data.toString();
	        if (relPath != fullPath)
	        {
	            if (Buffer* openBuf{ ws.findBufferByPath(relPath) }) return openBuf->m_data.toString();
	        }
	
	        auto readDisk = [](const std::string_view path) -> std::string
	        {
	            std::ifstream in{ std::string{ path }, std::ios::binary | std::ios::ate };
	            if (!in.is_open()) return {};
	
	            const std::streampos endPos{ in.tellg() };
	            if (endPos <= 0) return {};
	
	            std::string text(static_cast<size_t>(endPos), '\0');
	            in.seekg(0, std::ios::beg);
	            in.read(text.data(), static_cast<std::streamsize>(text.size()));
	            text.resize(static_cast<size_t>(in.gcount()));
	            std::erase(text, '\r');
	            return text;
	        };
	
	        if (std::string text{ readDisk(fullPath) }; !text.empty()) return text;
	        return (relPath != fullPath) ? readDisk(relPath) : std::string{};
		}

        void renderHighlightedFunctionPreview(
            Workspace& ws,
            const std::string_view rootDir,
            const FileAnalysisResult& file,
            const FunctionMetrics& fn,
            Buffer& scratchPreview)
        {
            const std::string fullPath{ resolveTargetFilePath(rootDir, file.m_filePath) };
            const std::string source{ loadFileSourceText(ws, fullPath, file.m_filePath) };

            // Build metadata header above the function source
            std::string header{};
            header += "Function: " + fn.m_name
                    + " (" + file.m_filePath + ":" + std::to_string(fn.m_startLine) + "-" + std::to_string(fn.m_endLine) + ")\n";
            header += "CC: " + std::to_string(fn.m_cyclomaticComplexity)
                    + " | Depth: " + formatCallDepth(fn.m_maxCallDepth)
                    + " | Stmts: " + std::to_string(fn.m_logicalStatements)
                    + " | [Red: Cyclomatic] [Yellow: Duplicate]\n";
            header += formatCallTrace(fn.m_callDepthTrace) + "\n";
            header += "------------------------------------------------------------------------\n";

            if (source.empty() || fn.m_startLine == 0U)
            {
                setPlainPreview(scratchPreview, "[Analysis: " + fn.m_name + "]", header + "(source unavailable)\n");
                return;
            }

            // Locate byte range [fnStartByte, fnEndByte) for [fn.m_startLine, fn.m_endLine]
            size_t fnStartByte{ 0ULL };
            size_t fnEndByte{ source.size() };
            uint32_t curLine{ 1U };
            bool foundStart{ fn.m_startLine == 1U };

            for (size_t i{ 0ULL }; i < source.size(); ++i)
            {
                if (source[i] == '\n')
                {
                    if (curLine == fn.m_endLine)
                    {
                        fnEndByte = i + 1ULL;
                        break;
                    }
                    ++curLine;
                    if (curLine == fn.m_startLine)
                    {
                        fnStartByte = i + 1ULL;
                        foundStart = true;
                    }
                }
            }

            if (!foundStart || fnStartByte >= fnEndByte)
            {
                setPlainPreview(scratchPreview, "[Analysis: " + fn.m_name + "]", header + "(line range unavailable)\n");
                return;
            }

            const std::string_view codeSlice{ source.data() + fnStartByte, fnEndByte - fnStartByte };

            // 1. Run Tree-Sitter syntax highlighting on just the function code
            scratchPreview.clear();
            scratchPreview.setFilePath(fullPath);
            scratchPreview.m_data.insert(codeSlice);
            scratchPreview.m_data.moveCursor(0ULL);
            ws.highlightBuffer(scratchPreview);

            const size_t headerLen{ header.size() };
            const size_t codeLen{ codeSlice.size() };
            const size_t totalLen{ headerLen + codeLen };

            std::vector<uint32_t> fg(totalLen, FOREGROUND);
            std::vector<uint32_t> bg(totalLen, BACKGROUND);

            // Dim header lines slightly with ACCENT_BLUE / MUTED_FOREGROUND
            for (size_t i{ 0ULL }; i < headerLen; ++i)
            {
                fg[i] = MUTED_FOREGROUND;
            }
            if (const size_t firstNl{ header.find('\n') }; firstNl != std::string::npos)
            {
                for (size_t i{ 0ULL }; i < firstNl; ++i) fg[i] = ACCENT_BLUE;
            }

            // Preserve syntax foreground for the function body
            for (size_t i{ 0ULL }; i < codeLen; ++i)
            {
                fg[headerLen + i] = scratchPreview.getForeground(static_cast<uint32_t>(i));
            }

            // 2. Highlight duplicated lines in yellow
            uint32_t lineNum{ fn.m_startLine };
            size_t lineStart{ 0ULL };
            for (size_t i{ 0ULL }; i <= codeLen; ++i)
            {
                if (i == codeLen || codeSlice[i] == '\n')
                {
                    if (std::binary_search(file.m_duplicatedLines.begin(), file.m_duplicatedLines.end(), lineNum))
                    {
                        for (size_t k{ lineStart }; k < i; ++k)
                        {
                            bg[headerLen + k] = kDuplicateLineBg;
                        }
                    }
                    lineStart = i + 1ULL;
                    ++lineNum;
                }
            }

            // 3. Highlight cyclomatic source tokens in red (takes visual precedence over duplicate yellow)
            std::vector<std::pair<uint32_t, uint32_t>> boldSpans{};
            for (const MetricSpan& sp : file.m_complexitySpans)
            {
                if (sp.m_startByte < fnStartByte || sp.m_startByte >= fnEndByte) continue;
                const size_t relStart{ sp.m_startByte - fnStartByte };
                const size_t relEnd{ std::min(sp.m_endByte, fnEndByte) - fnStartByte };
                if (relStart >= relEnd) continue;

                for (size_t k{ relStart }; k < relEnd; ++k)
                {
                    bg[headerLen + k] = kComplexityTokenBg;
                    fg[headerLen + k] = kComplexityTokenFg;
                }
                boldSpans.emplace_back(
                    static_cast<uint32_t>(headerLen + relStart),
                    static_cast<uint32_t>(headerLen + relEnd));
            }

            // 4. Write combined header + code and RLE style layers into scratchPreview
            scratchPreview.clear();
            scratchPreview.setFilePath("[Analysis: " + fn.m_name + "]");
            scratchPreview.m_language = Language::None;
            scratchPreview.m_data.insert(header);
            scratchPreview.m_data.insert(codeSlice);
            scratchPreview.m_data.moveCursor(0ULL);

            encodeStyleRle(fg, scratchPreview.m_foregroundOffset, scratchPreview.m_foreground);
            encodeStyleRle(bg, scratchPreview.m_backgroundOffset, scratchPreview.m_background);
            for (const auto& [s, e] : boldSpans)
            {
                scratchPreview.toggleBoldSpan(s, e);
            }

            scratchPreview.m_isDirty = false;
            scratchPreview.m_modified = false;
        }
    } // namespace

    void CodeAnalysisSource::refresh(MenuModel& model) const
    {
        model.m_title = "Static Code Analysis (Enter: expand/jump, /: filter)";
        model.m_emptyHint = "(no analyzed files)";
        model.m_options.clear();
        model.m_highlightTargetLineBg = false;
        m_visibleRows.clear();

        if (!m_analysis || !m_analysis->m_valid)
        {
            model.clampSelection();
            return;
        }

        const RepoAnalysisResult& repo{ m_analysis->m_result };
        if (repo.m_files.empty())
        {
            model.clampSelection();
            return;
        }

        const std::string_view query{ model.m_query };
        const bool filtering{ !query.empty() };

        // --- Section 1: [Violations] collapsible tree ---
        if (!repo.m_violations.empty())
        {
            const std::string vRootKey{ "violations" };
            const bool vRootExpanded{ filtering || m_expandedKeys.contains(vRootKey) };

            model.m_options.push_back(MenuOption{
                std::string{ vRootExpanded ? "v " : "> " } + "[Violations]",
                std::to_string(repo.m_violations.size()) + " findings",
                "",
                0ULL,
                0ULL,
                false,
                false
            });
            m_visibleRows.push_back(AnalysisRowMeta{ AnalysisNodeKind::ViolationsRoot, vRootKey, "", 0ULL, 0ULL });

            if (vRootExpanded)
            {
                constexpr ViolationKind kOrder[4]{
                    ViolationKind::DirectedDiamond,
                    ViolationKind::DuplicateCall,
                    ViolationKind::PureLinearChain,
                    ViolationKind::ShortFunction
                };

                for (const ViolationKind kind : kOrder)
                {
                    std::vector<size_t> matchingIndices{};
                    for (size_t i{ 0ULL }; i < repo.m_violations.size(); ++i)
                    {
                        const AnalysisViolation& v{ repo.m_violations[i] };
                        if (v.m_kind != kind) continue;
                        if (filtering &&
                            !containsCaseInsensitive(v.m_summary, query) &&
                            !containsCaseInsensitive(v.m_filePath, query) &&
                            !containsCaseInsensitive(v.m_functionName, query))
                        {
                            continue;
                        }
                        matchingIndices.push_back(i);
                    }
                    if (matchingIndices.empty()) continue;

                    const std::string catKey{ "vcat:" + std::to_string(static_cast<uint32_t>(kind)) };
                    const bool catExpanded{ filtering || m_expandedKeys.contains(catKey) };

                    model.m_options.push_back(MenuOption{
                        "  " + std::string{ catExpanded ? "v " : "> " } + std::string{ violationKindLabel(kind) },
                        std::to_string(matchingIndices.size()),
                        "",
                        0ULL,
                        0ULL,
                        false,
                        false
                    });
                    m_visibleRows.push_back(AnalysisRowMeta{
                        AnalysisNodeKind::ViolationCategory,
                        catKey,
                        "",
                        static_cast<size_t>(kind),
                        0ULL
                    });

                    if (!catExpanded) continue;

                    for (const size_t vIdx : matchingIndices)
                    {
                        const AnalysisViolation& v{ repo.m_violations[vIdx] };
                        const std::string fullPath{ resolveTargetFilePath(m_rootDir, v.m_filePath) };
                        const std::string vKey{
                            "viol:" + std::to_string(vIdx) + ":" + v.m_filePath + ":" + std::to_string(v.m_line)
                        };

                        model.m_options.push_back(MenuOption{
                            "    " + v.m_summary,
                            v.m_filePath + ":" + std::to_string(v.m_line),
                            fullPath,
                            0ULL,
                            0ULL,
                            false,
                            false
                        });
                        m_visibleRows.push_back(AnalysisRowMeta{
                            AnalysisNodeKind::Violation,
                            vKey,
                            "",
                            vIdx,
                            0ULL
                        });
                    }
                }
            }
        }

        // --- Section 2: [Repo] folder/file/function tree ---
        const FolderTreeNode tree{ buildFolderTree(repo) };

        const std::string repoKey{ "repo" };
        const bool repoExpanded{ filtering || m_expandedKeys.contains(repoKey) };
        const std::string repoLabel{ std::string{ repoExpanded ? "v " : "> " } + "[Repo]" };
        const std::string repoDetail{
            formatMetricsDetail(repo.m_totalComplexity, repo.duplicationRatio(), repo.m_maxCallDepth)
        };

        model.m_options.push_back(MenuOption{ repoLabel, repoDetail, "", 0ULL, 0ULL, false, false });
        m_visibleRows.push_back(AnalysisRowMeta{ AnalysisNodeKind::Repo, repoKey, "", 0ULL, 0ULL });

        if (!repoExpanded)
        {
            model.clampSelection();
            return;
        }

        auto emitFile = [&](const size_t fIdx, const size_t depth, const bool ancestorMatched)
        {
            const FileAnalysisResult& file{ repo.m_files[fIdx] };
            const bool pathMatch{ ancestorMatched || containsCaseInsensitive(file.m_filePath, query) };

            if (filtering && !pathMatch && !fileMatchesQuery(file, query)) return;

            const std::string fileKey{ "file:" + file.m_filePath };
            const bool hasFunctions{ !file.m_functions.empty() };
            const bool fileExpanded{
                hasFunctions && (filtering ? (!pathMatch || m_expandedKeys.contains(fileKey))
                                           : m_expandedKeys.contains(fileKey))
            };

            const std::string indent(depth * 2ULL, ' ');
            const std::string_view glyph{ !hasFunctions ? "  " : (fileExpanded ? "v " : "> ") };
            const std::string baseName{ std::filesystem::path{ file.m_filePath }.filename().string() };
            const std::string fullPath{ resolveTargetFilePath(m_rootDir, file.m_filePath) };

            model.m_options.push_back(MenuOption{
                indent + std::string{ glyph } + baseName,
                formatMetricsDetail(file.m_totalComplexity, file.duplicationRatio(), fileMaxCallDepth(file)),
                fullPath,
                0ULL,
                0ULL,
                false,
                false
            });
            m_visibleRows.push_back(AnalysisRowMeta{ AnalysisNodeKind::File, fileKey, "", fIdx, 0ULL });

            if (!fileExpanded) return;

            const std::string fnIndent((depth + 1ULL) * 2ULL, ' ');
            for (size_t fnIdx{ 0ULL }; fnIdx < file.m_functions.size(); ++fnIdx)
            {
                const FunctionMetrics& fn{ file.m_functions[fnIdx] };
                if (filtering && !pathMatch && !containsCaseInsensitive(fn.m_name, query)) continue;

                const std::string fnKey{
                    "fn:" + file.m_filePath + ":" + std::to_string(fn.m_startLine) + ":" + fn.m_name
                };
                const std::string fnDetail{
                    "L" + std::to_string(fn.m_startLine) + "-" + std::to_string(fn.m_endLine)
                    + " | CC " + std::to_string(fn.m_cyclomaticComplexity)
                    + " | Depth " + formatCallDepth(fn.m_maxCallDepth)
                };

                model.m_options.push_back(MenuOption{
                    fnIndent + "fn " + fn.m_name,
                    fnDetail,
                    fullPath,
                    0ULL,
                    0ULL,
                    false,
                    false
                });
                m_visibleRows.push_back(AnalysisRowMeta{ AnalysisNodeKind::Function, fnKey, "", fIdx, fnIdx });
            }
        };

        auto emitFolder = [&](auto&& self, const FolderTreeNode& node, const size_t depth, const bool ancestorMatched) -> void
        {
            for (const auto& [_, sub] : node.m_subdirs)
            {
                const bool folderDirectMatch{ ancestorMatched || containsCaseInsensitive(sub.m_path, query) };
                if (filtering && !folderDirectMatch && !folderMatchesQuery(sub, repo, query)) continue;

                const std::string dirKey{ "dir:" + sub.m_path };
                const std::string folderPrefix{ sub.m_path + "/" };
                const bool expanded{ filtering || m_expandedKeys.contains(dirKey) };
                const FolderSummaryStats stats{ aggregateFolderStats(repo, folderPrefix) };

                const std::string indent(depth * 2ULL, ' ');
                const std::string_view glyph{ expanded ? "v " : "> " };

                model.m_options.push_back(MenuOption{
                    indent + std::string{ glyph } + sub.m_name + "/",
                    formatMetricsDetail(stats.m_complexity, stats.duplicationPercent() / 100.0, stats.m_maxCallDepth),
                    "",
                    0ULL,
                    0ULL,
                    false,
                    false
                });
                m_visibleRows.push_back(AnalysisRowMeta{ AnalysisNodeKind::Folder, dirKey, folderPrefix, 0ULL, 0ULL });

                if (expanded)
                {
                    self(self, sub, depth + 1ULL, folderDirectMatch);
                }
            }

            for (const size_t fIdx : node.m_fileIndices)
            {
                emitFile(fIdx, depth, ancestorMatched);
            }
        };

        emitFolder(emitFolder, tree, 1ULL, false);
        model.clampSelection();
    }

    bool CodeAnalysisSource::toggleExpandAt(const size_t rowIndex)
    {
        if (rowIndex >= m_visibleRows.size()) return false;
        const AnalysisRowMeta& meta{ m_visibleRows[rowIndex] };
        if (meta.m_kind == AnalysisNodeKind::Function || meta.m_kind == AnalysisNodeKind::Violation)
        {
            return false;
        }

        if (m_expandedKeys.contains(meta.m_nodeKey))
        {
            m_expandedKeys.erase(meta.m_nodeKey);
        }
        else
        {
            m_expandedKeys.insert(meta.m_nodeKey);
        }
        return true;
    }

    void refreshCodeAnalysisPreview(Workspace& ws, MenuSession& session, Buffer& scratchPreview)
    {
        MenuModel& model{ session.m_model };
        const auto* src{ std::get_if<CodeAnalysisSource>(&session.m_source) };
        if (!src || !src->m_analysis || !src->m_analysis->m_valid)
        {
            model.m_previewBuffer = nullptr;
            return;
        }

        if (model.m_selectedIndex >= src->m_visibleRows.size())
        {
            model.m_previewBuffer = nullptr;
            return;
        }

        const RepoAnalysisResult& repo{ src->m_analysis->m_result };
        const AnalysisRowMeta& meta{ src->m_visibleRows[model.m_selectedIndex] };

        switch (meta.m_kind)
        {
            case AnalysisNodeKind::ViolationsRoot:
            {
                setPlainPreview(
                    scratchPreview,
                    "[Analysis: Violations]",
                    buildViolationsRootSummaryText(repo));
                break;
            }
            case AnalysisNodeKind::ViolationCategory:
            {
                const auto kind{ static_cast<ViolationKind>(meta.m_fileIndex) };
                setPlainPreview(
                    scratchPreview,
                    "[Analysis: " + std::string{ violationKindLabel(kind) } + "]",
                    buildViolationCategorySummaryText(repo, kind));
                break;
            }
            case AnalysisNodeKind::Violation:
            {
                if (meta.m_fileIndex < repo.m_violations.size())
                {
                    const AnalysisViolation& v{ repo.m_violations[meta.m_fileIndex] };
                    setPlainPreview(
                        scratchPreview,
                        "[Violation: " + v.m_functionName + "]",
                        buildViolationDetailText(v));
                }
                break;
            }
            case AnalysisNodeKind::Repo:
            {
                const FolderSummaryStats stats{ aggregateFolderStats(repo, "") };
                setPlainPreview(
                    scratchPreview,
                    "[Analysis: Repo]",
                    buildRepoOrFolderSummaryText("Repository Summary", repo, "", stats));
                break;
            }
            case AnalysisNodeKind::Folder:
            {
                const FolderSummaryStats stats{ aggregateFolderStats(repo, meta.m_folderPrefix) };
                setPlainPreview(
                    scratchPreview,
                    "[Analysis: " + meta.m_folderPrefix + "]",
                    buildRepoOrFolderSummaryText("Folder: " + meta.m_folderPrefix, repo, meta.m_folderPrefix, stats));
                break;
            }
            case AnalysisNodeKind::File:
            {
                if (meta.m_fileIndex < repo.m_files.size())
                {
                    const FileAnalysisResult& file{ repo.m_files[meta.m_fileIndex] };
                    setPlainPreview(
                        scratchPreview,
                        "[Analysis: " + file.m_filePath + "]",
                        buildFileSummaryText(file));
                }
                break;
            }
            case AnalysisNodeKind::Function:
            {
                if (meta.m_fileIndex < repo.m_files.size())
                {
                    const FileAnalysisResult& file{ repo.m_files[meta.m_fileIndex] };
                    if (meta.m_functionIndex < file.m_functions.size())
                    {
                        renderHighlightedFunctionPreview(
                            ws,
                            src->m_rootDir,
                            file,
                            file.m_functions[meta.m_functionIndex],
                            scratchPreview);
                    }
                }
                break;
            }
        }

        model.m_previewBuffer = &scratchPreview;
        model.m_showPreview = true;
    }

    bool CodeAnalysisSource::resolveJumpTarget(
        const size_t rowIndex,
        std::string& outPath,
        size_t& outLine) const
    {
        if (!m_analysis || !m_analysis->m_valid || rowIndex >= m_visibleRows.size()) return false;
        const AnalysisRowMeta& meta{ m_visibleRows[rowIndex] };
        const RepoAnalysisResult& repo{ m_analysis->m_result };

        if (meta.m_kind == AnalysisNodeKind::Violation)
        {
            if (meta.m_fileIndex >= repo.m_violations.size()) return false;
            const AnalysisViolation& v{ repo.m_violations[meta.m_fileIndex] };
            outPath = resolveTargetFilePath(m_rootDir, v.m_filePath);
            outLine = static_cast<size_t>(v.m_line);
            return !outPath.empty();
        }

        if (meta.m_kind != AnalysisNodeKind::Function || meta.m_fileIndex >= repo.m_files.size())
        {
            return false;
        }

        const FileAnalysisResult& file{ repo.m_files[meta.m_fileIndex] };
        if (meta.m_functionIndex >= file.m_functions.size()) return false;

        outPath = resolveTargetFilePath(m_rootDir, file.m_filePath);
        outLine = static_cast<size_t>(file.m_functions[meta.m_functionIndex].m_startLine);
        return !outPath.empty();
    }

    void saveCodeAnalysisViewState(const MenuSession& session, CodeAnalysisViewState& outState)
    {
        const auto* src{ std::get_if<CodeAnalysisSource>(&session.m_source) };
        if (!src) return;

        outState.m_expandedKeys = src->m_expandedKeys;
        outState.m_query = session.m_model.m_query;
        outState.m_selectedIndex = session.m_model.m_selectedIndex;
        outState.m_scrollOffset = session.m_model.m_scrollOffset;
        outState.m_selectedNodeKey = (session.m_model.m_selectedIndex < src->m_visibleRows.size())
            ? src->m_visibleRows[session.m_model.m_selectedIndex].m_nodeKey
            : std::string{};
    }
}