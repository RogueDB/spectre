#include "menus/menu_sources.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

#include "actor/user.h"
#include "algorithms/search.h"
#include "algorithms/metrics.h"
#include "menus/menu_common.h"
#include "intelligence/background_indexer.h"

namespace rogue
{
    namespace
    {
        [[nodiscard]] std::string resolveSymbolTargetPath(
            const std::string& symbolRelPath,
            const std::string& rootDir,
            const std::vector<Buffer*>& openBuffers)
        {
            if(symbolRelPath.empty()) return {};

            const std::filesystem::path rootPath{ rootDir.empty() ? "." : rootDir };
            const std::string normalizedSym{ normalizeRelativePath(symbolRelPath) };

            // Prefer exact path of an already-open buffer so dirty buffers are previewed/focused directly
            for (const Buffer* buf : openBuffers)
            {
                if(!buf || buf->m_filePath.empty()) continue;

                if(buf->m_filePath == symbolRelPath
                    || normalizeRelativePath(buf->m_filePath) == normalizedSym
                    || makeWorkspaceRelativePath(rootPath, std::filesystem::path(buf->m_filePath)) == normalizedSym)
                {
                    return buf->m_filePath;
                }
            }

            const std::filesystem::path symPath{ symbolRelPath };
            if(symPath.is_absolute() || rootDir.empty() || rootDir == ".")
            {
                return symbolRelPath;
            }

            return (rootPath / symPath).lexically_normal().string();
        }

        [[nodiscard]] std::string resolveTagPath(const TagRef& tag)
        {
            if(!tag.m_filePath.empty()) return tag.m_filePath;

            if(tag.m_buffer && !tag.m_buffer->m_filePath.empty()) return tag.m_buffer->m_filePath;

            return "[No Name]";
        }

        [[nodiscard]] std::string extractTagSnippet(const TagRef& tag, const size_t maxBytes = 120ULL)
        {
            if(!tag.m_buffer) return {};

            const auto& data = tag.m_buffer->m_data;
            const size_t totalBytes{ data.logicalSize() };
            if(totalBytes == 0ULL) return {};

            size_t byteIdx{ 0ULL };
            if(tag.m_line > 0U)
            {
                uint32_t currentLine{ 1U };
                while(byteIdx < totalBytes && currentLine < tag.m_line)
                {
                    if(data[byteIdx] == '\n') ++currentLine;

                    ++byteIdx;
                }
            }
            else
            {
                byteIdx = std::min(tag.m_byteOffset, totalBytes);
                while(byteIdx > 0ULL && data[byteIdx - 1ULL] != '\n') --byteIdx;
            }

            while(byteIdx < totalBytes && (data[byteIdx] == ' ' || data[byteIdx] == '\t' || data[byteIdx] == '\r'))
            {
                ++byteIdx;
            }

            std::string snippet;
            while(byteIdx < totalBytes && snippet.size() < maxBytes)
            {
                size_t nextIdx{ byteIdx };
                const char32_t cp{ data.codepointAt(byteIdx, &nextIdx) };
                if(cp == U'\n') break;

                if(cp == U'\r')
                {
                    byteIdx = (nextIdx > byteIdx) ? nextIdx : (byteIdx + 1ULL);
                    continue;
                }

                const size_t cpBytes{ (nextIdx > byteIdx) ? (nextIdx - byteIdx) : 1ULL };
                if(snippet.size() + cpBytes > maxBytes) break;

                if(cp == U'\t') snippet.push_back(' ');
                else if(cp >= 0x20U && cp != 0x7FU)
                {
                    for(size_t b{ byteIdx }; b < byteIdx + cpBytes; ++b) snippet.push_back(data[b]);
                }

                byteIdx += cpBytes;
            }
            return snippet;
        }

        void loadFileForReplacePreview(Buffer& buf, const std::string& path)
        {
            buf.clear();
            buf.setFilePath(path);

            std::ifstream file{ path, std::ios::binary };
            if(file.is_open())
            {
                std::array<char, 65536> readBuf{};
                while(file)
                {
                    file.read(readBuf.data(), static_cast<std::streamsize>(readBuf.size()));
                    const size_t bytesRead{ static_cast<size_t>(file.gcount()) };
                    if(bytesRead == 0ULL) break;

                    size_t spanStart{ 0ULL };
                    for(size_t i{ 0ULL }; i < bytesRead; ++i)
                    {
                        if(readBuf[i] == '\r')
                        {
                            if(i > spanStart)
                            {
                                buf.m_data.insert(std::string_view{ readBuf.data() + spanStart, i - spanStart });
                            }

                            spanStart = i + 1ULL;
                        }
                    }
                    if(bytesRead > spanStart)
                    {
                        buf.m_data.insert(std::string_view{ readBuf.data() + spanStart, bytesRead - spanStart });
                    }
                }
                buf.m_data.moveCursor(0ULL);

                buf.m_modified = false;
            }
        }

        void appendBufferReplaceMatches(
            const Buffer& buf,
            const std::string_view source,
            const std::string& displayPath,
            const std::string& targetPath,
            const std::vector<ReplaceMatchItem>& previousMatches,
            const bool defaultEnabled,
            std::vector<ReplaceMatchItem>& outMatches)
        {
            if(source.empty()) return;

            const std::string text{ buf.m_data.toString() };
            size_t lineStart{ 0ULL };
            uint32_t lineNum{ 1U };

            while(lineStart <= text.size())
            {
                const size_t lineEnd{ text.find('\n', lineStart) };
                const std::string_view lineView{
                    (lineEnd == std::string::npos)
                        ? std::string_view{ text }.substr(lineStart)
                        : std::string_view{ text }.substr(lineStart, lineEnd - lineStart)
                };

                size_t pos{ 0ULL };
                while((pos = lineView.find(source, pos)) != std::string_view::npos)
                {
                    const size_t byteOffset{ lineStart + pos };
                    bool enabled{ defaultEnabled };

                    const auto prevIt = std::find_if(
                        previousMatches.begin(),
                        previousMatches.end(),
                        [&](const ReplaceMatchItem& prev)
                        {
                            return prev.m_targetPath == targetPath &&
                                   prev.m_byteOffset == byteOffset &&
                                   prev.m_matchLength == source.size();
                        });
                    if(prevIt != previousMatches.end())
                    {
                        enabled = prevIt->m_enabled;
                    }

                    outMatches.push_back(ReplaceMatchItem{ displayPath + ":" + std::to_string(lineNum), std::string{ lineView }, targetPath, static_cast<size_t>(lineNum), byteOffset, source.size(), enabled });
                    pos += source.size();
                }

                if(lineEnd == std::string::npos) break;

                lineStart = lineEnd + 1ULL;
                ++lineNum;
            }
        }

