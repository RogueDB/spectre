#include "menus/menu_sources.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <filesystem>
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
            if (symbolRelPath.empty()) return {};

            const std::filesystem::path rootPath{ rootDir.empty() ? "." : rootDir };
            const std::string normalizedSym{ normalizeRelativePath(symbolRelPath) };

            // Prefer exact path of an already-open buffer so dirty buffers are previewed/focused directly
            for (const Buffer* buf : openBuffers)
            {
                if (!buf || buf->m_filePath.empty()) continue;
                if (buf->m_filePath == symbolRelPath ||
                    normalizeRelativePath(buf->m_filePath) == normalizedSym ||
                    makeWorkspaceRelativePath(rootPath, std::filesystem::path(buf->m_filePath)) == normalizedSym)
                {
                    return buf->m_filePath;
                }
            }

            const std::filesystem::path symPath{ symbolRelPath };
            if (symPath.is_absolute() || rootDir.empty() || rootDir == ".")
            {
                return symbolRelPath;
            }
            return (rootPath / symPath).lexically_normal().string();
        }

        [[nodiscard]] std::string resolveTagPath(const TagRef& tag)
        {
            if (!tag.m_filePath.empty()) return tag.m_filePath;
            if (tag.m_buffer && !tag.m_buffer->m_filePath.empty()) return tag.m_buffer->m_filePath;
            return "[No Name]";
        }

        [[nodiscard]] std::string extractTagSnippet(const TagRef& tag, const size_t maxBytes = 120ULL)
        {
            if (!tag.m_buffer) return {};
            const auto& data = tag.m_buffer->m_data;
            const size_t totalBytes{ data.logicalSize() };
            if (totalBytes == 0ULL) return {};

            size_t byteIdx{ 0ULL };
            if (tag.m_line > 0U)
            {
                uint32_t currentLine{ 1U };
                while (byteIdx < totalBytes && currentLine < tag.m_line)
                {
                    if (data[byteIdx] == '\n') ++currentLine;
                    ++byteIdx;
                }
            }
            else
            {
                byteIdx = std::min(tag.m_byteOffset, totalBytes);
                while (byteIdx > 0ULL && data[byteIdx - 1ULL] != '\n') --byteIdx;
            }

            while (byteIdx < totalBytes && (data[byteIdx] == ' ' || data[byteIdx] == '\t' || data[byteIdx] == '\r'))
            {
                ++byteIdx;
            }

            std::string snippet;
            while (byteIdx < totalBytes && snippet.size() < maxBytes)
            {
                size_t nextIdx{ byteIdx };
                const char32_t cp{ data.codepointAt(byteIdx, &nextIdx) };
                if (cp == U'\n') break;
                if (cp == U'\r')
                {
                    byteIdx = (nextIdx > byteIdx) ? nextIdx : (byteIdx + 1ULL);
                    continue;
                }
                const size_t cpBytes{ (nextIdx > byteIdx) ? (nextIdx - byteIdx) : 1ULL };
                if (snippet.size() + cpBytes > maxBytes) break;

                if (cp == U'\t') snippet.push_back(' ');
                else if (cp >= 0x20U && cp != 0x7FU)
                {
                    for (size_t b{ byteIdx }; b < byteIdx + cpBytes; ++b) snippet.push_back(data[b]);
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
            if (file.is_open())
            {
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
            if (source.empty()) return;

            const std::string text{ buf.m_data.toString() };
            size_t lineStart{ 0ULL };
            uint32_t lineNum{ 1U };

            while (lineStart <= text.size())
            {
                const size_t lineEnd{ text.find('\n', lineStart) };
                const std::string_view lineView{
                    (lineEnd == std::string::npos)
                        ? std::string_view{ text }.substr(lineStart)
                        : std::string_view{ text }.substr(lineStart, lineEnd - lineStart)
                };

                size_t pos{ 0ULL };
                while ((pos = lineView.find(source, pos)) != std::string_view::npos)
                {
                    const size_t byteOffset{ lineStart + pos };
                    bool enabled{ defaultEnabled };

                    const auto prevIt = std::find_if(
                        previousMatches.begin(),
                        previousMatches.end(),
                        [&](const ReplaceMatchItem& prev) {
                            return prev.m_targetPath == targetPath &&
                                   prev.m_byteOffset == byteOffset &&
                                   prev.m_matchLength == source.size();
                        });
                    if (prevIt != previousMatches.end())
                    {
                        enabled = prevIt->m_enabled;
                    }

                    outMatches.push_back(ReplaceMatchItem{
                        displayPath + ":" + std::to_string(lineNum),
                        std::string{ lineView },
                        targetPath,
                        static_cast<size_t>(lineNum),
                        byteOffset,
                        source.size(),
                        enabled
                    });
                    pos += source.size();
                }

                if (lineEnd == std::string::npos) break;
                lineStart = lineEnd + 1ULL;
                ++lineNum;
            }
        }

        void ensureSourceTargetInputs(MenuModel& model)
        {
            if (model.m_inputs.size() != 2ULL)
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

            if (!model.m_replaceMatches.empty())
            {
                model.m_allChecked = std::all_of(
                    model.m_replaceMatches.begin(),
                    model.m_replaceMatches.end(),
                    [](const ReplaceMatchItem& m) { return m.m_enabled; });
            }

            model.m_options.clear();
            model.m_options.reserve(1ULL + model.m_replaceMatches.size());

            model.m_options.push_back(MenuOption{
                "[All] " + std::string{ model.m_allChecked ? "[x]" : "[ ]" },
                "Toggle all (" + std::to_string(model.m_replaceMatches.size()) + " matches)",
                {},
                0ULL,
                0ULL,
                true,
                model.m_allChecked
            });

            for (size_t i{ 0ULL }; i < model.m_replaceMatches.size(); ++i)
            {
                const ReplaceMatchItem& item{ model.m_replaceMatches[i] };
                const std::string mark{ item.m_enabled ? "[x]" : "[ ]" };
                model.m_options.push_back(MenuOption{
                    "[toggle] Match " + std::to_string(i) + " " + mark + " (" + item.m_label + ")",
                    item.m_detail,
                    item.m_targetPath,
                    item.m_line,
                    item.m_byteOffset,
                    true,
                    item.m_enabled
                });
            }

            model.clampSelection();
        }
    
        constexpr size_t kMaxReplaceFileBytes{ 2ULL * 1024ULL * 1024ULL };

        [[nodiscard]] bool isSafeTextFileForReplace(const std::filesystem::path& filePath) noexcept
        {
            std::error_code ec{};
            if (!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec))
            {
                return false;
            }

            const auto fileSize{ std::filesystem::file_size(filePath, ec) };
            if (ec || fileSize > kMaxReplaceFileBytes)
            {
                return false;
            }

            std::ifstream probe{ filePath, std::ios::binary };
            if (!probe.is_open())
            {
                return false;
            }

            std::array<char, 4096> sample{};
            probe.read(sample.data(), static_cast<std::streamsize>(sample.size()));
            const size_t n{ static_cast<size_t>(probe.gcount()) };
            for (size_t i{ 0ULL }; i < n; ++i)
            {
                if (sample[i] == '\0')
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string resolveSearchableFilePath(const std::filesystem::path& rootPath, const std::string& rawPath)
        {
            if (rawPath.empty()) return {};
            std::error_code ec{};
            const std::filesystem::path p{ rawPath };
            if (p.is_absolute() && std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec))
            {
                return p.string();
            }
            if (std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec))
            {
                return p.string();
            }
            const std::filesystem::path joined{ rootPath / p };
            if (std::filesystem::exists(joined, ec) && std::filesystem::is_regular_file(joined, ec))
            {
                return joined.string();
            }
            return {};
        }
    }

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

            if (!trimmed.empty())
            {
                int32_t s{ 0 };
                if (matchQueryAgainstLine(trimmed, sym.m_name, s))
                {
                    bestScore = std::max(bestScore, s + 60);
                    matched = true;
                }
                if (matchQueryAgainstLine(trimmed, label, s))
                {
                    bestScore = std::max(bestScore, s + 30);
                    matched = true;
                }
                if (!preview.empty() && matchQueryAgainstLine(trimmed, preview, s))
                {
                    bestScore = std::max(bestScore, s);
                    matched = true;
                }
            }

            if (!matched) return;

            const std::string targetPath{
                resolveSymbolTargetPath(sym.m_filePath, m_rootDir, m_openBuffers)
            };

            scored.push_back(ScoredSymbolOption{
                bestScore,
                sym.m_isImplementation,
                origIdx,
                MenuOption{
                    label,
                    preview,
                    targetPath,
                    sym.m_lineNumber,
                    0ULL,
                    false,
                    false
                }
            });
        };

        if (!m_initialSymbol.empty())
        {
            scored.reserve(m_matches.size());
            for (size_t i{ 0ULL }; i < m_matches.size(); ++i)
            {
                considerSymbol(m_matches[i].m_symbol, i);
            }
        }
        else if (m_index && !trimmed.empty())
        {
            const std::vector<IndexedSymbol> allSyms{ m_index->getAllSymbols() };
            for (size_t i{ 0ULL }; i < allSyms.size(); ++i)
            {
                considerSymbol(allSyms[i], i);
            }
        }

        if (!trimmed.empty())
        {
            std::sort(scored.begin(), scored.end(), [](const ScoredSymbolOption& a, const ScoredSymbolOption& b) {
                if (a.m_score != b.m_score) return a.m_score > b.m_score;
                if (a.m_isImpl != b.m_isImpl) return !a.m_isImpl;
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
            while (dir.starts_with("./") || dir.starts_with(".\\"))
            {
                dir.remove_prefix(2ULL);
            }
            while (dir.size() > 1ULL && (dir.back() == '/' || dir.back() == '\\'))
            {
                dir.remove_suffix(1ULL);
            }
            if (dir == ".") return {};
            std::string out{ dir };
            std::replace(out.begin(), out.end(), '\\', '/');
            return out;
        };

        if (!model.m_query.empty())
        {
            const auto matches{ fuzzySearchPaths(model.m_query, m_allFiles) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                const auto [filename, directory] = splitPath(m.m_filePath);
                model.m_options.push_back(MenuOption{
                    std::string(filename),
                    cleanRelDir(directory),
                    m.m_filePath,
                    0ULL,
                    0ULL,
                    false,
                    false
                });
            }
        }
        else if (!m_allFiles.empty())
        {
            std::vector<std::string> sorted{ m_allFiles };
            std::sort(sorted.begin(), sorted.end(), [](const std::string& a, const std::string& b) {
                const auto [fnA, dirA] = splitPath(a);
                const auto [fnB, dirB] = splitPath(b);
                return fnA != fnB ? caseInsensitiveLess(fnA, fnB) : caseInsensitiveLess(dirA, dirB);
            });

            model.m_options.reserve(sorted.size());
            for (const auto& path : sorted)
            {
                const auto [filename, directory] = splitPath(path);
                model.m_options.push_back(MenuOption{
                    std::string(filename),
                    cleanRelDir(directory),
                    path,
                    0ULL,
                    0ULL,
                    false,
                    false
                });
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
            if (b) paths.push_back(b->m_filePath.empty() ? "[No Name]" : b->m_filePath);
        }

        if (!model.m_query.empty())
        {
            const auto matches{ fuzzySearchPaths(model.m_query, paths) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                const auto [filename, directory] = splitPath(m.m_filePath);
                model.m_options.push_back(MenuOption{
                    std::string(filename),
                    std::string(directory),
                    m.m_filePath,
                    0ULL,
                    0ULL,
                    false,
                    false
                });
            }
        }
        else
        {
            std::sort(paths.begin(), paths.end(), [](const std::string& a, const std::string& b) {
                if (a == b) return false;
                if (a == "[No Name]") return false;
                if (b == "[No Name]") return true;
                const auto [fnA, dirA] = splitPath(a);
                const auto [fnB, dirB] = splitPath(b);
                return fnA != fnB ? caseInsensitiveLess(fnA, fnB) : caseInsensitiveLess(dirA, dirB);
            });

            model.m_options.reserve(paths.size());
            for (const auto& path : paths)
            {
                const auto [filename, directory] = splitPath(path);
                model.m_options.push_back(MenuOption{
                    std::string(filename),
                    std::string(directory),
                    path,
                    0ULL,
                    0ULL,
                    false,
                    false
                });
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

        if (m_targetBuffer && !model.m_query.empty())
        {
            const std::string path{ m_targetBuffer->m_filePath.empty() ? "[No Name]" : m_targetBuffer->m_filePath };
            const auto matches{ searchBufferContent(*m_targetBuffer, model.m_query, path) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                std::string label{ (m.m_lineNumber > 0ULL) ? ("Line " + std::to_string(m.m_lineNumber)) : m.m_filePath };
                model.m_options.push_back(MenuOption{
                    std::move(label),
                    m.m_matchPreview,
                    m.m_filePath,
                    m.m_lineNumber,
                    0ULL,
                    false,
                    false
                });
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

        if (model.m_query.length() >= 3ULL)
        {
            const std::string root{ m_projectRoot.empty() ? "." : m_projectRoot };
            const auto matches{ ripgrepSearchDirectory(root, model.m_query, m_ignoreFile) };
            model.m_options.reserve(matches.size());
            for (const auto& m : matches)
            {
                const auto [filename, directory] = splitPath(m.m_filePath);
                std::string label{ filename };
                if (m.m_lineNumber > 0ULL) label += ":" + std::to_string(m.m_lineNumber);
                model.m_options.push_back(MenuOption{
                    std::move(label),
                    !m.m_matchPreview.empty() ? m.m_matchPreview : std::string(directory),
                    m.m_filePath,
                    m.m_lineNumber,
                    0ULL,
                    false,
                    false
                });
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
            if (m.m_lineNumber > 0ULL) label += ":" + std::to_string(m.m_lineNumber);
            model.m_options.push_back(MenuOption{
                std::move(label),
                !m.m_matchPreview.empty() ? m.m_matchPreview : std::string(directory),
                m.m_filePath,
                m.m_lineNumber,
                0ULL,
                false,
                false
            });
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
        if (m_targetBuffer && !source.empty())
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
        if (!source.empty())
        {
            for (const Buffer* buf : m_openBuffers)
            {
                if (!buf) continue;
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
        if (!source.empty())
        {
            const std::string root{ m_projectRoot.empty() ? "." : m_projectRoot };
            const std::filesystem::path rootPath{ root };
            const auto candidates{ getSearchableFiles(root) };

            Buffer tempBuf{};
            for (const std::string& candidate : candidates)
            {
                const std::string resolved{ resolveSearchableFilePath(rootPath, candidate) };
                if (resolved.empty()) continue;
                if (!isSafeTextFileForReplace(std::filesystem::path{ resolved })) continue;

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
        while (qStart < model.m_query.size() && (model.m_query[qStart] == ' ' || model.m_query[qStart] == '\t')) ++qStart;
        size_t qEnd{ model.m_query.size() };
        while (qEnd > qStart && (model.m_query[qEnd - 1ULL] == ' ' || model.m_query[qEnd - 1ULL] == '\t')) --qEnd;
        const std::string_view trimmed{ std::string_view(model.m_query).substr(qStart, qEnd - qStart) };

        struct ScoredTagOption
        {
            int32_t score{ 0 };
            size_t origIdx{ 0ULL };
            MenuOption opt{};
        };

        std::vector<ScoredTagOption> scored;
        scored.reserve(m_allTags.size());

        for (size_t i{ 0ULL }; i < m_allTags.size(); ++i)
        {
            const TagRef& tag{ m_allTags[i] };
            const std::string path{ resolveTagPath(tag) };
            const std::string snippet{ extractTagSnippet(tag) };
            const auto [filename, directory] = splitPath(path);

            std::string label{ filename };
            if (tag.m_line > 0U) label += ":" + std::to_string(tag.m_line);

            int32_t bestScore{ 0 };
            bool matched{ trimmed.empty() };

            if (!trimmed.empty())
            {
                const std::string pathWithLine{ (tag.m_line > 0U) ? (path + ":" + std::to_string(tag.m_line)) : path };
                int32_t s{ 0 };
                if (matchQueryAgainstLine(trimmed, filename, s)) { bestScore = std::max(bestScore, s + 40); matched = true; }
                if (matchQueryAgainstLine(trimmed, pathWithLine, s)) { bestScore = std::max(bestScore, s + 20); matched = true; }
                if (!snippet.empty() && matchQueryAgainstLine(trimmed, snippet, s)) { bestScore = std::max(bestScore, s); matched = true; }
            }

            if (matched)
            {
                scored.push_back(ScoredTagOption{
                    bestScore,
                    i,
                    MenuOption{
                        std::move(label),
                        !snippet.empty() ? snippet : std::string(directory),
                        path,
                        tag.m_line,
                        tag.m_byteOffset,
                        false,
                        false
                    }
                });
            }
        }

        if (!trimmed.empty())
        {
            std::sort(scored.begin(), scored.end(), [](const ScoredTagOption& a, const ScoredTagOption& b) {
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

        for (size_t slot{ 0ULL }; slot < MacroBank::kSlotCount; ++slot)
        {
            const std::string label{ "Macro @" + std::to_string(slot) };
            const std::string detail{ "Macro register " + std::to_string(slot) };
            if (!model.m_query.empty())
            {
                const bool matchLabel{ label.find(model.m_query) != std::string::npos };
                const bool matchDetail{ detail.find(model.m_query) != std::string::npos };
                if (!matchLabel && !matchDetail) continue;
            }
            model.m_options.push_back(MenuOption{
                label,
                detail,
                {},
                slot,
                0ULL,
                false,
                false
            });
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
        if (!std::filesystem::is_directory(searchDir, ec) || ec)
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
            for (size_t i{ 0ULL }; i < sv.size(); ++i)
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
            if (ec) break;
            const std::string entryName{ entry.path().filename().string() };
            if (entryName.empty() || entryName == ".git" || entryName == ".jj") continue;

            const std::string lowerName{ toLowerStr(entryName) };
            if (!lowerPrefix.empty() && !lowerName.starts_with(lowerPrefix)) continue;

            std::error_code typeEc{};
            const bool isDir{ entry.is_directory(typeEc) && !typeEc };
            candidates.push_back(Candidate{ dirPrefix + entryName + (isDir ? "/" : ""), isDir });
        }

        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
            if (a.m_isDir != b.m_isDir) return a.m_isDir;
            return a.m_relPath < b.m_relPath;
        });

        model.m_options.reserve(candidates.size());
        for (const Candidate& c : candidates)
        {
            model.m_options.push_back(MenuOption{
                c.m_relPath,
                c.m_isDir ? "[dir]" : "[file]",
                (baseDir / c.m_relPath).lexically_normal().string(),
                0ULL,
                0ULL
            });
        }

        model.clampSelection();
    }

    void MenuSession::refresh()
    {
        std::visit([this](const auto& src) {
            using T = std::decay_t<decltype(src)>;
            if constexpr (!std::is_same_v<T, std::monostate>)
            {
                src.refresh(m_model);
            }
        }, m_source);
    }

    void MenuSession::setQuery(const std::string_view newQuery)
    {
        m_model.m_query = newQuery;
        m_model.m_selectedIndex = 0ULL;
        refresh();
    }
}
