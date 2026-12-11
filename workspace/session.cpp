#include "workspace/session.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

namespace rogue
{
    bool parseDecimalSizeT(const std::string_view sv, size_t& out) noexcept
    {
        if(sv.empty()) return false;

        const auto res{ std::from_chars(sv.data(), sv.data() + sv.size(), out) };
        return res.ec == std::errc{} && res.ptr == (sv.data() + sv.size());
    }

    bool parseDecimalU32(const std::string_view sv, uint32_t& out) noexcept
    {
        if(sv.empty()) return false;

        const auto res{ std::from_chars(sv.data(), sv.data() + sv.size(), out) };
        return res.ec == std::errc{} && res.ptr == (sv.data() + sv.size());
    }

    std::vector<std::string_view> splitTabFields(const std::string_view line)
    {
        std::vector<std::string_view> parts{};
        size_t start{ 0ULL };
        while(start <= line.size())
        {
            const size_t tab{ line.find('\t', start) };
            if(tab == std::string_view::npos)
            {
                parts.push_back(line.substr(start));
                break;
            }

            parts.push_back(line.substr(start, tab - start));
            start = tab + 1ULL;
        }
        return parts;
    }

    bool sessionPathsEquivalent(const std::filesystem::path& a, const std::filesystem::path& b) noexcept
    {
        std::error_code ecA{};
        std::error_code ecB{};
        const std::filesystem::path canonA{ std::filesystem::weakly_canonical(a, ecA) };
        const std::filesystem::path canonB{ std::filesystem::weakly_canonical(b, ecB) };

        if(!ecA && !ecB && !canonA.empty() && !canonB.empty())
        {
            return canonA == canonB;
        }

        return a.lexically_normal() == b.lexically_normal();
    }

    std::string makePortableWorkspacePath(const std::string_view filePath, const std::string_view rootDir)
    {
        if(filePath == kHelpBufferPath) return std::string{ kHelpBufferPath };

        std::error_code ec{};
        const std::filesystem::path base{ rootDir.empty() ? "." : rootDir };
        const std::filesystem::path target{ filePath };
        if(!target.is_relative())
        {
            const std::filesystem::path rel{ std::filesystem::relative(target, base, ec) };
            if(!ec && !rel.empty() && !rel.generic_string().starts_with(".."))
            {
                return rel.generic_string();
            }
        }

        std::string clean{ target.lexically_normal().generic_string() };
        while(clean.starts_with("./")) clean.erase(0ULL, 2ULL);
        return clean.empty() ? std::string{ filePath } : clean;
    }

    bool readConfigLines(const std::filesystem::path& path, std::vector<std::string>& outLines)
    {
        outLines.clear();
        std::error_code ec{};
        if(!std::filesystem::exists(path, ec) || ec) return false;

        std::ifstream in{ path, std::ios::binary };
        if(!in.is_open()) return false;

        std::string line{};
        while(std::getline(in, line))
        {
            if(!line.empty() && line.back() == '\r') line.pop_back();

            outLines.push_back(std::move(line));
        }
        return true;
    }

