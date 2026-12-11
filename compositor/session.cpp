#include "compositor/session.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <optional>
#include <utility>

namespace rogue
{
    namespace
    {
        [[nodiscard]] std::filesystem::path resolveWorkspaceSessionPath(const Workspace& ws)
        {
            const std::filesystem::path root{ ws.activeDirectory().empty() ? "." : ws.activeDirectory() };
            return (root / Session::kDefaultFileName).lexically_normal();
        }

        [[nodiscard]] bool pathsPointToSameFile(
            const std::filesystem::path& a,
            const std::filesystem::path& b) noexcept
        {
            std::error_code ecA{};
            std::error_code ecB{};
            const std::filesystem::path canonA{ std::filesystem::weakly_canonical(a, ecA) };
            const std::filesystem::path canonB{ std::filesystem::weakly_canonical(b, ecB) };
            if (!ecA && !ecB && !canonA.empty() && !canonB.empty())
            {
                return canonA == canonB;
            }
            return a.lexically_normal() == b.lexically_normal();
        }

        [[nodiscard]] bool isRealTrackableBufferPath(const std::string_view path) noexcept
        {
            return !path.empty() &&
                   !isVirtualHelpPath(path) &&
                   path != "[No Name]" &&
                   !path.starts_with("[Buffer@");
        }

        [[nodiscard]] std::string toWorkspacePortablePath(
            const std::string_view filePath,
            const std::string_view rootDir)
        {
            if (isVirtualHelpPath(filePath)) return std::string{ kHelpBufferPath };
            const std::string rel{ normalizeRelativePath(filePath, rootDir) };
            return rel.empty() ? std::string{ filePath } : rel;
        }

        [[nodiscard]] std::string resolveWorkspaceDiskPath(
            const Workspace& ws,
            const std::string& rawPath)
        {
            std::filesystem::path p{ rawPath };
            if (p.is_relative() && !ws.activeDirectory().empty() && ws.activeDirectory() != ".")
            {
                const std::filesystem::path candidate{ (std::filesystem::path{ ws.activeDirectory() } / p).lexically_normal() };
                std::error_code ec{};
                if (std::filesystem::exists(candidate, ec) && !ec)
                {
                    return candidate.generic_string();
                }
            }

            std::string cleanPath{ p.lexically_normal().generic_string() };
            while (cleanPath.starts_with("./")) cleanPath.erase(0ULL, 2ULL);
            return cleanPath.empty() ? rawPath : cleanPath;
        }

        void snapshotLiveWindowViewports(const Workspace& ws) noexcept
        {
            for (const Window* win : ws)
            {
                if (!win || win->m_depth > 0U) continue;
                Buffer& doc{ const_cast<Buffer&>(win->getDocument()) };
                doc.m_savedCursorOffset = win->m_cursorIndex;
                doc.m_savedScrollOffset = win->m_scrollOffset;
                doc.m_savedPreferredColumn = win->m_preferredColumn;
            }
        }
    } // namespace

    bool isVirtualHelpPath(const std::string_view path) noexcept
    {
        return path == kHelpBufferPath;
    }

    bool parseSizeT(const std::string_view sv, size_t& out) noexcept
    {
        if (sv.empty()) return false;
        const auto res{ std::from_chars(sv.data(), sv.data() + sv.size(), out) };
        return res.ec == std::errc{} && res.ptr == (sv.data() + sv.size());
    }

    bool parseU32(const std::string_view sv, uint32_t& out) noexcept
    {
        if (sv.empty()) return false;
        const auto res{ std::from_chars(sv.data(), sv.data() + sv.size(), out) };
        return res.ec == std::errc{} && res.ptr == (sv.data() + sv.size());
    }

    std::vector<std::string_view> splitByTab(const std::string_view line)
    {
        std::vector<std::string_view> parts{};
        size_t start{ 0ULL };
        while (start <= line.size())
        {
            const size_t tab{ line.find('\t', start) };
            if (tab == std::string_view::npos)
            {
                parts.push_back(line.substr(start));
                break;
            }
            parts.push_back(line.substr(start, tab - start));
            start = tab + 1ULL;
        }
        return parts;
    }

