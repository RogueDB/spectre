#include "workspace/workspace.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "config/external_deps.h"

namespace rogue
{
    static bool isVirtualBufferPath(const std::string_view path) noexcept
    {
        return path.size() >= 2ULL && path.front() == '[' && path.back() == ']';
    }

    std::string resolveCanonicalDirectory(const std::string_view rawDir)
    {
        std::error_code ec{};
        std::filesystem::path p{ rawDir.empty() ? "." : rawDir };
        if(p.is_relative())
        {
            const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
            if(!ec && !cwd.empty()) p = cwd / p;
        }

        const std::filesystem::path canon{ std::filesystem::weakly_canonical(p, ec) };
        if(!ec && !canon.empty()) return canon.generic_string();

        const std::filesystem::path abs{ std::filesystem::absolute(p, ec) };
        if(!ec && !abs.empty()) return abs.lexically_normal().generic_string();

        return p.lexically_normal().generic_string();
    }

    std::string normalizeWorkspaceFilePath(const std::string_view rawPath, const std::string_view workspaceDir)
    {
        if(rawPath.empty() || isVirtualBufferPath(rawPath))
        {
            return std::string{ rawPath };
        }

        std::filesystem::path p{ rawPath };
        if(p.is_relative() && !workspaceDir.empty() && workspaceDir != ".")
        {
            const std::filesystem::path joined{ (std::filesystem::path{ workspaceDir } / p).lexically_normal() };
            std::error_code ec{};
            if(std::filesystem::exists(joined, ec) && !ec)
            {
                p = joined;
            }
        }

        std::string clean{ p.lexically_normal().generic_string() };
        while(clean.starts_with("./"))
        {
            clean.erase(0ULL, 2ULL);
        }

#ifdef _WIN32
        if(clean.size() >= 2ULL && clean[1] == ':' && clean[0] >= 'a' && clean[0] <= 'z')
        {
            clean[0] = static_cast<char>(clean[0] - 'a' + 'A');
        }
#endif
        return clean.empty() ? std::string{ rawPath } : clean;
    }

    bool pathsMatchBufferFile(
        const std::string_view bufPath,
        const std::string_view queryPath,
        const std::string_view workspaceDir) noexcept
    {
        if(bufPath == queryPath) return true;

        if(bufPath.empty() || queryPath.empty() || isVirtualBufferPath(bufPath) || isVirtualBufferPath(queryPath))
        {
            return false;
        }

        std::error_code ecA{};
        std::error_code ecB{};
        const std::filesystem::path base{ workspaceDir.empty() ? "." : workspaceDir };
        const std::filesystem::path pathA{ bufPath };

        const std::filesystem::path pathB{ queryPath };

        const std::filesystem::path canonA{
            std::filesystem::weakly_canonical(pathA.is_relative() ? (base / pathA) : pathA, ecA)
        };
        const std::filesystem::path canonB{
            std::filesystem::weakly_canonical(pathB.is_relative() ? (base / pathB) : pathB, ecB)
        };

        if(!ecA && !ecB && !canonA.empty() && canonA == canonB)
        {
            return true;
        }

        const std::string normA{ pathA.lexically_normal().generic_string() };
        const std::string normB{ pathB.lexically_normal().generic_string() };
#ifdef _WIN32
        if(normA.size() == normB.size())
        {
            bool sameCi{ true };
            for(size_t i{ 0ULL }; i < normA.size(); ++i)
            {
                if(std::tolower(static_cast<unsigned char>(normA[i])) != std::tolower(static_cast<unsigned char>(normB[i])))
                {
                    sameCi = false;
                    break;
                }
            }
            if(sameCi) return true;
        }
#endif
        return normA == normB;
    }