    WorkspaceSnapshot captureWorkspaceSnapshot(const Workspace& ws)
    {
        WorkspaceSnapshot snap{};
        snap.m_activeDirectory = ws.m_activeDirectory;
        snap.m_name = ws.m_name;
        const std::filesystem::path root{ ws.m_activeDirectory.empty() ? "." : ws.m_activeDirectory };

        snap.m_configPath = (root / kDefaultSessionRelativePath).lexically_normal();

        // Capture open trackable buffers (overlaying live window cursor/scroll when currently displayed)
        for (const Buffer& buf : ws.m_buffers)
        {
            if(buf.m_filePath.empty() || buf.m_filePath == "[No Name]" || buf.m_filePath.starts_with("[Term:"))
            {
                continue;
            }

            if(buf.m_filePath == kHelpBufferPath) continue;

            size_t curOff{ buf.m_savedCursorOffset };
            uint32_t scrOff{ buf.m_savedScrollOffset };
            uint32_t prefCol{ buf.m_savedPreferredColumn };

            for (const Window& win : ws.m_windows)
            {
                if(win.m_depth == 0U && win.m_bufferId == buf.m_id)
                {
                    curOff = win.m_cursorIndex;
                    scrOff = win.m_scrollOffset;
                    prefCol = win.m_preferredColumn;
                    if(win.m_id == ws.m_activeWindowId) break;
                }
            }

            snap.m_buffers.push_back(SavedBufferEntry{ makePortableWorkspacePath(buf.m_filePath, ws.m_activeDirectory), curOff, scrOff, prefCol });
        }

        // Iterative preorder serialization of flat BSP layout nodes
        if(ws.m_rootNodeIdx >= 0 && static_cast<size_t>(ws.m_rootNodeIdx) < ws.m_layoutNodes.size())
        {
            std::vector<int32_t> stack{};
            stack.push_back(ws.m_rootNodeIdx);

            while(!stack.empty())
            {
                const int32_t idx{ stack.back() };
                stack.pop_back();
                if(idx < 0 || static_cast<size_t>(idx) >= ws.m_layoutNodes.size()) continue;

                const LayoutNode& node{ ws.m_layoutNodes[static_cast<size_t>(idx)] };
                if(!node.m_alive) continue;

                if(node.isLeaf())
                {
                    for (const Window& win : ws.m_windows)
                    {
                        if(win.m_id != node.m_windowId) continue;

                        std::string leafPath{ kHelpBufferPath };
                        for (const Buffer& b : ws.m_buffers)
                        {
                            if(b.m_id == win.m_bufferId && !b.m_filePath.empty())
                            {
                                leafPath = makePortableWorkspacePath(b.m_filePath, ws.m_activeDirectory);
                                break;
                            }
                        }

                        LayoutToken tok{};
                        tok.m_isSplit = false;
                        tok.m_isActive = (win.m_id == ws.m_activeWindowId);
                        tok.m_filePath = std::move(leafPath);

                        tok.m_cursorOffset = win.m_cursorIndex;
                        tok.m_scrollOffset = win.m_scrollOffset;
                        tok.m_preferredColumn = win.m_preferredColumn;
                        snap.m_layoutTokens.push_back(std::move(tok));

                        break;
                    }
                }
                else
                {
                    LayoutToken tok{};
                    tok.m_isSplit = true;
                    tok.m_split = node.m_split;
                    tok.m_ratio = node.m_ratio;

                    snap.m_layoutTokens.push_back(std::move(tok));

                    if(node.m_second >= 0) stack.push_back(node.m_second);

                    if(node.m_first >= 0) stack.push_back(node.m_first);
                }
            }
        }

        return snap;
    }

    SessionSnapshot captureSessionSnapshot(
        const WorkspaceSet& set,
        const std::filesystem::path& rootConfigPath,
        const bool swapCapsEsc)
    {
        SessionSnapshot snap{};
        snap.m_rootConfigPath = rootConfigPath.empty() ? std::filesystem::path{ kDefaultSessionRelativePath } : rootConfigPath;
        snap.m_activeWorkspaceIndex = set.m_activeIndex;
        snap.m_swapCapsEsc = swapCapsEsc;

        snap.m_tags = set.m_tags;

        snap.m_workspaces.reserve(set.m_workspaces.size());
        for (const Workspace& ws : set.m_workspaces)
        {
            snap.m_workspaces.push_back(captureWorkspaceSnapshot(ws));
        }

        return snap;
    }

    std::string formatExternalWorkspaceConfig(const WorkspaceSnapshot& snap)
    {
        std::ostringstream out{};
        out << "[workspace]\n";
        out << "dir=" << snap.m_activeDirectory << "\n";
        if(!snap.m_name.empty())
        {
            out << "name=" << snap.m_name << "\n";
        }

        for (const SavedBufferEntry& b : snap.m_buffers)
        {
            out << "buffer=" << b.m_portablePath
                << '\t' << b.m_cursorOffset
                << '\t' << b.m_scrollOffset
                << '\t' << b.m_preferredColumn << "\n";
        }
        for (const LayoutToken& tok : snap.m_layoutTokens)
        {
            if(tok.m_isSplit)
            {
                out << "layout_split=" << (tok.m_split == SplitDirection::Vertical ? "V" : "H")
                    << '\t' << tok.m_ratio << "\n";
            }
            else
            {
                out << "layout_leaf=" << (tok.m_isActive ? "1" : "0")
                    << '\t' << tok.m_filePath
                    << '\t' << tok.m_cursorOffset
                    << '\t' << tok.m_scrollOffset
                    << '\t' << tok.m_preferredColumn << "\n";
            }
        }
        return out.str();
    }

