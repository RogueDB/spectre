#include "compositor/compositor.h"
#include <cerrno>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

#include <algorithm>
#include <charconv>
#include <cstring>
#include <utf8proc.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "actor/movement.h"
#include "document/appearance.h"
#include "view/graph_menu_view.h"
#include "view/menu_view.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] bool shouldSkipAnalysisDir(const std::string_view name) noexcept
        {
            return name == ".git" || name == ".jj" || name == ".spectre" ||
                   name == "node_modules" || name == "build" || name == "out" ||
                   name.starts_with("bazel-");
        }

        [[nodiscard]] bool readFileNormalized(const std::filesystem::path& path, std::string& out)
        {
            std::error_code ec{};
            const uint64_t size{ std::filesystem::file_size(path, ec) };
            if (ec) return false;

            std::ifstream in{ path, std::ios::binary };
            if (!in.is_open()) return false;

            out.resize(static_cast<size_t>(size));
            if (size > 0ULL)
            {
                in.read(out.data(), static_cast<std::streamsize>(size));
                out.resize(static_cast<size_t>(in.gcount()));
            }
            std::erase(out, '\r');
            return true;
        }

        [[nodiscard]] FileAnalysisResult analyzeSourceWithParser(
            TSParser* parser,
            const std::string_view filePath,
            const std::string_view source,
            const TSLanguage* language,
            const AnalysisConfig& config)
        {
            if (!parser || !language) return FileAnalysisResult{ std::string{ filePath } };
            ts_parser_set_language(parser, language);
            TSTree* tree{ ts_parser_parse_string(parser, nullptr, source.data(), static_cast<uint32_t>(source.size())) };
            FileAnalysisResult result{ analyzeSyntaxTree(filePath, source, tree, config) };
            if (tree) ts_tree_delete(tree);
            return result;
        }

        [[nodiscard]] inline char32_t sanitizeTerminalCodepoint(const char32_t cp) noexcept
        {
            // Replace C0 controls (0x00..0x1F), DEL (0x7F), C1 controls (0x80..0x9F), surrogates, & out-of-range
            if (cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU) ||
                (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU)
            {
                return 0xFFFDU;
            }

            if (cp < 0x7FU)
            {
                return cp; // Printable ASCII 0x20..0x7E
            }

            // Replace Unicode noncharacters (U+FDD0..U+FDEF and U+*FFFE / U+*FFFF)
            if ((cp >= 0xFDD0U && cp <= 0xFDEFU) || (cp & 0xFFFEU) == 0xFFFEU)
            {
                return 0xFFFDU;
            }

            const auto cat{ utf8proc_category(static_cast<utf8proc_int32_t>(cp)) };
            switch (cat)
            {
                case UTF8PROC_CATEGORY_CC: // Control
                case UTF8PROC_CATEGORY_CF: // Format (ZWSP, soft hyphen, BiDi overrides, BOM, tags)
                case UTF8PROC_CATEGORY_CS: // Surrogate
                case UTF8PROC_CATEGORY_CN: // Unassigned
                case UTF8PROC_CATEGORY_MN: // Nonspacing combining mark (0-width)
                case UTF8PROC_CATEGORY_MC: // Spacing combining mark
                case UTF8PROC_CATEGORY_ME: // Enclosing mark
                case UTF8PROC_CATEGORY_ZL: // Line separator (U+2028)
                case UTF8PROC_CATEGORY_ZP: // Paragraph separator (U+2029)
                    return 0xFFFDU;
                default:
                    break;
            }

            if (utf8proc_charwidth(static_cast<utf8proc_int32_t>(cp)) <= 0)
            {
                return 0xFFFDU;
            }

            return cp;
        }

        [[nodiscard]] inline size_t encodeUtf8(char32_t codepoint, char out[4]) noexcept
        {
            if ((codepoint >= 0xD800U && codepoint <= 0xDFFFU) || codepoint > 0x10FFFFU)
            {
                codepoint = 0xFFFDU;
            }

            if (codepoint <= 0x7FU)
            {
                out[0] = static_cast<char>(codepoint);
                return 1ULL;
            }
            if (codepoint <= 0x7FFU)
            {
                out[0] = static_cast<char>(0xC0U | ((codepoint >> 6U) & 0x1FU));
                out[1] = static_cast<char>(0x80U | (codepoint & 0x3FU));
                return 2ULL;
            }
            if (codepoint <= 0xFFFFU)
            {
                out[0] = static_cast<char>(0xE0U | ((codepoint >> 12U) & 0x0FU));
                out[1] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
                out[2] = static_cast<char>(0x80U | (codepoint & 0x3FU));
                return 3ULL;
            }

            out[0] = static_cast<char>(0xF0U | ((codepoint >> 18U) & 0x07U));
            out[1] = static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU));
            out[2] = static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU));
            out[3] = static_cast<char>(0x80U | (codepoint & 0x3FU));
            return 4ULL;
        }

        inline void writeToTerminalFd(const int32_t fd, const char* data, const size_t size) noexcept
        {
            if (size == 0ULL) return;
#ifdef _WIN32
            if (fd == STDOUT_FILENO)
            {
                HANDLE hOut{ GetStdHandle(STD_OUTPUT_HANDLE) };
                if (hOut != INVALID_HANDLE_VALUE && hOut != nullptr)
                {
                    size_t totalWritten{ 0ULL };
                    while (totalWritten < size)
                    {
                        const size_t remaining{ size - totalWritten };
                        const DWORD chunk{ static_cast<DWORD>(remaining > 32768ULL ? 32768ULL : remaining) };
                        DWORD written{ 0 };
                        if (!WriteFile(hOut, data + totalWritten, chunk, &written, nullptr) || written == 0)
                        {
                            break;
                        }
                        totalWritten += static_cast<size_t>(written);
                    }
                    return;
                }
            }
            _write(fd, data, static_cast<unsigned int>(size));
#else
            size_t totalWritten{ 0ULL };
            while (totalWritten < size)
            {
                const ssize_t n{ ::write(fd, data + totalWritten, size - totalWritten) };
                if (n < 0)
                {
                    if (errno == EINTR || errno == EAGAIN) continue;
                    break;
                }
                if (n == 0) break;
                totalWritten += static_cast<size_t>(n);
            }
#endif
        }

        void applyActiveCursorColor(
            const Workspace& workspace,
            const Mode mode,
            ViewBuffer& physicalBack,
            const uint32_t screenCols,
            const uint32_t screenRows) noexcept
        {
            const Window& win{ workspace.getActiveWindow() };
            const uint32_t headerRows{ win.m_showHeader ? 1U : 0U };
            if (win.m_width <= win.m_gutterWidth || win.m_height <= headerRows ||
                screenCols == 0U || screenRows == 0U)
            {
                return;
            }

            const Buffer& doc{ win.getDocument() };
            const size_t clampedCursor{ std::min(win.m_cursorIndex, doc.m_data.logicalSize()) };

            uint32_t visualRow{ 0U };
            uint32_t visualCol{ 0U };
            win.getCursorVisualPosition(clampedCursor, visualRow, visualCol);

            if (visualRow < win.m_scrollOffset) return;

            const uint32_t displayRow{ visualRow - win.m_scrollOffset };
            const uint32_t textHeight{ win.getTextHeight() };
            if (displayRow >= textHeight) return;

            const uint32_t usableWidth{ win.getTextWidth() };
            if (usableWidth == 0U) return;

            const uint32_t winRow{ headerRows + displayRow };
            const uint32_t winCol{ win.m_gutterWidth + std::min(visualCol, usableWidth - 1U) };
            const uint32_t screenRow{ win.m_y + winRow };
            const uint32_t screenCol{ win.m_x + winCol };
            if (screenRow >= screenRows || screenCol >= screenCols) return;

            // Do not paint cursor highlight through an overlay popup covering this screen cell
            for (const Window& overlay : workspace.m_overlays)
            {
                if (overlay.m_depth > win.m_depth &&
                    overlay.m_width > 0U && overlay.m_height > 0U &&
                    screenCol >= overlay.m_x && screenCol < (overlay.m_x + overlay.m_width) &&
                    screenRow >= overlay.m_y && screenRow < (overlay.m_y + overlay.m_height))
                {
                    return;
                }
            }

            const uint32_t idx{ (screenRow * screenCols) + screenCol };
            if (idx < physicalBack.m_background.size() && idx < physicalBack.m_foreground.size())
            {
                uint32_t cursorBg{ ACCENT_YELLOW };
                if (mode == Mode::Insert) cursorBg = ACCENT_GREEN;
                else if (mode == Mode::MultiCursor) cursorBg = FOREGROUND;

                physicalBack.m_background[idx] = cursorBg;
                physicalBack.m_foreground[idx] = BACKGROUND;
            }
        }
    } // namespace

    Compositor::~Compositor()
    {
        stopAsyncRepoAnalysis();
    }

    void Compositor::stopAsyncRepoAnalysis()
    {
        m_analysisCancel.store(true, std::memory_order_release);
        if (m_analysisThread.joinable())
        {
            m_analysisThread.join();
        }
        m_analysisRunning.store(false, std::memory_order_release);
    }

    void Compositor::startAsyncRepoAnalysis()
    {
        startAsyncRepoAnalysis(Workspace::resolveTreeSitterLanguageForPath);
    }

    void Compositor::startAsyncRepoAnalysis(LanguageResolver resolveLanguage)
    {
        if (!resolveLanguage || m_workspaces.empty()) return;
        if (m_analysisRunning.load(std::memory_order_acquire)) return;

        if (m_analysisThread.joinable())
        {
            m_analysisThread.join();
        }

        const std::string rootDir{ getActiveWorkspace().activeDirectory() };
        if (rootDir.empty()) return;

        // Snapshot open buffers on the main thread so the worker never touches live GapBuffers
        std::unordered_map<std::string, std::string> openSnapshots{};
        for (const auto& wsPtr : m_workspaces)
        {
            if (!wsPtr) continue;
            for (const Buffer* buf : wsPtr->m_openBuffers)
            {
                if (!buf || buf->m_filePath.empty()) continue;
                const std::string key{ normalizeRelativePath(buf->m_filePath, rootDir) };
                if (!key.empty()) openSnapshots.emplace(key, buf->m_data.toString());
            }
        }

        const AnalysisConfig configCopy{ m_repoAnalysis.m_config };
        m_repoAnalysis.m_dirty = false;
        m_analysisCancel.store(false, std::memory_order_release);
        m_analysisRunning.store(true, std::memory_order_release);

        m_analysisThread = std::thread(
            [this,
             rootDir,
             configCopy,
             resolver = std::move(resolveLanguage),
             snapshots = std::move(openSnapshots)]()
            {
                std::vector<FileAnalysisResult> fileResults{};
                std::unordered_set<std::string> analyzedKeys{};
                TSParser* parser{ ts_parser_new() };

                std::error_code ec{};
                const std::filesystem::path rootPath{ rootDir };
                if (std::filesystem::exists(rootPath, ec) && !ec)
                {
                    std::filesystem::recursive_directory_iterator it{
                        rootPath,
                        std::filesystem::directory_options::skip_permission_denied,
                        ec
                    };
                    const std::filesystem::recursive_directory_iterator end{};

                    for (; !ec && it != end && !m_analysisCancel.load(std::memory_order_acquire); it.increment(ec))
                    {
                        const std::filesystem::path entryPath{ it->path() };
                        if (it->is_directory(ec))
                        {
                            if (shouldSkipAnalysisDir(entryPath.filename().string()))
                            {
                                it.disable_recursion_pending();
                            }
                            continue;
                        }
                        if (!it->is_regular_file(ec)) continue;

                        const std::string key{ normalizeRelativePath(entryPath.string(), rootDir) };
                        if (key.empty() || !analyzedKeys.insert(key).second) continue;

                        const TSLanguage* lang{ resolver(key) };
                        if (!lang) continue;

                        if (const auto openIt{ snapshots.find(key) }; openIt != snapshots.end())
                        {
                            fileResults.push_back(analyzeSourceWithParser(parser, key, openIt->second, lang, configCopy));
                        }
                        else
                        {
                            std::string diskText{};
                            if (readFileNormalized(entryPath, diskText))
                            {
                                fileResults.push_back(analyzeSourceWithParser(parser, key, diskText, lang, configCopy));
                            }
                        }
                    }
                }

                for (const auto& [key, text] : snapshots)
                {
                    if (m_analysisCancel.load(std::memory_order_acquire)) break;
                    if (!analyzedKeys.insert(key).second) continue;
                    const TSLanguage* lang{ resolver(key) };
                    if (!lang) continue;
                    fileResults.push_back(analyzeSourceWithParser(parser, key, text, lang, configCopy));
                }

                if (parser) ts_parser_delete(parser);

                if (!m_analysisCancel.load(std::memory_order_acquire))
                {
                    RepoAnalysisResult aggregated{ aggregateRepoAnalysis(std::move(fileResults), configCopy) };
                    std::lock_guard lock{ m_analysisMutex };
                    m_completedAnalysis = PendingAnalysisResult{ rootDir, std::move(aggregated) };
                }

                m_analysisRunning.store(false, std::memory_order_release);
            });
    }

    bool Compositor::pollAsyncRepoAnalysis()
    {
        std::optional<PendingAnalysisResult> ready{};
        {
            std::lock_guard lock{ m_analysisMutex };
            if (!m_completedAnalysis.has_value()) return false;
            ready = std::move(m_completedAnalysis);
            m_completedAnalysis.reset();
        }

        m_repoAnalysis.setResult(ready->m_rootDir, std::move(ready->m_result));
        return true;
    }

    bool Compositor::refreshRepoAnalysis()
    {
        return refreshRepoAnalysis(Workspace::resolveTreeSitterLanguageForPath);
    }

    bool Compositor::refreshRepoAnalysis(const LanguageResolver& resolveLanguage)
    {
        if (!resolveLanguage || m_workspaces.empty()) return false;

        const Workspace& activeWs{ getActiveWorkspace() };
        const std::string rootDir{ activeWs.activeDirectory() };
        if (rootDir.empty()) return false;

        std::error_code ec{};
        const std::filesystem::path rootPath{ rootDir };
        if (!std::filesystem::exists(rootPath, ec) || ec) return false;

        TSParser* parser{ ts_parser_new() };
        if (!parser) return false;

        // Index open buffers so live edits override disk contents
        std::unordered_map<std::string, const Buffer*> openByKey{};
        for (const auto& wsPtr : m_workspaces)
        {
            if (!wsPtr) continue;
            for (const Buffer* buf : wsPtr->m_openBuffers)
            {
                if (!buf || buf->m_filePath.empty()) continue;
                const std::string key{ normalizeRelativePath(buf->m_filePath, rootDir) };
                if (!key.empty()) openByKey.emplace(key, buf);
            }
        }

        std::vector<FileAnalysisResult> fileResults{};
        std::unordered_set<std::string> analyzedKeys{};

        std::filesystem::recursive_directory_iterator it{
            rootPath,
            std::filesystem::directory_options::skip_permission_denied,
            ec
        };
        const std::filesystem::recursive_directory_iterator end{};

        for (; !ec && it != end; it.increment(ec))
        {
            const std::filesystem::path entryPath{ it->path() };
            if (it->is_directory(ec))
            {
                if (shouldSkipAnalysisDir(entryPath.filename().string()))
                {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!it->is_regular_file(ec)) continue;

            const std::string key{ normalizeRelativePath(entryPath.string(), rootDir) };
            if (key.empty() || !analyzedKeys.insert(key).second) continue;

            const TSLanguage* lang{ resolveLanguage(key) };
            if (!lang) continue;

            if (const auto openIt{ openByKey.find(key) }; openIt != openByKey.end())
            {
                const std::string text{ openIt->second->m_data.toString() };
                fileResults.push_back(analyzeSourceWithParser(parser, key, text, lang, m_repoAnalysis.m_config));
            }
            else
            {
                std::string diskText{};
                if (readFileNormalized(entryPath, diskText))
                {
                    fileResults.push_back(analyzeSourceWithParser(parser, key, diskText, lang, m_repoAnalysis.m_config));
                }
            }
        }

        // Also include any open buffers outside the walked tree
        for (const auto& [key, buf] : openByKey)
        {
            if (!analyzedKeys.insert(key).second) continue;
            const TSLanguage* lang{ resolveLanguage(key) };
            if (!lang) continue;
            const std::string text{ buf->m_data.toString() };
            fileResults.push_back(analyzeSourceWithParser(parser, key, text, lang, m_repoAnalysis.m_config));
        }

        ts_parser_delete(parser);

        // Stage the full result before swapping so previous state is never invalidated mid-pass
        RepoAnalysisResult nextResult{ aggregateRepoAnalysis(std::move(fileResults), m_repoAnalysis.m_config) };
        m_repoAnalysis.setResult(rootDir, std::move(nextResult));
        return true;
    }

    Compositor::Compositor(const int32_t outputFd, const std::string_view initialDirectory)
        : m_outputFd(outputFd)
    {
        Workspace& ws{ *m_workspaces.emplace_back(std::make_unique<Workspace>(initialDirectory)) };
        ws.attachUser(&m_user);
        ws.attachRepoAnalysis(&m_repoAnalysis);
        m_activeWorkspaceIndex = 0ULL;
    }

    Workspace& Compositor::addWorkspace(const std::string_view workingDirectory, const std::string_view name)
    {
        Workspace& ws{ *m_workspaces.emplace_back(std::make_unique<Workspace>(workingDirectory)) };
        if (!name.empty()) ws.setName(name);
        ws.attachRepoAnalysis(&m_repoAnalysis);
        if (m_rows > 0U && m_columns > 0U)
        {
            ws.calculateLayout(0U, contentTopRow(), m_columns, contentHeight());
        }
        return ws;
    }

    bool Compositor::setActiveWorkspace(const size_t index) noexcept
    {
        if (index >= m_workspaces.size()) return false;
        if (index == m_activeWorkspaceIndex) return true;

        Window& prevWin{ m_workspaces[m_activeWorkspaceIndex]->getActiveWindow() };
        if (m_user.m_mode == Mode::MultiCursor)
        {
            prevWin.m_isMultiCursorMode = false;
            prevWin.snapToFirstCursor();
            m_user.m_mode = Mode::Normal;
        }
        else if (m_user.m_mode == Mode::Visual)
        {
            prevWin.exitVisualMode();
            m_user.m_mode = Mode::Normal;
        }

        m_workspaces[m_activeWorkspaceIndex]->attachUser(nullptr);
        m_previousWorkspaceIndex = m_activeWorkspaceIndex;
        m_activeWorkspaceIndex = index;
        m_workspaces[m_activeWorkspaceIndex]->attachUser(&m_user);

        if (m_repoAnalysis.m_rootDirectory != m_workspaces[m_activeWorkspaceIndex]->activeDirectory())
        {
            invalidateRepoAnalysis();
        }
        return true;
    }

    bool Compositor::switchToWorkspaceNumber(const size_t oneBasedNumber) noexcept
    {
        if (oneBasedNumber == 0ULL || oneBasedNumber > m_workspaces.size()) return false;
        return setActiveWorkspace(oneBasedNumber - 1ULL);
    }

    bool Compositor::togglePreviousWorkspace() noexcept
    {
        if (m_workspaces.size() <= 1ULL) return false;
        if (m_previousWorkspaceIndex < m_workspaces.size() &&
            m_previousWorkspaceIndex != m_activeWorkspaceIndex)
        {
            return setActiveWorkspace(m_previousWorkspaceIndex);
        }
        return setActiveWorkspace((m_activeWorkspaceIndex + 1ULL) % m_workspaces.size());
    }

    bool Compositor::cycleWorkspace(const int32_t delta) noexcept
    {
        if (m_workspaces.size() <= 1ULL || delta == 0) return false;
        const int64_t count{ static_cast<int64_t>(m_workspaces.size()) };
        const int64_t raw{ (static_cast<int64_t>(m_activeWorkspaceIndex) + static_cast<int64_t>(delta)) % count };
        const size_t next{ static_cast<size_t>((raw < 0LL) ? (raw + count) : raw) };
        return setActiveWorkspace(next);
    }

    bool Compositor::renameActiveWorkspace(const std::string_view newName)
    {
        if (m_workspaces.empty()) return false;
        getActiveWorkspace().setName(newName);
        return true;
    }

    bool Compositor::removeWorkspace(const size_t index)
    {
        if (m_workspaces.size() <= 1ULL || index >= m_workspaces.size()) return false;

        m_workspaces[index]->autoSaveAllBuffers();

        Workspace* prevActive{ m_workspaces[m_activeWorkspaceIndex].get() };
        if (index == m_activeWorkspaceIndex &&
            (m_user.m_mode == Mode::MultiCursor || m_user.m_mode == Mode::Visual))
        {
            m_user.m_mode = Mode::Normal;
        }

		if (m_workspaces[index])
        {
            m_agentManagers.erase(m_workspaces[index].get());
        }
        m_workspaces.erase(m_workspaces.begin() + static_cast<std::ptrdiff_t>(index));
        if (m_activeWorkspaceIndex >= m_workspaces.size())
        {
            m_activeWorkspaceIndex = m_workspaces.size() - 1ULL;
        }
        if (index < m_previousWorkspaceIndex)
        {
            --m_previousWorkspaceIndex;
        }
        if (m_previousWorkspaceIndex >= m_workspaces.size())
        {
            m_previousWorkspaceIndex = m_activeWorkspaceIndex;
        }

        Workspace* nextActive{ m_workspaces[m_activeWorkspaceIndex].get() };
        if (prevActive != nextActive)
        {
            for (const auto& wsPtr : m_workspaces)
            {
                if (wsPtr.get() == prevActive)
                {
                    Window& prevWin{ prevActive->getActiveWindow() };
                    if (m_user.m_mode == Mode::MultiCursor)
                    {
                        prevWin.m_isMultiCursorMode = false;
                        prevWin.snapToFirstCursor();
                        m_user.m_mode = Mode::Normal;
                    }
                    else if (m_user.m_mode == Mode::Visual)
                    {
                        prevWin.exitVisualMode();
                        m_user.m_mode = Mode::Normal;
                    }
                    prevActive->attachUser(nullptr);
                    break;
                }
            }
        }
        nextActive->attachUser(&m_user);
        if (m_repoAnalysis.m_rootDirectory != m_workspaces[m_activeWorkspaceIndex]->activeDirectory())
        {
            invalidateRepoAnalysis();
        }
        return true;
    }

    bool Compositor::closeActiveWorkspace()
    {
        return removeWorkspace(m_activeWorkspaceIndex);
    }

    void Compositor::renderWorkspaceBar()
    {
        if (m_rows <= kWorkspaceBarHeight || m_columns == 0U || m_workspaces.empty()) return;

        auto putCell = [&](const uint32_t col, const char32_t cp, const uint32_t fg, const uint32_t bg, const bool bold) noexcept
        {
            if (col >= m_columns) return;
            const uint32_t idx{ getPhysicalIndex(0U, col) };
            if (idx >= m_physicalBack.m_codepoints.size()) return;

            m_physicalBack.m_codepoints[idx] = cp;
            m_physicalBack.m_foreground[idx] = fg;
            m_physicalBack.m_background[idx] = bg;

            const size_t word{ static_cast<size_t>(idx) >> 6ULL };
            const uint64_t bit{ 1ULL << (idx & 63U) };
            if (word < m_physicalBack.m_bold.size())
            {
                if (bold) m_physicalBack.m_bold[word] |= bit;
                else m_physicalBack.m_bold[word] &= ~bit;
            }
            if (word < m_physicalBack.m_italic.size()) m_physicalBack.m_italic[word] &= ~bit;
            if (word < m_physicalBack.m_underline.size()) m_physicalBack.m_underline[word] &= ~bit;
        };

        auto decodeCodepoints = [](const std::string_view text) -> std::vector<char32_t>
        {
            std::vector<char32_t> out{};
            out.reserve(text.size());
            const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(text.data()) };
            utf8proc_ssize_t remaining{ static_cast<utf8proc_ssize_t>(text.size()) };
            while (remaining > 0)
            {
                utf8proc_int32_t cp{ 0 };
                const utf8proc_ssize_t n{ utf8proc_iterate(ptr, remaining, &cp) };
                if (n <= 0)
                {
                    out.push_back(U'?');
                    ++ptr;
                    --remaining;
                }
                else
                {
                    out.push_back(static_cast<char32_t>(cp));
                    ptr += n;
                    remaining -= n;
                }
            }
            return out;
        };

        auto resolveAbsoluteDir = [](const std::string_view rawDir) -> std::string
        {
            std::error_code ec{};
            std::filesystem::path p{ rawDir.empty() ? "." : rawDir };
            if (p.is_relative())
            {
                const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
                if (!ec && !cwd.empty()) p = cwd / p;
            }
            const std::filesystem::path canon{ std::filesystem::weakly_canonical(p, ec) };
            if (!ec && !canon.empty()) return canon.generic_string();

            const std::filesystem::path abs{ std::filesystem::absolute(p, ec) };
            if (!ec && !abs.empty()) return abs.lexically_normal().generic_string();

            return p.lexically_normal().generic_string();
        };

        // 1. Fill top bar background
        for (uint32_t c{ 0U }; c < m_columns; ++c)
        {
            putCell(c, U' ', MUTED_FOREGROUND, BAR_BACKGROUND, false);
        }

        const size_t activeIdx{ std::min(m_activeWorkspaceIndex, m_workspaces.size() - 1UL) };
        const Workspace& activeWs{ *m_workspaces[activeIdx] };

        // 2. Left-aligned active workspace: "[#] - [optional: name] - [absolute directory]"
        const std::string activeBadge{ " [" + std::to_string(activeIdx + 1ULL) + "]" };
        const std::string& optName{ activeWs.name() };
        const std::string absDir{ resolveAbsoluteDir(activeWs.activeDirectory()) };

        std::string leftPrefix{ activeBadge };
        if (!optName.empty())
        {
            leftPrefix += " - " + optName;
        }
        leftPrefix += " - ";

        const std::vector<char32_t> prefixCps{ decodeCodepoints(leftPrefix) };
        const std::vector<char32_t> dirCps{ decodeCodepoints(absDir + " ") };

        uint32_t leftCol{ 0U };
        for (const char32_t cp : prefixCps)
        {
            if (leftCol >= m_columns) break;
            putCell(leftCol++, cp, ACCENT_GREEN, BAR_BACKGROUND, true);
        }
        for (const char32_t cp : dirCps)
        {
            if (leftCol >= m_columns) break;
            putCell(leftCol++, cp, FOREGROUND, BAR_BACKGROUND, false);
        }

        // 3. Right-aligned other workspaces: comma-delineated "[#] - [optional: name]"
        if (m_workspaces.size() <= 1ULL || (leftCol + 2U) >= m_columns) return;

        std::string rightText{};
        for (size_t i{ 0ULL }; i < m_workspaces.size(); ++i)
        {
            if (i == activeIdx || !m_workspaces[i]) continue;
            if (!rightText.empty()) rightText += ", ";

            rightText += "[" + std::to_string(i + 1ULL) + "]";
            if (!m_workspaces[i]->name().empty())
            {
                rightText += " - " + m_workspaces[i]->name();
            }
        }
        if (rightText.empty()) return;
        rightText += " ";

        const std::vector<char32_t> rightCps{ decodeCodepoints(rightText) };
        const uint32_t availCols{ m_columns - leftCol - 1U };
        if (availCols == 0U) return;

        if (rightCps.size() <= availCols)
        {
            uint32_t col{ m_columns - static_cast<uint32_t>(rightCps.size()) };
            for (const char32_t cp : rightCps)
            {
                putCell(col++, cp, MUTED_FOREGROUND, BAR_BACKGROUND, false);
            }
        }
        else if (availCols > 3U)
        {
            // Truncate from the left with "..." if inactive workspace list overflows remaining width
            uint32_t col{ m_columns - availCols };
            putCell(col++, U'.', MUTED_FOREGROUND, BAR_BACKGROUND, false);
            putCell(col++, U'.', MUTED_FOREGROUND, BAR_BACKGROUND, false);
            putCell(col++, U'.', MUTED_FOREGROUND, BAR_BACKGROUND, false);
            const size_t tailCount{ static_cast<size_t>(availCols - 3U) };
            const size_t startIdx{ rightCps.size() - tailCount };
            for (size_t k{ startIdx }; k < rightCps.size(); ++k)
            {
                putCell(col++, rightCps[k], MUTED_FOREGROUND, BAR_BACKGROUND, false);
            }
        }
    }

    Agent& Compositor::addAgent(const std::string_view name)
    {
        Agent& agent{ m_agents.emplace_back() };
        agent.m_id = static_cast<uint32_t>(m_agents.size());
        agent.m_name = std::string(name);
        return agent;
    }

    void Compositor::clear(const uint32_t backgroundColor)
    {
        m_physicalBack.clear(backgroundColor);
    }

    void Compositor::compositeAndPresent()
    {
        if (m_rows == 0U || m_columns == 0U || m_workspaces.empty()) return;

        const Workspace& activeWorkspace{ getActiveWorkspace() };

        std::vector<const Window*> renderList;
        activeWorkspace.getWindowsSortedByZ(renderList);

        bool separatorsRendered{ false };

        for (const Window* window : renderList)
        {
            if (window->m_width == 0U || window->m_height == 0U) continue;

            if (!separatorsRendered && window->m_depth > 0U)
            {
                activeWorkspace.renderSeparators(m_physicalBack, m_columns, m_rows);
                separatorsRendered = true;
            }

            for (uint32_t row{ 0U }; row < window->m_height; ++row)
            {
                const uint32_t absoluteRow{ window->m_y + row };
                if (absoluteRow >= m_rows) break;

                for (uint32_t column{ 0U }; column < window->m_width; ++column)
                {
                    const uint32_t absoluteColumn{ window->m_x + column };
                    if (absoluteColumn >= m_columns) break;

                    const uint32_t localIndex{ window->getLocalIndex(row, column) };
                    if (localIndex >= window->m_back.m_codepoints.size()) continue;

                    const uint32_t physIndex{ getPhysicalIndex(absoluteRow, absoluteColumn) };

                    m_physicalBack.m_codepoints[physIndex] = window->m_back.m_codepoints[localIndex];
                    m_physicalBack.m_foreground[physIndex] = window->m_back.m_foreground[localIndex];
                    m_physicalBack.m_background[physIndex] = window->m_back.m_background[localIndex];

                    const uint64_t lWord{ localIndex >> 6ULL };
                    const uint64_t lBit{ 1ULL << (localIndex & 63U) };
                    const uint64_t pWord{ physIndex >> 6ULL };
                    const uint64_t pBit{ 1ULL << (physIndex & 63U) };

                    if (lWord < window->m_back.m_bold.size() && (window->m_back.m_bold[lWord] & lBit))
                    {
                        m_physicalBack.m_bold[pWord] |= pBit;
                    }
                    else
                    {
                        m_physicalBack.m_bold[pWord] &= ~pBit;
                    }

                    if (lWord < window->m_back.m_italic.size() && (window->m_back.m_italic[lWord] & lBit))
                    {
                        m_physicalBack.m_italic[pWord] |= pBit;
                    }
                    else
                    {
                        m_physicalBack.m_italic[pWord] &= ~pBit;
                    }

                    if (lWord < window->m_back.m_underline.size() && (window->m_back.m_underline[lWord] & lBit))
                    {
                        m_physicalBack.m_underline[pWord] |= pBit;
                    }
                    else
                    {
                        m_physicalBack.m_underline[pWord] &= ~pBit;
                    }
                }
            }
        }

        if (!separatorsRendered)
        {
            activeWorkspace.renderSeparators(m_physicalBack, m_columns, m_rows);
        }

        // Paint row 0 workspace top bar
        renderWorkspaceBar();

        if (!m_graphMenuOpen && !m_activeMenu.isActive() && m_activeMenu.m_model.m_title.empty())
        {
            applyActiveCursorColor(activeWorkspace, m_user.m_mode, m_physicalBack, m_columns, m_rows);
        }

        // Render modal popup (dedicated DAG graph menu or standard menu) over all windows and split borders
        if (m_graphMenuOpen)
        {
            renderGraphMenu(m_graphMenu, m_physicalBack, m_columns, m_rows);
        }
        else if (m_activeMenu.isActive() || !m_activeMenu.m_model.m_title.empty())
        {
            renderMenu(m_activeMenu.m_model, m_physicalBack, m_columns, m_rows);
        }

        flushToTerminal();
    }

    void Compositor::resize(const uint32_t newRows, const uint32_t newColumns)
    {
        if (m_rows == newRows && m_columns == newColumns) return;

        m_rows = newRows;
        m_columns = newColumns;

        const uint32_t totalCells{ m_rows * m_columns };
        m_physicalFront.resize(totalCells);
        m_physicalBack.resize(totalCells);

        std::fill(m_physicalFront.m_codepoints.begin(), m_physicalFront.m_codepoints.end(), 0xFFFFFFFFU);
        std::fill(m_physicalFront.m_foreground.begin(), m_physicalFront.m_foreground.end(), 0xFFFFFFFFU);
        std::fill(m_physicalFront.m_background.begin(), m_physicalFront.m_background.end(), 0xFFFFFFFFU);
        std::fill(m_physicalFront.m_bold.begin(), m_physicalFront.m_bold.end(), 0ULL);
        std::fill(m_physicalFront.m_italic.begin(), m_physicalFront.m_italic.end(), 0ULL);
        std::fill(m_physicalFront.m_underline.begin(), m_physicalFront.m_underline.end(), 0ULL);

        // Worst-case cell with explicit CUP + SGR style resets + 24-bit FG/BG + 4-byte UTF-8 is 67 bytes
        const size_t maxFrameBytes{ 512ULL + static_cast<size_t>(totalCells) * 96ULL };
        m_renderBuffer.assign(maxFrameBytes, ' ');

        for (auto& wsPtr : m_workspaces)
        {
            if (wsPtr) wsPtr->calculateLayout(0U, contentTopRow(), m_columns, contentHeight());
        }
    }

    void Compositor::flushToTerminal()
    {
        if (m_rows == 0U || m_columns == 0U || m_renderBuffer.empty()) return;

        const uint64_t totalCells{ static_cast<uint64_t>(m_rows) * static_cast<uint64_t>(m_columns) };
        bool anyCellChanged{ false };

        uint64_t scanIdx{ 0ULL };
#if defined(__AVX2__)
        while (scanIdx + 8ULL <= totalCells)
        {
            const __m256i bCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_codepoints[scanIdx])) };
            const __m256i fCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_codepoints[scanIdx])) };
            const __m256i diffCp{ _mm256_xor_si256(bCp, fCp) };

            const __m256i bForeground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_foreground[scanIdx])) };
            const __m256i fForeground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_foreground[scanIdx])) };
            const __m256i diffForeground{ _mm256_xor_si256(bForeground, fForeground) };

            const __m256i bBackground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_background[scanIdx])) };
            const __m256i fBackground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_background[scanIdx])) };
            const __m256i diffBackground{ _mm256_xor_si256(bBackground, fBackground) };

            const __m256i diffAll{ _mm256_or_si256(_mm256_or_si256(diffCp, diffForeground), diffBackground) };

            const uint64_t wordIndex{ scanIdx >> 6ULL };
            const uint32_t bitOffset{ static_cast<uint32_t>(scanIdx & 63ULL) };

            uint64_t styleDiff{
                (m_physicalBack.m_bold[wordIndex] ^ m_physicalFront.m_bold[wordIndex]) |
                (m_physicalBack.m_italic[wordIndex] ^ m_physicalFront.m_italic[wordIndex]) |
                (m_physicalBack.m_underline[wordIndex] ^ m_physicalFront.m_underline[wordIndex])
            };

            uint64_t mask8{ styleDiff >> bitOffset };
            if (bitOffset > 56U && (wordIndex + 1ULL < m_physicalBack.m_bold.size()))
            {
                const uint64_t nextStyleDiff{
                    (m_physicalBack.m_bold[wordIndex + 1ULL] ^ m_physicalFront.m_bold[wordIndex + 1ULL]) |
                    (m_physicalBack.m_italic[wordIndex + 1ULL] ^ m_physicalFront.m_italic[wordIndex + 1ULL]) |
                    (m_physicalBack.m_underline[wordIndex + 1ULL] ^ m_physicalFront.m_underline[wordIndex + 1ULL])
                };
                mask8 |= (nextStyleDiff << (64U - bitOffset));
            }
            mask8 &= 0xFFULL;

            if (!_mm256_testz_si256(diffAll, diffAll) || mask8 != 0ULL)
            {
                anyCellChanged = true;
                break;
            }
            scanIdx += 8ULL;
        }