        void ensureSourceTargetInputs(MenuModel& model)
        {
            if(model.m_inputs.size() != 2ULL)
            {
                model.m_inputs.clear();
                model.m_inputs.push_back(MenuInputField{ "Source", "source pattern or revision", "" });
                model.m_inputs.push_back(MenuInputField{ "Target", "target text or revision", "" });
            }
            else
            {
                model.m_inputs[0].m_label = "Source";
                model.m_inputs[0].m_placeholder = "source pattern or revision";
                model.m_inputs[1].m_label = "Target";
                model.m_inputs[1].m_placeholder = "target text or revision";
            }
        }

        void populateReplaceOptionsOnly(MenuModel& model, std::vector<ReplaceMatchItem> collectedMatches)
        {
            ensureSourceTargetInputs(model);
            model.m_replaceMatches = std::move(collectedMatches);

            if(!model.m_replaceMatches.empty())
            {
                model.m_allChecked = std::all_of(
                    model.m_replaceMatches.begin(),
                    model.m_replaceMatches.end(),
                    [](const ReplaceMatchItem& m)
                    { return m.m_enabled; });
            }

            model.m_options.clear();
            model.m_options.reserve(1ULL + model.m_replaceMatches.size());

            model.m_options.push_back(MenuOption{ "[All] " + std::string{ model.m_allChecked ? "[x]" : "[ ]" }, "Toggle all (" + std::to_string(model.m_replaceMatches.size()) + " matches)", {}, 0ULL, 0ULL, true, model.m_allChecked });

            for(size_t i{ 0ULL }; i < model.m_replaceMatches.size(); ++i)
            {
                const ReplaceMatchItem& item{ model.m_replaceMatches[i] };
                const std::string mark{ item.m_enabled ? "[x]" : "[ ]" };
                model.m_options.push_back(MenuOption{ "[toggle] Match " + std::to_string(i) + " " + mark + " (" + item.m_label + ")", item.m_detail, item.m_targetPath, item.m_line, item.m_byteOffset, true, item.m_enabled });
            }

            model.clampSelection();
        }

        constexpr size_t kMaxReplaceFileBytes{ 2ULL * 1024ULL * 1024ULL };

        [[nodiscard]] bool isSafeTextFileForReplace(const std::filesystem::path& filePath) noexcept
        {
            std::error_code ec{};
            if(!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec))
            {
                return false;
            }

            const auto fileSize{ std::filesystem::file_size(filePath, ec) };
            if(ec || fileSize > kMaxReplaceFileBytes)
            {
                return false;
            }

            std::ifstream probe{ filePath, std::ios::binary };
            if(!probe.is_open())
            {
                return false;
            }

            std::array<char, 4096> sample{};
            probe.read(sample.data(), static_cast<std::streamsize>(sample.size()));
            const size_t n{ static_cast<size_t>(probe.gcount()) };
            for(size_t i{ 0ULL }; i < n; ++i)
            {
                if(sample[i] == '\0')
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string resolveSearchableFilePath(const std::filesystem::path& rootPath, const std::string& rawPath)
        {
            if(rawPath.empty()) return {};

            std::error_code ec{};
            const std::filesystem::path p{ rawPath };
            if(p.is_absolute() && std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec))
            {
                return p.string();
            }

            if(std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec))
            {
                return p.string();
            }

            const std::filesystem::path joined{ rootPath / p };
            if(std::filesystem::exists(joined, ec) && std::filesystem::is_regular_file(joined, ec))
            {
                return joined.string();
            }

            return {};
        }

        [[nodiscard]] bool containsCI(const std::string_view haystack, const std::string_view needle) noexcept
        {
            if(needle.empty()) return true;

            if(needle.size() > haystack.size()) return false;

            return std::search(
                haystack.begin(),
                haystack.end(),
                needle.begin(),
                needle.end(),
                [](const char a, const char b) noexcept
                {
                    return std::tolower(static_cast<unsigned char>(a)) ==
                           std::tolower(static_cast<unsigned char>(b));
                }) != haystack.end();
        }

        [[nodiscard]] std::filesystem::path expandHomePath(const std::string_view raw)
        {
            if(raw.starts_with("~"))
            {
#ifdef _WIN32
                const char* home{ std::getenv("USERPROFILE") };
#else
                const char* home{ std::getenv("HOME") };
#endif
                if(home && *home)
                {
                    if(raw.size() == 1ULL) return std::filesystem::path{ home };

                    if(raw[1] == '/' || raw[1] == '\\')
                    {
                        return std::filesystem::path{ home } / std::filesystem::path{ raw.substr(2ULL) };
                    }
                }
            }

            return std::filesystem::path{ raw };
        }

        [[nodiscard]] std::filesystem::path canonicalizeDir(const std::string_view raw)
        {
            std::error_code ec{};
            std::filesystem::path p{ raw.empty() ? std::filesystem::current_path(ec) : expandHomePath(raw) };
            if(p.is_relative())
            {
                const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
                if(!ec) p = cwd / p;
            }

            const std::filesystem::path canon{ std::filesystem::weakly_canonical(p, ec) };
            return (!ec && !canon.empty()) ? canon : p.lexically_normal();
        }

        [[nodiscard]] std::string detectVcsBadge(const std::filesystem::path& dir)
        {
            std::error_code ec{};
            const bool hasJj{ std::filesystem::exists(dir / ".jj", ec) && !ec };
            const bool hasGit{ std::filesystem::exists(dir / ".git", ec) && !ec };
            const bool hasSession{ std::filesystem::exists(dir / ".spectre" / "spectre.conf", ec) && !ec };

            std::string badge{};
            if(hasJj) badge += "[jj]";
            else if(hasGit) badge += "[git]";

            if(hasSession)
            {
                if(!badge.empty()) badge += " ";

                badge += "[session]";
            }

            return badge;
        }
        
        [[nodiscard]] std::string normalizeDirKey(const std::string_view raw)
        {
            std::string key{ canonicalizeDir(raw).generic_string() };
#ifdef _WIN32
            for (char& ch : key)
            {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
#endif
            return key;
        }
        
        [[nodiscard]] bool isModelDirectory(const std::filesystem::path& dir)
        {
            std::error_code ec{};
            return std::filesystem::is_regular_file(dir / "config.json", ec) && !ec;
        }

        [[nodiscard]] bool isGgufFile(const std::filesystem::path& path)
        {
            std::string ext{ path.extension().string() };
            for (char& ch : ext)
            {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }

            return ext == ".gguf";
        }

        [[nodiscard]] std::string_view formatAgentStateBadge(const AgentState state) noexcept
        {
            switch(state)
            {
            case AgentState::Idle:                return "[IDLE]";
            case AgentState::Running:             return "[RUN]";
            case AgentState::Yielding:            return "[YIELD]";
            case AgentState::WaitingConfirmation: return "[CONFIRM]";

            case AgentState::Completed:           return "[DONE]";
            case AgentState::Failed:              return "[FAIL]";
            case AgentState::Terminated:          return "[TERM]";
            default:                              return "[?]";
            }
        }
    } // namespace