    void populateHelpBuffer(Buffer& helpBuf)
    {
        const std::vector<uint32_t> savedTags{ helpBuf.m_taggedLines };
        const size_t savedCursor{ helpBuf.m_savedCursorOffset };
        const uint32_t savedScroll{ helpBuf.m_savedScrollOffset };
        const uint32_t savedPrefCol{ helpBuf.m_savedPreferredColumn };

        helpBuf.clear();
        helpBuf.setFilePath(kHelpBufferPath);
        helpBuf.m_displayName = std::string{ kHelpBufferPath };

        constexpr std::string_view kHelpText{
R"(================================================================================
                                SPECTRE COMMANDS
================================================================================

  [MODES]
    i|a, I|A              Insert (before|after, line start|new line below)
    v|V, o                Visual char|line (toggle), swap anchor
    b                     Multi-cursor mode
    Esc                   Normal mode / close menu / clear extra cursors

  [GLOBAL]
    Space + ; + q         Quit
    Space + ; + n         New file
    Space + ; + a         Static code analysis
    Space + ; + r|R       Request|release workspace lease
    Space + ; + t|T       Create|rename terminal

  [SEARCH & REPLACE]
    s + f|b               Find file|buffer
    s + a|c               Search in files|buffers
    s + s, /              Search active buffer
    r + a|c|s             Replace in files|buffers|active buffer

  [MENUS]
    Space + t|.           Select tag|macro
    Space + u             History graph (Enter: rewind, /: filter, v: diff)
    Space + h|H           Symbol lookup|diagnostics
    Menu keys             j|k: move, /|i: filter, Enter: accept/expand

  [WINDOW & WORKSPACE]
    Space + w + v|h       Split window vertically|horizontally
    Space + w + c|b       Close active window|buffer
    Space + w + n|N       Create|delete workspace
    Space + w + r         Rename current workspace
    # + Space + w         Jump to workspace #
    Space + w + w         Toggle last active workspace
    Space + w + [|]       Previous|next workspace
    Ctrl + h|j|k|l        Focus window left|down|up|right

  [NAVIGATION]
    h|j|k|l               Move left|down|up|right
    w|W, e|E              Word start|end (next|previous)
    0|$                   Start|end of line
    %                     Matching block boundary
    g|G                   Top|bottom of file
    f|F + <char>          Find char on line (forward|backward)
    t, T, [#] + t         Toggle tag, untag line, jump to tag slot

  [EDITING & MACROS]
    H|J|K|L, g            Add cursor (L|D|U|R), toggle/cycle cursor
    x|X, dd, d + <mot>    Delete char (at|behind), line, motion
    yy, y + <mot>, p|P    Yank line, motion, paste after|before
    c|C + <mot>           Change motion (forward|backward)
    u|U                   Undo|redo
    ., [#] + Shift + .    Repeat last action, toggle macro recording

  [AGENTS]
    m + a|c|g|t           Ask|complete|spawn|terminate agent
    m + y|n               Confirm|deny request
    m + r|s               Agent review panel|AI settings

================================================================================
)" };

        helpBuf.m_data.insert(kHelpText);
        helpBuf.m_data.moveCursor(0ULL);
        helpBuf.m_modified = false;
        helpBuf.m_isColdEvicted = false;

        helpBuf.m_taggedLines = savedTags;
        helpBuf.m_savedCursorOffset = std::min(savedCursor, helpBuf.m_data.logicalSize());
        helpBuf.m_savedScrollOffset = savedScroll;
        helpBuf.m_savedPreferredColumn = savedPrefCol;

        helpBuf.applyTagBackgrounds();
    }

    bool hydrateBufferFromDisk(Buffer& buf, const std::string_view workspaceDir)
    {
        if(!buf.m_isColdEvicted) return true;

        if(buf.m_filePath.empty() || isVirtualBufferPath(buf.m_filePath))
        {
            buf.m_isColdEvicted = false;
            return true;
        }

        std::filesystem::path target{ buf.m_filePath };
        if(target.is_relative() && !workspaceDir.empty() && workspaceDir != ".")
        {
            const std::filesystem::path candidate{ (std::filesystem::path{ workspaceDir } / target).lexically_normal() };
            std::error_code ec{};
            if(std::filesystem::exists(candidate, ec) && !ec)
            {
                target = candidate;
            }
        }

        std::ifstream file{ target, std::ios::binary };
        if(!file.is_open()) return false;

        buf.m_isColdEvicted = false;
        buf.m_data.clear();

        std::array<char, 65536> chunk{};
        while(file)
        {
            file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const size_t n{ static_cast<size_t>(file.gcount()) };
            if(n == 0ULL) break;

            size_t spanStart{ 0ULL };
            for(size_t i{ 0ULL }; i < n; ++i)
            {
                if(chunk[i] == '\r')
                {
                    if(i > spanStart)
                    {
                        buf.m_data.insert(std::string_view{ chunk.data() + spanStart, i - spanStart });
                    }

                    spanStart = i + 1ULL;
                }
            }
            if(n > spanStart)
            {
                buf.m_data.insert(std::string_view{ chunk.data() + spanStart, n - spanStart });
            }
        }

        buf.m_savedCursorOffset = std::min(buf.m_savedCursorOffset, buf.m_data.logicalSize());
        buf.m_data.moveCursor(buf.m_savedCursorOffset);
        buf.m_modified = false;
        buf.applyTagBackgrounds();

        return true;
    }

    Buffer* findWorkspaceBuffer(Workspace& ws, const BufferId id) noexcept
    {
        for (Buffer& b : ws.m_buffers)
        {
            if(b.m_id == id) return &b;
        }

        return nullptr;
    }

    const Buffer* findWorkspaceBufferConst(const Workspace& ws, const BufferId id) noexcept
    {
        for (const Buffer& b : ws.m_buffers)
        {
            if(b.m_id == id) return &b;
        }

        return nullptr;
    }

    Buffer* findWorkspaceBufferByPath(Workspace& ws, const std::string_view path) noexcept
    {
        if(path.empty()) return nullptr;

        for (Buffer& b : ws.m_buffers)
        {
            if(pathsMatchBufferFile(b.m_filePath, path, ws.m_activeDirectory))
            {
                return &b;
            }
        }
        return nullptr;
    }

    Window* findWorkspaceWindow(Workspace& ws, const WindowId id) noexcept
    {
        for (Window& w : ws.m_windows)
        {
            if(w.m_id == id) return &w;
        }

        return nullptr;
    }

    const Window* findWorkspaceWindowConst(const Workspace& ws, const WindowId id) noexcept
    {
        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == id) return &w;
        }

        return nullptr;
    }