    std::string formatRootSessionConfig(const SessionSnapshot& snap)
    {
        std::ostringstream out{};
        out << "# Spectre Session Configuration\n";
        out << "version=2\n";
        out << "active_workspace=" << snap.m_activeWorkspaceIndex << "\n";

        out << "swap_caps_esc=" << (snap.m_swapCapsEsc ? "1" : "0") << "\n";

        for (const WorkspaceSnapshot& wsSnap : snap.m_workspaces)
        {
            const bool isLocal{ sessionPathsEquivalent(wsSnap.m_configPath, snap.m_rootConfigPath) };
            out << "\n[workspace]\n";
            out << "dir=" << wsSnap.m_activeDirectory << "\n";
            if(!wsSnap.m_name.empty())
            {
                out << "name=" << wsSnap.m_name << "\n";
            }

            if(isLocal)
            {
                for (const SavedBufferEntry& b : wsSnap.m_buffers)
                {
                    out << "buffer=" << b.m_portablePath
                        << '\t' << b.m_cursorOffset
                        << '\t' << b.m_scrollOffset
                        << '\t' << b.m_preferredColumn << "\n";
                }
                for (const LayoutToken& tok : wsSnap.m_layoutTokens)
                {
                    if(tok.m_isSplit)
                    {
                        out << "layout_split=" << (tok.m_split == SplitDirection::Vertical ? "V" : "H")
                            << '\t' << tok.m_ratio << "\n";
                    }
                    else
                    {
                        out << "layout_leaf=" << (tok.m_isActive ? "1" : "0")
                            << '\t' << tok.m_filePath
                            << '\t' << tok.m_cursorOffset
                            << '\t' << tok.m_scrollOffset
                            << '\t' << tok.m_preferredColumn << "\n";
                    }
                }
            }
        }

        if(!snap.m_tags.empty())
        {
            out << "\n[tags]\n";
            for (const BookmarkTag& tag : snap.m_tags)
            {
                if(tag.m_filePath.empty() || tag.m_filePath == "[No Name]") continue;

                out << "tag=" << tag.m_filePath << '\t' << tag.m_line << '\t' << tag.m_byteOffset << "\n";
            }
        }

        return out.str();
    }

    bool writeFileAtomically(const std::filesystem::path& targetPath, const std::string_view content)
    {
        if(targetPath.empty()) return false;

        std::error_code ec{};
        if(targetPath.has_parent_path())
        {
            std::filesystem::create_directories(targetPath.parent_path(), ec);
            if(ec) return false;
        }

        const std::filesystem::path tmpPath{ targetPath.string() + ".tmp" };
        {
            std::ofstream out{ tmpPath, std::ios::binary | std::ios::trunc };
            if(!out.is_open()) return false;

            if(!content.empty())
            {
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
            }

            out.flush();
            if(!out.good())
            {
                out.close();
                std::error_code rmEc{};
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }
        }

        std::filesystem::rename(tmpPath, targetPath, ec);
        if(ec)
        {
            ec.clear();
            std::filesystem::remove(targetPath, ec);
            ec.clear();
            std::filesystem::rename(tmpPath, targetPath, ec);

            if(ec)
            {
                std::error_code rmEc{};
                std::filesystem::remove(tmpPath, rmEc);
                return false;
            }
        }

        return true;
    }

