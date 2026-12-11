#include "driver/menu_modes.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <utility>

#include "config/external_deps.h"
#include "document/appearance.h"
#include "search/fuzzy_match.h"

namespace rogue
{
	std::string expandBrowsePath(const std::string_view rawPath, const std::string_view currentBrowseDir)
    {
        std::string_view p{ trimMenuWhitespace(rawPath) };
        if(p.empty())
        {
            return std::string{ currentBrowseDir };
        }

        if(p == "~" || p.starts_with("~/") || p.starts_with("~\\"))
        {
#ifdef _WIN32
            const char* homeEnv{ std::getenv("USERPROFILE") };
#else
            const char* homeEnv{ std::getenv("HOME") };
#endif
            if(homeEnv != nullptr && *homeEnv != '\0')
            {
                std::filesystem::path base{ homeEnv };
                if(p.size() > 1ULL)
                {
                    std::string_view rest{ p.substr(2ULL) };
                    while(!rest.empty() && (rest.front() == '/' || rest.front() == '\\'))
                    {
                        rest.remove_prefix(1ULL);
                    }

                    if(!rest.empty())
                    {
                        base /= std::filesystem::path{ rest };
                    }
                }

	            return base.lexically_normal().generic_string();
            }
        }

        const std::filesystem::path candidate{ p };
        if(candidate.is_absolute() || (p.size() >= 2ULL && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':'))
        {
            return candidate.lexically_normal().generic_string();
        }

        if(currentBrowseDir.empty())
        {
            return candidate.lexically_normal().generic_string();
        }

        return (std::filesystem::path{ currentBrowseDir } / candidate).lexically_normal().generic_string();
    }

    bool tryAddExternalDepRoot(Workspace& ws, OutboxSet& outboxes, const std::string_view candidateDir)
    {
        if(candidateDir.empty()) return false;

        std::error_code ec{};
        const std::filesystem::path fsCandidate{ candidateDir };
        if(!std::filesystem::is_directory(fsCandidate, ec) || ec)
        {
            return false;
        }

        ExternalDepRoot added{ makeDefaultExternalDepRoot(ws.m_activeDirectory, candidateDir) };
        const bool exists{ std::any_of(
            ws.m_externalDeps.begin(),
            ws.m_externalDeps.end(),
            [&added](const ExternalDepRoot& r)
            { return r.m_path == added.m_path; }) };

        if(!exists)
        {
            ws.m_externalDeps.push_back(std::move(added));
            (void)saveExternalDepsToml(ws.m_activeDirectory, ws.m_externalDeps);
            dispatchExternalIndexSync(ws, outboxes, false);
        }

        return true;
    }
        
	bool isSymbolIdentChar(const char ch) noexcept
    {
        const unsigned char uc{ static_cast<unsigned char>(ch) };
        return std::isalnum(uc) != 0 || ch == '_';
    }

    std::string extractSymbolUnderCursor(const Buffer& buf, const size_t cursorOffset)
    {
        const GapBuffer& data{ buf.m_data };
        const size_t total{ data.logicalSize() };
        if(total == 0ULL || cursorOffset >= total || !isSymbolIdentChar(data[cursorOffset]))
        {
            return {};
        }

        size_t start{ cursorOffset };
        while(start > 0ULL && isSymbolIdentChar(data[start - 1ULL]))
        {
            --start;
        }

        size_t end{ cursorOffset + 1ULL };
        while(end < total && isSymbolIdentChar(data[end]))
        {
            ++end;
        }

        std::string out{};
        out.reserve(end - start);
        for(size_t i{ start }; i < end; ++i)
        {
            out.push_back(data[i]);
        }

        return out;
    }
    