    Workspace& activeWorkspace(WorkspaceSet& set) noexcept
    {
        const size_t idx{ std::min(set.m_activeIndex, set.m_workspaces.size() - 1UL) };
        return set.m_workspaces[idx];
    }

    const Workspace& activeWorkspaceConst(const WorkspaceSet& set) noexcept
    {
        const size_t idx{ std::min(set.m_activeIndex, set.m_workspaces.size() - 1UL) };
        return set.m_workspaces[idx];
    }

    void setWorkspaceName(Workspace& ws, const std::string_view name)
    {
        size_t start{ 0ULL };
        while(start < name.size() && std::isspace(static_cast<unsigned char>(name[start])) != 0)
        {
            ++start;
        }

        size_t end{ name.size() };
        while(end > start && std::isspace(static_cast<unsigned char>(name[end - 1ULL])) != 0)
        {
            --end;
        }

        ws.m_name.assign(name.substr(start, end - start));
    }

    void setWorkspaceDirectory(Workspace& ws, const std::string_view dir)
    {
        ws.m_activeDirectory = dir.empty() ? std::string{ "." } : std::string{ dir };
        ws.m_resolvedDirectory = resolveCanonicalDirectory(ws.m_activeDirectory);
    }

    void recalculateWorkspaceLayout(
        Workspace& ws,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height)
    {
        ws.m_layoutX = x;
        ws.m_layoutY = y;
        ws.m_layoutWidth = width;
        ws.m_layoutHeight = height;

        ws.m_separators.clear();

        if(ws.m_rootNodeIdx < 0 || static_cast<size_t>(ws.m_rootNodeIdx) >= ws.m_layoutNodes.size())
        {
            return;
        }

        // 1. Collect flat preorder sequence so reverse iteration gives exact post-order
        std::vector<int32_t> order{};
        order.reserve(ws.m_layoutNodes.size());
        std::vector<int32_t> visitStack{};
        visitStack.push_back(ws.m_rootNodeIdx);

        while(!visitStack.empty())
        {
            const int32_t idx{ visitStack.back() };
            visitStack.pop_back();
            if(idx < 0 || static_cast<size_t>(idx) >= ws.m_layoutNodes.size()) continue;

            const LayoutNode& node{ ws.m_layoutNodes[static_cast<size_t>(idx)] };
            if(!node.m_alive) continue;

            order.push_back(idx);

            if(!node.isLeaf())
            {
                if(node.m_second >= 0) visitStack.push_back(node.m_second);

                if(node.m_first >= 0) visitStack.push_back(node.m_first);
            }
        }

        // 2. Bottom-up even ratio rebalancing across consecutive same-axis splits
        std::vector<uint32_t> vWeight(ws.m_layoutNodes.size(), 1U);
        std::vector<uint32_t> hWeight(ws.m_layoutNodes.size(), 1U);

        for(size_t rev{ order.size() }; rev > 0ULL; --rev)
        {
            const size_t uIdx{ static_cast<size_t>(order[rev - 1ULL]) };
            LayoutNode& node{ ws.m_layoutNodes[uIdx] };
            if(node.isLeaf() || node.m_first < 0 || node.m_second < 0) continue;

            const size_t fIdx{ static_cast<size_t>(node.m_first) };
            const size_t sIdx{ static_cast<size_t>(node.m_second) };

            if(node.m_split == SplitDirection::Vertical)
            {
                const uint32_t fw{ vWeight[fIdx] };
                const uint32_t sw{ vWeight[sIdx] };
                vWeight[uIdx] = fw + sw;
                node.m_ratio = static_cast<float>(fw) / static_cast<float>(fw + sw);
            }
            else
            {
                const uint32_t fw{ hWeight[fIdx] };
                const uint32_t sw{ hWeight[sIdx] };
                hWeight[uIdx] = fw + sw;
                node.m_ratio = static_cast<float>(fw) / static_cast<float>(fw + sw);
            }
        }

        // 3. Top-down iterative rectangle partitioning & separator emission
        struct RectItem
        {
            int32_t m_nodeIdx;
            uint32_t m_x;
            uint32_t m_y;
            uint32_t m_w;

            uint32_t m_h;
        };

        std::vector<RectItem> rectStack{};
        rectStack.push_back(RectItem{ ws.m_rootNodeIdx, x, y, width, height });

        while(!rectStack.empty())
        {
            const RectItem cur{ rectStack.back() };
            rectStack.pop_back();
            if(cur.m_nodeIdx < 0 || static_cast<size_t>(cur.m_nodeIdx) >= ws.m_layoutNodes.size()) continue;

            const LayoutNode& node{ ws.m_layoutNodes[static_cast<size_t>(cur.m_nodeIdx)] };
            if(!node.m_alive) continue;

            if(node.isLeaf())
            {
                for (Window& win : ws.m_windows)
                {
                    if(win.m_id == node.m_windowId)
                    {
                        win.setBounds(cur.m_x, cur.m_y, cur.m_w, cur.m_h, win.m_depth);
                        break;
                    }
                }
                continue;
            }

            if(node.m_split == SplitDirection::Vertical)
            {
                const uint32_t usable{ (cur.m_w > 1U) ? (cur.m_w - 1U) : 0U };
                const uint32_t firstW{ static_cast<uint32_t>(static_cast<float>(usable) * node.m_ratio) };
                const uint32_t secondW{ usable - firstW };
                const uint32_t sepX{ cur.m_x + firstW };

                if(cur.m_h > 0U && cur.m_w > 1U)
                {
                    ws.m_separators.push_back(SplitSeparator{ sepX, cur.m_y, cur.m_h, true });
                }

                rectStack.push_back(RectItem{ node.m_second, sepX + 1U, cur.m_y, secondW, cur.m_h });
                rectStack.push_back(RectItem{ node.m_first, cur.m_x, cur.m_y, firstW, cur.m_h });
            }
            else
            {
                const uint32_t usable{ (cur.m_h > 1U) ? (cur.m_h - 1U) : 0U };
                const uint32_t firstH{ static_cast<uint32_t>(static_cast<float>(usable) * node.m_ratio) };
                const uint32_t secondH{ usable - firstH };
                const uint32_t sepY{ cur.m_y + firstH };

                if(cur.m_w > 0U && cur.m_h > 1U)
                {
                    ws.m_separators.push_back(SplitSeparator{ cur.m_x, sepY, cur.m_w, false });
                }

                rectStack.push_back(RectItem{ node.m_second, cur.m_x, sepY + 1U, cur.m_w, secondH });
                rectStack.push_back(RectItem{ node.m_first, cur.m_x, cur.m_y, cur.m_w, firstH });
            }
        }
    }