    bool writeSessionSnapshotToDisk(const SessionSnapshot& snap)
    {
        bool ok{ true };
        for (const WorkspaceSnapshot& wsSnap : snap.m_workspaces)
        {
            if(!sessionPathsEquivalent(wsSnap.m_configPath, snap.m_rootConfigPath))
            {
                const std::string wsText{ formatExternalWorkspaceConfig(wsSnap) };
                if(!writeFileAtomically(wsSnap.m_configPath, wsText))
                {
                    ok = false;
                }
            }
        }

        const std::string rootText{ formatRootSessionConfig(snap) };
        if(!writeFileAtomically(snap.m_rootConfigPath, rootText))
        {
            ok = false;
        }

        return ok;
    }

    void parseWorkspaceConfigEntry(
        Workspace& ws,
        const std::string_view key,
        const std::string_view val,
        const bool ignoreDirEntry,
        std::vector<LayoutToken>& outTokens,
        std::vector<std::string>& warnings)
    {
        if(key == "name")
        {
            setWorkspaceName(ws, val);
            return;
        }

        if(key == "dir")
        {
            if(ignoreDirEntry) return;

            std::error_code ec{};
            if(std::filesystem::exists(val, ec) && !ec)
            {
                setWorkspaceDirectory(ws, val);
            }
            else
            {
                warnings.push_back("Missing workspace directory: " + std::string{ val });
            }

            return;
        }

        if(key == "buffer")
        {
            const std::vector<std::string_view> parts{ splitTabFields(val) };
            if(parts.empty() || parts[0].empty()) return;

            const std::string_view rawPath{ parts[0] };
            if(rawPath != kHelpBufferPath)
            {
                const std::string resolved{ normalizeWorkspaceFilePath(rawPath, ws.m_activeDirectory) };
                std::error_code fileEc{};
                if(!std::filesystem::exists(resolved, fileEc) || fileEc)
                {
                    warnings.push_back("Missing file skipped: " + resolved);
                    return;
                }
            }

            // Register buffer COLD (0 bytes in GapBuffer RAM until visible in a layout leaf)
            Buffer& buf{ createOrReuseBuffer(ws, rawPath, false) };
            if(parts.size() >= 2ULL) (void)parseDecimalSizeT(parts[1], buf.m_savedCursorOffset);

            if(parts.size() >= 3ULL) (void)parseDecimalU32(parts[2], buf.m_savedScrollOffset);

            if(parts.size() >= 4ULL) (void)parseDecimalU32(parts[3], buf.m_savedPreferredColumn);

            return;
        }

        if(key == "layout_split")
        {
            const std::vector<std::string_view> parts{ splitTabFields(val) };
            if(parts.size() != 2ULL || (parts[0] != "V" && parts[0] != "H"))
            {
                warnings.push_back("Malformed layout_split entry ignored.");
                return;
            }

            char ratioBuf[32]{};
            const size_t copyLen{ std::min(parts[1].size(), sizeof(ratioBuf) - 1UL) };
            for(size_t i{ 0ULL }; i < copyLen; ++i) ratioBuf[i] = parts[1][i];
            char* endPtr{ nullptr };

            float ratio{ std::strtof(ratioBuf, &endPtr) };
            if(endPtr == ratioBuf || ratio <= 0.05f || ratio >= 0.95f) ratio = 0.5f;

            LayoutToken tok{};
            tok.m_isSplit = true;
            tok.m_split = (parts[0] == "V") ? SplitDirection::Vertical : SplitDirection::Horizontal;
            tok.m_ratio = ratio;

            outTokens.push_back(std::move(tok));
            return;
        }

        if(key == "layout_leaf")
        {
            const std::vector<std::string_view> parts{ splitTabFields(val) };
            if(parts.size() < 2ULL || (parts[0] != "0" && parts[0] != "1"))
            {
                warnings.push_back("Malformed layout_leaf entry ignored.");
                return;
            }

            LayoutToken tok{};
            tok.m_isSplit = false;
            tok.m_isActive = (parts[0] == "1");
            tok.m_filePath = std::string{ parts[1] };

            if(parts.size() >= 3ULL) (void)parseDecimalSizeT(parts[2], tok.m_cursorOffset);

            if(parts.size() >= 4ULL) (void)parseDecimalU32(parts[3], tok.m_scrollOffset);

            if(parts.size() >= 5ULL) (void)parseDecimalU32(parts[4], tok.m_preferredColumn);

            outTokens.push_back(std::move(tok));
        }
    }