    uint32_t countLinesInBuffer(const Buffer& buf) noexcept
    {
        const auto& data = buf.m_data;
        const size_t total{ data.logicalSize() };
        uint32_t lines{ 1U };
        for (size_t i{ 0ULL }; i < total; ++i)
        {
            if (data[i] == '\n') ++lines;
        }
        return lines;
    }

    void ensureHelpBufferPopulated(Workspace& ws)
    {
        Buffer& defBuf{ ws.getDefaultBuffer() };
        if (defBuf.m_filePath.empty())
        {
            defBuf.setFilePath(kHelpBufferPath);
        }
        if (defBuf.m_data.empty())
        {
            ws.populateDefaultHelpBuffer();
        }
    }

    bool loadDiskFileIntoBuffer(Buffer& buf, const std::string& path)
    {
        std::ifstream file{ path, std::ios::binary };
        if (!file.is_open()) return false;

        buf.clear();
        buf.setFilePath(path);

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
        return true;
    }

    void parseRootEntry(
        const std::string_view key,
        const std::string_view val,
        size_t& requestedActiveWorkspace,
        bool& swapCapsEsc,
        std::vector<std::string>& warnings)
    {
        if (key == "active_workspace")
        {
            if (!parseSizeT(val, requestedActiveWorkspace))
            {
                warnings.push_back("Invalid active_workspace value; defaulting to 0.");
                requestedActiveWorkspace = 0ULL;
            }
        }
        else if (key == "swap_caps_esc")
        {
            swapCapsEsc = (val == "1" || val == "true");
        }
    }

    void loadWorkspaceBufferEntry(
        Workspace& ws,
        const std::string_view val,
        std::vector<std::string>& warnings)
    {
        const auto parts{ splitByTab(val) };
        if (parts.empty() || parts[0].empty()) return;

        const std::string path{ parts[0] };
        Buffer* targetBuf{ nullptr };

        if (isVirtualHelpPath(path) || path == ws.getDefaultBuffer().m_filePath)
        {
            ensureHelpBufferPopulated(ws);
            targetBuf = &ws.getDefaultBuffer();
        }
        else
        {
            const std::string cleanPath{ resolveWorkspaceDiskPath(ws, path) };

            if (Buffer* existing{ ws.findBufferByPath(cleanPath) })
            {
                targetBuf = existing;
            }
            else
            {
                std::error_code fileEc{};
                if (!std::filesystem::exists(cleanPath, fileEc) || fileEc)
                {
                    warnings.push_back("Missing file skipped: " + cleanPath);
                    return;
                }

                Buffer& created{ ws.createBuffer(cleanPath) };
                if (!loadDiskFileIntoBuffer(created, created.m_filePath))
                {
                    warnings.push_back("Failed to read file: " + cleanPath);
                    ws.closeBuffer(&created);
                    return;
                }
                ws.anchorBufferHistory(created, true);
                targetBuf = &created;
            }
        }

        Buffer& buf{ *targetBuf };
        const size_t totalBytes{ buf.m_data.logicalSize() };
        size_t cursorOffset{ 0ULL };
        uint32_t scrollOffset{ 0U };
        uint32_t preferredCol{ 0U };

        if (parts.size() >= 2ULL)
        {
            if (!parseSizeT(parts[1], cursorOffset) || cursorOffset > totalBytes)
            {
                warnings.push_back("Invalid cursor offset in " + path + "; reset to 0.");
                cursorOffset = 0ULL;
            }
            else if (cursorOffset < totalBytes &&
                     (static_cast<uint8_t>(buf.m_data[cursorOffset]) & 0xC0U) == 0x80U)
            {
                cursorOffset = buf.m_data.prevCodepointOffset(cursorOffset);
            }
        }

        if (parts.size() >= 3ULL && !parseU32(parts[2], scrollOffset))
        {
            scrollOffset = 0U;
        }
        if (parts.size() >= 4ULL && !parseU32(parts[3], preferredCol))
        {
            preferredCol = 0U;
        }

        buf.m_savedCursorOffset = cursorOffset;
        buf.m_savedScrollOffset = scrollOffset;
        buf.m_savedPreferredColumn = preferredCol;
        buf.m_data.moveCursor(cursorOffset);

        if (!isVirtualHelpPath(path) &&
            &ws.getActiveWindow().getDocument() == &ws.getDefaultBuffer())
        {
            Window& win{ ws.getActiveWindow() };
            win.setDocument(buf);
            win.m_cursorIndex = cursorOffset;
            win.m_scrollOffset = scrollOffset;
            win.m_preferredColumn = preferredCol;
        }
    }