#endif
        while (!anyCellChanged && scanIdx < totalCells)
        {
            const uint64_t currentWord{ scanIdx >> 6ULL };
            const uint64_t currentBit{ 1ULL << (scanIdx & 63ULL) };

            if ((m_physicalBack.m_codepoints[scanIdx] != m_physicalFront.m_codepoints[scanIdx]) ||
                (m_physicalBack.m_foreground[scanIdx] != m_physicalFront.m_foreground[scanIdx]) ||
                (m_physicalBack.m_background[scanIdx] != m_physicalFront.m_background[scanIdx]) ||
                ((m_physicalBack.m_bold[currentWord] & currentBit) != (m_physicalFront.m_bold[currentWord] & currentBit)) ||
                ((m_physicalBack.m_italic[currentWord] & currentBit) != (m_physicalFront.m_italic[currentWord] & currentBit)) ||
                ((m_physicalBack.m_underline[currentWord] & currentBit) != (m_physicalFront.m_underline[currentWord] & currentBit)))
            {
                anyCellChanged = true;
                break;
            }
            ++scanIdx;
        }

        if (!anyCellChanged) return;

        char* out{ m_renderBuffer.data() };

        auto writeBytes = [&out](const char* source, const size_t length)
        {
            std::memcpy(out, source, length);
            out += length;
        };

        auto appendUint = [&out](const uint32_t value)
        {
            out = std::to_chars(out, out + 16, value).ptr;
        };

        constexpr char syncStart[]{ "\033[?2026h\033[?7l\033[0m" };
        writeBytes(syncStart, sizeof(syncStart) - 1U);

        // Force explicit 24-bit FG/BG emission after \033[0m so cleared cells never inherit terminal defaults
        uint32_t activeForeground{ 0xFFFFFFFFU };
        uint32_t activeBackground{ 0xFFFFFFFFU };
        bool activeBold{ false };
        bool activeItalic{ false };
        bool activeUnderline{ false };

        int32_t cursorRow{ -1 };
        int32_t cursorCol{ -1 };

        constexpr char32_t kWideTrailSentinel{ 0xFFFFFFFEU };

        auto isWideLeadInBack = [&](const uint64_t cellIdx) noexcept -> bool
        {
            const uint32_t col{ static_cast<uint32_t>(cellIdx % m_columns) };
            if ((col + 1U) >= m_columns || (cellIdx + 1ULL) >= totalCells) return false;

            const char32_t leadCp{ sanitizeTerminalCodepoint(m_physicalBack.m_codepoints[cellIdx]) };
            if (leadCp < 0x80U) return false;

            return utf8proc_charwidth(static_cast<utf8proc_int32_t>(leadCp)) == 2 &&
                   m_physicalBack.m_codepoints[cellIdx + 1ULL] == U' ';
        };

        auto renderCell = [&](const uint32_t index, const uint32_t row, const uint32_t column)
        {
            if (column > 0U && isWideLeadInBack(static_cast<uint64_t>(index) - 1ULL))
            {
                // Trailing half of a 2-column glyph: do not overwrite with ' ', and mark sentinel
                // in m_physicalFront so this cell redraws cleanly once the wide glyph disappears.
                m_physicalFront.m_codepoints[index] = kWideTrailSentinel;
                m_physicalFront.m_foreground[index] = m_physicalBack.m_foreground[index];
                m_physicalFront.m_background[index] = m_physicalBack.m_background[index];
                return;
            }

            if (cursorRow != static_cast<int32_t>(row) || cursorCol != static_cast<int32_t>(column))
            {
                *out++ = '\033'; *out++ = '[';
                appendUint(row + 1U); *out++ = ';';
                appendUint(column + 1U); *out++ = 'H';
                cursorRow = static_cast<int32_t>(row);
                cursorCol = static_cast<int32_t>(column);
            }

            const uint64_t wordIndex{ index >> 6ULL };
            const uint64_t bitMask{ 1ULL << (index & 63U) };

            const bool bBold{ (m_physicalBack.m_bold[wordIndex] & bitMask) != 0ULL };
            if (bBold != activeBold)
            {
                if (bBold) writeBytes("\033[1m", 4);
                else writeBytes("\033[22m", 5);
                activeBold = bBold;
            }

            const bool bItalic{ (m_physicalBack.m_italic[wordIndex] & bitMask) != 0ULL };
            if (bItalic != activeItalic)
            {
                if (bItalic) writeBytes("\033[3m", 4);
                else writeBytes("\033[23m", 5);
                activeItalic = bItalic;
            }

            const bool bUnderline{ (m_physicalBack.m_underline[wordIndex] & bitMask) != 0ULL };
            if (bUnderline != activeUnderline)
            {
                if (bUnderline) writeBytes("\033[4m", 4);
                else writeBytes("\033[24m", 5);
                activeUnderline = bUnderline;
            }

            const uint32_t foreground{ m_physicalBack.m_foreground[index] };
            if (foreground != activeForeground)
            {
                writeBytes("\033[38;2;", 7);
                appendUint((foreground >> 16U) & 0xFFU); *out++ = ';';
                appendUint((foreground >> 8U) & 0xFFU); *out++ = ';';
                appendUint(foreground & 0xFFU); *out++ = 'm';
                activeForeground = foreground;
            }

            const uint32_t background{ m_physicalBack.m_background[index] };
            if (background != activeBackground)
            {
                writeBytes("\033[48;2;", 7);
                appendUint((background >> 16U) & 0xFFU); *out++ = ';';
                appendUint((background >> 8U) & 0xFFU); *out++ = ';';
                appendUint(background & 0xFFU); *out++ = 'm';
                activeBackground = background;
            }

            const char32_t rawCp{ m_physicalBack.m_codepoints[index] };
            const char32_t safeCp{ sanitizeTerminalCodepoint(rawCp) };
            char utf8Buf[4];
            const size_t length{ encodeUtf8(safeCp, utf8Buf) };
            writeBytes(utf8Buf, length);

            if (safeCp >= 0x80U)
            {
                cursorRow = -1;
                cursorCol = -1;
                if (isWideLeadInBack(index))
                {
                    m_physicalFront.m_codepoints[index + 1U] = kWideTrailSentinel;
                }
            }
            else
            {
                cursorCol += 1;
                if (cursorCol >= static_cast<int32_t>(m_columns))
                {
                    cursorRow = -1;
                    cursorCol = -1;
                }
            }

            m_physicalFront.m_codepoints[index] = rawCp;
            m_physicalFront.m_foreground[index] = foreground;
            m_physicalFront.m_background[index] = background;
        };

        uint64_t index{ 0ULL };