    bool applyLayoutTokensToWorkspace(
        Workspace& ws,
        const std::span<const LayoutToken> tokens,
        std::vector<std::string>& warnings)
    {
        if(tokens.empty()) return false;

        std::vector<Window> nextWindows{};
        std::vector<LayoutNode> nextNodes{};
        nextNodes.reserve(tokens.size());
        WindowId nextWinId{ 1U };

        WindowId activeWinId{ kInvalidId };

        struct PendingAttach
        {
            int32_t m_parentIdx;
            bool m_isSecondChild;
        };

        std::vector<PendingAttach> stack{};
        stack.push_back(PendingAttach{ -1, false });

        size_t tokIdx{ 0ULL };
        bool malformed{ false };

        while(!stack.empty())
        {
            if(tokIdx >= tokens.size())
            {
                malformed = true;
                break;
            }

            const PendingAttach slot{ stack.back() };
            stack.pop_back();
            const LayoutToken& tok{ tokens[tokIdx++] };

            const int32_t nodeIdx{ static_cast<int32_t>(nextNodes.size()) };
            LayoutNode node{};
            node.m_parent = slot.m_parentIdx;
            node.m_alive = true;

            if(slot.m_parentIdx >= 0)
            {
                if(slot.m_isSecondChild)
                {
                    nextNodes[static_cast<size_t>(slot.m_parentIdx)].m_second = nodeIdx;
                }
                else
                {
                    nextNodes[static_cast<size_t>(slot.m_parentIdx)].m_first = nodeIdx;
                }
            }

            if(tok.m_isSplit)
            {
                node.m_split = tok.m_split;
                node.m_ratio = tok.m_ratio;
                nextNodes.push_back(node);

                stack.push_back(PendingAttach{ nodeIdx, true });
                stack.push_back(PendingAttach{ nodeIdx, false });
            }
            else
            {
                Buffer* leafBuf{ findWorkspaceBufferByPath(ws, tok.m_filePath) };
                if(!leafBuf)
                {
                    leafBuf = findWorkspaceBuffer(ws, ws.m_helpBufferId);
                }

                if(!leafBuf)
                {
                    malformed = true;
                    break;
                }

                // Hydrate ONLY buffers actively displayed in a layout leaf
                (void)hydrateBufferFromDisk(*leafBuf, ws.m_activeDirectory);

                const WindowId winId{ nextWinId++ };
                Window& win{ nextWindows.emplace_back(winId, leafBuf->m_id) };
                win.m_cursorIndex = clampCodepointOffset(*leafBuf, tok.m_cursorOffset);
                win.m_visualAnchor = win.m_cursorIndex;

                win.m_scrollOffset = tok.m_scrollOffset;
                win.m_preferredColumn = tok.m_preferredColumn;

                node.m_windowId = winId;
                nextNodes.push_back(node);

                if(tok.m_isActive || activeWinId == kInvalidId)
                {
                    activeWinId = winId;
                }
            }
        }

        if(malformed || tokIdx != tokens.size() || nextWindows.empty() || nextNodes.empty())
        {
            warnings.push_back("Malformed window layout in session config; reverted to single window.");
            const BufferId fallbackBuf{ ws.m_buffers.empty() ? ws.m_helpBufferId : ws.m_buffers.back().m_id };
            if(Buffer* fb{ findWorkspaceBuffer(ws, fallbackBuf) })
            {
                (void)hydrateBufferFromDisk(*fb, ws.m_activeDirectory);
            }

            resetWorkspaceToSingleWindow(ws, fallbackBuf);
            return false;
        }

        ws.m_windows = std::move(nextWindows);
        ws.m_layoutNodes = std::move(nextNodes);
        ws.m_nextWindowId = nextWinId;
        ws.m_rootNodeIdx = 0;

        ws.m_activeWindowId = activeWinId;

        if(ws.m_layoutWidth > 0U && ws.m_layoutHeight > 0U)
        {
            recalculateWorkspaceLayout(ws, ws.m_layoutX, ws.m_layoutY, ws.m_layoutWidth, ws.m_layoutHeight);
        }

        return true;
    }