    void parseWorkspaceEntry(
        Workspace& ws,
        const std::string_view key,
        const std::string_view val,
        std::vector<LayoutToken>& outLayoutTokens,
        std::vector<std::string>& warnings)
    {
        if (key == "name")
        {
            ws.setName(val);
            return;
        }

        if (key == "dir")
        {
            std::error_code dirEc{};
            if (std::filesystem::exists(val, dirEc) && !dirEc)
            {
                ws.setActiveDirectory(val);
            }
            else
            {
                warnings.push_back("Missing workspace directory: " + std::string(val));
            }
        }
        else if (key == "buffer")
        {
            loadWorkspaceBufferEntry(ws, val, warnings);
        }
        else if (key == "layout_split" || key == "layout_leaf")
        {
            if (!parseLayoutEntry(key, val, outLayoutTokens))
            {
                warnings.push_back("Malformed layout entry ignored.");
            }
        }
    }

    void parseTagEntry(
        Compositor& compositor,
        const std::string_view key,
        const std::string_view val,
        std::vector<std::string>& warnings)
    {
        if (key != "tag") return;

        const auto parts{ splitByTab(val) };
        if (parts.size() < 2ULL || parts[0].empty())
        {
            warnings.push_back("Malformed tag entry discarded.");
            return;
        }

        const std::string path{ parts[0] };
        uint32_t tagLine{ 0U };
        size_t tagByteOffset{ 0ULL };
        if (!parseU32(parts[1], tagLine) || tagLine == 0U)
        {
            warnings.push_back("Invalid tag line in " + path + "; tag discarded.");
            return;
        }
        if (parts.size() >= 3ULL)
        {
            parseSizeT(parts[2], tagByteOffset);
        }

        Buffer* targetBuf{ nullptr };
        for (const auto& wsPtr : compositor.m_workspaces)
        {
            if (!wsPtr) continue;
            if (isVirtualHelpPath(path) || path == wsPtr->getDefaultBuffer().m_filePath)
            {
                ensureHelpBufferPopulated(*wsPtr);
                targetBuf = &wsPtr->getDefaultBuffer();
                break;
            }
            targetBuf = wsPtr->findBufferByPath(path);
            if (targetBuf) break;
        }

        if (!targetBuf)
        {
            std::error_code fileEc{};
            if (!std::filesystem::exists(path, fileEc) || fileEc)
            {
                warnings.push_back("Tag target file missing (" + path + ":" + std::to_string(tagLine) + "); tag discarded.");
                return;
            }
            compositor.m_user.m_tags.push_back(Tag{ nullptr, path, tagByteOffset, tagLine });
            return;
        }

        const uint32_t maxLines{ countLinesInBuffer(*targetBuf) };
        if (tagLine > maxLines)
        {
            warnings.push_back("Tag line " + std::to_string(tagLine) + " out of range in " + path + "; tag discarded.");
            return;
        }

        const size_t clampedOffset{ std::min(tagByteOffset, targetBuf->m_data.logicalSize()) };
        compositor.m_user.m_tags.push_back(Tag{ targetBuf, path, clampedOffset, tagLine });
        targetBuf->setLineTagged(tagLine, true);
    }

    void serializeLayoutTree(
        const Workspace& ws,
        const LayoutNode* node,
        std::ostream& out)
    {
        if (!node) return;
        if (node->isLeaf())
        {
            const Window* win{ node->m_window };
            if (!win) return;
            const bool isActive{ win == ws.m_activeWindow };
            out << "layout_leaf=" << (isActive ? "1" : "0")
                << '\t' << win->getDocument().m_filePath
                << '\t' << win->m_cursorIndex
                << '\t' << win->m_scrollOffset
                << '\t' << win->m_preferredColumn << "\n";
            return;
        }

        out << "layout_split=" << (node->m_split == SplitDirection::Vertical ? "V" : "H")
            << '\t' << node->m_ratio << "\n";
        serializeLayoutTree(ws, node->m_first.get(), out);
        serializeLayoutTree(ws, node->m_second.get(), out);
    }

