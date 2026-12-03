#include "compositor/session.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <utility>

namespace rogue
{
    namespace
    {
        inline constexpr std::string_view kSessionHistoryMagic{ "SHS2" };
        inline constexpr uint32_t kMaxHistoryWorkspaces{ 4096U };

        void writeStreamU32(std::ostream& out, const uint32_t v)
        {
            const char bytes[4]{
                static_cast<char>(v & 0xFFU),
                static_cast<char>((v >> 8U) & 0xFFU),
                static_cast<char>((v >> 16U) & 0xFFU),
                static_cast<char>((v >> 24U) & 0xFFU)
            };
            out.write(bytes, 4);
        }

        [[nodiscard]] bool readSpanU32(
            const std::string_view buf,
            size_t& pos,
            uint32_t& out) noexcept
        {
            if ((buf.size() - pos) < 4ULL) return false;
            const auto* b{ reinterpret_cast<const uint8_t*>(buf.data() + pos) };
            out = static_cast<uint32_t>(b[0]) |
                  (static_cast<uint32_t>(b[1]) << 8U) |
                  (static_cast<uint32_t>(b[2]) << 16U) |
                  (static_cast<uint32_t>(b[3]) << 24U);
            pos += 4ULL;
            return true;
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
            std::filesystem::path normFsPath{ std::filesystem::path{ path }.lexically_normal() };
            std::string cleanPath{ normFsPath.generic_string() };
            while (cleanPath.starts_with("./")) cleanPath.erase(0ULL, 2ULL);
            if (cleanPath.empty()) cleanPath = path;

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
        , m_historyPath(historyPath.empty() ? (m_configPath.parent_path() / kDefaultHistoryFileName) : std::move(historyPath))
        , m_lastSaveTime(std::chrono::steady_clock::now())
    {
    }

    bool Session::save(const Compositor& compositor)
    {
        std::ofstream out{ m_configPath, std::ios::binary | std::ios::trunc };
        if (!out.is_open()) return false;

        out << "# Spectre Session Configuration\n";
        out << "version=1\n";
        out << "active_workspace=" << compositor.m_activeWorkspaceIndex << "\n";
        out << "swap_caps_esc=" << (m_swapCapsEsc ? "1" : "0") << "\n";

        for (size_t wsIdx{ 0ULL }; wsIdx < compositor.m_workspaces.size(); ++wsIdx)
        {
            const Workspace& ws{ *compositor.m_workspaces[wsIdx] };
            out << "\n[workspace]\n";
            out << "dir=" << ws.activeDirectory() << "\n";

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
                    parseTagEntry(compositor, key, val, result.m_warnings);
                    break;
            }
        }

        for (size_t wsIdx{ 0ULL }; wsIdx < layoutTokensPerWs.size() && wsIdx < compositor.m_workspaces.size(); ++wsIdx)
        {
            if (!layoutTokensPerWs[wsIdx].empty() && compositor.m_workspaces[wsIdx])
            {
                restoreWorkspaceLayout(*compositor.m_workspaces[wsIdx], layoutTokensPerWs[wsIdx], result.m_warnings);
            }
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

    bool Session::saveHistory(const Compositor& compositor) const
    {
        std::ofstream out{ m_historyPath, std::ios::binary | std::ios::trunc };
        if (!out.is_open()) return false;

        std::vector<std::pair<uint32_t, std::string>> serializedBlocks{};
        serializedBlocks.reserve(compositor.m_workspaces.size());

        for (size_t wsIdx{ 0ULL }; wsIdx < compositor.m_workspaces.size(); ++wsIdx)
        {
            const Workspace& ws{ *compositor.m_workspaces[wsIdx] };
            const HistoryGraph& hist{ ws.m_history };
            // Skip workspaces that only contain the global commit root + unmodified file roots
            if (hist.m_files.empty() || hist.m_nodes.size() <= (hist.m_files.size() + 1ULL)) continue;

            serializedBlocks.emplace_back(static_cast<uint32_t>(wsIdx), hist.serializeHistoryLog());
        }

        if (!serializedBlocks.empty())
        {
            out.write(kSessionHistoryMagic.data(), static_cast<std::streamsize>(kSessionHistoryMagic.size()));
            writeStreamU32(out, static_cast<uint32_t>(serializedBlocks.size()));

            for (const auto& [wsIdx, blob] : serializedBlocks)
            {
                writeStreamU32(out, wsIdx);
                writeStreamU32(out, static_cast<uint32_t>(blob.size()));
                out.write(blob.data(), static_cast<std::streamsize>(blob.size()));
            }
        }

        out.flush();
        return out.good();
    }

    void Session::loadHistory(Compositor& compositor, std::vector<std::string>& warnings) const
    {
        std::error_code ec{};
        if (!std::filesystem::exists(m_historyPath, ec) || ec) return;

        std::ifstream in{ m_historyPath, std::ios::binary };
        if (!in.is_open()) return;

        const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (content.empty()) return;

        const std::string_view view{ content };
        if (view.size() < (kSessionHistoryMagic.size() + 4ULL) ||
            !view.starts_with(kSessionHistoryMagic))
        {
            warnings.push_back("Corrupt history in " + m_historyPath.string() + "; discarded.");
            return;
        }

        size_t pos{ kSessionHistoryMagic.size() };
        uint32_t blockCount{ 0U };
        if (!readSpanU32(view, pos, blockCount) || blockCount > kMaxHistoryWorkspaces)
        {
            warnings.push_back("Corrupt history in " + m_historyPath.string() + "; discarded.");
            return;
        }

        for (uint32_t i{ 0U }; i < blockCount; ++i)
        {
            uint32_t wsIdx{ 0U };
            uint32_t blockLen{ 0U };
            if (!readSpanU32(view, pos, wsIdx) ||
                !readSpanU32(view, pos, blockLen) ||
                blockLen > (view.size() - pos))
            {
                warnings.push_back("Corrupt history in " + m_historyPath.string() + "; discarded.");
                return;
            }

            const std::string_view block{ view.substr(pos, blockLen) };
            pos += blockLen;

            if (wsIdx >= compositor.m_workspaces.size() || !compositor.m_workspaces[wsIdx]) continue;

            Workspace& ws{ *compositor.m_workspaces[wsIdx] };
            HistoryGraph staged{ "", ws.m_history.m_baseResolver };
            if (!staged.deserializeHistoryLog(block))
            {
                warnings.push_back(
                    "Corrupt history in " + m_historyPath.string() +
                    " for workspace " + std::to_string(wsIdx) + "; discarded.");
                continue;
            }

            // If jj commit moved externally since last session, reset history onto the live base commit
            const std::string liveBase{ ws.m_jjClient.getBaseCommitId().value_or(staged.m_baseCommitId) };
            if (!staged.m_baseCommitId.empty() && !liveBase.empty() && staged.m_baseCommitId != liveBase)
            {
                warnings.push_back("jj base commit changed since last session; history reset.");
                ws.m_history.resetForNewCommit(liveBase);
                continue;
            }

            ws.m_history = std::move(staged);
            for (const Buffer* buf : ws.m_openBuffers)
            {
                if (!buf || isVirtualHelpPath(buf->m_filePath) || buf->m_filePath.empty()) continue;
                const std::string fileKey{ ws.historyKeyFor(*buf) };
                if (!ws.m_history.subtreeFor(fileKey))
                {
                    ws.anchorBufferHistory(*buf, true);
                }
                else
                {
                    ws.m_history.syncExternalChanges(
                        fileKey,
                        buf->m_data.toString(),
                        std::filesystem::path{ buf->m_filePath });
                }
            }
        }

        if (pos != view.size())
        {
            warnings.push_back("Corrupt history in " + m_historyPath.string() + "; discarded.");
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