    void initWorkspace(
        Workspace& ws,
        const WorkspaceId id,
        const std::string_view workingDir,
        const std::string_view name,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height)
    {
        ws = Workspace{};
        ws.m_id = id;
        setWorkspaceDirectory(ws, workingDir);
        setWorkspaceName(ws, name);

        Buffer& helpBuf{ ws.m_buffers.emplace_back() };
        helpBuf.m_id = ws.m_nextBufferId++;
        populateHelpBuffer(helpBuf);
        ws.m_helpBufferId = helpBuf.m_id;

        Window& rootWin{ ws.m_windows.emplace_back(ws.m_nextWindowId++, helpBuf.m_id) };
        ws.m_activeWindowId = rootWin.m_id;

        LayoutNode rootNode{};
        rootNode.m_windowId = rootWin.m_id;
        ws.m_layoutNodes.push_back(rootNode);
        ws.m_rootNodeIdx = 0;

        recalculateWorkspaceLayout(ws, x, y, width, height);
    }

    void resetWorkspaceToSingleWindow(Workspace& ws, const BufferId bufferId)
    {
        const BufferId resolvedBufId{ (bufferId != kInvalidId) ? bufferId : ws.m_helpBufferId };
        ws.m_windows.clear();
        ws.m_layoutNodes.clear();

        Window& win{ ws.m_windows.emplace_back(ws.m_nextWindowId++, resolvedBufId) };
        ws.m_activeWindowId = win.m_id;

        LayoutNode rootNode{};
        rootNode.m_windowId = win.m_id;
        ws.m_layoutNodes.push_back(rootNode);
        ws.m_rootNodeIdx = 0;

        if(ws.m_layoutWidth > 0U && ws.m_layoutHeight > 0U)
        {
            recalculateWorkspaceLayout(ws, ws.m_layoutX, ws.m_layoutY, ws.m_layoutWidth, ws.m_layoutHeight);
        }
    }

    Buffer& createOrReuseBuffer(Workspace& ws, const std::string_view rawPath, const bool hydrateNow)
    {
        if(rawPath == kHelpBufferPath)
        {
            for (Buffer& b : ws.m_buffers)
            {
                if(b.m_id == ws.m_helpBufferId) return b;
            }
        }

        if(!rawPath.empty() && rawPath != "[No Name]" && !rawPath.starts_with("[Term:"))
        {
            for (Buffer& existing : ws.m_buffers)
            {
                if(pathsMatchBufferFile(existing.m_filePath, rawPath, ws.m_activeDirectory))
                {
                    if(hydrateNow && existing.m_isColdEvicted)
                    {
                        (void)hydrateBufferFromDisk(existing, ws.m_activeDirectory);
                    }

                    return existing;
                }
            }
        }

        const std::string cleanPath{ normalizeWorkspaceFilePath(rawPath, ws.m_activeDirectory) };
        Buffer& created{ ws.m_buffers.emplace_back() };
        created.m_id = ws.m_nextBufferId++;
        if(!cleanPath.empty())
        {
            created.setFilePath(cleanPath);
        }

        created.m_isColdEvicted = true;

        if(hydrateNow)
        {
            if(!hydrateBufferFromDisk(created, ws.m_activeDirectory))
            {
                created.m_isColdEvicted = false;
            }
        }
        else
        {
            created.evictColdPayload();
        }

        return created;
    }