    void applyRestoredBookmarkTag(WorkspaceSet& set, const std::string_view val, std::vector<std::string>& warnings)
    {
        const std::vector<std::string_view> parts{ splitTabFields(val) };
        if(parts.size() < 2ULL || parts[0].empty())
        {
            warnings.push_back("Malformed tag entry discarded.");
            return;
        }

        uint32_t tagLine{ 0U };
        size_t byteOffset{ 0ULL };
        if(!parseDecimalU32(parts[1], tagLine) || tagLine == 0U)
        {
            warnings.push_back("Invalid tag line in " + std::string{ parts[0] } + "; tag discarded.");
            return;
        }

        if(parts.size() >= 3ULL)
        {
            (void)parseDecimalSizeT(parts[2], byteOffset);
        }

        BookmarkTag tag{};
        tag.m_filePath = std::string{ parts[0] };
        tag.m_line = tagLine;
        tag.m_byteOffset = byteOffset;

        for (Workspace& ws : set.m_workspaces)
        {
            if(Buffer* buf{ findWorkspaceBufferByPath(ws, tag.m_filePath) })
            {
                tag.m_workspaceId = ws.m_id;
                tag.m_bufferId = buf->m_id;
                buf->setLineTagged(tagLine, true);
                set.m_tags.push_back(std::move(tag));

                return;
            }
        }

        std::error_code ec{};
        if(!std::filesystem::exists(tag.m_filePath, ec) || ec)
        {
            warnings.push_back("Tag target missing (" + tag.m_filePath + "); tag discarded.");
            return;
        }

        set.m_tags.push_back(std::move(tag));
    }