    void SymbolLookupSource::refresh(MenuModel& model) const
    {
        model.m_title = m_initialSymbol.empty()
            ? "Symbol Lookup"
            : ("Symbol: " + m_initialSymbol);
        model.m_emptyHint = m_initialSymbol.empty() && model.m_query.empty()
            ? "(type a symbol name)"
            : "(no matches)";

        model.m_showPreview = true;
        model.m_highlightTargetLineBg = true;
        model.m_options.clear();

        const std::string_view trimmed{ trimWhitespace(model.m_query) };

        struct ScoredSymbolOption
        {
            int32_t m_score{ 0 };
            bool m_isImpl{ false };
            size_t m_origIdx{ 0ULL };
            MenuOption m_opt{};
        };

        std::vector<ScoredSymbolOption> scored{};

        auto considerSymbol = [&](const IndexedSymbol& sym, const size_t origIdx)
        {
            const std::string label{ formatSymbolLookupLabel(sym) };
            const std::string preview{ formatSymbolLookupPreview(sym) };

            int32_t bestScore{ 0 };
            bool matched{ trimmed.empty() };

            if(!trimmed.empty())
            {
                int32_t s{ 0 };
                if(matchQueryAgainstLine(trimmed, sym.m_name, s))
                {
                    bestScore = std::max(bestScore, s + 60);
                    matched = true;
                }

                if(matchQueryAgainstLine(trimmed, label, s))
                {
                    bestScore = std::max(bestScore, s + 30);
                    matched = true;
                }

                if(!preview.empty() && matchQueryAgainstLine(trimmed, preview, s))
                {
                    bestScore = std::max(bestScore, s);
                    matched = true;
                }
            }

            if(!matched) return;

            const std::string targetPath{
                resolveSymbolTargetPath(sym.m_filePath, m_rootDir, m_openBuffers)
            };

            scored.push_back(ScoredSymbolOption{ bestScore, sym.m_isImplementation, origIdx, MenuOption{ label, preview, targetPath, sym.m_lineNumber, 0ULL, false, false } });
        };

        if(!m_initialSymbol.empty())
        {
            scored.reserve(m_matches.size());
            for(size_t i{ 0ULL }; i < m_matches.size(); ++i)
            {
                considerSymbol(m_matches[i].m_symbol, i);
            }
        }
        else if(m_index && !trimmed.empty())
        {
            const std::vector<IndexedSymbol> allSyms{ m_index->getAllSymbols() };
            for(size_t i{ 0ULL }; i < allSyms.size(); ++i)
            {
                considerSymbol(allSyms[i], i);
            }
        }

        if(!trimmed.empty())
        {
            std::sort(
                scored.begin(),
                scored.end(),
                [](const ScoredSymbolOption& a, const ScoredSymbolOption& b)
                {
                if(a.m_score != b.m_score) return a.m_score > b.m_score;

                if(a.m_isImpl != b.m_isImpl) return !a.m_isImpl;

                return a.m_origIdx < b.m_origIdx;
            });
        }

        model.m_options.reserve(scored.size());
        for (auto& entry : scored)
        {
            model.m_options.push_back(std::move(entry.m_opt));
        }

        model.clampSelection();
    }

    void FindFileSource::refresh(MenuModel& model) const
    {
        model.m_title = "Find File";
        model.m_emptyHint = "(no matches)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;

        model.m_options.clear();

        auto cleanRelDir = [](std::string_view dir) -> std::string
        {
            while(dir.starts_with("./") || dir.starts_with(".\\"))
            {
                dir.remove_prefix(2ULL);
            }

            while(dir.size() > 1ULL && (dir.back() == '/' || dir.back() == '\\'))
            {
                dir.remove_suffix(1ULL);
            }

            if(dir == ".") return {};

            std::string out{ dir };
            std::replace(out.begin(), out.end(), '\\', '/');
            return out;
        };

        if(!model.m_query.empty())
        {
            const auto matches{ fuzzySearchPaths(model.m_query, m_allFiles) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                const auto [filename, directory] = splitPath(m.m_filePath);
                model.m_options.push_back(MenuOption{ std::string(filename), cleanRelDir(directory), m.m_filePath, 0ULL, 0ULL, false, false });
            }
        }
        else if(!m_allFiles.empty())
        {
            std::vector<std::string> sorted{ m_allFiles };
            std::sort(
                sorted.begin(),
                sorted.end(),
                [](const std::string& a, const std::string& b)
                {
                const auto [fnA, dirA] = splitPath(a);
                const auto [fnB, dirB] = splitPath(b);
                return fnA != fnB ? caseInsensitiveLess(fnA, fnB) : caseInsensitiveLess(dirA, dirB);
            });

            model.m_options.reserve(sorted.size());
            for (const auto& path : sorted)
            {
                const auto [filename, directory] = splitPath(path);
                model.m_options.push_back(MenuOption{ std::string(filename), cleanRelDir(directory), path, 0ULL, 0ULL, false, false });
            }
        }

        model.clampSelection();
    }

    void FindBufferSource::refresh(MenuModel& model) const
    {
        model.m_title = "Find Buffer (Normal: x to close)";
        model.m_emptyHint = "(no buffers)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;

        model.m_options.clear();

        std::vector<std::string> paths;
        paths.reserve(m_openBuffers.size());
        for (const Buffer* b : m_openBuffers)
        {
            if(b) paths.push_back(b->m_filePath.empty() ? "[No Name]" : b->m_filePath);
        }

        if(!model.m_query.empty())
        {
            const auto matches{ fuzzySearchPaths(model.m_query, paths) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                const auto [filename, directory] = splitPath(m.m_filePath);
                model.m_options.push_back(MenuOption{ std::string(filename), std::string(directory), m.m_filePath, 0ULL, 0ULL, false, false });
            }
        }
        else
        {
            std::sort(
                paths.begin(),
                paths.end(),
                [](const std::string& a, const std::string& b)
                {
                if(a == b) return false;

                if(a == "[No Name]") return false;

                if(b == "[No Name]") return true;

                const auto [fnA, dirA] = splitPath(a);
                const auto [fnB, dirB] = splitPath(b);
                return fnA != fnB ? caseInsensitiveLess(fnA, fnB) : caseInsensitiveLess(dirA, dirB);
            });

            model.m_options.reserve(paths.size());
            for (const auto& path : paths)
            {
                const auto [filename, directory] = splitPath(path);
                model.m_options.push_back(MenuOption{ std::string(filename), std::string(directory), path, 0ULL, 0ULL, false, false });
            }
        }

        model.clampSelection();
    }