    bool parseLayoutEntry(
        const std::string_view key,
        const std::string_view val,
        std::vector<LayoutToken>& outTokens)
    {
        if (key == "layout_split")
        {
            const auto parts{ splitByTab(val) };
            if (parts.size() != 2ULL || (parts[0] != "V" && parts[0] != "H")) return false;
            float ratio{ 0.5f };
            const auto res{ std::from_chars(parts[1].data(), parts[1].data() + parts[1].size(), ratio) };
            if (res.ec != std::errc{} || ratio <= 0.05f || ratio >= 0.95f) ratio = 0.5f;

            LayoutToken tok{};
            tok.m_isSplit = true;
            tok.m_split = (parts[0] == "V") ? SplitDirection::Vertical : SplitDirection::Horizontal;
            tok.m_ratio = ratio;
            outTokens.push_back(std::move(tok));
            return true;
        }

        if (key == "layout_leaf")
        {
            const auto parts{ splitByTab(val) };
            if (parts.size() < 2ULL || (parts[0] != "0" && parts[0] != "1")) return false;

            LayoutToken tok{};
            tok.m_isSplit = false;
            tok.m_isActive = (parts[0] == "1");
            tok.m_filePath = std::string{ parts[1] };
            if (parts.size() >= 3ULL) parseSizeT(parts[2], tok.m_cursorOffset);
            if (parts.size() >= 4ULL) parseU32(parts[3], tok.m_scrollOffset);
            if (parts.size() >= 5ULL) parseU32(parts[4], tok.m_preferredColumn);
            outTokens.push_back(std::move(tok));
            return true;
        }
        return false;
    }

    bool restoreWorkspaceLayout(
        Workspace& ws,
        const std::vector<LayoutToken>& tokens,
        std::vector<std::string>& warnings)
    {
        if (tokens.empty()) return false;

        size_t idx{ 0ULL };
        bool usedRootWindow{ false };
        Window* restoredActive{ nullptr };

        auto resolveLeafBuffer = [&](const std::string& path) -> Buffer&
        {
            if (isVirtualHelpPath(path) || path == ws.getDefaultBuffer().m_filePath)
            {
                ensureHelpBufferPopulated(ws);
                return ws.getDefaultBuffer();
            }
            if (Buffer* open{ ws.findBufferByPath(path) }) return *open;
            const std::string resolved{ resolveWorkspaceDiskPath(ws, path) };
            if (Buffer* openResolved{ ws.findBufferByPath(resolved) }) return *openResolved;
            if (!ws.m_openBuffers.empty() && ws.m_openBuffers.back()) return *ws.m_openBuffers.back();
            ensureHelpBufferPopulated(ws);
            return ws.getDefaultBuffer();
        };

        auto buildNode = [&](auto&& self, LayoutNode* target, LayoutNode* parent) -> bool
        {
            if (idx >= tokens.size()) return false;
            const LayoutToken& tok{ tokens[idx++] };
            target->m_parent = parent;

            if (!tok.m_isSplit)
            {
                Buffer& buf{ resolveLeafBuffer(tok.m_filePath) };
                Window* win{ nullptr };
                if (!usedRootWindow)
                {
                    usedRootWindow = true;
                    win = &ws.getActiveWindow();
                    win->setDocument(buf);
                }
                else
                {
                    win = &ws.emplaceLayoutWindow(buf);
                }

                const size_t total{ buf.m_data.logicalSize() };
                size_t clamped{ std::min(tok.m_cursorOffset, total) };
                if (clamped < total && (static_cast<uint8_t>(buf.m_data[clamped]) & 0xC0U) == 0x80U)
                {
                    clamped = buf.m_data.prevCodepointOffset(clamped);
                }
                win->m_cursorIndex = clamped;
                win->m_scrollOffset = tok.m_scrollOffset;
                win->m_preferredColumn = tok.m_preferredColumn;
                target->m_window = win;
                target->m_first.reset();
                target->m_second.reset();
                if (tok.m_isActive) restoredActive = win;
                return true;
            }

            target->m_window = nullptr;
            target->m_split = tok.m_split;
            target->m_ratio = tok.m_ratio;
            target->m_first = std::make_unique<LayoutNode>();
            target->m_second = std::make_unique<LayoutNode>();
            return self(self, target->m_first.get(), target) &&
                   self(self, target->m_second.get(), target);
        };

        ws.resetLayoutToSingleWindow(ws.getDefaultBuffer());
        if (!buildNode(buildNode, ws.m_root, nullptr) || idx != tokens.size())
        {
            warnings.push_back("Malformed window layout in session config; reverted to single window.");
            ws.resetLayoutToSingleWindow(ws.m_openBuffers.empty() ? ws.getDefaultBuffer() : *ws.m_openBuffers.back());
            return false;
        }

        if (restoredActive) ws.setActiveWindow(*restoredActive);
        return true;
    }