    SessionLoadResult loadSessionFromDisk(
        WorkspaceSet& set,
        const std::filesystem::path& rootConfigPath,
        const uint32_t viewX,
        const uint32_t viewY,
        const uint32_t viewWidth,
        const uint32_t viewHeight)
    {
        SessionLoadResult res{};
        initDefaultWorkspaceSet(set, ".", viewX, viewY, viewWidth, viewHeight);

        const std::filesystem::path confPath{
            rootConfigPath.empty() ? std::filesystem::path{ kDefaultSessionRelativePath } : rootConfigPath
        };

        std::vector<std::string> lines{};
        if(!readConfigLines(confPath, lines))
        {
            return res;
        }

        res.m_loaded = true;

        SessionSection section{ SessionSection::Root };
        size_t requestedActiveWs{ 0ULL };
        bool firstWorkspaceSeen{ false };
        size_t currentWsIdx{ 0ULL };

        std::vector<std::vector<LayoutToken>> inlineTokens(1ULL);
        std::vector<std::string> pendingTagVals{};

        for (const std::string& rawLine : lines)
        {
            size_t firstNonSpace{ 0ULL };
            while(firstNonSpace < rawLine.size() && (rawLine[firstNonSpace] == ' ' || rawLine[firstNonSpace] == '\t'))
            {
                ++firstNonSpace;
            }

            if(firstNonSpace >= rawLine.size() || rawLine[firstNonSpace] == '#' || rawLine[firstNonSpace] == ';')
            {
                continue;
            }

            const std::string_view line{ std::string_view{ rawLine }.substr(firstNonSpace) };
            if(line == "[workspace]")
            {
                section = SessionSection::Workspace;
                if(!firstWorkspaceSeen)
                {
                    firstWorkspaceSeen = true;
                    currentWsIdx = 0ULL;
                }
                else
                {
                    (void)addWorkspaceToSet(set, ".");
                    currentWsIdx = set.m_workspaces.size() - 1ULL;
                }

                if(inlineTokens.size() <= currentWsIdx)
                {
                    inlineTokens.resize(currentWsIdx + 1ULL);
                }

                continue;
            }

            if(line == "[tags]")
            {
                section = SessionSection::Tags;
                continue;
            }

            const size_t eq{ line.find('=') };
            if(eq == std::string_view::npos) continue;

            const std::string_view key{ line.substr(0ULL, eq) };
            const std::string_view val{ line.substr(eq + 1ULL) };

            if(section == SessionSection::Root)
            {
                if(key == "active_workspace")
                {
                    if(!parseDecimalSizeT(val, requestedActiveWs))
                    {
                        res.m_warnings.push_back("Invalid active_workspace value; defaulting to 0.");
                        requestedActiveWs = 0ULL;
                    }
                }
                else if(key == "swap_caps_esc")
                {
                    res.m_swapCapsEsc = (val == "1" || val == "true");
                }
            }
            else if(section == SessionSection::Workspace)
            {
                parseWorkspaceConfigEntry(
                    set.m_workspaces[currentWsIdx],
                    key,
                    val,
                    false,
                    inlineTokens[currentWsIdx],
                    res.m_warnings);
            }
            else if(section == SessionSection::Tags && key == "tag")
            {
                pendingTagVals.emplace_back(val);
            }
        }

        // Load external <dir>/.spectre/spectre.conf sessions or apply inline layout tokens
        for(size_t wsIdx{ 0ULL }; wsIdx < set.m_workspaces.size(); ++wsIdx)
        {
            Workspace& ws{ set.m_workspaces[wsIdx] };
            const std::filesystem::path wsConf{
                (std::filesystem::path{ ws.m_activeDirectory } / kDefaultSessionRelativePath).lexically_normal()
            };

            std::vector<std::string> extLines{};
            if(!sessionPathsEquivalent(wsConf, confPath) && readConfigLines(wsConf, extLines))
            {
                const std::string fallbackName{ ws.m_name };
                SessionSection extSec{ SessionSection::Workspace };
                std::vector<LayoutToken> extTokens{};

                for (const std::string& rawExt : extLines)
                {
                    size_t pos{ 0ULL };
                    while(pos < rawExt.size() && (rawExt[pos] == ' ' || rawExt[pos] == '\t')) ++pos;
                    if(pos >= rawExt.size() || rawExt[pos] == '#' || rawExt[pos] == ';') continue;

                    const std::string_view trimmed{ std::string_view{ rawExt }.substr(pos) };
                    if(trimmed.front() == '[' && trimmed.back() == ']')
                    {
                        extSec = (trimmed == "[workspace]") ? SessionSection::Workspace : SessionSection::Root;
                        continue;
                    }

                    if(extSec != SessionSection::Workspace) continue;

                    const size_t eq{ trimmed.find('=') };
                    if(eq == std::string_view::npos) continue;

                    parseWorkspaceConfigEntry(
                        ws,
                        trimmed.substr(0ULL, eq),
                        trimmed.substr(eq + 1ULL),
                        true,
                        extTokens,
                        res.m_warnings);
                }

                if(ws.m_name.empty() && !fallbackName.empty())
                {
                    ws.m_name = fallbackName;
                }

                if(!extTokens.empty())
                {
                    (void)applyLayoutTokensToWorkspace(ws, extTokens, res.m_warnings);
                }
            }
            else if(wsIdx < inlineTokens.size() && !inlineTokens[wsIdx].empty())
            {
                (void)applyLayoutTokensToWorkspace(ws, inlineTokens[wsIdx], res.m_warnings);
            }
            else if(ws.m_buffers.size() > 1ULL)
            {
                // Bind first restored real buffer if no explicit layout tokens were present
                Buffer& lastBuf{ ws.m_buffers.back() };
                (void)hydrateBufferFromDisk(lastBuf, ws.m_activeDirectory);
                resetWorkspaceToSingleWindow(ws, lastBuf.m_id);
            }
        }

        for (const std::string& tagVal : pendingTagVals)
        {
            applyRestoredBookmarkTag(set, tagVal, res.m_warnings);
        }

        if(!switchActiveWorkspace(set, requestedActiveWs))
        {
            res.m_warnings.push_back("Invalid active workspace index; defaulted to 0.");
            (void)switchActiveWorkspace(set, 0ULL);
        }

        return res;
    }
}