    bool closeBufferInWorkspace(Workspace& ws, const BufferId targetBufferId)
    {
        if(targetBufferId == kInvalidId || targetBufferId == ws.m_helpBufferId)
        {
            return false;
        }

        size_t targetIdx{ ws.m_buffers.size() };
        BufferId fallbackId{ ws.m_helpBufferId };

        for(size_t i{ 0ULL }; i < ws.m_buffers.size(); ++i)
        {
            if(ws.m_buffers[i].m_id == targetBufferId)
            {
                targetIdx = i;
            }
            else if(ws.m_buffers[i].m_id != ws.m_helpBufferId)
            {
                fallbackId = ws.m_buffers[i].m_id;
            }
        }
        if(targetIdx >= ws.m_buffers.size()) return false;

        Buffer* fallbackPtr{ nullptr };
        for (Buffer& b : ws.m_buffers)
        {
            if(b.m_id == fallbackId)
            {
                fallbackPtr = &b;
                break;
            }
        }
        if(!fallbackPtr) return false;

        (void)hydrateBufferFromDisk(*fallbackPtr, ws.m_activeDirectory);

        Buffer& closingBuf{ ws.m_buffers[targetIdx] };
        for (Window& win : ws.m_windows)
        {
            if(win.m_bufferId == targetBufferId)
            {
                win.bindBuffer(closingBuf, *fallbackPtr);
            }
        }

        ws.m_buffers.erase(ws.m_buffers.begin() + static_cast<std::ptrdiff_t>(targetIdx));
        return true;
    }