    Session::Session(std::filesystem::path configPath, std::filesystem::path historyPath)
        : m_configPath(std::move(configPath))
        , m_historyPath(historyPath.empty() ? (m_configPath.parent_path() / "history") : std::move(historyPath))
        , m_lastSaveTime(std::chrono::steady_clock::now())
    {
    }

    bool Session::save(const Compositor& compositor)
    {
        std::error_code dirEc{};
        if (m_configPath.has_parent_path())
        {
            std::filesystem::create_directories(m_configPath.parent_path(), dirEc);
        }

        // Persist per-directory session files first for any workspace living outside m_configPath
        for (const auto& wsPtr : compositor.m_workspaces)
        {
            if (!wsPtr) continue;
            snapshotLiveWindowViewports(*wsPtr);
            const std::filesystem::path wsConf{ resolveWorkspaceSessionPath(*wsPtr) };
            if (!pathsPointToSameFile(wsConf, m_configPath))
            {
                (void)Session::saveWorkspace(*wsPtr);
            }
        }

        std::ofstream out{ m_configPath, std::ios::binary | std::ios::trunc };
        if (!out.is_open()) return false;

        out << "# Spectre Session Configuration\n";
        out << "version=1\n";
        out << "active_workspace=" << compositor.m_activeWorkspaceIndex << "\n";
        out << "swap_caps_esc=" << (m_swapCapsEsc ? "1" : "0") << "\n";

        for (size_t wsIdx{ 0ULL }; wsIdx < compositor.m_workspaces.size(); ++wsIdx)
        {
            const Workspace& ws{ *compositor.m_workspaces[wsIdx] };
            const std::filesystem::path wsConf{ resolveWorkspaceSessionPath(ws) };
            const bool isLocalConfig{ pathsPointToSameFile(wsConf, m_configPath) };

            out << "\n[workspace]\n";
            out << "dir=" << ws.activeDirectory() << "\n";
            if (!ws.name().empty())
            {
                out << "name=" << ws.name() << "\n";
            }

            // External workspaces store their own buffers & layout inside <dir>/.spectre/spectre.conf;
            // only inline buffer/layout state for the workspace sharing m_configPath.
            if (isLocalConfig)
            {
                for (const Buffer* buf : ws.m_openBuffers)
                {
                    if (!buf || buf->m_filePath.empty()) continue;
                    out << "buffer=" << buf->m_filePath
                        << '\t' << buf->m_savedCursorOffset
                        << '\t' << buf->m_savedScrollOffset
                        << '\t' << buf->m_savedPreferredColumn << "\n";
                }

                serializeLayoutTree(ws, ws.m_root, out);
            }
        }

        if (!compositor.m_user.m_tags.empty())
        {
            out << "\n[tags]\n";
            for (const Tag& tag : compositor.m_user.m_tags)
            {
                const std::string path{
                    !tag.m_filePath.empty() ? tag.m_filePath
                    : (tag.m_buffer ? tag.m_buffer->m_filePath : "")
                };
                if (path.empty() || path == "[No Name]") continue;
                out << "tag=" << path << '\t' << tag.m_line << '\t' << tag.m_byteOffset << "\n";
            }
        }

        out.flush();
        const bool historyOk{ saveHistory(compositor) };
        m_lastSaveTime = std::chrono::steady_clock::now();
        return out.good() && historyOk;
    }