    void SearchBufferSource::refresh(MenuModel& model) const
    {
        model.m_title = "Search Current Buffer";
        model.m_emptyHint = model.m_query.empty() ? "(type to search current buffer)" : "(no matches)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;

        model.m_options.clear();
        model.m_previewBuffer = m_targetBuffer;
        model.m_highlightTargetLineBg = true;

        if(m_targetBuffer && !model.m_query.empty())
        {
            const std::string path{ m_targetBuffer->m_filePath.empty() ? "[No Name]" : m_targetBuffer->m_filePath };
            const auto matches{ searchBufferContent(*m_targetBuffer, model.m_query, path) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                std::string label{ (m.m_lineNumber > 0ULL) ? ("Line " + std::to_string(m.m_lineNumber)) : m.m_filePath };
                model.m_options.push_back(MenuOption{ std::move(label), m.m_matchPreview, m.m_filePath, m.m_lineNumber, 0ULL, false, false });
            }
        }

        model.clampSelection();
    }

    void FindContentFilesSource::refresh(MenuModel& model) const
    {
        model.m_title = "Search Files";
        model.m_emptyHint = (model.m_query.length() < 3ULL)
            ? "(type at least 3 characters to search)"
            : "(no matches)";

        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;
        model.m_options.clear();
        model.m_highlightTargetLineBg = true;

        if(model.m_query.length() >= 3ULL)
        {
            const std::string root{ m_projectRoot.empty() ? "." : m_projectRoot };
            const auto matches{ ripgrepSearchDirectory(root, model.m_query, m_ignoreFile) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                const auto [filename, directory] = splitPath(m.m_filePath);
                std::string label{ filename };
                if(m.m_lineNumber > 0ULL) label += ":" + std::to_string(m.m_lineNumber);

                model.m_options.push_back(MenuOption{ std::move(label), !m.m_matchPreview.empty() ? m.m_matchPreview : std::string(directory), m.m_filePath, m.m_lineNumber, 0ULL, false, false });
            }
        }

        model.clampSelection();
    }

    void FindContentBuffersSource::refresh(MenuModel& model) const
    {
        model.m_title = "Search Open Buffers";
        model.m_emptyHint = "(no matches)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;

        model.m_options.clear();
        model.m_highlightTargetLineBg = true;

        const auto matches{ searchBuffersContent(m_openBuffers, model.m_query) };
        model.m_options.reserve(matches.size());
        for (const auto& m : matches)
        {
            const auto [filename, directory] = splitPath(m.m_filePath);
            std::string label{ filename };
            if(m.m_lineNumber > 0ULL) label += ":" + std::to_string(m.m_lineNumber);

            model.m_options.push_back(MenuOption{ std::move(label), !m.m_matchPreview.empty() ? m.m_matchPreview : std::string(directory), m.m_filePath, m.m_lineNumber, 0ULL, false, false });
        }

        model.clampSelection();
    }

    void ReplaceInBufferSource::refresh(MenuModel& model) const
    {
        model.m_title = "Replace in Active Buffer";
        model.m_emptyHint = "(type source pattern)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = true;

        std::vector<ReplaceMatchItem> matches{};
        const std::string_view source{ model.sourceValue() };
        if(m_targetBuffer && !source.empty())
        {
            const std::string path{ m_targetBuffer->m_filePath.empty() ? "[No Name]" : m_targetBuffer->m_filePath };
            appendBufferReplaceMatches(
                *m_targetBuffer,
                source,
                path,
                m_targetBuffer->m_filePath,
                model.m_replaceMatches,
                model.m_allChecked,
                matches);
        }

        populateReplaceOptionsOnly(model, std::move(matches));
    }

    void ReplaceInBuffersSource::refresh(MenuModel& model) const
    {
        model.m_title = "Replace in Open Buffers";
        model.m_emptyHint = "(type source pattern)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = true;

        std::vector<ReplaceMatchItem> matches{};
        const std::string_view source{ model.sourceValue() };
        if(!source.empty())
        {
            for (const Buffer* buf : m_openBuffers)
            {
                if(!buf) continue;

                const std::string path{ buf->m_filePath.empty() ? "[No Name]" : buf->m_filePath };
                appendBufferReplaceMatches(
                    *buf,
                    source,
                    path,
                    buf->m_filePath,
                    model.m_replaceMatches,
                    model.m_allChecked,
                    matches);
            }
        }

        populateReplaceOptionsOnly(model, std::move(matches));
    }

    void ReplaceInFilesSource::refresh(MenuModel& model) const
    {
        model.m_title = "Replace in Project Files";
        model.m_emptyHint = "(type source pattern)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = true;

        model.syncQueryFromActiveInput();

        std::vector<ReplaceMatchItem> matches{};
        const std::string_view source{ model.sourceValue() };
        if(!source.empty())
        {
            const std::string root{ m_projectRoot.empty() ? "." : m_projectRoot };
            const std::filesystem::path rootPath{ root };
            const auto candidates{ getSearchableFiles(root) };

            Buffer tempBuf{};
            for (const std::string& candidate : candidates)
            {
                const std::string resolved{ resolveSearchableFilePath(rootPath, candidate) };
                if(resolved.empty()) continue;

                if(!isSafeTextFileForReplace(std::filesystem::path{ resolved })) continue;

                loadFileForReplacePreview(tempBuf, resolved);
                appendBufferReplaceMatches(
                    tempBuf,
                    source,
                    resolved,
                    resolved,
                    model.m_replaceMatches,
                    model.m_allChecked,
                    matches);
            }
        }

        populateReplaceOptionsOnly(model, std::move(matches));
    }

    void SelectTagSource::refresh(MenuModel& model) const
    {
        model.m_title = "Bookmarks & Tags";
        model.m_emptyHint = model.m_query.empty() ? "(no tags)" : "(no matches)";
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = true;

        model.m_options.clear();

        size_t qStart{ 0ULL };
        while(qStart < model.m_query.size() && (model.m_query[qStart] == ' ' || model.m_query[qStart] == '\t')) ++qStart;

        size_t qEnd{ model.m_query.size() };
        while(qEnd > qStart && (model.m_query[qEnd - 1ULL] == ' ' || model.m_query[qEnd - 1ULL] == '\t')) --qEnd;

        const std::string_view trimmed{ std::string_view(model.m_query).substr(qStart, qEnd - qStart) };

        struct ScoredTagOption
        {
            int32_t score{ 0 };
            size_t origIdx{ 0ULL };
            MenuOption opt{};
        };

        std::vector<ScoredTagOption> scored;
        scored.reserve(m_allTags.size());

        for(size_t i{ 0ULL }; i < m_allTags.size(); ++i)
        {
            const TagRef& tag{ m_allTags[i] };
            const std::string path{ resolveTagPath(tag) };
            const std::string snippet{ extractTagSnippet(tag) };
            const auto [filename, directory] = splitPath(path);

            std::string label{ filename };
            if(tag.m_line > 0U) label += ":" + std::to_string(tag.m_line);

            int32_t bestScore{ 0 };
            bool matched{ trimmed.empty() };

            if(!trimmed.empty())
            {
                const std::string pathWithLine{ (tag.m_line > 0U) ? (path + ":" + std::to_string(tag.m_line)) : path };
                int32_t s{ 0 };
                if(matchQueryAgainstLine(trimmed, filename, s))
                { bestScore = std::max(bestScore, s + 40); matched = true; }

                if(matchQueryAgainstLine(trimmed, pathWithLine, s))
                { bestScore = std::max(bestScore, s + 20); matched = true; }

                if(!snippet.empty() && matchQueryAgainstLine(trimmed, snippet, s))
                { bestScore = std::max(bestScore, s); matched = true; }
            }

            if(matched)
            {
                scored.push_back(ScoredTagOption{ bestScore, i, MenuOption{ std::move(label), !snippet.empty() ? snippet : std::string(directory), path, tag.m_line, tag.m_byteOffset, false, false } });
            }
        }

        if(!trimmed.empty())
        {
            std::sort(
                scored.begin(),
                scored.end(),
                [](const ScoredTagOption& a, const ScoredTagOption& b)
                {
                return (a.score != b.score) ? (a.score > b.score) : (a.origIdx < b.origIdx);
            });
        }

        model.m_options.reserve(scored.size());
        for (auto& entry : scored)
        {
            model.m_options.push_back(std::move(entry.opt));
        }

        model.clampSelection();
    }