#if defined(__AVX2__)
        while (index + 8ULL <= totalCells)
        {
            const __m256i bCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_codepoints[index])) };
            const __m256i fCp{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_codepoints[index])) };
            const __m256i diffCp{ _mm256_xor_si256(bCp, fCp) };

            const __m256i bForeground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_foreground[index])) };
            const __m256i fForeground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_foreground[index])) };
            const __m256i diffForeground{ _mm256_xor_si256(bForeground, fForeground) };

            const __m256i bBackground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalBack.m_background[index])) };
            const __m256i fBackground{ _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&m_physicalFront.m_background[index])) };
            const __m256i diffBackground{ _mm256_xor_si256(bBackground, fBackground) };

            const __m256i diffAll{ _mm256_or_si256(_mm256_or_si256(diffCp, diffForeground), diffBackground) };

            const uint64_t wordIndex{ index >> 6ULL };
            const uint32_t bitOffset{ static_cast<uint32_t>(index & 63ULL) };

            uint64_t styleDiff{
                (m_physicalBack.m_bold[wordIndex] ^ m_physicalFront.m_bold[wordIndex]) |
                (m_physicalBack.m_italic[wordIndex] ^ m_physicalFront.m_italic[wordIndex]) |
                (m_physicalBack.m_underline[wordIndex] ^ m_physicalFront.m_underline[wordIndex])
            };

            uint64_t mask8{ styleDiff >> bitOffset };
            if (bitOffset > 56U && (wordIndex + 1ULL < m_physicalBack.m_bold.size()))
            {
                const uint64_t nextStyleDiff{
                    (m_physicalBack.m_bold[wordIndex + 1ULL] ^ m_physicalFront.m_bold[wordIndex + 1ULL]) |
                    (m_physicalBack.m_italic[wordIndex + 1ULL] ^ m_physicalFront.m_italic[wordIndex + 1ULL]) |
                    (m_physicalBack.m_underline[wordIndex + 1ULL] ^ m_physicalFront.m_underline[wordIndex + 1ULL])
                };
                mask8 |= (nextStyleDiff << (64U - bitOffset));
            }
            mask8 &= 0xFFULL;

            if (_mm256_testz_si256(diffAll, diffAll) && mask8 == 0ULL)
            {
                index += 8ULL;
                continue;
            }

            for (uint64_t offset{ 0ULL }; offset < 8ULL; ++offset)
            {
                const uint64_t currentIndex{ index + offset };
                const uint64_t currentWord{ currentIndex >> 6ULL };
                const uint64_t currentBit{ 1ULL << (currentIndex & 63ULL) };

                const bool changed = (m_physicalBack.m_codepoints[currentIndex] != m_physicalFront.m_codepoints[currentIndex])
                    || (m_physicalBack.m_foreground[currentIndex] != m_physicalFront.m_foreground[currentIndex])
                    || (m_physicalBack.m_background[currentIndex] != m_physicalFront.m_background[currentIndex])
                    || ((m_physicalBack.m_bold[currentWord] & currentBit) != (m_physicalFront.m_bold[currentWord] & currentBit))
                    || ((m_physicalBack.m_italic[currentWord] & currentBit) != (m_physicalFront.m_italic[currentWord] & currentBit))
                    || ((m_physicalBack.m_underline[currentWord] & currentBit) != (m_physicalFront.m_underline[currentWord] & currentBit));

                if (changed)
                {
                    renderCell(
                        static_cast<uint32_t>(currentIndex),
                        static_cast<uint32_t>(currentIndex / m_columns),
                        static_cast<uint32_t>(currentIndex % m_columns));
                }
            }

            index += 8ULL;
        }