    SessionLoadResult Session::load(Compositor& compositor)
    {
        SessionLoadResult result{};

        std::error_code ec{};
        if (!std::filesystem::exists(m_configPath, ec) || ec)
        {
            return result;
        }

        std::ifstream in{ m_configPath, std::ios::binary };
        if (!in.is_open())
        {
            result.m_warnings.push_back("Could not open " + m_configPath.string() + " for reading.");
            return result;
        }

        result.m_loaded = true;

        SessionSection section{ SessionSection::Root };
        size_t requestedActiveWorkspace{ 0ULL };
        bool firstWorkspaceSeen{ false };
        size_t currentWsIdx{ 0ULL };
        Workspace* currentWs{ &compositor.getActiveWorkspace() };

        std::vector<std::vector<LayoutToken>> layoutTokensPerWs(1ULL);
        std::vector<std::pair<std::string, std::string>> pendingTags{};

        std::string line{};
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;

            if (line == "[workspace]")
            {
                section = SessionSection::Workspace;
                if (!firstWorkspaceSeen)
                {
                    firstWorkspaceSeen = true;
                    currentWsIdx = 0ULL;
                    currentWs = compositor.m_workspaces[0].get();
                }
                else
                {
                    currentWs = &compositor.addWorkspace(".");
                    currentWsIdx = compositor.m_workspaces.size() - 1ULL;
                }
                if (layoutTokensPerWs.size() <= currentWsIdx)
                {
                    layoutTokensPerWs.resize(currentWsIdx + 1ULL);
                }
                continue;
            }
            if (line == "[tags]")
            {
                section = SessionSection::Tags;
                continue;
            }

            const size_t eq{ line.find('=') };
            if (eq == std::string::npos) continue;

            const std::string_view key{ std::string_view(line).substr(0ULL, eq) };
            const std::string_view val{ std::string_view(line).substr(eq + 1ULL) };

            switch (section)
            {
                case SessionSection::Root:
                    parseRootEntry(key, val, requestedActiveWorkspace, m_swapCapsEsc, result.m_warnings);
                    break;
                case SessionSection::Workspace:
                    if (currentWs)
                    {
                        parseWorkspaceEntry(*currentWs, key, val, layoutTokensPerWs[currentWsIdx], result.m_warnings);
                    }
                    break;
                case SessionSection::Tags:
                    pendingTags.emplace_back(std::string{ key }, std::string{ val });
                    break;
            }
        }

        // Restore inline layouts for local workspace(s), and load per-directory sessions for external workspaces
        for (size_t wsIdx{ 0ULL }; wsIdx < compositor.m_workspaces.size(); ++wsIdx)
        {
            Workspace* wsPtr{ compositor.m_workspaces[wsIdx].get() };
            if (!wsPtr) continue;

            const std::filesystem::path wsConf{ resolveWorkspaceSessionPath(*wsPtr) };
            if (!pathsPointToSameFile(wsConf, m_configPath) && std::filesystem::exists(wsConf, ec) && !ec)
            {
                const std::string fallbackName{ wsPtr->name() };
                const SessionLoadResult subRes{ Session::loadWorkspace(*wsPtr) };
                if (wsPtr->name().empty() && !fallbackName.empty())
                {
                    wsPtr->setName(fallbackName);
                }
                result.m_warnings.insert(
                    result.m_warnings.end(),
                    subRes.m_warnings.begin(),
                    subRes.m_warnings.end());
            }
            else if (wsIdx < layoutTokensPerWs.size() && !layoutTokensPerWs[wsIdx].empty())
            {
                restoreWorkspaceLayout(*wsPtr, layoutTokensPerWs[wsIdx], result.m_warnings);
            }
        }