    void dispatchExternalIndexSync(const Workspace& ws, OutboxSet& outboxes, const bool forceRebuild)
    {
        outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::SyncExternalIndex, .m_workspaceId = ws.m_id, .m_rootDir = ws.m_activeDirectory, .m_externalRoots = ws.m_externalDeps, .m_forceRebuildExternal = forceRebuild });
    }

    void refreshExternalDepsMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        if(!ws.m_externalDepsLoaded)
        {
            ws.m_externalDeps = loadExternalDepsToml(ws.m_activeDirectory);
            ws.m_externalDepsLoaded = true;
        }

        const std::string_view q{ trimMenuWhitespace(menu.m_surface.m_query) };
        menu.m_surface.m_options.clear();

        // Row 0: Action to add a new directory via filesystem browser
        if(q.empty() || containsCaseInsensitive("Add External Dependency Directory", q))
        {
            menu.m_surface.m_options.push_back(MenuOption{ .m_label = "[+] Add External Dependency Directory...", .m_detail = "Browse filesystem (e.g. /usr/include/c++/16, bazel-bin/external, node_modules)", .m_targetPath = "__add__", .m_entityId = 0ULL });
        }

        for(size_t i{ 0ULL }; i < ws.m_externalDeps.size(); ++i)
        {
            const ExternalDepRoot& dep{ ws.m_externalDeps[i] };
            std::string statusTag{ "configured" };
            for(const ExternalDepStatus& st : ws.m_externalDepStatuses)
            {
                if(st.m_path == dep.m_path)
                {
                    statusTag = st.m_indexing
                        ? "indexing..."
                        : (std::to_string(st.m_symbolCount) + " symbols, " + std::to_string(st.m_indexedFiles) + " files");
                    break;
                }
            }

            const std::string label{ "[" + dep.m_name + "] " + dep.m_path };
            const std::string detail{
                statusTag + (dep.m_includeExtensionless ? " | extless: [ON]" : " | extless: [OFF]")
            };

            if(!q.empty() && !containsCaseInsensitive(label, q) && !containsCaseInsensitive(detail, q))
            {
                continue;
            }

            menu.m_surface.m_options.push_back(MenuOption{ .m_label = label, .m_detail = detail, .m_targetPath = dep.m_path, .m_entityId = i + 1ULL });
        }

        menu.m_surface.clampSelection();
    }

    void previewExternalDepSelection(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel)
        {
            menu.m_surface.m_previewBuffer = nullptr;
            return;
        }

        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        std::string desc{};

        if(sel->m_entityId == 0ULL)
        {
            desc =
                "Add External Dependency Root\n"
                "----------------------------\n"
                "Config file: " + externalDepsConfigPath(ws.m_activeDirectory) + "\n\n"
                "Controls:\n"
                "  Enter : Open directory browser to add a new dependency root\n"
                "  x     : Remove selected dependency root\n"
                "  r     : Force full re-index of all configured roots\n\n"
                "Examples:\n"
                "  - /usr/include/c++/16  (auto-enables extensionless STL headers)\n"
                "  - bazel-bin/external   (indexes generated & external headers)\n"
                "  - node_modules         (indexes .d.ts type declarations)\n";
        }
        else if((sel->m_entityId - 1ULL) < ws.m_externalDeps.size())
        {
            const ExternalDepRoot& dep{ ws.m_externalDeps[sel->m_entityId - 1ULL] };
            desc = "Name: " + dep.m_name + "\n"
                 + "Path: " + dep.m_path + "\n"
                 + "Extensionless Headers (<vector>, <string>): "
                 + (dep.m_includeExtensionless ? "[ON]" : "[OFF]") + "\n"
                 + "Max File Size: " + std::to_string(dep.m_maxFileBytes / 1024ULL) + " KB\n\n";

            if(!dep.m_includeGlobs.empty())
            {
                desc += "Include Globs:\n";
                for(const std::string& g : dep.m_includeGlobs) desc += "  + " + g + "\n";
                desc += "\n";
            }

            if(!dep.m_excludeGlobs.empty())
            {
                desc += "Exclude Globs:\n";
                for(const std::string& g : dep.m_excludeGlobs) desc += "  - " + g + "\n";
                desc += "\n";
            }

            desc += "Controls:\n"
                    "  Enter : Toggle extensionless headers [ON]/[OFF]\n"
                    "  x     : Remove this root from .spectre/deps.toml\n"
                    "  r     : Force rebuild external index\n";
        }

        menu.m_previewScratch.replaceText(desc, false);
        menu.m_surface.m_previewBuffer = &menu.m_previewScratch;
    }

    void refreshExternalDepDirPickerMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;

        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        std::vector<std::string> taken{};
        taken.reserve(ws.m_externalDeps.size());
        for(const ExternalDepRoot& dep : ws.m_externalDeps)
        {
            std::filesystem::path p{ dep.m_path };
            if(p.is_relative() && !ws.m_activeDirectory.empty())
            {
                p = std::filesystem::path{ ws.m_activeDirectory } / p;
            }

            std::error_code ec{};
            const std::filesystem::path canon{ std::filesystem::weakly_canonical(p, ec) };
            taken.push_back((!ec && !canon.empty() ? canon : p.lexically_normal()).generic_string());
        }

        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::ListDirectoryEntries, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = menu.m_browseDir, .m_query = menu.m_surface.m_query, .m_takenDirs = std::move(taken) });
    }

    StepOutcome acceptExternalDepDirPickerMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const std::string typed{ trimMenuWhitespace(menu.m_surface.m_query) };
        const MenuOption* sel{ menu.m_surface.selectedOption() };

        // 1. If the user typed a filesystem path (e.g. "/", "~", "..", "/usr/include/c++/v1", "/usr/lib/llvm-19/include"),
        //    navigate into it if it's a directory, or add it if it's a concrete dependency directory.
        if(!typed.empty())
        {
            const std::string expanded{ expandBrowsePath(typed, menu.m_browseDir) };
            std::error_code ec{};
            if(std::filesystem::is_directory(expanded, ec) && !ec)
            {
                const bool looksLikeDirectAdd{
                    typed.ends_with("!") ||
                    (sel != nullptr && !sel->m_isDirectory && sel->m_targetPath == expanded) };

                if(!looksLikeDirectAdd && typed != "." && !typed.ends_with("/"))
                {
                    menu.m_browseDir = std::filesystem::weakly_canonical(expanded, ec).generic_string();
                    if(ec || menu.m_browseDir.empty())
                    {
                        menu.m_browseDir = expanded;
                    }

                    menu.m_surface.m_query.clear();
                    menu.m_surface.m_selectedIndex = 0ULL;
                    refreshExternalDepDirPickerMenu(state, outboxes);
                    return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
                }

                const std::string cleanTyped{ typed.ends_with("!") ? trimMenuWhitespace(typed.substr(0ULL, typed.size() - 1ULL)) : typed };
                const std::string finalPath{ expandBrowsePath(cleanTyped, menu.m_browseDir) };
                if(tryAddExternalDepRoot(ws, outboxes, finalPath))
                {
                    return openExternalDepsMenu(state, outboxes, menu.m_returnEditorMode);
                }
            }
        }

        if(!sel || sel->m_isDisabled)
        {
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        // 2. Drill into any directory (including ".." or directories outside ws.m_activeDirectory)
        if(sel->m_isDirectory && !sel->m_targetPath.empty())
        {
            std::error_code ec{};
            const std::filesystem::path canonDir{ std::filesystem::weakly_canonical(sel->m_targetPath, ec) };
            menu.m_browseDir = (!ec && !canonDir.empty())
                ? canonDir.generic_string()
                : std::filesystem::path{ sel->m_targetPath }.lexically_normal().generic_string();

            menu.m_surface.m_query.clear();
            menu.m_surface.m_selectedIndex = 0ULL;
            refreshExternalDepDirPickerMenu(state, outboxes);
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        // 3. Add the selected target path (works for directories outside the workspace as well)
        if(!sel->m_targetPath.empty())
        {
            (void)tryAddExternalDepRoot(ws, outboxes, sel->m_targetPath);
        }

        return openExternalDepsMenu(state, outboxes, menu.m_returnEditorMode);
    }

    StepOutcome acceptExternalDepsMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel) return StepOutcome{};

        Workspace& ws{ activeWorkspace(state.m_workspaces) };

        // Row 0 -> Open directory browser (supports both walking directories and typing /usr/include/...)
        if(sel->m_entityId == 0ULL)
        {
            const Mode* retMode{ menu.m_returnEditorMode };
            menu.m_browseDir = ws.m_activeDirectory;
            beginMenuSession(
                state,
                retMode,
                &kMenuInputMode,
                &kMenuListMode,
                "Add External Dependency (Browse or Type Absolute Path)",
                false,
                false,
                &refreshExternalDepDirPickerMenu,
                &previewNone,
                &acceptExternalDepDirPickerMenu);

            refreshExternalDepDirPickerMenu(state, outboxes);
            return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
        }

        // Existing root -> Toggle include_extensionless, save .spectre/deps.toml, and re-sync
        const size_t idx{ static_cast<size_t>(sel->m_entityId - 1ULL) };
        if(idx < ws.m_externalDeps.size())
        {
            ws.m_externalDeps[idx].m_includeExtensionless = !ws.m_externalDeps[idx].m_includeExtensionless;
            (void)saveExternalDepsToml(ws.m_activeDirectory, ws.m_externalDeps);
            dispatchExternalIndexSync(ws, outboxes, false);

            refreshExternalDepsMenu(state, outboxes);
            previewExternalDepSelection(state, outboxes);
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepExternalDepRemoveSelected(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        const MenuOption* sel{ state.m_menu.m_surface.selectedOption() };
        if(!sel || sel->m_entityId == 0ULL)
        {
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const size_t idx{ static_cast<size_t>(sel->m_entityId - 1ULL) };
        if(idx < ws.m_externalDeps.size())
        {
            ws.m_externalDeps.erase(ws.m_externalDeps.begin() + static_cast<ptrdiff_t>(idx));
            (void)saveExternalDepsToml(ws.m_activeDirectory, ws.m_externalDeps);
            dispatchExternalIndexSync(ws, outboxes, false);
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepExternalDepRebuildAll(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        ws.m_externalDeps = loadExternalDepsToml(ws.m_activeDirectory);
        ws.m_externalDepsLoaded = true;
        dispatchExternalIndexSync(ws, outboxes, true);

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openExternalDepsMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kExternalDepsListMode,
            "External Dependencies (Enter: add/toggle, x: remove, r: rebuild)",
            false,
            true,
            &refreshExternalDepsMenu,
            &previewExternalDepSelection,
            &acceptExternalDepsMenu);

        refreshExternalDepsMenu(state, outboxes);
        previewExternalDepSelection(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kExternalDepsListMode, .m_damage = DamageMenu, .m_quit = false };
    }
    
    std::string_view trimMenuWhitespace(std::string_view sv) noexcept
    {
        while(!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        {
            sv.remove_prefix(1ULL);
        }

        while(!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        {
            sv.remove_suffix(1ULL);
        }

        return sv;
    }

    std::pair<std::string_view, std::string_view> splitMenuPath(const std::string_view fullPath) noexcept
    {
        const size_t slash{ fullPath.find_last_of("/\\") };
        if(slash == std::string_view::npos)
        {
            return { fullPath, std::string_view{} };
        }

        return { fullPath.substr(slash + 1ULL), fullPath.substr(0ULL, slash) };
    }

    bool containsCaseInsensitive(const std::string_view haystack, const std::string_view needle) noexcept
    {
        if(needle.empty()) return true;

        if(needle.size() > haystack.size()) return false;

        const size_t limit{ haystack.size() - needle.size() };
        for(size_t i{ 0ULL }; i <= limit; ++i)
        {
            bool match{ true };
            for(size_t j{ 0ULL }; j < needle.size(); ++j)
            {
                if(std::tolower(static_cast<unsigned char>(haystack[i + j])) != std::tolower(static_cast<unsigned char>(needle[j])))
                {
                    match = false;
                    break;
                }
            }
            if(match) return true;
        }
        return false;
    }

    bool fuzzyScoreCandidate(
        const std::string_view query,
        const std::string_view candidate,
        int32_t& outScore) noexcept
    {
        outScore = 0;
        if(query.empty()) return true;

        size_t qIdx{ 0ULL };
        int32_t score{ 0 };
        int32_t streak{ 0 };

        for(size_t cIdx{ 0ULL }; cIdx < candidate.size() && qIdx < query.size(); ++cIdx)
        {
            const int qc{ std::tolower(static_cast<unsigned char>(query[qIdx])) };
            const int cc{ std::tolower(static_cast<unsigned char>(candidate[cIdx])) };
            if(qc == cc)
            {
                ++qIdx;
                ++streak;
                score += 10 + (streak * 5);
                if(cIdx == 0ULL
                    || candidate[cIdx - 1ULL] == '/'
                    || candidate[cIdx - 1ULL] == '_'
                    || candidate[cIdx - 1ULL] == '.')
                {
                    score += 15;
                }
            }
            else
            {
                streak = 0;
                --score;
            }
        }
        if(qIdx < query.size()) return false;

        outScore = score;
        return true;
    }

    bool compareScoredCandidateBetter(const ScoredPathCandidate& a, const ScoredPathCandidate& b) noexcept
    {
        if(a.m_score != b.m_score) return a.m_score > b.m_score;

        return a.m_path < b.m_path;
    }

    bool compareReplacePatchDescending(const FileReplacementPatch& a, const FileReplacementPatch& b) noexcept
    {
        if(a.m_filePath != b.m_filePath) return a.m_filePath < b.m_filePath;

        return a.m_byteOffset > b.m_byteOffset;
    }

    std::string extractBufferLineSnippet(const Buffer& buf, const uint32_t targetLine, const size_t maxBytes)
    {
        const GapBuffer& data{ buf.m_data };
        const size_t total{ data.logicalSize() };
        if(total == 0ULL || targetLine == 0U) return {};

        size_t idx{ 0ULL };
        uint32_t curLine{ 1U };
        while(idx < total && curLine < targetLine)
        {
            if(data[idx] == '\n') ++curLine;

            ++idx;
        }
        while(idx < total && (data[idx] == ' ' || data[idx] == '\t' || data[idx] == '\r'))
        {
            ++idx;
        }

        std::string out{};
        while(idx < total && out.size() < maxBytes)
        {
            const char ch{ data[idx++] };
            if(ch == '\n') break;

            if(ch == '\r') continue;

            out.push_back(ch == '\t' ? ' ' : ch);
        }
        return out;
    }

    void beginMenuSession(
        EditorState& state,
        const Mode* returnMode,
        const Mode* inputMode,
        const Mode* listMode,
        const std::string_view title,
        const bool startInInput,
        const bool showPreview,
        const MenuRefreshFn onRefresh,
        const MenuPreviewFn onPreview,
        const MenuAcceptFn onAccept)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_generation;
        ++menu.m_queryRevision;
        ++menu.m_previewTicket;

        menu.m_graphSurface.reset();
        menu.m_surface.reset();
        menu.m_surface.m_visible = true;
        menu.m_surface.m_title.assign(title.data(), title.size());

        menu.m_surface.m_showPreview = showPreview;
        menu.m_surface.m_showInputCaret = startInInput;
        menu.m_surface.m_modeBadge = startInInput ? "-- INSERT --" : "-- NORMAL --";
        menu.m_previewScratch.clear();

        menu.m_returnEditorMode = returnMode;
        menu.m_inputMode = inputMode;
        menu.m_listMode = listMode;
        menu.m_onRefresh = onRefresh;

        menu.m_onPreview = onPreview;
        menu.m_onAccept = onAccept;
    }

    StepOutcome closeMenuAndReturn(EditorState& state) noexcept
    {
        const Mode* targetMode{ state.m_menu.m_returnEditorMode };
        ++state.m_menu.m_generation;
        state.m_menu.m_surface.reset();
        state.m_menu.m_graphSurface.reset();

        state.m_menu.m_previewScratch.clear();
        return StepOutcome{
            .m_hotSwapMode = targetMode,
            .m_damage = DamageFull,
            .m_quit = false
        };
    }

    Buffer* openOrFocusPathInActiveWindow(
        Workspace& ws,
        OutboxSet& outboxes,
        const std::string_view targetPath,
        const size_t targetLine)
	{
	    if(targetPath.empty()) return nullptr;
	
	    Buffer& nextBuf{ createOrReuseBuffer(ws, targetPath, true) };
	    const BufferId nextId{ nextBuf.m_id };
	
	    Window* win{ findWorkspaceWindow(ws, ws.m_activeWindowId) };
	    Buffer* targetBuf{ findWorkspaceBuffer(ws, nextId) };
	    if(!win || !targetBuf) return targetBuf;
	
	    if(Buffer* prevBuf{ findWorkspaceBuffer(ws, win->m_bufferId) })
	    {
	        win->bindBuffer(*prevBuf, *targetBuf);
	    }
	    else
	    {
	        win->m_bufferId = targetBuf->m_id;
	    }
	
	    if(targetLine > 0ULL)
	    {
	        const size_t total{ targetBuf->m_data.logicalSize() };
	        size_t idx{ 0ULL };
	        size_t curLine{ 1ULL };
	        while(idx < total && curLine < targetLine)
	        {
	            if(targetBuf->m_data[idx] == '\n') ++curLine;
	
	            ++idx;
	        }
	        win->m_cursorIndex = idx;
	
	        win->m_visualAnchor = idx;
	        targetBuf->m_data.moveCursor(idx);
	        win->centerScrollOffset(*targetBuf, idx);
	    }
	    else
	    {
	        win->snapScrollOffset(*targetBuf, win->m_cursorIndex);
	    }
	
	    if(!targetBuf->m_isTerminal && targetBuf->m_language != Language::None)
    	{
    	    std::vector<BufferEditDelta> deltas{};
    	    if(!targetBuf->m_pendingDeltas.empty())
    	    {
    	        deltas = targetBuf->m_pendingDeltas;
    	    }
	
    	    outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = targetBuf->m_id, .m_revision = targetBuf->m_revision, .m_language = targetBuf->m_language, .m_filePath = targetBuf->m_filePath, .m_deltas = std::move(deltas) });
    	}
	
	    return targetBuf;
	}
	
    void collectBufferReplaceRows(
        const Buffer& buf,
        const std::string_view sourcePattern,
        std::vector<AsyncMenuRow>& outRows)
    {
        if(sourcePattern.empty() || buf.m_isColdEvicted) return;

        const std::string text{ buf.m_data.toString() };
        const std::string dispPath{ buf.m_filePath.empty() ? buf.m_displayName : buf.m_filePath };
        size_t lineStart{ 0ULL };
        size_t lineNum{ 1ULL };

        while(lineStart <= text.size())
        {
            const size_t lineEnd{ text.find('\n', lineStart) };
            const std::string_view lineView{
                (lineEnd == std::string::npos)
                    ? std::string_view{ text }.substr(lineStart)
                    : std::string_view{ text }.substr(lineStart, lineEnd - lineStart)
            };

            size_t pos{ 0ULL };
            while((pos = lineView.find(sourcePattern, pos)) != std::string_view::npos)
            {
                outRows.push_back(AsyncMenuRow{ .m_label = dispPath + ":" + std::to_string(lineNum), .m_detail = std::string{ trimMenuWhitespace(lineView) }, .m_targetPath = buf.m_filePath, .m_targetLine = lineNum, .m_targetByteOffset = lineStart + pos, .m_matchLength = sourcePattern.size(), .m_toggleable = true, .m_checked = true });
                pos += sourcePattern.size();
            }

            if(lineEnd == std::string::npos) break;

            lineStart = lineEnd + 1ULL;
            ++lineNum;
        }
    }

    void applyEnabledReplacementsToBuffer(
        Buffer& buf,
        const std::span<const ReplaceMatchItem> items,
        const std::string_view replacementText,
        OutboxSet& outboxes,
        const WorkspaceId wsId)
    {
        std::vector<FileReplacementPatch> patches{};
        for (const ReplaceMatchItem& item : items)
        {
            if(!item.m_enabled) continue;

            if(item.m_targetPath == buf.m_filePath)
            {
                patches.push_back(FileReplacementPatch{ item.m_targetPath, item.m_byteOffset, item.m_matchLength });
            }
        }
        if(patches.empty()) return;

        std::sort(patches.begin(), patches.end(), &compareReplacePatchDescending);
        const uint32_t insNl{ countNewlinesInSpan(replacementText) };

        for (const FileReplacementPatch& p : patches)
        {
            if(p.m_byteOffset + p.m_matchLength > buf.m_data.logicalSize()) continue;

            uint32_t delNl{ 0U };
            for(size_t i{ 0ULL }; i < p.m_matchLength; ++i)
            {
                if(buf.m_data[p.m_byteOffset + i] == '\n') ++delNl;
            }

            const uint32_t editLine{ buf.lineNumberAtOffset(p.m_byteOffset) };
            const bool atStart{ p.m_byteOffset == 0ULL || buf.m_data[p.m_byteOffset - 1ULL] == '\n' };

            (void)buf.m_data.deleteBytes(p.m_byteOffset, p.m_byteOffset + p.m_matchLength);
            buf.m_data.moveCursor(p.m_byteOffset);
            buf.m_data.insert(replacementText);
            buf.recordEdit(p.m_byteOffset, p.m_matchLength, replacementText.size(), editLine, atStart, delNl, insNl);
        }

        if(!buf.m_filePath.empty() && buf.m_filePath != kHelpBufferPath && buf.m_filePath[0] != '[')
        {
            outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::SaveBuffer, .m_workspaceId = wsId, .m_bufferId = buf.m_id, .m_revision = buf.m_revision, .m_filePath = buf.m_filePath, .m_payload = buf.m_data.toString() });
        }
    }

    // =========================================================================
    // Refresh Hooks
    // =========================================================================

    void refreshFindFileMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;

        if(!menu.m_cachedFiles.empty())
        {
            std::vector<ScoredPathCandidate> matches{};
            for (const std::string& path : menu.m_cachedFiles)
            {
                int32_t score{ 0 };
                if(fuzzyScoreCandidate(menu.m_surface.m_query, path, score))
                {
                    matches.push_back(ScoredPathCandidate{ score, path });
                }
            }
            if(!menu.m_surface.m_query.empty())
            {
                std::sort(matches.begin(), matches.end(), &compareScoredCandidateBetter);
            }

            menu.m_surface.m_options.clear();
            menu.m_surface.m_options.reserve(matches.size());
            for (const ScoredPathCandidate& m : matches)
            {
                const auto [fn, dir]{ splitMenuPath(m.m_path) };
                menu.m_surface.m_options.push_back(MenuOption{ .m_label = std::string{ fn }, .m_detail = std::string{ dir }, .m_targetPath = m.m_path });
            }
            menu.m_surface.clampSelection();

            return;
        }

        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        menu.m_surface.m_emptyHint = "(scanning workspace files...)";
        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::ListWorkspaceFiles, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = ws.m_activeDirectory, .m_query = menu.m_surface.m_query });
    }

    void refreshFindBufferMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };

        std::vector<ScoredPathCandidate> matches{};
        for (const Buffer& b : ws.m_buffers)
        {
            const std::string path{ b.m_filePath.empty() ? b.m_displayName : b.m_filePath };
            int32_t score{ 0 };
            if(fuzzyScoreCandidate(menu.m_surface.m_query, path, score))
            {
                matches.push_back(ScoredPathCandidate{ score, path });
            }
        }
        if(!menu.m_surface.m_query.empty())
        {
            std::sort(matches.begin(), matches.end(), &compareScoredCandidateBetter);
        }

        menu.m_surface.m_options.clear();
        menu.m_surface.m_options.reserve(matches.size());
        for (const ScoredPathCandidate& m : matches)
        {
            const auto [fn, dir]{ splitMenuPath(m.m_path) };
            menu.m_surface.m_options.push_back(MenuOption{ .m_label = std::string{ fn }, .m_detail = std::string{ dir }, .m_targetPath = m.m_path });
        }
        menu.m_surface.clampSelection();
    }

    void refreshSearchBufferMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        const Buffer* buf{ findWorkspaceBufferConst(ws, menu.m_targetBufferId) };

        menu.m_surface.m_options.clear();
        menu.m_surface.m_highlightTargetLineBg = true;
        menu.m_surface.m_previewBuffer = buf;
        menu.m_surface.m_emptyHint = menu.m_surface.m_query.empty() ? "(type to search current buffer)" : "(no matches)";

        if(!buf || menu.m_surface.m_query.empty() || buf->m_isColdEvicted)
        {
            menu.m_surface.clampSelection();
            return;
        }

        struct ScoredLineHit
        {
            int32_t m_score{ 0 };
            size_t m_lineNum{ 1ULL };
            std::string_view m_lineView{};
        };

        const std::string text{ buf->m_data.toString() };
        std::vector<ScoredLineHit> hits{};
        size_t lineStart{ 0ULL };
        size_t lineNum{ 1ULL };

        while(lineStart <= text.size())
        {
            const size_t lineEnd{ text.find('\n', lineStart) };
            const std::string_view lineView{
                (lineEnd == std::string::npos)
                    ? std::string_view{ text }.substr(lineStart)
                    : std::string_view{ text }.substr(lineStart, lineEnd - lineStart)
            };

            int32_t score{ 0 };
            if(matchQueryAgainstLine(menu.m_surface.m_query, lineView, score))
            {
                hits.push_back(ScoredLineHit{ score, lineNum, lineView });
            }

            if(lineEnd == std::string::npos) break;

            lineStart = lineEnd + 1ULL;
            ++lineNum;
        }

        std::sort(
            hits.begin(),
            hits.end(),
            [](const ScoredLineHit& a, const ScoredLineHit& b) noexcept
            {
                if(a.m_score != b.m_score) return a.m_score > b.m_score;

                return a.m_lineNum < b.m_lineNum;
            });

        menu.m_surface.m_options.reserve(hits.size());
        for(const ScoredLineHit& hit : hits)
        {
            menu.m_surface.m_options.push_back(MenuOption{ .m_label = "Line " + std::to_string(hit.m_lineNum), .m_detail = std::string{ trimMenuWhitespace(hit.m_lineView) }, .m_targetPath = buf->m_filePath, .m_targetLine = hit.m_lineNum });
        }

        menu.m_surface.clampSelection();
    }

    void refreshFindContentBuffersMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };

        menu.m_surface.m_options.clear();
        menu.m_surface.m_highlightTargetLineBg = true;
        if(menu.m_surface.m_query.empty())
        {
            menu.m_surface.clampSelection();
            return;
        }

        for (const Buffer& buf : ws.m_buffers)
        {
            if(buf.m_isColdEvicted) continue;

            const std::string text{ buf.m_data.toString() };
            const auto [fn, dir]{ splitMenuPath(buf.m_filePath.empty() ? buf.m_displayName : buf.m_filePath) };
            (void)dir;

            size_t lineStart{ 0ULL };
            size_t lineNum{ 1ULL };
            while(lineStart <= text.size())
            {
                const size_t lineEnd{ text.find('\n', lineStart) };
                const std::string_view lineView{
                    (lineEnd == std::string::npos)
                        ? std::string_view{ text }.substr(lineStart)
                        : std::string_view{ text }.substr(lineStart, lineEnd - lineStart)
                };

                if(containsCaseInsensitive(lineView, menu.m_surface.m_query))
                {
                    menu.m_surface.m_options.push_back(MenuOption{ .m_label = std::string{ fn } + ":" + std::to_string(lineNum), .m_detail = std::string{ trimMenuWhitespace(lineView) }, .m_targetPath = buf.m_filePath, .m_targetLine = lineNum });
                }

                if(lineEnd == std::string::npos) break;

                lineStart = lineEnd + 1ULL;
                ++lineNum;
            }
        }
        menu.m_surface.clampSelection();
    }

    void refreshFindContentFilesMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;
        menu.m_surface.m_highlightTargetLineBg = true;

        if(menu.m_surface.m_query.size() < 3ULL)
        {
            menu.m_surface.m_options.clear();
            menu.m_surface.m_emptyHint = "(type at least 3 characters to search)";
            menu.m_surface.clampSelection();
            return;
        }

        menu.m_surface.m_emptyHint = "(searching files asynchronously...)";
        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::GrepWorkspaceFiles, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = activeWorkspaceConst(state.m_workspaces).m_activeDirectory, .m_query = menu.m_surface.m_query });
    }

    void refreshReplaceInBufferMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        const Buffer* buf{ findWorkspaceBufferConst(ws, menu.m_targetBufferId) };

        std::vector<AsyncMenuRow> rows{};
        if(buf)
        {
            collectBufferReplaceRows(*buf, menu.m_surface.sourceValue(), rows);
        }

        populateReplaceOptionsFromAsyncRows(menu.m_surface, rows);
    }

    void refreshReplaceInBuffersMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };

        std::vector<AsyncMenuRow> rows{};
        for (const Buffer& buf : ws.m_buffers)
        {
            collectBufferReplaceRows(buf, menu.m_surface.sourceValue(), rows);
        }

        populateReplaceOptionsFromAsyncRows(menu.m_surface, rows);
    }

    void refreshReplaceInFilesMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;

        const std::string_view src{ menu.m_surface.sourceValue() };
        if(src.empty())
        {
            populateReplaceOptionsFromAsyncRows(menu.m_surface, {});
            return;
        }

        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::ScanReplaceFiles, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = activeWorkspaceConst(state.m_workspaces).m_activeDirectory, .m_query = std::string{ src } });
    }

    void refreshSelectTagMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_options.clear();
        menu.m_surface.m_highlightTargetLineBg = true;
        const std::string_view q{ trimMenuWhitespace(menu.m_surface.m_query) };

        for (const BookmarkTag& tag : state.m_workspaces.m_tags)
        {
            const auto [fn, dir]{ splitMenuPath(tag.m_filePath) };
            const std::string label{ std::string{ fn } + ":" + std::to_string(tag.m_line) };
            if(!q.empty() && !containsCaseInsensitive(label, q) && !containsCaseInsensitive(tag.m_filePath, q))
            {
                continue;
            }

            std::string snippet{ dir };
            for (const Workspace& ws : state.m_workspaces.m_workspaces)
            {
                if(const Buffer* b{ findWorkspaceBufferConst(ws, tag.m_bufferId) })
                {
                    if(!b->m_isColdEvicted)
                    {
                        const std::string extracted{ extractBufferLineSnippet(*b, tag.m_line) };
                        if(!extracted.empty()) snippet = extracted;
                    }

                    break;
                }
            }

            menu.m_surface.m_options.push_back(MenuOption{ .m_label = label, .m_detail = std::move(snippet), .m_targetPath = tag.m_filePath, .m_targetLine = tag.m_line, .m_targetByteOffset = tag.m_byteOffset });
        }
        menu.m_surface.clampSelection();
    }

    void refreshSelectMacroMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_options.clear();

        for(size_t slot{ 0ULL }; slot < EditorState::kMacroSlotCount; ++slot)
        {
            const std::string label{ "Macro @" + std::to_string(slot) };
            const std::string detail{
                std::to_string(state.m_macros[slot].m_stepLabels.size()) + " recorded steps"
            };

            if(!menu.m_surface.m_query.empty()
                && !containsCaseInsensitive(label, menu.m_surface.m_query)
                && !containsCaseInsensitive(detail, menu.m_surface.m_query))
            {
                continue;
            }

            menu.m_surface.m_options.push_back(MenuOption{ .m_label = label, .m_detail = detail, .m_targetLine = slot, .m_entityId = slot });
        }
        menu.m_surface.clampSelection();
    }

    void refreshNewFileMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;
        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::ListDirectoryEntries, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = menu.m_browseDir, .m_query = menu.m_surface.m_query });
    }

    void refreshWorkspaceDirMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;

        std::vector<std::string> taken{};
        taken.reserve(state.m_workspaces.m_workspaces.size());
        for (const Workspace& ws : state.m_workspaces.m_workspaces)
        {
            taken.push_back(ws.m_resolvedDirectory);
        }

        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::ListDirectoryEntries, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = menu.m_browseDir, .m_query = menu.m_surface.m_query, .m_takenDirs = std::move(taken) });
    }

    void refreshRenameWorkspaceMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        const std::string nextName{ menu.m_surface.m_query.empty() ? ws.m_name : menu.m_surface.m_query };

        menu.m_surface.m_options.clear();
        menu.m_surface.m_options.push_back(MenuOption{ .m_label = "Rename to: " + nextName, .m_detail = "current: " + (ws.m_name.empty() ? "(unnamed)" : ws.m_name), .m_targetPath = nextName });
        menu.m_surface.clampSelection();
    }

    void refreshRenameTerminalMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_options.clear();
        menu.m_surface.m_options.push_back(MenuOption{ .m_label = "Terminal name: " + menu.m_surface.m_query, .m_detail = "Press Enter to confirm" });

        menu.m_surface.clampSelection();
    }

    void refreshSymbolLookupMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;
        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::LookupSymbols, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = activeWorkspaceConst(state.m_workspaces).m_activeDirectory, .m_query = menu.m_surface.m_query });
    }

    void refreshCodeAnalysisMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        ++menu.m_queryRevision;
        outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::QueryAnalysisMenuRows, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_workspaceId = ws.m_id, .m_rootDir = ws.m_activeDirectory, .m_query = menu.m_surface.m_query, .m_expandedKeys = menu.m_expandedAnalysisKeys });
    }

    void refreshAgentAskMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const std::string promptText{
            menu.m_surface.m_query.empty() ? "(type question or instruction)" : menu.m_surface.m_query
        };

        menu.m_surface.m_options.clear();
        menu.m_surface.m_options.push_back(MenuOption{ .m_label = "Send: " + promptText, .m_detail = "Non-blocking llama.cpp stream", .m_targetPath = menu.m_surface.m_query });
        menu.m_surface.clampSelection();
    }

    void refreshAgentSpawnMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_options.clear();
        menu.m_surface.m_options.push_back(MenuOption{ .m_label = "[custom] Default Read-Only Agent", .m_detail = "read=workspace | write=none", .m_targetPath = "" });
        for (const std::string& role : state.m_aiConfig.m_roleNames)
        {
            menu.m_surface.m_options.push_back(MenuOption{ .m_label = role, .m_detail = "Configured role in .spectre/ai.toml", .m_targetPath = role });
        }

        menu.m_surface.clampSelection();
    }

    void refreshAgentReviewMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;
        outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::QueryActiveAgents, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_workspaceId = activeWorkspaceConst(state.m_workspaces).m_id, .m_prompt = menu.m_surface.m_query });
    }

    void refreshAiSettingsMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const AiRuntimeSnapshot& cfg{ state.m_aiConfig };
        const std::string_view q{ menu.m_surface.m_query };

        menu.m_surface.m_title = cfg.m_engineReady
            ? "AI Settings (.spectre/ai.toml) [Engine Ready]"
            : "AI Settings (.spectre/ai.toml) [Engine Not Loaded]";
        menu.m_surface.m_options.clear();

        struct RowDef
        {
            uint64_t m_id;
            std::string m_key;
            std::string m_label;
            std::string m_detail;
        };

        std::ostringstream tempSs{};
        tempSs << std::fixed << std::setprecision(2) << cfg.m_temperature;

        const std::array<RowDef, 17> rows{{
            { 1ULL,  "model_path",         "Model Weights (.gguf)",          cfg.m_modelPath.empty() ? "(not set — Enter to browse)" : cfg.m_modelPath },
            { 2ULL,  "max_context_tokens", "Max Context Tokens",             std::to_string(cfg.m_maxContextTokens) },
            { 3ULL,  "max_output_tokens",  "Max Output Tokens",              std::to_string(cfg.m_maxOutputTokens) },
            { 4ULL,  "fim_window_bytes",   "FIM Window Bytes",               std::to_string(cfg.m_fimWindowBytes) },
            { 5ULL,  "fim_max_tokens",     "FIM Max Tokens",                 std::to_string(cfg.m_fimMaxTokens) },
            { 6ULL,  "gpu_layers",         "GPU Layers (-1=all, 0=CPU)",     std::to_string(cfg.m_gpuLayers) },
            { 7ULL,  "threads",            "CPU Threads (0=auto)",           std::to_string(cfg.m_threads) },
            { 8ULL,  "temperature",        "Temperature",                    tempSs.str() },
            { 9ULL,  "context.enabled",    "Spectre GraphRAG Context",       cfg.m_contextEnabled ? "[ON]" : "[OFF]" },
            { 10ULL, "context.ast",        "Supply AST Slices",              cfg.m_contextAst ? "[ON]" : "[OFF]" },
            { 11ULL, "context.complexity", "Supply Code Complexity",         cfg.m_contextComplexity ? "[ON]" : "[OFF]" },
            { 12ULL, "context.duplicate",  "Supply Duplicate Metrics",       cfg.m_contextDuplicate ? "[ON]" : "[OFF]" },
            { 13ULL, "context.depth",      "Supply Function Call Depth",     cfg.m_contextFunctionDepth ? "[ON]" : "[OFF]" },
            { 14ULL, "violation.diamond",  "Gate: Directed Diamond",         cfg.m_violationDiamond ? "[ON]" : "[OFF]" },
            { 15ULL, "violation.dup_call", "Gate: Duplicate Call",           cfg.m_violationDuplicateCall ? "[ON]" : "[OFF]" },
            { 16ULL, "violation.chain",    "Gate: Pure Linear Chain",        cfg.m_violationLinearChain ? "[ON]" : "[OFF]" },
            { 17ULL, "violation.short_fn", "Gate: Short Function (3-4 LOC)", cfg.m_violationShortFunction ? "[ON]" : "[OFF]" },
        }};

        for (const RowDef& r : rows)
        {
            if(!q.empty() && !containsCaseInsensitive(r.m_label, q) && !containsCaseInsensitive(r.m_detail, q))
            {
                continue;
            }

            menu.m_surface.m_options.push_back(MenuOption{ .m_label = r.m_label, .m_detail = r.m_detail, .m_targetPath = r.m_key, .m_entityId = r.m_id });
        }
        menu.m_surface.clampSelection();
    }

    void refreshAiModelPickerMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        ++menu.m_queryRevision;
        outboxes.m_search.push_back(SearchRequest{ .m_kind = SearchRequestKind::ListModelEntries, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_rootDir = menu.m_browseDir, .m_query = menu.m_surface.m_query });
    }

    void refreshAiScalarEditMenu(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_options.clear();
        menu.m_surface.m_options.push_back(MenuOption{ .m_label = "Set " + menu.m_settingKey + " = " + menu.m_surface.m_query, .m_detail = "Press Enter to save and reload llama.cpp asynchronously" });

        menu.m_surface.clampSelection();
    }

    // =========================================================================
    // Preview Hooks
    // =========================================================================

    void previewNone(EditorState& state, OutboxSet&)
    {
        state.m_menu.m_surface.m_previewBuffer = nullptr;
    }

    void previewActiveTargetBuffer(EditorState& state, OutboxSet&)
    {
        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        state.m_menu.m_surface.m_previewBuffer = findWorkspaceBufferConst(ws, state.m_menu.m_targetBufferId);
    }

    void previewSelectedPathOrBuffer(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.resetPreviewScroll();
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel || sel->m_targetPath.empty())
        {
            menu.m_surface.m_previewBuffer = nullptr;
            return;
        }

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        if(const Buffer* openBuf{ findWorkspaceBufferByPath(ws, sel->m_targetPath) })
        {
            if(!openBuf->m_isColdEvicted)
            {
                menu.m_surface.m_previewBuffer = openBuf;
                if(!openBuf->m_isTerminal && openBuf->m_language != Language::None && openBuf->m_foreground.empty())
                {
                    outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::ParseBufferDelta, .m_workspaceId = ws.m_id, .m_bufferId = openBuf->m_id, .m_revision = openBuf->m_revision, .m_language = openBuf->m_language, .m_rootDir = ws.m_activeDirectory, .m_filePath = openBuf->m_filePath, .m_sourceSnapshot = openBuf->m_data.toString() });
                }

                return;
            }
        }

        ++menu.m_previewTicket;
        outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::LoadPreviewFile, .m_menuGeneration = menu.m_generation, .m_ticket = menu.m_previewTicket, .m_workspaceId = ws.m_id, .m_filePath = sel->m_targetPath });
    }

    void previewSelectedMacroSlot(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel || sel->m_entityId >= EditorState::kMacroSlotCount)
        {
            menu.m_surface.m_previewBuffer = nullptr;
            return;
        }

        const MacroSlot& slot{ state.m_macros[static_cast<size_t>(sel->m_entityId)] };
        std::string text{ "Macro @" + std::to_string(sel->m_entityId) + ":\n\n" };
        if(slot.m_stepLabels.empty())
        {
            text += "  (empty register)\n";
        }
        else
        {
            for(size_t i{ 0ULL }; i < slot.m_stepLabels.size(); ++i)
            {
                text += "  " + std::to_string(i + 1ULL) + ". " + slot.m_stepLabels[i] + "\n";
            }
        }

        menu.m_previewScratch.replaceText(text, false);
        menu.m_surface.m_previewBuffer = &menu.m_previewScratch;
    }

    void previewCodeAnalysisSelection(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel)
        {
            menu.m_surface.m_previewBuffer = nullptr;
            return;
        }

        const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
        outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::QueryAnalysisPreview, .m_menuGeneration = menu.m_generation, .m_queryRevision = menu.m_queryRevision, .m_workspaceId = ws.m_id, .m_cursorLineOneBased = static_cast<uint32_t>(sel->m_targetLine), .m_rootDir = ws.m_activeDirectory, .m_query = sel->m_targetPath });
    }

    void previewAiSettingSelection(EditorState& state, OutboxSet&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel)
        {
            menu.m_surface.m_previewBuffer = nullptr;
            return;
        }

        std::string desc{ "Setting: " + sel->m_label + "\nCurrent: " + sel->m_detail + "\n\n" };
        if(sel->m_entityId == 1ULL)
        {
            desc += "Press Enter to browse the filesystem for a .gguf model file.";
        }
        else if(sel->m_entityId >= 9ULL)
        {
            desc += "Press Enter to toggle [ON]/[OFF] immediately.";
        }
        else
        {
            desc += "Press Enter to edit value.";
        }

        menu.m_previewScratch.replaceText(desc, false);
        menu.m_surface.m_previewBuffer = &menu.m_previewScratch;
    }

    // =========================================================================
    // Accept Hooks (Diamond-Free Flat Orchestration)
    // =========================================================================

    StepOutcome acceptJumpToTargetMenu(EditorState& state, OutboxSet& outboxes)
	{
	    const MenuOption* sel{ state.m_menu.m_surface.selectedOption() };
	    const std::string targetPath{ sel ? sel->m_targetPath : std::string{} };
	    const size_t targetLine{ sel ? sel->m_targetLine : 0ULL };
	
	    const StepOutcome closed{ closeMenuAndReturn(state) };
	    if(!targetPath.empty())
	    {
	        (void)openOrFocusPathInActiveWindow(activeWorkspace(state.m_workspaces), outboxes, targetPath, targetLine);
	    }
	
	    return closed;
	}

    StepOutcome acceptReplaceMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const std::string replacement{ menu.m_surface.targetValue() };
        const std::vector<ReplaceMatchItem> matches{ menu.m_surface.m_replaceMatches };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };

        for (Buffer& buf : ws.m_buffers)
        {
            if(!buf.m_isColdEvicted)
            {
                applyEnabledReplacementsToBuffer(buf, matches, replacement, outboxes, ws.m_id);
            }
        }

        std::vector<FileReplacementPatch> closedPatches{};
        for (const ReplaceMatchItem& item : matches)
        {
            if(!item.m_enabled || item.m_targetPath.empty()) continue;

            const Buffer* openBuf{ findWorkspaceBufferByPath(ws, item.m_targetPath) };
            if(!openBuf || openBuf->m_isColdEvicted)
            {
                closedPatches.push_back(FileReplacementPatch{ item.m_targetPath, item.m_byteOffset, item.m_matchLength });
            }
        }
        if(!closedPatches.empty())
        {
            outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::ApplyFileReplacements, .m_workspaceId = ws.m_id, .m_replaceTarget = replacement, .m_patches = std::move(closedPatches) });
        }

        return closeMenuAndReturn(state);
    }

    StepOutcome acceptSelectMacroMenu(EditorState& state, OutboxSet&)
    {
        if(const MenuOption* sel{ state.m_menu.m_surface.selectedOption() })
        {
            if(sel->m_entityId < EditorState::kMacroSlotCount)
            {
                state.m_activeMacroSlot = static_cast<uint32_t>(sel->m_entityId);
            }
        }

        return closeMenuAndReturn(state);
    }

    StepOutcome acceptNewFileMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        std::string typed{ trimMenuWhitespace(menu.m_surface.m_query) };
        if(typed.empty())
        {
            if(const MenuOption* sel{ menu.m_surface.selectedOption() })
            {
                typed = sel->m_label;
            }
        }

        if(typed.empty())
        {
            return closeMenuAndReturn(state);
        }

        if(typed.back() == '/')
        {
            menu.m_browseDir += "/" + typed;
            menu.m_surface.m_query.clear();
            refreshNewFileMenu(state, outboxes);
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        const std::string fullPath{ normalizeWorkspaceFilePath(typed, ws.m_activeDirectory) };
        const StepOutcome closed{ closeMenuAndReturn(state) };

        if(const Buffer* created{ openOrFocusPathInActiveWindow(ws, outboxes, fullPath, 0ULL) })
        {
            outboxes.m_storage.push_back(StorageRequest{ .m_kind = StorageRequestKind::CreateFileOnDisk, .m_workspaceId = ws.m_id, .m_bufferId = created->m_id, .m_filePath = created->m_filePath });
        }

        return closed;
    }

    StepOutcome acceptWorkspaceDirMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel || sel->m_isDisabled)
        {
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        if(sel->m_isDirectory)
        {
            menu.m_browseDir = sel->m_targetPath;
            menu.m_surface.m_query.clear();
            menu.m_surface.m_selectedIndex = 0ULL;
            refreshWorkspaceDirMenu(state, outboxes);

            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        const std::string chosenDir{ sel->m_targetPath };
        const StepOutcome closed{ closeMenuAndReturn(state) };
        if(!chosenDir.empty())
		{
		    (void)addWorkspaceToSet(state.m_workspaces, chosenDir);
		    (void)switchActiveWorkspace(state.m_workspaces, state.m_workspaces.m_workspaces.size() - 1ULL);
		
		    const Workspace& addedWs{ activeWorkspaceConst(state.m_workspaces) };
		    outboxes.m_analysis.push_back(AnalysisRequest{ .m_kind = AnalysisRequestKind::StartWorkspaceIndex, .m_workspaceId = addedWs.m_id, .m_rootDir = addedWs.m_activeDirectory });
		}

        return closed;
    }

    StepOutcome acceptRenameWorkspaceMenu(EditorState& state, OutboxSet&)
    {
        const std::string nextName{ state.m_menu.m_surface.m_query };
        setWorkspaceName(activeWorkspace(state.m_workspaces), nextName);
        return closeMenuAndReturn(state);
    }

    StepOutcome acceptRenameTerminalMenu(EditorState& state, OutboxSet&)
    {
        const std::string nextName{ state.m_menu.m_surface.m_query };
        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        if(Buffer* buf{ findWorkspaceBuffer(ws, state.m_menu.m_targetBufferId) })
        {
            if(buf->m_isTerminal) buf->setTerminalName(nextName);
        }

        return closeMenuAndReturn(state);
    }

    StepOutcome acceptCodeAnalysisMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel)
        {
            return closeMenuAndReturn(state);
        }

        const std::string_view key{ sel->m_targetPath };
        const bool isExpandableNode{
            sel->m_expandable ||
            key == "repo" ||
            key == "violations" ||
            key.starts_with("violtype:") ||
            key.starts_with("file:")
        };

        if(isExpandableNode)
        {
            const auto it{ std::find(
                menu.m_expandedAnalysisKeys.begin(),
                menu.m_expandedAnalysisKeys.end(),
                sel->m_targetPath) };

            if(it != menu.m_expandedAnalysisKeys.end())
            {
                menu.m_expandedAnalysisKeys.erase(it);
            }
            else
            {
                menu.m_expandedAnalysisKeys.push_back(sel->m_targetPath);
            }

            refreshCodeAnalysisMenu(state, outboxes);
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        std::string jumpPath{ sel->m_targetPath };
        const size_t jumpLine{ sel->m_targetLine };

        // Violation rows store "viol:<idx>" in m_targetPath and "<filePath>:<line>" in m_detail
        if(key.starts_with("viol:"))
        {
            const size_t colonPos{ sel->m_detail.rfind(':') };
            if(colonPos != std::string::npos && colonPos > 0ULL)
            {
                jumpPath = sel->m_detail.substr(0ULL, colonPos);
            }
            else
            {
                jumpPath.clear();
            }
        }

        const StepOutcome closed{ closeMenuAndReturn(state) };
        if(!jumpPath.empty())
        {
            Workspace& ws{ activeWorkspace(state.m_workspaces) };
            std::filesystem::path resolved{ jumpPath };
            if(resolved.is_relative() && !ws.m_activeDirectory.empty())
            {
                resolved = (std::filesystem::path{ ws.m_activeDirectory } / resolved).lexically_normal();
            }

            (void)openOrFocusPathInActiveWindow(ws, outboxes, resolved.generic_string(), jumpLine);
        }

        return closed;
    }

    StepOutcome acceptAgentAskMenu(EditorState& state, OutboxSet& outboxes)
    {
        const std::string prompt{ trimMenuWhitespace(state.m_menu.m_surface.m_query) };
        const StepOutcome closed{ closeMenuAndReturn(state) };

        if(!prompt.empty())
        {
            Workspace& ws{ activeWorkspace(state.m_workspaces) };
            Buffer& resp{ createOrReuseBuffer(ws, "[AI Response]", false) };
            resp.replaceText("", false);
            const BufferId respId{ resp.m_id };

            (void)splitActiveWindow(ws, SplitDirection::Vertical, respId);

            outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::AskStream, .m_workspaceId = ws.m_id, .m_bufferId = respId, .m_prompt = prompt });
        }

        return closed;
    }

    StepOutcome acceptAgentSpawnMenu(EditorState& state, OutboxSet& outboxes)
    {
        const MenuOption* sel{ state.m_menu.m_surface.selectedOption() };
        const std::string role{ sel ? sel->m_targetPath : std::string{} };
        const std::string overridePrompt{ trimMenuWhitespace(state.m_menu.m_surface.m_query) };
        const Mode* returnMode{ state.m_menu.m_returnEditorMode };

        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const WorkspaceId wsId{ state.m_workspaces.m_workspaces[wsIdx].m_id };

        outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::SpawnAgent, .m_workspaceId = wsId, .m_roleName = role, .m_prompt = overridePrompt });
        return openAgentReviewMenu(state, outboxes, returnMode);
    }

    StepOutcome acceptAgentReviewMenu(EditorState& state, OutboxSet& outboxes)
    {
        if(const MenuOption* sel{ state.m_menu.m_surface.selectedOption() })
        {
            const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
            outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::MergeAgent, .m_workspaceId = state.m_workspaces.m_workspaces[wsIdx].m_id, .m_agentId = static_cast<uint32_t>(sel->m_entityId) });
        }

        refreshAgentReviewMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome acceptAiSettingsMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel) return StepOutcome{};

        AiRuntimeSnapshot& cfg{ state.m_aiConfig };
        if(sel->m_entityId == 1ULL)
        {
            const Mode* retMode{ menu.m_returnEditorMode };
            const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
            menu.m_browseDir = state.m_workspaces.m_workspaces[wsIdx].m_activeDirectory;
            beginMenuSession(
                state,
                retMode,
                &kMenuInputMode,
                &kMenuListMode,
                "Select GGUF Model",
                false,
                false,
                &refreshAiModelPickerMenu,
                &previewNone,
                &acceptAiModelPickerMenu);
            refreshAiModelPickerMenu(state, outboxes);

            return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
        }

        if(sel->m_entityId >= 9ULL)
        {
            switch(sel->m_entityId)
            {
            case 9ULL:  cfg.m_contextEnabled = !cfg.m_contextEnabled; break;
            case 10ULL: cfg.m_contextAst = !cfg.m_contextAst; break;
            case 11ULL: cfg.m_contextComplexity = !cfg.m_contextComplexity; break;
            case 12ULL: cfg.m_contextDuplicate = !cfg.m_contextDuplicate; break;

            case 13ULL: cfg.m_contextFunctionDepth = !cfg.m_contextFunctionDepth; break;
            case 14ULL: cfg.m_violationDiamond = !cfg.m_violationDiamond; break;
            case 15ULL: cfg.m_violationDuplicateCall = !cfg.m_violationDuplicateCall; break;
            case 16ULL: cfg.m_violationLinearChain = !cfg.m_violationLinearChain; break;

            case 17ULL: cfg.m_violationShortFunction = !cfg.m_violationShortFunction; break;
            default: break;
            }

            refreshAiSettingsMenu(state, outboxes);
            previewAiSettingSelection(state, outboxes);
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        const Mode* retMode{ menu.m_returnEditorMode };
        const std::string key{ sel->m_targetPath };
        const std::string prefill{ sel->m_detail };
        beginMenuSession(
            state,
            retMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Edit " + sel->m_label,
            true,
            false,
            &refreshAiScalarEditMenu,
            &previewNone,
            &acceptAiScalarEditMenu);
        state.m_menu.m_settingKey = key;

        state.m_menu.m_surface.m_query = prefill;
        refreshAiScalarEditMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome acceptAiModelPickerMenu(EditorState& state, OutboxSet& outboxes)
    {
        MenuRuntimeState& menu{ state.m_menu };
        const MenuOption* sel{ menu.m_surface.selectedOption() };
        if(!sel) return openAiSettingsMenu(state, outboxes, menu.m_returnEditorMode);

        if(sel->m_isDirectory)
        {
            menu.m_browseDir = sel->m_targetPath;
            menu.m_surface.m_query.clear();
            refreshAiModelPickerMenu(state, outboxes);
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        state.m_aiConfig.m_modelPath = sel->m_targetPath;
        outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::ReloadConfig });
        return openAiSettingsMenu(state, outboxes, menu.m_returnEditorMode);
    }

    StepOutcome acceptAiScalarEditMenu(EditorState& state, OutboxSet& outboxes)
    {
        const std::string_view val{ trimMenuWhitespace(state.m_menu.m_surface.m_query) };
        const std::string& key{ state.m_menu.m_settingKey };
        AiRuntimeSnapshot& cfg{ state.m_aiConfig };

        uint32_t parsedU32{ 0U };
        int32_t parsedI32{ 0 };
        const bool okU32{
            !val.empty() &&
            std::from_chars(val.data(), val.data() + val.size(), parsedU32).ec == std::errc{}
        };

        const bool okI32{
            !val.empty() &&
            std::from_chars(val.data(), val.data() + val.size(), parsedI32).ec == std::errc{}
        };

        if(key == "max_context_tokens" && okU32 && parsedU32 >= 256U) cfg.m_maxContextTokens = parsedU32;
        else if(key == "max_output_tokens" && okU32 && parsedU32 >= 16U) cfg.m_maxOutputTokens = parsedU32;
        else if(key == "fim_window_bytes" && okU32 && parsedU32 >= 128U) cfg.m_fimWindowBytes = parsedU32;
        else if(key == "fim_max_tokens" && okU32 && parsedU32 >= 16U) cfg.m_fimMaxTokens = parsedU32;
        else if(key == "gpu_layers" && okI32 && parsedI32 >= -1) cfg.m_gpuLayers = parsedI32;
        else if(key == "threads" && okU32) cfg.m_threads = parsedU32;
        else if(key == "temperature" && !val.empty())
        {
            const std::string s{ val };
            char* endPtr{ nullptr };
            const float f{ std::strtof(s.c_str(), &endPtr) };
            if(endPtr && *endPtr == '\0' && f >= 0.0f && f <= 2.0f) cfg.m_temperature = f;
        }

        outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::ReloadConfig });
        return openAiSettingsMenu(state, outboxes, state.m_menu.m_returnEditorMode);
    }

    // =========================================================================
    // Flat Menu Steps (Call Depth 1 — Steps Never Call Other Steps)
    // =========================================================================

    StepOutcome stepMenuNoop(EditorState&, OutboxSet&, const CommandArgs&)
    {
        return StepOutcome{};
    }

    StepOutcome stepMenuClose(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        return closeMenuAndReturn(state);
    }

    StepOutcome stepMenuSwitchToListMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_focusInPreview = false;
        menu.m_surface.m_showInputCaret = false;
        menu.m_surface.m_modeBadge = "-- NORMAL --";

        if(!menu.m_surface.m_inputs.empty())
        {
            menu.m_surface.m_focusInOptions = true;
        }

        return StepOutcome{ .m_hotSwapMode = menu.m_listMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuSwitchToInputMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_focusInPreview = false;
        menu.m_surface.m_focusInOptions = false;
        menu.m_surface.m_showInputCaret = true;

        menu.m_surface.m_modeBadge = "-- INSERT --";
        return StepOutcome{ .m_hotSwapMode = menu.m_inputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuEnterPreviewMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        if(!state.m_menu.m_surface.canFocusPreview())
        {
            return StepOutcome{};
        }

        state.m_menu.m_surface.m_focusInPreview = true;
        return StepOutcome{ .m_hotSwapMode = &kMenuPreviewMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuExitPreviewMode(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        menu.m_surface.m_focusInPreview = false;
        const Mode* back{ menu.m_surface.m_showInputCaret ? menu.m_inputMode : menu.m_listMode };
        return StepOutcome{ .m_hotSwapMode = back, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuAppendChar(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        if(!state.m_menu.m_surface.appendInputChar(args.m_char))
        {
            return StepOutcome{};
        }

        state.m_menu.m_surface.m_selectedIndex = 0ULL;
        state.m_menu.m_surface.m_scrollOffset = 0ULL;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuBackspaceChar(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        if(!state.m_menu.m_surface.backspaceInputChar())
        {
            return StepOutcome{};
        }

        state.m_menu.m_surface.m_selectedIndex = 0ULL;
        state.m_menu.m_surface.m_scrollOffset = 0ULL;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuTriggerRefresh(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        if(state.m_menu.m_onRefresh != nullptr)
        {
            state.m_menu.m_onRefresh(state, outboxes);
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuTriggerPreview(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        if(state.m_menu.m_onPreview != nullptr)
        {
            state.m_menu.m_onPreview(state, outboxes);
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuMoveDown(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int64_t step{ static_cast<int64_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_surface.moveSelectionBy(step);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuMoveUp(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int64_t step{ static_cast<int64_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_surface.moveSelectionBy(-step);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuMoveTop(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_surface.m_selectedIndex = 0ULL;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuMoveBottom(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuModel& surf{ state.m_menu.m_surface };
        if(!surf.m_options.empty())
        {
            surf.m_selectedIndex = surf.m_options.size() - 1ULL;
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuAccept(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        if(state.m_menu.m_onAccept != nullptr)
        {
            return state.m_menu.m_onAccept(state, outboxes);
        }

        return closeMenuAndReturn(state);
    }

    StepOutcome stepMenuCompleteNewFileTab(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuModel& surf{ state.m_menu.m_surface };
        if(surf.m_options.empty()) return StepOutcome{};

        std::string lcp{ surf.m_options.front().m_label };
        for(size_t i{ 1ULL }; i < surf.m_options.size() && !lcp.empty(); ++i)
        {
            const std::string& cand{ surf.m_options[i].m_label };
            const size_t limit{ std::min(lcp.size(), cand.size()) };
            size_t common{ 0ULL };
            while(common < limit && lcp[common] == cand[common]) ++common;

            lcp.resize(common);
        }

        if(lcp.size() > surf.m_query.size())
        {
            surf.m_query = std::move(lcp);
        }
        else if(const MenuOption* sel{ surf.selectedOption() })
        {
            surf.m_query = sel->m_label;
        }

        surf.m_selectedIndex = 0ULL;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepMenuCloseSelectedBuffer(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuModel& surf{ state.m_menu.m_surface };
        const MenuOption* sel{ surf.selectedOption() };
        if(!sel || sel->m_targetPath.empty()) return StepOutcome{};

        Workspace& ws{ activeWorkspace(state.m_workspaces) };
        if(const Buffer* target{ findWorkspaceBufferByPath(ws, sel->m_targetPath) })
        {
            surf.m_previewBuffer = nullptr;
            (void)closeBufferInWorkspace(ws, target->m_id);
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageFull, .m_quit = false };
    }

    StepOutcome stepReplaceAdvanceFocus(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        MenuModel& surf{ menu.m_surface };
        if(surf.m_activeInputIndex + 1ULL < surf.m_inputs.size())
        {
            ++surf.m_activeInputIndex;
            surf.syncQueryFromActiveInput();
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        surf.m_focusInOptions = true;
        surf.m_showInputCaret = false;
        surf.m_modeBadge = "-- NORMAL --";
        surf.syncQueryFromActiveInput();

        return StepOutcome{ .m_hotSwapMode = menu.m_listMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepReplaceRetreatFocus(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuRuntimeState& menu{ state.m_menu };
        MenuModel& surf{ menu.m_surface };
        if(surf.m_focusInOptions)
        {
            surf.m_focusInOptions = false;
            surf.m_showInputCaret = true;
            surf.m_modeBadge = "-- INSERT --";
            surf.m_activeInputIndex = surf.m_inputs.empty() ? 0ULL : (surf.m_inputs.size() - 1ULL);

            surf.syncQueryFromActiveInput();
            return StepOutcome{ .m_hotSwapMode = menu.m_inputMode, .m_damage = DamageMenu, .m_quit = false };
        }

        if(surf.m_activeInputIndex > 0ULL)
        {
            --surf.m_activeInputIndex;
            surf.syncQueryFromActiveInput();
            return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
        }

        return closeMenuAndReturn(state);
    }

    StepOutcome stepReplaceToggleOption(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        MenuModel& surf{ state.m_menu.m_surface };
        if(!surf.toggleReplaceSelection()) return StepOutcome{};

        if(!surf.m_options.empty())
        {
            surf.m_options[0].m_label = std::string{ "[All] " } + (surf.m_allChecked ? "[x]" : "[ ]");
            surf.m_options[0].m_checked = surf.m_allChecked;
        }

        for(size_t i{ 0ULL }; i < surf.m_replaceMatches.size() && (i + 1ULL) < surf.m_options.size(); ++i)
        {
            const ReplaceMatchItem& m{ surf.m_replaceMatches[i] };
            const std::string mark{ m.m_enabled ? "[x]" : "[ ]" };
            surf.m_options[i + 1ULL].m_label = "[toggle] Match " + std::to_string(i) + " " + mark + " (" + m.m_label + ")";
            surf.m_options[i + 1ULL].m_checked = m.m_enabled;
        }
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepAgentTerminateSelected(EditorState& state, OutboxSet& outboxes, const CommandArgs&)
    {
        if(const MenuOption* sel{ state.m_menu.m_surface.selectedOption() })
        {
            outboxes.m_ai.push_back(AiRequest{ .m_kind = AiRequestKind::TerminateAgent, .m_workspaceId = activeWorkspaceConst(state.m_workspaces).m_id, .m_agentId = static_cast<uint32_t>(sel->m_entityId) });
        }

        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepPreviewScrollDown(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_surface.scrollPreviewVertical(delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepPreviewScrollUp(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count)) };
        state.m_menu.m_surface.scrollPreviewVertical(-delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepPreviewScrollRight(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count) * 4U) };
        state.m_menu.m_surface.scrollPreviewHorizontal(delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepPreviewScrollLeft(EditorState& state, OutboxSet&, const CommandArgs& args)
    {
        const int32_t delta{ static_cast<int32_t>(std::max(1U, args.m_count) * 4U) };
        state.m_menu.m_surface.scrollPreviewHorizontal(-delta);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepPreviewScrollTop(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_surface.m_previewScrollManual = true;
        state.m_menu.m_surface.m_previewScrollOffset = 0U;
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome stepPreviewScrollBottom(EditorState& state, OutboxSet&, const CommandArgs&)
    {
        state.m_menu.m_surface.scrollPreviewVertical(1000000);
        return StepOutcome{ .m_hotSwapMode = nullptr, .m_damage = DamageMenu, .m_quit = false };
    }

    // =========================================================================
    // Menu Openers (Diamond-Free — Zero Shared Callees With Refresh Hooks)
    // =========================================================================

    StepOutcome openFindFileMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        state.m_menu.m_cachedFiles.clear();
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Find File",
            true,
            true,
            &refreshFindFileMenu,
            &previewSelectedPathOrBuffer,
            &acceptJumpToTargetMenu);

        refreshFindFileMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openFindBufferMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kFindBufferListMode,
            "Find Buffer (Normal: x to close)",
            true,
            true,
            &refreshFindBufferMenu,
            &previewSelectedPathOrBuffer,
            &acceptJumpToTargetMenu);
        refreshFindBufferMenu(state, outboxes);

        previewSelectedPathOrBuffer(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openSearchBufferMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const Workspace& ws{ state.m_workspaces.m_workspaces[wsIdx] };
        BufferId targetBufId{ ws.m_helpBufferId };
        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                targetBufId = w.m_bufferId;
                break;
            }
        }

        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Search Current Buffer",
            true,
            true,
            &refreshSearchBufferMenu,
            &previewActiveTargetBuffer,
            &acceptJumpToTargetMenu);
        state.m_menu.m_targetBufferId = targetBufId;

        refreshSearchBufferMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openFindContentBuffersMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Search Open Buffers",
            true,
            true,
            &refreshFindContentBuffersMenu,
            &previewSelectedPathOrBuffer,
            &acceptJumpToTargetMenu);
        refreshFindContentBuffersMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openFindContentFilesMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Search Project Files",
            true,
            true,
            &refreshFindContentFilesMenu,
            &previewSelectedPathOrBuffer,
            &acceptJumpToTargetMenu);
        refreshFindContentFilesMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openReplaceInBufferMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const Workspace& ws{ state.m_workspaces.m_workspaces[wsIdx] };
        BufferId targetBufId{ ws.m_helpBufferId };
        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                targetBufId = w.m_bufferId;
                break;
            }
        }

        beginMenuSession(
            state,
            returnMode,
            &kReplaceInputMode,
            &kReplaceListMode,
            "Replace in Active Buffer",
            true,
            true,
            &refreshReplaceInBufferMenu,
            &previewActiveTargetBuffer,
            &acceptReplaceMenu);
        state.m_menu.m_targetBufferId = targetBufId;

        state.m_menu.m_surface.configureDualInput("Source", "Target");
        refreshReplaceInBufferMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kReplaceInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openReplaceInBuffersMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kReplaceInputMode,
            &kReplaceListMode,
            "Replace in Open Buffers",
            true,
            true,
            &refreshReplaceInBuffersMenu,
            &previewSelectedPathOrBuffer,
            &acceptReplaceMenu);
        state.m_menu.m_surface.configureDualInput("Source", "Target");

        refreshReplaceInBuffersMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kReplaceInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openReplaceInFilesMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kReplaceInputMode,
            &kReplaceListMode,
            "Replace in Project Files",
            true,
            true,
            &refreshReplaceInFilesMenu,
            &previewSelectedPathOrBuffer,
            &acceptReplaceMenu);
        state.m_menu.m_surface.configureDualInput("Source", "Target");

        refreshReplaceInFilesMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kReplaceInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openSelectTagMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Bookmarks & Tags",
            true,
            true,
            &refreshSelectTagMenu,
            &previewSelectedPathOrBuffer,
            &acceptJumpToTargetMenu);
        refreshSelectTagMenu(state, outboxes);

        previewSelectedPathOrBuffer(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openSelectMacroMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Macros (@0-@9)",
            false,
            true,
            &refreshSelectMacroMenu,
            &previewSelectedMacroSlot,
            &acceptSelectMacroMenu);
        refreshSelectMacroMenu(state, outboxes);

        previewSelectedMacroSlot(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openNewFileMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        state.m_menu.m_browseDir = state.m_workspaces.m_workspaces[wsIdx].m_activeDirectory;
        beginMenuSession(
            state,
            returnMode,
            &kNewFileInputMode,
            &kMenuListMode,
            "New File (Tab to complete)",
            true,
            false,
            &refreshNewFileMenu,
            &previewNone,
            &acceptNewFileMenu);

        refreshNewFileMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kNewFileInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openWorkspaceDirMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        state.m_menu.m_browseDir = state.m_workspaces.m_workspaces[wsIdx].m_activeDirectory;
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "New Workspace Directory",
            false,
            false,
            &refreshWorkspaceDirMenu,
            &previewNone,
            &acceptWorkspaceDirMenu);

        refreshWorkspaceDirMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openRenameWorkspaceMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const std::string curName{ state.m_workspaces.m_workspaces[wsIdx].m_name };
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Rename Workspace",
            true,
            false,
            &refreshRenameWorkspaceMenu,
            &previewNone,
            &acceptRenameWorkspaceMenu);

        state.m_menu.m_surface.m_query = curName;
        refreshRenameWorkspaceMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openRenameTerminalMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        const size_t wsIdx{ std::min(state.m_workspaces.m_activeIndex, state.m_workspaces.m_workspaces.size() - 1UL) };
        const Workspace& ws{ state.m_workspaces.m_workspaces[wsIdx] };

        BufferId activeBufId{ kInvalidId };
        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                activeBufId = w.m_bufferId;
                break;
            }
        }

        const Buffer* termBuf{ nullptr };
        for (const Buffer& b : ws.m_buffers)
        {
            if(b.m_id == activeBufId && b.m_isTerminal)
            {
                termBuf = &b;
                break;
            }
        }
        if(!termBuf)
        {
            return StepOutcome{};
        }

        const BufferId termId{ termBuf->m_id };
        const std::string initialName{ termBuf->m_terminalName };
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Rename Terminal",
            true,
            false,
            &refreshRenameTerminalMenu,
            &previewNone,
            &acceptRenameTerminalMenu);

        state.m_menu.m_targetBufferId = termId;
        state.m_menu.m_surface.m_query = initialName;
        refreshRenameTerminalMenu(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openSymbolLookupMenu(
        EditorState& state,
        OutboxSet& outboxes,
        const Mode* returnMode,
        const bool diagnosticsOnly)
    {
        std::string initialQuery{};
        if(!diagnosticsOnly)
        {
            const Workspace& ws{ activeWorkspaceConst(state.m_workspaces) };
            const Window* win{ findWorkspaceWindowConst(ws, ws.m_activeWindowId) };
            const Buffer* buf{ win ? findWorkspaceBufferConst(ws, win->m_bufferId) : nullptr };
            if(win && buf && !buf->m_isColdEvicted && !buf->m_isTerminal)
            {
                initialQuery = extractSymbolUnderCursor(*buf, win->m_cursorIndex);
            }
        }

        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            diagnosticsOnly ? "Diagnostics" : "Symbol Lookup",
            true,
            true,
            &refreshSymbolLookupMenu,
            &previewSelectedPathOrBuffer,
            &acceptJumpToTargetMenu);

        if(!initialQuery.empty())
        {
            state.m_menu.m_surface.m_query = std::move(initialQuery);
        }

        refreshSymbolLookupMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openCodeAnalysisMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Static Code Analysis",
            false,
            true,
            &refreshCodeAnalysisMenu,
            &previewCodeAnalysisSelection,
            &acceptCodeAnalysisMenu);
        refreshCodeAnalysisMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openAgentAskMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Ask Agent",
            true,
            true,
            &refreshAgentAskMenu,
            &previewNone,
            &acceptAgentAskMenu);
        refreshAgentAskMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kMenuInputMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openAgentSpawnMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "Spawn Agent — Pick Role",
            false,
            true,
            &refreshAgentSpawnMenu,
            &previewNone,
            &acceptAgentSpawnMenu);
        refreshAgentSpawnMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openAgentReviewMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kAgentReviewListMode,
            "Agent Review Panel (Enter: merge, x: terminate)",
            false,
            true,
            &refreshAgentReviewMenu,
            &previewNone,
            &acceptAgentReviewMenu);
        refreshAgentReviewMenu(state, outboxes);

        return StepOutcome{ .m_hotSwapMode = &kAgentReviewListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    StepOutcome openAiSettingsMenu(EditorState& state, OutboxSet& outboxes, const Mode* returnMode)
    {
        beginMenuSession(
            state,
            returnMode,
            &kMenuInputMode,
            &kMenuListMode,
            "AI Settings (.spectre/ai.toml)",
            false,
            true,
            &refreshAiSettingsMenu,
            &previewAiSettingSelection,
            &acceptAiSettingsMenu);
        refreshAiSettingsMenu(state, outboxes);

        previewAiSettingSelection(state, outboxes);
        return StepOutcome{ .m_hotSwapMode = &kMenuListMode, .m_damage = DamageMenu, .m_quit = false };
    }

    // =========================================================================
    // Isolated Menu Mode Tables & Flat Recipes
    // =========================================================================

    static constexpr std::array<StepFn, 1> kRecMenuNoop{{ &stepMenuNoop }};
    static constexpr std::array<StepFn, 1> kRecMenuClose{{ &stepMenuClose }};
    static constexpr std::array<StepFn, 1> kRecMenuToList{{ &stepMenuSwitchToListMode }};
    static constexpr std::array<StepFn, 1> kRecMenuToInput{{ &stepMenuSwitchToInputMode }};

    static constexpr std::array<StepFn, 1> kRecMenuToPreview{{ &stepMenuEnterPreviewMode }};
    static constexpr std::array<StepFn, 1> kRecMenuExitPreview{{ &stepMenuExitPreviewMode }};
    static constexpr std::array<StepFn, 1> kRecMenuAccept{{ &stepMenuAccept }};

    static constexpr std::array<StepFn, 3> kRecMenuTypeChar{{
        &stepMenuAppendChar, &stepMenuTriggerRefresh, &stepMenuTriggerPreview
    }};
    static constexpr std::array<StepFn, 3> kRecMenuBackspace{{
        &stepMenuBackspaceChar, &stepMenuTriggerRefresh, &stepMenuTriggerPreview
    }};

    static constexpr std::array<StepFn, 2> kRecMenuDown{{ &stepMenuMoveDown, &stepMenuTriggerPreview }};
    static constexpr std::array<StepFn, 2> kRecMenuUp{{ &stepMenuMoveUp, &stepMenuTriggerPreview }};
    static constexpr std::array<StepFn, 2> kRecMenuTop{{ &stepMenuMoveTop, &stepMenuTriggerPreview }};
    static constexpr std::array<StepFn, 2> kRecMenuBottom{{ &stepMenuMoveBottom, &stepMenuTriggerPreview }};

    static constexpr std::array<StepFn, 2> kRecNewFileTab{{ &stepMenuCompleteNewFileTab, &stepMenuTriggerRefresh }};
    static constexpr std::array<StepFn, 3> kRecCloseSelectedBuf{{
        &stepMenuCloseSelectedBuffer, &stepMenuTriggerRefresh, &stepMenuTriggerPreview
    }};

    static constexpr std::array<StepFn, 1> kRecReplaceNextField{{ &stepReplaceAdvanceFocus }};
    static constexpr std::array<StepFn, 1> kRecReplacePrevField{{ &stepReplaceRetreatFocus }};
    static constexpr std::array<StepFn, 1> kRecReplaceToggle{{ &stepReplaceToggleOption }};
    static constexpr std::array<StepFn, 2> kRecAgentTerminate{{ &stepAgentTerminateSelected, &stepMenuTriggerRefresh }};

    static constexpr std::array<StepFn, 1> kRecPreviewDown{{ &stepPreviewScrollDown }};
    static constexpr std::array<StepFn, 1> kRecPreviewUp{{ &stepPreviewScrollUp }};
    static constexpr std::array<StepFn, 1> kRecPreviewRight{{ &stepPreviewScrollRight }};
    static constexpr std::array<StepFn, 1> kRecPreviewLeft{{ &stepPreviewScrollLeft }};

    static constexpr std::array<StepFn, 1> kRecPreviewTop{{ &stepPreviewScrollTop }};
    static constexpr std::array<StepFn, 1> kRecPreviewBottom{{ &stepPreviewScrollBottom }};

    // Shared Space + ; + q inside modal menu modes
    static constexpr std::array<KeyEntry, 1> kMenuGlobalSub{{ { U'q', kRecMenuClose } }};
    static constexpr std::array<PrefixEntry, 1> kMenuSpaceSub{{ { U';', kMenuGlobalSub } }};
    static constexpr std::array<KeyEntry, 1> kMenuSpaceDirect{{ { KeyEscape, kRecMenuNoop } }};
    static constexpr std::array<PrefixEntry, 1> kMenuModalPrefixes{{ { U' ', kMenuSpaceDirect } }};

    // 1. Standard Menu Input Mode
    static constexpr std::array<KeyEntry, 9> kMenuInputDirect{{
        { KeyEscape,         kRecMenuToList },
        { KeyEnter,          kRecMenuAccept },
        { KeyBackspace,      kRecMenuBackspace },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'j' | KeyModCtrl, kRecMenuDown },
        { KeyLineFeed,       kRecMenuDown },
        { U'k' | KeyModCtrl, kRecMenuUp },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
    }};

    const Mode kMenuInputMode{
        .m_name = "MENU-INSERT",
        .m_cursorStyle = 1U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeDirectStream,
        .m_map = ChordMap{ .m_onUnmappedPrintable = kRecMenuTypeChar, .m_direct = kMenuInputDirect }
    };

    // 2. New-File Input Mode (adds Tab LCP completion)
    static constexpr std::array<KeyEntry, 10> kNewFileInputDirect{{
        { KeyEscape,         kRecMenuToList },
        { KeyEnter,          kRecMenuAccept },
        { KeyBackspace,      kRecMenuBackspace },
        { KeyTab,            kRecNewFileTab },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'j' | KeyModCtrl, kRecMenuDown },
        { KeyLineFeed,       kRecMenuDown },
        { U'k' | KeyModCtrl, kRecMenuUp },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
    }};

    const Mode kNewFileInputMode{
        .m_name = "NEWFILE-INSERT",
        .m_cursorStyle = 1U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeDirectStream,
        .m_map = ChordMap{ .m_onUnmappedPrintable = kRecMenuTypeChar, .m_direct = kNewFileInputDirect }
    };

    // 3. Standard Menu List Mode (# + j|k count jumps)
    static constexpr std::array<KeyEntry, 15> kMenuListDirect{{
        { KeyEscape,         kRecMenuClose },
        { KeyEnter,          kRecMenuAccept },
        { U'j',              kRecMenuDown },
        { U'k',              kRecMenuUp },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'j' | KeyModCtrl, kRecMenuDown },
        { KeyLineFeed,       kRecMenuDown },
        { U'k' | KeyModCtrl, kRecMenuUp },
        { U'g',              kRecMenuTop },
        { U'G',              kRecMenuBottom },
        { U'i',              kRecMenuToInput },
        { U'a',              kRecMenuToInput },
        { U'/',              kRecMenuToInput },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
    }};

    const Mode kMenuListMode{
        .m_name = "MENU-NORMAL",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kMenuListDirect,
            .m_prefixes = kMenuModalPrefixes,
            .m_subPrefixes = kMenuSpaceSub
        }
    };

    // 4. Find-Buffer List Mode (adds 'x' to close buffer)
    static constexpr std::array<KeyEntry, 16> kFindBufferListDirect{{
        { KeyEscape,         kRecMenuClose },
        { KeyEnter,          kRecMenuAccept },
        { U'x',              kRecCloseSelectedBuf },
        { U'j',              kRecMenuDown },
        { U'k',              kRecMenuUp },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'j' | KeyModCtrl, kRecMenuDown },
        { KeyLineFeed,       kRecMenuDown },
        { U'k' | KeyModCtrl, kRecMenuUp },
        { U'g',              kRecMenuTop },
        { U'G',              kRecMenuBottom },
        { U'i',              kRecMenuToInput },
        { U'a',              kRecMenuToInput },
        { U'/',              kRecMenuToInput },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
    }};

    const Mode kFindBufferListMode{
        .m_name = "BUFFER-MENU",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kFindBufferListDirect,
            .m_prefixes = kMenuModalPrefixes,
            .m_subPrefixes = kMenuSpaceSub
        }
    };

    // 5. Dual-Input Replace Input & List Modes
    static constexpr std::array<KeyEntry, 7> kReplaceInputDirect{{
        { KeyEscape,         kRecMenuToList },
        { KeyEnter,          kRecReplaceNextField },
        { KeyTab,            kRecReplaceNextField },
        { KeyBackspace,      kRecMenuBackspace },
        { KeyDown,           kRecReplaceNextField },
        { KeyUp,             kRecReplacePrevField },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
    }};

    const Mode kReplaceInputMode{
        .m_name = "REPLACE-INSERT",
        .m_cursorStyle = 1U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeDirectStream,
        .m_map = ChordMap{ .m_onUnmappedPrintable = kRecMenuTypeChar, .m_direct = kReplaceInputDirect }
    };

    static constexpr std::array<KeyEntry, 14> kReplaceListDirect{{
        { KeyEscape,         kRecReplacePrevField },
        { KeyTab,            kRecReplacePrevField },
        { KeyEnter,          kRecMenuAccept },
        { U'x',              kRecReplaceToggle },
        { U'j',              kRecMenuDown },
        { U'k',              kRecMenuUp },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'g',              kRecMenuTop },
        { U'G',              kRecMenuBottom },
        { U'i',              kRecReplacePrevField },
        { U'/',              kRecReplacePrevField },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
        { U'h' | KeyModCtrl, kRecMenuNoop },
    }};

    const Mode kReplaceListMode{
        .m_name = "REPLACE-LIST",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kReplaceListDirect,
            .m_prefixes = kMenuModalPrefixes,
            .m_subPrefixes = kMenuSpaceSub
        }
    };
    
    static constexpr std::array<StepFn, 3> kRecExtDepRemove{{
        &stepExternalDepRemoveSelected, &stepMenuTriggerRefresh, &stepMenuTriggerPreview
    }};
    static constexpr std::array<StepFn, 3> kRecExtDepRebuild{{
        &stepExternalDepRebuildAll, &stepMenuTriggerRefresh, &stepMenuTriggerPreview
    }};

    static constexpr std::array<KeyEntry, 17> kExternalDepsListDirect{{
        { KeyEscape,         kRecMenuClose },
        { KeyEnter,          kRecMenuAccept },
        { U'x',              kRecExtDepRemove },
        { U'r',              kRecExtDepRebuild },
        { U'j',              kRecMenuDown },
        { U'k',              kRecMenuUp },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'j' | KeyModCtrl, kRecMenuDown },
        { KeyLineFeed,       kRecMenuDown },
        { U'k' | KeyModCtrl, kRecMenuUp },
        { U'g',              kRecMenuTop },
        { U'G',              kRecMenuBottom },
        { U'i',              kRecMenuToInput },
        { U'a',              kRecMenuToInput },
        { U'/',              kRecMenuToInput },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
    }};

    const Mode kExternalDepsListMode{
        .m_name = "EXT-DEPS",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kExternalDepsListDirect,
            .m_prefixes = kMenuModalPrefixes,
            .m_subPrefixes = kMenuSpaceSub
        }
    };

    // 6. Agent Review List Mode (adds 'x' to terminate selected agent)
    static constexpr std::array<KeyEntry, 13> kAgentReviewListDirect{{
        { KeyEscape,         kRecMenuClose },
        { KeyEnter,          kRecMenuAccept },
        { U'x',              kRecAgentTerminate },
        { U'j',              kRecMenuDown },
        { U'k',              kRecMenuUp },
        { KeyDown,           kRecMenuDown },
        { KeyUp,             kRecMenuUp },
        { U'g',              kRecMenuTop },
        { U'G',              kRecMenuBottom },
        { U'i',              kRecMenuToInput },
        { U'/',              kRecMenuToInput },
        { U'l' | KeyModCtrl, kRecMenuToPreview },
        { U'h' | KeyModCtrl, kRecMenuNoop },
    }};

    const Mode kAgentReviewListMode{
        .m_name = "AGENT-REVIEW",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_YELLOW,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kAgentReviewListDirect,
            .m_prefixes = kMenuModalPrefixes,
            .m_subPrefixes = kMenuSpaceSub
        }
    };

    // 7. Universal Menu Preview Mode (Ctrl+l enters, Ctrl+h or Esc returns)
    static constexpr std::array<KeyEntry, 16> kMenuPreviewDirect{{
        { KeyEscape,         kRecMenuExitPreview },
        { U'h' | KeyModCtrl, kRecMenuExitPreview },
        { U'h' | KeyModAlt,  kRecMenuExitPreview },
        { U'j',              kRecPreviewDown },
        { U'k',              kRecPreviewUp },
        { U'l',              kRecPreviewRight },
        { U'h',              kRecPreviewLeft },
        { KeyDown,           kRecPreviewDown },
        { KeyUp,             kRecPreviewUp },
        { KeyRight,          kRecPreviewRight },
        { KeyLeft,           kRecPreviewLeft },
        { U'j' | KeyModCtrl, kRecPreviewDown },
        { KeyLineFeed,       kRecPreviewDown },
        { U'k' | KeyModCtrl, kRecPreviewUp },
        { U'g',              kRecPreviewTop },
        { U'G',              kRecPreviewBottom },
    }};

    const Mode kMenuPreviewMode{
        .m_name = "MENU-PREVIEW",
        .m_cursorStyle = 0U,
        .m_cursorColor = ACCENT_GREEN,
        .m_route = &routeModalChord,
        .m_map = ChordMap{
            .m_direct = kMenuPreviewDirect,
            .m_prefixes = kMenuModalPrefixes,
            .m_subPrefixes = kMenuSpaceSub
        }
    };
}