#endif

        while (index < totalCells)
        {
            const uint64_t currentWord{ index >> 6ULL };
            const uint64_t currentBit{ 1ULL << (index & 63ULL) };

            const bool changed = (m_physicalBack.m_codepoints[index] != m_physicalFront.m_codepoints[index])
                || (m_physicalBack.m_foreground[index] != m_physicalFront.m_foreground[index])
                || (m_physicalBack.m_background[index] != m_physicalFront.m_background[index])
                || ((m_physicalBack.m_bold[currentWord] & currentBit) != (m_physicalFront.m_bold[currentWord] & currentBit))
                || ((m_physicalBack.m_italic[currentWord] & currentBit) != (m_physicalFront.m_italic[currentWord] & currentBit))
                || ((m_physicalBack.m_underline[currentWord] & currentBit) != (m_physicalFront.m_underline[currentWord] & currentBit));

            if (changed)
            {
                renderCell(
                    static_cast<uint32_t>(index),
                    static_cast<uint32_t>(index / m_columns),
                    static_cast<uint32_t>(index % m_columns));
            }
            ++index;
        }

        std::copy(m_physicalBack.m_bold.begin(), m_physicalBack.m_bold.end(), m_physicalFront.m_bold.begin());
        std::copy(m_physicalBack.m_italic.begin(), m_physicalBack.m_italic.end(), m_physicalFront.m_italic.begin());
        std::copy(m_physicalBack.m_underline.begin(), m_physicalBack.m_underline.end(), m_physicalFront.m_underline.begin());

        constexpr char syncEnd[]{ "\033[1;1H\033[?7h\033[?2026l" };
        writeBytes(syncEnd, sizeof(syncEnd) - 1U);

        writeToTerminalFd(m_outputFd, m_renderBuffer.data(), static_cast<size_t>(out - m_renderBuffer.data()));
    }
    
    AgentManager& Compositor::getOrCreateAgentManager(Workspace& ws)
    {
        auto it{ m_agentManagers.find(&ws) };
        if (it != m_agentManagers.end() && it->second)
        {
            return *it->second;
        }

        const std::filesystem::path root{ ws.activeDirectory().empty() ? "." : ws.activeDirectory() };
        AiConfig cfg{ loadOrCreateAiConfig(root) };
        auto mgr{ std::make_unique<AgentManager>(root, std::move(cfg), &m_llmClient, &ws.m_jjClient) };
        AgentManager& ref{ *mgr };
        m_agentManagers[&ws] = std::move(mgr);
        return ref;
    }

    bool Compositor::ensureLlmInitialized(Workspace& ws, std::string* outError)
    {
        if (m_llmClient.isReady()) return true;

        AgentManager& mgr{ getOrCreateAgentManager(ws) };
        const LlmEngineConfig& llmCfg{ mgr.config().m_llm };
        if (llmCfg.m_modelPath.empty())
        {
            if (outError) *outError = "Model path is not configured in .spectre/ai.toml";
            return false;
        }

        if (!m_llmClient.initialize(llmCfg))
        {
            if (outError) *outError = m_llmClient.lastError();
            return false;
        }
        return true;
    }
}