        // Resolve tags after all external workspace buffers have been loaded
        for (const auto& [tagKey, tagVal] : pendingTags)
        {
            parseTagEntry(compositor, tagKey, tagVal, result.m_warnings);
        }

        loadHistory(compositor, result.m_warnings);

        if (!compositor.setActiveWorkspace(requestedActiveWorkspace))
        {
            result.m_warnings.push_back("Invalid active workspace index; defaulted to 0.");
            compositor.setActiveWorkspace(0ULL);
        }

        m_lastSaveTime = std::chrono::steady_clock::now();
        return result;
    }

    bool Session::saveWorkspace(const Workspace& ws)
    {
        const std::filesystem::path confPath{ resolveWorkspaceSessionPath(ws) };
        std::error_code ec{};
        if (confPath.has_parent_path())
        {
            std::filesystem::create_directories(confPath.parent_path(), ec);
            if (ec) return false;
        }

        const std::filesystem::path tmpPath{ confPath.string() + ".tmp" };
        {
            std::ofstream out{ tmpPath, std::ios::binary | std::ios::trunc };
            if (!out.is_open()) return false;

            out << "[workspace]\n";
            out << "dir=" << ws.activeDirectory() << "\n";
            if (!ws.name().empty())
            {
                out << "name=" << ws.name() << "\n";
            }

            snapshotLiveWindowViewports(ws);

            for (const Buffer* buf : ws.m_openBuffers)
            {
                if (!buf || !isRealTrackableBufferPath(buf->m_filePath)) continue;

                const std::string portablePath{ toWorkspacePortablePath(buf->m_filePath, ws.activeDirectory()) };
                out << "buffer=" << portablePath
                    << '\t' << buf->m_savedCursorOffset
                    << '\t' << buf->m_savedScrollOffset
                    << '\t' << buf->m_savedPreferredColumn
                    << '\n';
            }

            if (ws.m_root)
            {
                serializeLayoutTree(ws, ws.m_root, out);
            }

            out.flush();
            if (!out.good()) return false;
        }

        // Atomic replace (Windows rename fails if destination already exists unless removed)
        std::filesystem::rename(tmpPath, confPath, ec);
        if (ec)
        {
            ec.clear();
            std::filesystem::remove(confPath, ec);
            ec.clear();
            std::filesystem::rename(tmpPath, confPath, ec);
            if (ec)
            {
                std::error_code rmEc{};
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }
        }

        // Persist per-file undo/redo history into <workspaceDir>/.spectre/...
        for (const Buffer* buf : ws.m_openBuffers)
        {
            if (!buf || !isRealTrackableBufferPath(buf->m_filePath)) continue;
            ws.m_history.saveFileHistory(ws.activeDirectory(), ws.historyKeyFor(*buf));
        }

        return true;
    }

    SessionLoadResult Session::loadWorkspace(Workspace& ws)
    {
        SessionLoadResult res{};
        ensureHelpBufferPopulated(ws);

        const std::filesystem::path confPath{ resolveWorkspaceSessionPath(ws) };
        std::error_code ec{};
        if (!std::filesystem::exists(confPath, ec) || ec)
        {
            return res;
        }

        std::ifstream in{ confPath, std::ios::binary };
        if (!in.is_open())
        {
            res.m_warnings.push_back("Failed to open workspace session: " + confPath.generic_string());
            return res;
        }

        SessionSection section{ SessionSection::Workspace };
        std::vector<LayoutToken> layoutTokens{};
        std::string line{};

        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();

            // Skip blank lines & '#' / ';' comments
            size_t firstNonSpace{ 0ULL };
            while (firstNonSpace < line.size() && (line[firstNonSpace] == ' ' || line[firstNonSpace] == '\t'))
            {
                ++firstNonSpace;
            }
            if (firstNonSpace >= line.size() || line[firstNonSpace] == '#' || line[firstNonSpace] == ';')
            {
                continue;
            }

            const std::string_view trimmed{ std::string_view{ line }.substr(firstNonSpace) };
            if (trimmed.front() == '[' && trimmed.back() == ']')
            {
                if (trimmed == "[workspace]") section = SessionSection::Workspace;
                else if (trimmed == "[tags]") section = SessionSection::Tags;
                else section = SessionSection::Root;
                continue;
            }

            if (section != SessionSection::Workspace) continue;

            const size_t eq{ trimmed.find('=') };
            if (eq == std::string_view::npos) continue;

            const std::string_view key{ trimmed.substr(0ULL, eq) };
            const std::string_view val{ trimmed.substr(eq + 1ULL) };

            // Keep the directory chosen by the workspace creator rather than overwriting with stale "dir="
            if (key == "dir") continue;

            parseWorkspaceEntry(ws, key, val, layoutTokens, res.m_warnings);
        }

        if (!layoutTokens.empty())
        {
            restoreWorkspaceLayout(ws, layoutTokens, res.m_warnings);
        }

        // Load per-file undo/redo history & highlight restored buffers
        for (Buffer* buf : ws.m_openBuffers)
        {
            if (!buf) continue;
            if (isRealTrackableBufferPath(buf->m_filePath))
            {
                ws.anchorBufferHistory(*buf, true);
                ws.highlightBuffer(*buf);
            }
        }

        if (ws.m_layoutWidth > 0U && ws.m_layoutHeight > 0U)
        {
            ws.calculateLayout(ws.m_layoutX, ws.m_layoutY, ws.m_layoutWidth, ws.m_layoutHeight);
        }

        res.m_loaded = true;
        return res;
    }

    bool Session::saveHistory(const Compositor& compositor) const
    {
        bool allOk{ true };
        for (const auto& wsPtr : compositor.m_workspaces)
        {
            if (!wsPtr) continue;
            const Workspace& ws{ *wsPtr };
            const std::filesystem::path rootDir{ ws.activeDirectory() };
            if (rootDir.empty()) continue;

            for (const Buffer* buf : ws.m_openBuffers)
            {
                if (!buf || buf->m_filePath.empty() || isVirtualHelpPath(buf->m_filePath)) continue;
                const std::string fileKey{ ws.historyKeyFor(*buf) };
                const FileSubtreeState* sub{ ws.m_history.subtreeFor(fileKey) };
                if (!sub || sub->m_changeCount == 0ULL) continue;

                if (!ws.m_history.saveFileHistory(rootDir, fileKey))
                {
                    allOk = false;
                }
            }
        }
        return allOk;
    }

    void Session::loadHistory(Compositor& compositor, std::vector<std::string>& warnings) const
    {
        (void)warnings;
        for (const auto& wsPtr : compositor.m_workspaces)
        {
            if (!wsPtr) continue;
            Workspace& ws{ *wsPtr };
            const std::filesystem::path rootDir{ ws.activeDirectory() };
            if (rootDir.empty()) continue;

            for (const Buffer* buf : ws.m_openBuffers)
            {
                if (!buf || buf->m_filePath.empty() || isVirtualHelpPath(buf->m_filePath)) continue;
                const std::string fileKey{ ws.historyKeyFor(*buf) };
                if (!ws.m_history.subtreeFor(fileKey))
                {
                    ws.m_history.loadFileHistory(rootDir, fileKey, buf->m_data.toString());
                }
            }
        }
    }

    bool Session::tickAutosave(const Compositor& compositor)
    {
        const auto now{ std::chrono::steady_clock::now() };
        if ((now - m_lastSaveTime) >= kAutosaveInterval)
        {
            return save(compositor);
        }
        return false;
    }

    void Session::presentWarningsPopup(Compositor& compositor, const std::vector<std::string>& warnings)
    {
        if (warnings.empty()) return;

        MenuSession& menu{ compositor.getActiveMenu() };
        menu.close();
        menu.m_model.m_title = "Session Recovery Warnings (Esc/Enter to close)";
        menu.m_model.m_mode = InputMode::Normal;
        menu.m_model.m_showPreview = false;
        menu.m_model.m_options.reserve(warnings.size());

        for (const std::string& w : warnings)
        {
            menu.m_model.m_options.push_back(MenuOption{ w, {}, {}, 0ULL, 0ULL });
        }
        menu.m_model.m_selectedIndex = 0ULL;
        compositor.getUser().m_mode = Mode::Menu;
    }
}