    void SelectMacroSource::refresh(MenuModel& model) const
    {
        model.m_title = "Macros (@0-@9)";
        model.m_emptyHint = "(no macros)";
        model.m_showPreview = false;
        model.m_highlightTargetLineBg = false;

        model.m_options.clear();

        for(size_t slot{ 0ULL }; slot < MacroBank::kSlotCount; ++slot)
        {
            const std::string label{ "Macro @" + std::to_string(slot) };
            const std::string detail{ "Macro register " + std::to_string(slot) };
            if(!model.m_query.empty())
            {
                const bool matchLabel{ label.find(model.m_query) != std::string::npos };
                const bool matchDetail{ detail.find(model.m_query) != std::string::npos };
                if(!matchLabel && !matchDetail) continue;
            }

            model.m_options.push_back(MenuOption{ label, detail, {}, slot, 0ULL, false, false });
        }

        model.clampSelection();
    }

    void NewFileSource::refresh(MenuModel& model) const
    {
        model.m_title = "New File (relative path, Tab to complete)";
        model.m_emptyHint = "(new file — press Enter to create)";
        model.m_showPreview = false;
        model.m_options.clear();

        std::string normalizedQuery{ model.m_query };
        std::replace(normalizedQuery.begin(), normalizedQuery.end(), '\\', '/');

        const size_t lastSlash{ normalizedQuery.rfind('/') };
        const std::string dirPrefix{
            (lastSlash == std::string::npos) ? std::string{} : normalizedQuery.substr(0ULL, lastSlash + 1ULL)
        };

        const std::string namePrefix{
            (lastSlash == std::string::npos) ? normalizedQuery : normalizedQuery.substr(lastSlash + 1ULL)
        };

        const std::filesystem::path baseDir{ m_rootDir.empty() ? "." : m_rootDir };
        const std::filesystem::path searchDir{ dirPrefix.empty() ? baseDir : (baseDir / dirPrefix) };

        std::error_code ec{};
        if(!std::filesystem::is_directory(searchDir, ec) || ec)
        {
            model.m_selectedIndex = 0ULL;
            return;
        }

        struct Candidate
        {
            std::string m_relPath{};
            bool m_isDir{ false };
        };

        auto toLowerStr = [](const std::string_view sv)
        {
            std::string out(sv.size(), '\0');
            for(size_t i{ 0ULL }; i < sv.size(); ++i)
            {
                const char c{ sv[i] };
                out[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
            }
            return out;
        };

        const std::string lowerPrefix{ toLowerStr(namePrefix) };
        std::vector<Candidate> candidates{};

        for (const auto& entry : std::filesystem::directory_iterator(searchDir, ec))
        {
            if(ec) break;

            const std::string entryName{ entry.path().filename().string() };
            if(entryName.empty() || entryName == ".git" || entryName == ".jj") continue;

            const std::string lowerName{ toLowerStr(entryName) };
            if(!lowerPrefix.empty() && !lowerName.starts_with(lowerPrefix)) continue;

            std::error_code typeEc{};
            const bool isDir{ entry.is_directory(typeEc) && !typeEc };
            candidates.push_back(Candidate{ dirPrefix + entryName + (isDir ? "/" : ""), isDir });
        }

        std::sort(
            candidates.begin(),
            candidates.end(),
            [](const Candidate& a, const Candidate& b)
            {
            if(a.m_isDir != b.m_isDir) return a.m_isDir;

            return a.m_relPath < b.m_relPath;
        });

        model.m_options.reserve(candidates.size());
        for (const Candidate& c : candidates)
        {
            model.m_options.push_back(MenuOption{ c.m_relPath, c.m_isDir ? "[dir]" : "[file]", (baseDir / c.m_relPath).lexically_normal().string(), 0ULL, 0ULL });
        }

        model.clampSelection();
    }

    void WorkspaceDirectorySource::refresh(MenuModel& model) const
    {
        model.m_title = "New Workspace Directory (Enter: open/select, /: filter)";
        model.m_emptyHint = "(no subdirectories)";
        model.m_options.clear();
        model.m_showPreview = false;

        model.m_previewBuffer = nullptr;
        model.m_highlightTargetLineBg = false;
        m_entryPaths.clear();
        m_isSelectCurrent.clear();

        m_isDisabled.clear();

        auto isTaken = [&](const std::string_view dirStr) noexcept -> bool
        {
            const std::string targetKey{ normalizeDirKey(dirStr) };
            for (const std::string& taken : m_takenDirs)
            {
                if(normalizeDirKey(taken) == targetKey) return true;
            }

            return false;
        };

        const std::filesystem::path curPath{ canonicalizeDir(m_currentDir) };
        const std::string curStr{ curPath.generic_string() };
        const std::string_view query{ model.m_query };

        // Row 0: Select current directory (disabled if already an open workspace)
        const bool curTaken{ isTaken(curStr) };
        const std::string curBadge{ detectVcsBadge(curPath) };
        std::string curDetail{};

        if(curTaken)
        {
            curDetail = "[in use] " + curStr;
        }
        else
        {
            curDetail = curBadge.empty() ? curStr : (curBadge + " " + curStr);
        }

        const std::string curLabel{
            curTaken ? "[Select Current Directory] (already open)" : "[Select Current Directory]"
        };
        model.m_options.push_back(MenuOption{ curLabel, curDetail, curStr, 0ULL, 0ULL, false, false });

        m_entryPaths.push_back(curStr);
        m_isSelectCurrent.push_back(true);
        m_isDisabled.push_back(curTaken);

        // Row 1: Climb to parent directory (allows escaping CWD)
        if(curPath.has_parent_path() && curPath.parent_path() != curPath)
        {
            const std::filesystem::path parent{ curPath.parent_path() };
            const std::string parentStr{ parent.generic_string() };
            if(query.empty() || containsCI("..", query))
            {
                model.m_options.push_back(MenuOption{ "../", parentStr, parentStr, 0ULL, 0ULL, false, false });
                m_entryPaths.push_back(parentStr);
                m_isSelectCurrent.push_back(false);
                m_isDisabled.push_back(false);
            }
        }

        // Subdirectories of curPath
        std::vector<std::filesystem::path> subdirs{};
        std::error_code ec{};
        for(std::filesystem::directory_iterator it{ curPath, std::filesystem::directory_options::skip_permission_denied, ec };
             !ec && it != std::filesystem::directory_iterator{};
             it.increment(ec))
        {
            std::error_code entryEc{};
            if(!it->is_directory(entryEc) || entryEc) continue;

            const std::string name{ it->path().filename().string() };
            if(name == ".git" || name == ".jj" || name == ".spectre" || name == "node_modules") continue;

            if(!containsCI(name, query)) continue;

            subdirs.push_back(it->path());
        }

        std::sort(
            subdirs.begin(),
            subdirs.end(),
            [](const std::filesystem::path& a, const std::filesystem::path& b)
        {
            return a.filename().string() < b.filename().string();
        });

        for (const std::filesystem::path& sub : subdirs)
        {
            const std::string fullStr{ sub.lexically_normal().generic_string() };
            const bool taken{ isTaken(fullStr) };
            const std::string name{
                taken ? (sub.filename().string() + "/ [in use]") : (sub.filename().string() + "/")
            };

            std::string detail{ detectVcsBadge(sub) };
            if(taken)
            {
                detail = detail.empty() ? "already open" : ("already open " + detail);
            }

            model.m_options.push_back(MenuOption{ name, detail, fullStr, 0ULL, 0ULL, false, false });
            m_entryPaths.push_back(fullStr);
            m_isSelectCurrent.push_back(false);
            m_isDisabled.push_back(taken);
        }

        model.clampSelection();
    }

    bool WorkspaceDirectorySource::activateRow(const size_t rowIndex, std::string& outSelectedDir)
    {
        outSelectedDir.clear();
        if(rowIndex >= m_entryPaths.size()) return false;

        if(m_isSelectCurrent[rowIndex])
        {
            if(m_isDisabled[rowIndex])
            {
                return false; // Disabled: do not select existing workspace directory
            }

            outSelectedDir = m_entryPaths[rowIndex];
            return false;
        }

        if(m_isDisabled[rowIndex])
        {
            return false;
        }

        m_currentDir = m_entryPaths[rowIndex];
        return true; // Navigated into directory — caller should clear query and refresh()
    }

    bool WorkspaceDirectorySource::tryConsumeTypedPath(std::string& inOutQuery)
    {
        if(inOutQuery.empty()) return false;

        const char last{ inOutQuery.back() };
        if(last != '/' && last != '\\') return false;

        const std::filesystem::path typed{ expandHomePath(inOutQuery) };
        const std::filesystem::path candidate{
            typed.is_absolute() ? typed : (canonicalizeDir(m_currentDir) / typed)
        };

        std::error_code ec{};
        if(std::filesystem::is_directory(candidate, ec) && !ec)
        {
            m_currentDir = canonicalizeDir(candidate.string()).generic_string();
            inOutQuery.clear();
            return true;
        }

        return false;
    }

    void RenameWorkspaceSource::refresh(MenuModel& model) const
    {
        model.m_title = "Rename Workspace (Enter: confirm, Esc: cancel)";
        model.m_emptyHint = "";
        model.m_options.clear();
        model.m_showPreview = false;

        model.m_previewBuffer = nullptr;
        model.m_highlightTargetLineBg = false;

        const std::string previewName{ model.m_query.empty() ? m_currentName : model.m_query };
        model.m_options.push_back(MenuOption{ "Rename to: " + previewName, "current: " + m_currentName, previewName, 0ULL, 0ULL, false, false });
        model.clampSelection();
    }
    
    void AgentAskSource::refresh(MenuModel& model) const
    {
        model.m_title = m_targetLabel.empty()
            ? "Ask Agent (Enter: send, Esc: cancel)"
            : ("Ask Agent [" + m_targetLabel + "] (Enter: send, Esc: cancel)");
        model.m_emptyHint = "(type prompt and press Enter)";

        model.m_options.clear();
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;

        const std::string promptPreview{
            model.m_query.empty() ? "(type your question or instruction)" : model.m_query
        };
        const std::string ctxDetail{
            "scope=" + std::string{ formatContextScopeLabel(m_context.m_scope) } +
            " (~" + std::to_string(m_context.m_estimatedTokens) + " tok)" +
            (m_context.m_truncated ? " [truncated]" : "")
        };

        model.m_options.push_back(MenuOption{ "Send: " + promptPreview, ctxDetail, model.m_query, 0ULL, 0ULL, false, false });
        model.clampSelection();
    }

    void AgentSpawnSource::refresh(MenuModel& model) const
    {
        model.m_title = "Spawn Agent — Pick Role (type optional prompt override, Enter: spawn)";
        model.m_emptyHint = "(no roles)";
        model.m_options.clear();
        model.m_showPreview = true;

        model.m_highlightTargetLineBg = false;
        m_roleKeys.clear();

        // First option: blank/custom read-only role
        model.m_options.push_back(MenuOption{ "[custom] Default Read-Only Agent", "read=workspace | write=none | cmds=none", "", 0ULL, 0ULL, false, false });
        m_roleKeys.emplace_back();

        for (const auto& [roleName, role] : m_config.m_roles)
        {
            std::ostringstream detail{};
            detail << "write=" << role.m_writeDirs.size()
                   << " read=" << role.m_readDirs.size()
                   << " cmds=" << role.m_allowedCommands.size();

            model.m_options.push_back(MenuOption{ roleName, detail.str(), roleName, 0ULL, 0ULL, false, false });
            m_roleKeys.push_back(roleName);
        }

        model.clampSelection();
    }

    void AgentReviewSource::refresh(MenuModel& model) const
    {
        model.m_title = "Agent Review Panel (Enter: merge, x: terminate, Esc: close)";
        model.m_emptyHint = "(no active agents)";
        model.m_options.clear();
        model.m_showPreview = true;

        model.m_highlightTargetLineBg = false;
        m_agentIds.clear();

        if(!m_agentManager)
        {
            model.clampSelection();
            return;
        }

        const std::string_view query{ model.m_query };
        for (const auto& sessionPtr : m_agentManager->sessions())
        {
            if(!sessionPtr) continue;

            const AgentSession& s{ *sessionPtr };
            const std::string roleLabel{ s.m_role.m_name.empty() ? "custom" : s.m_role.m_name };

            if(!query.empty() && !containsCI(s.m_agent.m_name, query) && !containsCI(roleLabel, query))
            {
                continue;
            }

            std::string label{
                "#" + std::to_string(s.m_agent.m_id) + " " +
                std::string{ formatAgentStateBadge(s.m_agent.m_state) } + " " +
                s.m_agent.m_name
            };

            std::string detail{ "role=" + roleLabel + " files=" + std::to_string(s.m_agent.m_modifiedFiles.size()) };
            if(s.m_hasAnalysisGate)
            {
                detail += s.m_lastAnalysisGate.m_passed ? " [GATE:PASS]" : " [GATE:FAIL]";
            }

            if(s.m_agent.hasPendingConfirmation())
            {
                detail += " [PENDING:" + std::to_string(s.m_agent.m_pendingConfirmations.size()) + "]";
            }

            model.m_options.push_back(MenuOption{ std::move(label), std::move(detail), s.m_agent.m_jjWorkspaceName, s.m_agent.m_id, 0ULL, false, false });
            m_agentIds.push_back(s.m_agent.m_id);
        }

        model.clampSelection();
    }

    void AiSettingsSource::refresh(MenuModel& model) const
    {
        model.m_title = m_engineReady
            ? "AI Settings (.spectre/ai.toml) [Engine Ready]"
            : "AI Settings (.spectre/ai.toml) [Engine Not Loaded]";
        model.m_emptyHint = "(no matching settings)";

        model.m_options.clear();
        model.m_showPreview = true;
        model.m_highlightTargetLineBg = false;
        m_rows.clear();

        const std::string_view query{ model.m_query };
        auto onOff = [](const bool b) noexcept -> std::string
        { return b ? "[ON]" : "[OFF]"; };

        auto addRow = [&](const AiSettingKind kind, std::string key, std::string label, std::string detail)
        {
            if(!query.empty() && !containsCI(label, query) && !containsCI(detail, query)) return;

            model.m_options.push_back(MenuOption{ std::move(label), std::move(detail), key, static_cast<size_t>(kind), 0ULL, false, false });
            m_rows.push_back(AiSettingRowMeta{ kind, std::move(key) });
        };

        // Engine / llm.cpp settings
        addRow(
            AiSettingKind::ModelPath,
            "model_path",
            "Model Weights (model_path)",
            m_config.m_llm.m_modelPath.empty() ? "(not set — Enter to browse)" : m_config.m_llm.m_modelPath);
        addRow(
            AiSettingKind::MaxContextTokens,
            "max_context_tokens",
            "Max Context Tokens",
            std::to_string(m_config.m_llm.m_maxContextTokens));
        addRow(
            AiSettingKind::MaxOutputTokens,
            "max_output_tokens",
            "Max Output Tokens",
            std::to_string(m_config.m_llm.m_maxOutputTokens));
        addRow(
            AiSettingKind::KvCacheMemoryMb,
            "kv_cache_memory_mb",
            "KV Cache Pool Size (MiB)",
            std::to_string(m_config.m_llm.m_kvCacheMemoryMb));
        addRow(
            AiSettingKind::KvCacheDtype,
            "kv_cache_dtype",
            "KV Cache Dtype (Enter to cycle)",
            m_config.m_llm.m_kvCacheDtype.empty() ? "auto" : m_config.m_llm.m_kvCacheDtype);
        addRow(
            AiSettingKind::OffloadConfig,
            "offload_config",
            "Offload Config (JSON)",
            m_config.m_llm.m_offloadConfigJson.empty()
                ? "(default)"
                : m_config.m_llm.m_offloadConfigJson);
        addRow(
            AiSettingKind::FimWindowBytes,
            "fim_window_bytes",
            "FIM Window Size (bytes each side)",
            std::to_string(m_config.m_llm.m_fimWindowBytes));
        addRow(
            AiSettingKind::FimMaxTokens,
            "fim_max_tokens",
            "FIM Max Completion Tokens",
            std::to_string(m_config.m_llm.m_fimMaxTokens));

        const std::string gpuDetail{
            (m_config.m_llm.m_gpuLayers < 0)
                ? "-1 [auto]"
                : (m_config.m_llm.m_gpuLayers == 0 ? "0 [cpu]" : (std::to_string(m_config.m_llm.m_gpuLayers) + " [cuda]")) };

        addRow(AiSettingKind::GpuLayers, "gpu_layers", "Device / GPU Layers", gpuDetail);
        addRow(AiSettingKind::Threads, "threads", "CPU Threads (0=auto)", std::to_string(m_config.m_llm.m_threads));

        std::ostringstream tempSs{};
        tempSs << std::fixed << std::setprecision(2) << m_config.m_llm.m_temperature;
        addRow(AiSettingKind::Temperature, "temperature", "Temperature", tempSs.str());
        addRow(
            AiSettingKind::PrefixCaching,
            "prefix_caching",
            "Prefix Caching (RadixAttention)",
            onOff(m_config.m_llm.m_prefixCaching));

        addRow(
            AiSettingKind::BaseSystemPrompt,
            "base_system_prompt",
            "Base System Prompt",
            m_config.m_baseSystemPrompt);

        // Automatic GraphRAG & Static Analysis Opt-Out Toggles
        addRow(
            AiSettingKind::ContextEnabled,
            "context.enabled",
            "Spectre Context (Master)",
            onOff(m_config.m_context.m_enabled));
        addRow(
            AiSettingKind::ContextAst,
            "context.ast",
            "Supply AST Slices & Outlines",
            onOff(m_config.m_context.m_includeAst));
        addRow(
            AiSettingKind::ContextComplexity,
            "context.code_complexity",
            "Supply Code Complexity",
            onOff(m_config.m_context.m_includeCodeComplexity));

        addRow(
            AiSettingKind::ContextDuplicate,
            "context.duplicate_code",
            "Supply Duplicate Code Metrics",
            onOff(m_config.m_context.m_includeDuplicateCode));
        addRow(
            AiSettingKind::ContextFunctionDepth,
            "context.function_depth",
            "Supply Function Call Depth",
            onOff(m_config.m_context.m_includeFunctionDepth));

        addRow(
            AiSettingKind::ViolationDirectedDiamond,
            "violations.directed_diamond",
            "Violation: Directed Diamond",
            onOff(m_config.m_context.m_violationDirectedDiamond));
        addRow(
            AiSettingKind::ViolationDuplicateCall,
            "violations.duplicate_call",
            "Violation: Duplicate Call",
            onOff(m_config.m_context.m_violationDuplicateCall));
        addRow(
            AiSettingKind::ViolationPureLinearChain,
            "violations.pure_linear_chain",
            "Violation: Pure Linear Chain",
            onOff(m_config.m_context.m_violationPureLinearChain));
        addRow(
            AiSettingKind::ViolationShortFunction,
            "violations.short_function",
            "Violation: Short Function",
            onOff(m_config.m_context.m_violationShortFunction));

        // User-supplied commands
        for (const auto& [cmdKey, cmdVal] : m_config.m_commands)
        {
            addRow(AiSettingKind::CommandEntry, cmdKey, "Command [" + cmdKey + "]", cmdVal);
        }

        // Configured Roles (inspectable in preview pane)
        for (const auto& [roleName, role] : m_config.m_roles)
        {
            addRow(
                AiSettingKind::RoleInfo,
                roleName,
                "Role [" + roleName + "]",
                "write=" + std::to_string(role.m_writeDirs.size()) +
                " read=" + std::to_string(role.m_readDirs.size()) +
                " cmds=" + std::to_string(role.m_allowedCommands.size()));
        }

        addRow(
            AiSettingKind::EditTomlFile,
            "edit_toml",
            "[Open .spectre/ai.toml in Editor]",
            "Edit roles & raw TOML directly");

        model.clampSelection();
    }

    void AiModelPickerSource::refresh(MenuModel& model) const
    {
        model.m_title = "Select Model Weights (.gguf or model directory)";
        model.m_emptyHint = "(no .gguf files or subdirectories)";
        model.m_options.clear();
        model.m_showPreview = false;

        model.m_previewBuffer = nullptr;
        model.m_highlightTargetLineBg = false;
        m_entryPaths.clear();
        m_isDirectory.clear();

        m_isSelectableModel.clear();

        const std::filesystem::path curPath{ canonicalizeDir(m_currentDir) };
        const std::string curStr{ curPath.generic_string() };
        const std::string_view query{ model.m_query };

        // If current directory is a HuggingFace/safetensors model directory (has config.json), allow selecting it directly
        if(isModelDirectory(curPath))
        {
            model.m_options.push_back(MenuOption{ "[Select Current Model Directory]", "[config.json] " + curStr, curStr, 0ULL, 0ULL, false, false });
            m_entryPaths.push_back(curStr);

            m_isDirectory.push_back(false);
            m_isSelectableModel.push_back(true);
        }

        // Parent directory navigation
        if(curPath.has_parent_path() && curPath.parent_path() != curPath)
        {
            const std::string parentStr{ curPath.parent_path().generic_string() };
            if(query.empty() || containsCI("..", query))
            {
                model.m_options.push_back(MenuOption{ "../", parentStr, parentStr, 0ULL, 0ULL, false, false });
                m_entryPaths.push_back(parentStr);
                m_isDirectory.push_back(true);
                m_isSelectableModel.push_back(false);
            }
        }

        std::vector<std::filesystem::path> subdirs{};
        std::vector<std::filesystem::path> ggufFiles{};
        std::error_code ec{};

        for(std::filesystem::directory_iterator it{ curPath, std::filesystem::directory_options::skip_permission_denied, ec };
             !ec && it != std::filesystem::directory_iterator{};
             it.increment(ec))
        {
            std::error_code entryEc{};
            const std::string name{ it->path().filename().string() };
            if(!containsCI(name, query)) continue;

            if(it->is_directory(entryEc) && !entryEc)
            {
                if(name == ".git" || name == ".jj" || name == ".spectre") continue;

                subdirs.push_back(it->path());
            }
            else if(it->is_regular_file(entryEc) && !entryEc && isGgufFile(it->path()))
            {
                ggufFiles.push_back(it->path());
            }
        }

        auto byName = [](const std::filesystem::path& a, const std::filesystem::path& b)
        {
            return a.filename().string() < b.filename().string();
        };

        std::sort(subdirs.begin(), subdirs.end(), byName);
        std::sort(ggufFiles.begin(), ggufFiles.end(), byName);

        for (const std::filesystem::path& sub : subdirs)
        {
            const std::string fullStr{ sub.lexically_normal().generic_string() };
            const bool isModelDir{ isModelDirectory(sub) };
            model.m_options.push_back(MenuOption{ sub.filename().string() + "/", isModelDir ? "[model dir — Enter to open]" : "[dir]", fullStr, 0ULL, 0ULL, false, false });
            m_entryPaths.push_back(fullStr);

            m_isDirectory.push_back(true);
            m_isSelectableModel.push_back(false);
        }

        for (const std::filesystem::path& file : ggufFiles)
        {
            const std::string fullStr{ file.lexically_normal().generic_string() };
            model.m_options.push_back(MenuOption{ file.filename().string(), "[gguf model]", fullStr, 0ULL, 0ULL, false, false });
            m_entryPaths.push_back(fullStr);

            m_isDirectory.push_back(false);
            m_isSelectableModel.push_back(true);
        }

        model.clampSelection();
    }

    bool AiModelPickerSource::activateRow(const size_t rowIndex, std::string& outModelPath)
    {
        outModelPath.clear();
        if(rowIndex >= m_entryPaths.size()) return false;

        if(m_isSelectableModel[rowIndex])
        {
            outModelPath = m_entryPaths[rowIndex];
            return false;
        }

        if(m_isDirectory[rowIndex])
        {
            m_currentDir = m_entryPaths[rowIndex];
            return true;
        }

        return false;
    }

    bool AiModelPickerSource::tryConsumeTypedPath(std::string& inOutQuery)
    {
        if(inOutQuery.empty()) return false;

        const char last{ inOutQuery.back() };
        if(last != '/' && last != '\\') return false;

        const std::filesystem::path typed{ expandHomePath(inOutQuery) };
        const std::filesystem::path candidate{
            typed.is_absolute() ? typed : (canonicalizeDir(m_currentDir) / typed)
        };

        std::error_code ec{};
        if(std::filesystem::is_directory(candidate, ec) && !ec)
        {
            m_currentDir = canonicalizeDir(candidate.string()).generic_string();
            inOutQuery.clear();
            return true;
        }

        return false;
    }

    void AiSettingEditSource::refresh(MenuModel& model) const
    {
        model.m_title = "Edit " + m_label + " (Enter: save, Esc: cancel)";
        model.m_emptyHint = "";
        model.m_options.clear();
        model.m_showPreview = false;

        model.m_previewBuffer = nullptr;
        model.m_highlightTargetLineBg = false;

        const std::string previewVal{ model.m_query.empty() ? m_currentValue : model.m_query };
        model.m_options.push_back(MenuOption{ "Set to: " + previewVal, m_validationHint, previewVal, 0ULL, 0ULL, false, false });
        model.clampSelection();
    }

    void MenuSession::refresh()
    {
        std::visit([this](const auto& src)
        { using T = std::decay_t<decltype(src)>; if constexpr (!std::is_same_v<T, std::monostate>)
        { src.refresh(m_model); } }, m_source);
    }

    void MenuSession::setQuery(const std::string_view newQuery)
    {
        m_model.m_query = newQuery;
        if(auto* dirSrc{ std::get_if<WorkspaceDirectorySource>(&m_source) })
        {
            (void)dirSrc->tryConsumeTypedPath(m_model.m_query);
        }
        else if(auto* modelSrc{ std::get_if<AiModelPickerSource>(&m_source) })
        {
            (void)modelSrc->tryConsumeTypedPath(m_model.m_query);
        }

        m_model.m_selectedIndex = 0ULL;
        refresh();
    }
}