    Window* splitActiveWindow(Workspace& ws, const SplitDirection direction, const BufferId targetBufferId)
    {
        int32_t leafIdx{ -1 };
        for(size_t i{ 0ULL }; i < ws.m_layoutNodes.size(); ++i)
        {
            if(ws.m_layoutNodes[i].m_alive && ws.m_layoutNodes[i].m_windowId == ws.m_activeWindowId)
            {
                leafIdx = static_cast<int32_t>(i);
                break;
            }
        }
        if(leafIdx < 0) return nullptr;

        uint32_t oldGutter{ 6U };
        uint32_t oldScroll{ 0U };
        size_t oldCursor{ 0ULL };
        uint32_t oldPrefCol{ 0U };

        BufferId activeBufId{ ws.m_helpBufferId };

        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                oldGutter = w.m_gutterWidth;
                oldScroll = w.m_scrollOffset;
                oldCursor = w.m_cursorIndex;
                oldPrefCol = w.m_preferredColumn;

                activeBufId = w.m_bufferId;
                break;
            }
        }

        const BufferId nextBufId{ (targetBufferId != kInvalidId) ? targetBufferId : activeBufId };
        size_t maxBufBytes{ 0ULL };
        for (Buffer& b : ws.m_buffers)
        {
            if(b.m_id == nextBufId)
            {
                (void)hydrateBufferFromDisk(b, ws.m_activeDirectory);
                maxBufBytes = b.m_data.logicalSize();
                break;
            }
        }

        const WindowId oldWinId{ ws.m_activeWindowId };
        const WindowId newWinId{ ws.m_nextWindowId++ };
        Window& newWin{ ws.m_windows.emplace_back(newWinId, nextBufId) };
        newWin.m_gutterWidth = oldGutter;

        newWin.m_scrollOffset = (nextBufId == activeBufId) ? oldScroll : 0U;
        newWin.m_cursorIndex = (nextBufId == activeBufId) ? std::min(oldCursor, maxBufBytes) : 0ULL;
        newWin.m_preferredColumn = (nextBufId == activeBufId) ? oldPrefCol : 0U;

        const int32_t firstIdx{ static_cast<int32_t>(ws.m_layoutNodes.size()) };
        ws.m_layoutNodes.push_back(LayoutNode{ SplitDirection::Vertical, 0.5f, oldWinId, -1, -1, leafIdx, true });

        const int32_t secondIdx{ static_cast<int32_t>(ws.m_layoutNodes.size()) };
        ws.m_layoutNodes.push_back(LayoutNode{ SplitDirection::Vertical, 0.5f, newWinId, -1, -1, leafIdx, true });

        LayoutNode& splitNode{ ws.m_layoutNodes[static_cast<size_t>(leafIdx)] };
        splitNode.m_split = direction;
        splitNode.m_ratio = 0.5f;
        splitNode.m_windowId = kInvalidId;

        splitNode.m_first = firstIdx;
        splitNode.m_second = secondIdx;

        ws.m_activeWindowId = newWinId;
        if(ws.m_layoutWidth > 0U && ws.m_layoutHeight > 0U)
        {
            recalculateWorkspaceLayout(ws, ws.m_layoutX, ws.m_layoutY, ws.m_layoutWidth, ws.m_layoutHeight);
        }

        for (Window& w : ws.m_windows)
        {
            if(w.m_id == newWinId) return &w;
        }

        return nullptr;
    }

    bool closeWindowInWorkspace(Workspace& ws, const WindowId targetWindowId)
    {
        int32_t leafIdx{ -1 };
        for(size_t i{ 0ULL }; i < ws.m_layoutNodes.size(); ++i)
        {
            if(ws.m_layoutNodes[i].m_alive && ws.m_layoutNodes[i].m_windowId == targetWindowId)
            {
                leafIdx = static_cast<int32_t>(i);
                break;
            }
        }
        if(leafIdx < 0) return false;

        const int32_t parentIdx{ ws.m_layoutNodes[static_cast<size_t>(leafIdx)].m_parent };
        if(parentIdx < 0) return false;

        LayoutNode& parentNode{ ws.m_layoutNodes[static_cast<size_t>(parentIdx)] };
        const int32_t siblingIdx{ (parentNode.m_first == leafIdx) ? parentNode.m_second : parentNode.m_first };
        if(siblingIdx < 0) return false;

        const int32_t grandParentIdx{ parentNode.m_parent };
        LayoutNode promoted{ ws.m_layoutNodes[static_cast<size_t>(siblingIdx)] };
        promoted.m_parent = grandParentIdx;

        ws.m_layoutNodes[static_cast<size_t>(leafIdx)].m_alive = false;
        ws.m_layoutNodes[static_cast<size_t>(siblingIdx)].m_alive = false;
        ws.m_layoutNodes[static_cast<size_t>(parentIdx)] = promoted;

        if(promoted.m_first >= 0)
        {
            ws.m_layoutNodes[static_cast<size_t>(promoted.m_first)].m_parent = parentIdx;
        }

        if(promoted.m_second >= 0)
        {
            ws.m_layoutNodes[static_cast<size_t>(promoted.m_second)].m_parent = parentIdx;
        }

        for(size_t i{ 0ULL }; i < ws.m_windows.size(); ++i)
        {
            if(ws.m_windows[i].m_id == targetWindowId)
            {
                ws.m_windows.erase(ws.m_windows.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }

        if(ws.m_activeWindowId == targetWindowId)
        {
            int32_t walk{ parentIdx };
            while(walk >= 0 && !ws.m_layoutNodes[static_cast<size_t>(walk)].isLeaf())
            {
                walk = ws.m_layoutNodes[static_cast<size_t>(walk)].m_first;
            }

            if(walk >= 0)
            {
                ws.m_activeWindowId = ws.m_layoutNodes[static_cast<size_t>(walk)].m_windowId;
            }
            else if(!ws.m_windows.empty())
            {
                ws.m_activeWindowId = ws.m_windows.front().m_id;
            }
        }

        if(ws.m_layoutWidth > 0U && ws.m_layoutHeight > 0U)
        {
            recalculateWorkspaceLayout(ws, ws.m_layoutX, ws.m_layoutY, ws.m_layoutWidth, ws.m_layoutHeight);
        }

        return true;
    }

    bool focusWindowInDirection(Workspace& ws, const FocusDirection direction) noexcept
    {
        const Window* fromWin{ nullptr };
        for (const Window& w : ws.m_windows)
        {
            if(w.m_id == ws.m_activeWindowId)
            {
                fromWin = &w;
                break;
            }
        }
        if(!fromWin) return false;

        uint32_t visRow{ 0U };
        uint32_t visCol{ 0U };
        for (const Buffer& b : ws.m_buffers)
        {
            if(b.m_id == fromWin->m_bufferId)
            {
                fromWin->getCursorVisualPosition(b, fromWin->m_cursorIndex, visRow, visCol);
                break;
            }
        }

        const uint32_t headerOff{ fromWin->m_showHeader ? 1U : 0U };
        const uint32_t dispRow{ (visRow >= fromWin->m_scrollOffset) ? (visRow - fromWin->m_scrollOffset) : 0U };
        const uint32_t cursorScreenX{ fromWin->m_x + fromWin->m_gutterWidth + visCol };
        const uint32_t cursorScreenY{ fromWin->m_y + headerOff + dispRow };

        const bool horiz{ direction == FocusDirection::Left || direction == FocusDirection::Right };
        const bool forward{ direction == FocusDirection::Right || direction == FocusDirection::Down };
        const uint32_t fromStart{ horiz ? fromWin->m_x : fromWin->m_y };
        const uint32_t fromEnd{ fromStart + (horiz ? fromWin->m_width : fromWin->m_height) };

        const uint32_t curOff{
            horiz
                ? std::clamp(
                    cursorScreenY,
                    fromWin->m_y,
                    fromWin->m_y + (fromWin->m_height > 0U ? fromWin->m_height - 1U : 0U))
                : std::clamp(
                    cursorScreenX,
                    fromWin->m_x,
                    fromWin->m_x + (fromWin->m_width > 0U ? fromWin->m_width - 1U : 0U))
        };

        WindowId bestId{ kInvalidId };
        uint32_t bestOffAxis{ UINT32_MAX };
        uint32_t bestOnAxis{ UINT32_MAX };

        for (const Window& cand : ws.m_windows)
        {
            if(cand.m_id == fromWin->m_id || cand.m_depth > 0U || cand.m_width == 0U || cand.m_height == 0U)
            {
                continue;
            }

            const uint32_t wOnStart{ horiz ? cand.m_x : cand.m_y };
            const uint32_t wOnEnd{ wOnStart + (horiz ? cand.m_width : cand.m_height) };
            if(forward ? (wOnStart < fromEnd) : (wOnEnd > fromStart))
            {
                continue;
            }

            const uint32_t wOffStart{ horiz ? cand.m_y : cand.m_x };
            const uint32_t wOffEnd{ wOffStart + (horiz ? cand.m_height : cand.m_width) };
            const uint32_t onAxisDist{ forward ? (wOnStart - fromEnd) : (fromStart - wOnEnd) };
            const uint32_t offAxisDist{
                (curOff < wOffStart) ? (wOffStart - curOff) : ((curOff >= wOffEnd) ? (curOff - (wOffEnd - 1U)) : 0U)
            };

            if(offAxisDist < bestOffAxis || (offAxisDist == bestOffAxis && onAxisDist < bestOnAxis))
            {
                bestOffAxis = offAxisDist;
                bestOnAxis = onAxisDist;
                bestId = cand.m_id;
            }
        }

        if(bestId == kInvalidId) return false;

        ws.m_activeWindowId = bestId;
        return true;
    }

    void reconcileSiblingCursors(Workspace& ws) noexcept
    {
        for (Buffer& buf : ws.m_buffers)
        {
            if(buf.m_pendingDeltas.empty()) continue;

            const size_t maxBytes{ buf.m_data.logicalSize() };
            for (Window& win : ws.m_windows)
            {
                if(win.m_id == ws.m_activeWindowId || win.m_depth != 0U || win.m_bufferId != buf.m_id)
                {
                    continue;
                }

                for (const BufferEditDelta& d : buf.m_pendingDeltas)
                {
                    win.m_cursorIndex = shiftOffsetForEditDelta(
                        win.m_cursorIndex,
                        d.m_begin,
                        d.m_oldLen,
                        d.m_newLen,
                        maxBytes);
                    win.m_visualAnchor = shiftOffsetForEditDelta(
                        win.m_visualAnchor,
                        d.m_begin,
                        d.m_oldLen,
                        d.m_newLen,
                        maxBytes);
                    for (SecondaryCursor& sc : win.m_secondaryCursors)
                    {
                        sc.m_offset = shiftOffsetForEditDelta(
                            sc.m_offset,
                            d.m_begin,
                            d.m_oldLen,
                            d.m_newLen,
                            maxBytes);
                        sc.m_visualAnchor = shiftOffsetForEditDelta(
                            sc.m_visualAnchor,
                            d.m_begin,
                            d.m_oldLen,
                            d.m_newLen,
                            maxBytes);
                    }
                }
                win.normalizeCursors(buf, true);
            }
            buf.m_pendingDeltas.clear();
        }
    }

    void prepareWorkspaceRenderScene(
        Workspace& ws,
        std::vector<const Window*>& outWindowsByZ,
        const uint32_t damageMask)
    {
        reconcileSiblingCursors(ws);
        outWindowsByZ.clear();
        outWindowsByZ.reserve(ws.m_windows.size());

        const bool redrawSurfaces{
            (damageMask & (DamageViewport | DamageStatusBar | DamageLayout | DamageCursor)) != 0U
        };

        for (Window& win : ws.m_windows)
        {
            if(win.m_width == 0U || win.m_height == 0U) continue;

            Buffer* docPtr{ nullptr };
            for (Buffer& b : ws.m_buffers)
            {
                if(b.m_id == win.m_bufferId)
                {
                    docPtr = &b;
                    break;
                }
            }
            if(!docPtr) continue;

            if(docPtr->m_isColdEvicted)
            {
                (void)hydrateBufferFromDisk(*docPtr, ws.m_activeDirectory);
            }

            if(redrawSurfaces)
            {
                const bool isActive{ win.m_id == ws.m_activeWindowId };
                win.snapScrollOffset(*docPtr, win.m_cursorIndex);
                win.render(*docPtr, isActive, win.m_depth == 0U);
            }

            // Stable insertion by z-depth (avoids comparator lambdas & extra function hops)
            size_t insertPos{ outWindowsByZ.size() };
            while(insertPos > 0ULL && outWindowsByZ[insertPos - 1ULL]->m_depth > win.m_depth)
            {
                --insertPos;
            }

            outWindowsByZ.insert(outWindowsByZ.begin() + static_cast<std::ptrdiff_t>(insertPos), &win);
        }
    }

    void initDefaultWorkspaceSet(
        WorkspaceSet& set,
        const std::string_view initialDir,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height)
    {
        set = WorkspaceSet{};
        set.m_viewX = x;
        set.m_viewY = y;
        set.m_viewWidth = width;

        set.m_viewHeight = height;

        Workspace& ws{ set.m_workspaces.emplace_back() };
        initWorkspace(ws, set.m_nextWorkspaceId++, initialDir, {}, x, y, width, height);
        set.m_activeIndex = 0ULL;
        set.m_previousIndex = 0ULL;
    }

    void resizeWorkspaceSetViewport(
        WorkspaceSet& set,
        const uint32_t x,
        const uint32_t y,
        const uint32_t width,
        const uint32_t height)
    {
        set.m_viewX = x;
        set.m_viewY = y;
        set.m_viewWidth = width;
        set.m_viewHeight = height;

        for (Workspace& ws : set.m_workspaces)
        {
            recalculateWorkspaceLayout(ws, x, y, width, height);
        }
    }

    Workspace& addWorkspaceToSet(WorkspaceSet& set, const std::string_view workingDir, const std::string_view name)
    {
        Workspace& ws{ set.m_workspaces.emplace_back() };
        initWorkspace(
            ws,
            set.m_nextWorkspaceId++,
            workingDir,
            name,
            set.m_viewX,
            set.m_viewY,
            set.m_viewWidth,
            set.m_viewHeight);
        
        ws.m_externalDeps = loadExternalDepsToml(ws.m_activeDirectory);
     	ws.m_externalDepsLoaded = true;
     	if(!ws.m_externalDeps.empty())
     	{
     	    ws.m_externalDeps = loadExternalDepsToml(ws.m_activeDirectory);
			ws.m_externalDepsLoaded = true;
     	}

        return ws;
    }

    bool switchActiveWorkspace(WorkspaceSet& set, const size_t targetIndex)
    {
        if(targetIndex >= set.m_workspaces.size()) return false;

        if(targetIndex == set.m_activeIndex) return true;

        Workspace& outgoing{ set.m_workspaces[set.m_activeIndex] };
        for (Window& w : outgoing.m_windows)
        {
            if(w.m_id == outgoing.m_activeWindowId)
            {
                w.clearSelection();
                if(w.m_multiCursorBadge)
                {
                    w.m_multiCursorBadge = false;
                    for (const Buffer& b : outgoing.m_buffers)
                    {
                        if(b.m_id == w.m_bufferId)
                        {
                            w.snapToFirstCursor(b);
                            break;
                        }
                    }
                }

                break;
            }
        }

        set.m_previousIndex = set.m_activeIndex;
        set.m_activeIndex = targetIndex;

        Workspace& incoming{ set.m_workspaces[set.m_activeIndex] };
        if(incoming.m_layoutWidth != set.m_viewWidth || incoming.m_layoutHeight != set.m_viewHeight)
        {
            recalculateWorkspaceLayout(incoming, set.m_viewX, set.m_viewY, set.m_viewWidth, set.m_viewHeight);
        }

        return true;
    }

    bool togglePreviousWorkspace(WorkspaceSet& set)
    {
        if(set.m_workspaces.size() <= 1ULL) return false;

        const size_t next{
            (set.m_previousIndex < set.m_workspaces.size() && set.m_previousIndex != set.m_activeIndex)
                ? set.m_previousIndex
                : ((set.m_activeIndex + 1ULL) % set.m_workspaces.size())
        };
        return switchActiveWorkspace(set, next);
    }

    bool cycleActiveWorkspace(WorkspaceSet& set, const int32_t delta)
    {
        if(set.m_workspaces.size() <= 1ULL || delta == 0) return false;

        const int64_t count{ static_cast<int64_t>(set.m_workspaces.size()) };
        const int64_t raw{ (static_cast<int64_t>(set.m_activeIndex) + static_cast<int64_t>(delta)) % count };
        const size_t next{ static_cast<size_t>((raw < 0LL) ? (raw + count) : raw) };
        return switchActiveWorkspace(set, next);
    }

    bool closeWorkspaceAt(WorkspaceSet& set, const size_t targetIndex)
    {
        if(set.m_workspaces.size() <= 1ULL || targetIndex >= set.m_workspaces.size())
        {
            return false;
        }

        set.m_workspaces.erase(set.m_workspaces.begin() + static_cast<std::ptrdiff_t>(targetIndex));
        if(set.m_activeIndex >= set.m_workspaces.size())
        {
            set.m_activeIndex = set.m_workspaces.size() - 1ULL;
        }
        else if(targetIndex < set.m_activeIndex)
        {
            --set.m_activeIndex;
        }

        if(targetIndex < set.m_previousIndex)
        {
            --set.m_previousIndex;
        }

        if(set.m_previousIndex >= set.m_workspaces.size())
        {
            set.m_previousIndex = set.m_activeIndex;
        }

        return true;
    }

    void buildWorkspaceTabViews(const WorkspaceSet& set, std::vector<WorkspaceTabView>& outTabs)
    {
        outTabs.clear();
        outTabs.reserve(set.m_workspaces.size());
        for (const Workspace& ws : set.m_workspaces)
        {
            outTabs.push_back(WorkspaceTabView{ ws.m_name, ws.m_resolvedDirectory });
        }
    }
}