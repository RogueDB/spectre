#include "workspace/workspace.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <type_traits>
#include <utility>

#include "document/appearance.h"

namespace rogue
{
    namespace
    {
        constexpr std::chrono::seconds kCompactionIdleInterval{ 5 };

        struct AdapterSpec
        {
            Language m_lang;
            const TSLanguage* (*m_langFn)();
            std::decay_t<decltype(kCHighlightQuery)> m_query;
        };

        const std::array<AdapterSpec, 11> kAdapterSpecs{{
            { Language::C,          tree_sitter_c,          kCHighlightQuery        },
            { Language::Cpp,        tree_sitter_cpp,        kCppHighlightQuery      },
            { Language::Go,         tree_sitter_go,         kGoHighlightQuery       },
            { Language::JavaScript, tree_sitter_javascript, kJsHighlightQuery       },
            { Language::Rust,       tree_sitter_rust,       kRustHighlightQuery     },
            { Language::Java,       tree_sitter_java,       kJavaHighlightQuery     },
            { Language::CSharp,     tree_sitter_c_sharp,    kCSharpHighlightQuery   },
            { Language::Python,     tree_sitter_python,     kPythonHighlightQuery   },
            { Language::Proto,      tree_sitter_proto,      kProtoHighlightQuery    },
            { Language::TypeScript, tree_sitter_typescript, kTsHighlightQuery       },
            { Language::Markdown,   tree_sitter_markdown,   kMarkdownHighlightQuery },
        }};

        struct SplitSizes
        {
            uint32_t m_first{ 0U };
            uint32_t m_second{ 0U };
        };

        struct TextDiff
        {
            size_t m_prefix{ 0ULL };
            size_t m_erasedCount{ 0ULL };
            std::string_view m_replacement{};
        };

        [[nodiscard]] TextDiff computeTextDiff(const std::string_view before, const std::string_view after) noexcept
        {
            const size_t minLen{ std::min(before.size(), after.size()) };
            size_t prefix{ 0ULL };
            while (prefix < minLen && before[prefix] == after[prefix]) ++prefix;

            size_t suffix{ 0ULL };
            const size_t maxSuffix{ minLen - prefix };
            while (suffix < maxSuffix &&
                   before[before.size() - 1ULL - suffix] == after[after.size() - 1ULL - suffix])
            {
                ++suffix;
            }

            return TextDiff{ prefix, before.size() - prefix - suffix, after.substr(prefix, after.size() - prefix - suffix) };
        }

        [[nodiscard]] constexpr SplitSizes computeSplitSizes(const uint32_t extent, const float ratio) noexcept
        {
            const uint32_t usable{ (extent > 1U) ? (extent - 1U) : 0U };
            const uint32_t first{ static_cast<uint32_t>(static_cast<float>(usable) * ratio) };
            return SplitSizes{ first, usable - first };
        }

        void drawSeparatorLine(
            ViewBuffer& buffer,
            const uint32_t startIdx,
            const uint32_t stride,
            const uint32_t count,
            const char32_t glyph,
            const char32_t crossGlyph,
            const bool joinStart,
            const bool joinEnd) noexcept
        {
            const size_t cap{ buffer.m_codepoints.size() };
            for (uint32_t i{ 0U }; i < count; ++i)
            {
                const uint32_t idx{ startIdx + (i * stride) };
                if (idx >= cap) break;
                const char32_t existing{ buffer.m_codepoints[idx] };
                buffer.m_codepoints[idx] = (existing == crossGlyph || existing == U'+') ? U'+' : glyph;
                buffer.m_foreground[idx] = GUTTER_FOREGROUND;
                buffer.m_background[idx] = BACKGROUND;
                const size_t word{ static_cast<size_t>(idx) >> 6ULL };
                const uint64_t mask{ ~(1ULL << (idx & 63U)) };
                if (word < buffer.m_bold.size()) buffer.m_bold[word] &= mask;
                if (word < buffer.m_italic.size()) buffer.m_italic[word] &= mask;
                if (word < buffer.m_underline.size()) buffer.m_underline[word] &= mask;
            }
            auto join = [&](const uint32_t idx) noexcept {
                if (idx < cap && (buffer.m_codepoints[idx] == crossGlyph || buffer.m_codepoints[idx] == U'+'))
                {
                    buffer.m_codepoints[idx] = U'+';
                }
            };
            if (joinStart) join(startIdx - stride);
            if (joinEnd) join(startIdx + (count * stride));
        }

        [[nodiscard]] constexpr uint32_t rangeDistance(const uint32_t pos, const uint32_t start, const uint32_t end) noexcept
        {
            return (pos < start) ? (start - pos) : ((pos >= end) ? (pos - (end - 1U)) : 0U);
        }

        [[nodiscard]] constexpr size_t saturatingSub(const size_t value, const size_t amount) noexcept
        {
            return (value > amount) ? (value - amount) : 0ULL;
        }

        void shiftTrailingSpansAfterErase(std::vector<CursorEditSpan>& spans, const size_t startIndex, const size_t eraseLength) noexcept
        {
            for (size_t j{ startIndex }; j < spans.size(); ++j)
            {
                spans[j].m_curBegin = saturatingSub(spans[j].m_curBegin, eraseLength);
                spans[j].m_curEnd = saturatingSub(spans[j].m_curEnd, eraseLength);
            }
        }

        [[nodiscard]] bool isVirtualBufferPath(const std::string_view path) noexcept
        {
            return path.empty() || path == "[Help - Keybindings]" || path == "[No Name]" || path.starts_with("[Buffer@");
        }

        [[nodiscard]] bool shouldSkipDirectoryName(const std::string_view name) noexcept
        {
            return name == ".git" || name == ".jj" || name == ".svn" || name == ".spectre" ||
                   name == "node_modules" || name == "target" || name == "build" || name.starts_with("bazel-");
        }

        [[nodiscard]] std::vector<std::string> defaultEnumerateWorkspaceFiles(const std::filesystem::path& root)
        {
            std::vector<std::string> files;
            std::error_code ec;
            if (root.empty() || !std::filesystem::exists(root, ec) || ec) return files;

            files.reserve(256ULL);
            std::filesystem::recursive_directory_iterator it{ root, std::filesystem::directory_options::skip_permission_denied, ec };
            for (const std::filesystem::recursive_directory_iterator endIt{}; !ec && it != endIt; it.increment(ec))
            {
                std::error_code entryEc;
                const std::filesystem::path entryPath{ it->path() };
                if (it->is_directory(entryEc) && !entryEc)
                {
                    if (shouldSkipDirectoryName(entryPath.filename().generic_string())) it.disable_recursion_pending();
                }
                else if (it->is_regular_file(entryEc) && !entryEc)
                {
                    std::string s{ entryPath.lexically_normal().generic_string() };
                    while (s.starts_with("./")) s.erase(0ULL, 2ULL);
                    files.push_back(std::move(s));
                }
            }
            return files;
        }

        [[nodiscard]] constexpr size_t shiftOffsetForDelta(
            const size_t offset, const size_t begin, const size_t oldLen, const size_t newLen, const size_t maxBytes) noexcept
        {
            if (offset <= begin) return std::min(offset, maxBytes);
            if (offset >= begin + oldLen) return std::min((offset - oldLen) + newLen, maxBytes);
            return std::min(begin + newLen, maxBytes);
        }

        void coalesceCursorEditSpans(std::vector<CursorEditSpan>& spans)
        {
            if (spans.size() < 2ULL) return;
            std::sort(spans.begin(), spans.end(), [](const CursorEditSpan& a, const CursorEditSpan& b) noexcept {
                return (a.m_origBegin != b.m_origBegin) ? (a.m_origBegin < b.m_origBegin) : (a.m_curBegin < b.m_curBegin);
            });

            size_t outIdx{ 0ULL };
            for (size_t i{ 1ULL }; i < spans.size(); ++i)
            {
                if (spans[i].m_origBegin < spans[outIdx].m_origEnd || spans[i].m_curBegin < spans[outIdx].m_curEnd)
                {
                    spans[outIdx].m_origEnd = std::max(spans[outIdx].m_origEnd, spans[i].m_origEnd);
                    spans[outIdx].m_curEnd = std::max(spans[outIdx].m_curEnd, spans[i].m_curEnd);
                }
                else if (++outIdx != i)
                {
                    spans[outIdx] = spans[i];
                }
            }
            spans.resize(outIdx + 1ULL);
        }

        [[nodiscard]] std::string normalizeBufferFilePath(const std::string_view rawPath)
        {
            if (isVirtualBufferPath(rawPath)) return std::string{ rawPath };

            namespace fs = std::filesystem;
            const fs::path p{ rawPath };

            if (p.is_absolute())
            {
                std::string absStr{ p.lexically_normal().generic_string() };
#ifdef _WIN32
                if (absStr.size() >= 2ULL && absStr[1] == ':' && absStr[0] >= 'a' && absStr[0] <= 'z')
                {
                    absStr[0] = static_cast<char>(absStr[0] - 'a' + 'A');
                }
#endif
                return absStr;
            }

            std::string normStr{ p.lexically_normal().generic_string() };
            while (normStr.starts_with("./"))
            {
                normStr.erase(0ULL, 2ULL);
            }
            return normStr.empty() ? std::string{ rawPath } : normStr;
        }

        [[nodiscard]] bool pathsReferToSameFile(
            const std::string_view a,
            const std::string_view b,
            const std::string_view activeDir) noexcept
        {
            if (a == b) return true;
            if (isVirtualBufferPath(a) || isVirtualBufferPath(b)) return false;

            const std::string normA{ normalizeBufferFilePath(a) };
            const std::string normB{ normalizeBufferFilePath(b) };
            if (normA == normB) return true;

#ifdef _WIN32
            if (normA.size() == normB.size() &&
                std::equal(normA.begin(), normA.end(), normB.begin(), [](const unsigned char ca, const unsigned char cb) noexcept {
                    return std::tolower(ca) == std::tolower(cb);
                }))
            {
                return true;
            }
#endif
            namespace fs = std::filesystem;
            std::error_code ec1{}, ec2{};
            const fs::path base{ activeDir.empty() ? "." : activeDir };
            const fs::path absA{ fs::weakly_canonical(fs::path{ normA }.is_relative() ? (base / fs::path{ normA }) : fs::path{ normA }, ec1) };
            const fs::path absB{ fs::weakly_canonical(fs::path{ normB }.is_relative() ? (base / fs::path{ normB }) : fs::path{ normB }, ec2) };
            if (!ec1 && !ec2 && !absA.empty() && absA == absB) return true;

            return false;
        }
        
        [[nodiscard]] uint32_t countAxisWeight(const LayoutNode* node, const SplitDirection axis) noexcept
        {
            if (!node || node->isLeaf() || node->m_split != axis) return 1U;
            return countAxisWeight(node->m_first.get(), axis) +
                   countAxisWeight(node->m_second.get(), axis);
        }

        void rebalanceLayoutRatios(LayoutNode* node) noexcept
        {
            if (!node || node->isLeaf()) return;

            rebalanceLayoutRatios(node->m_first.get());
            rebalanceLayoutRatios(node->m_second.get());

            const uint32_t firstWeight{ countAxisWeight(node->m_first.get(), node->m_split) };
            const uint32_t secondWeight{ countAxisWeight(node->m_second.get(), node->m_split) };
            const uint32_t totalWeight{ firstWeight + secondWeight };
            if (totalWeight > 0U)
            {
                node->m_ratio = static_cast<float>(firstWeight) / static_cast<float>(totalWeight);
            }
        }
    } // namespace

    const TSLanguage* Workspace::resolveTreeSitterLanguage(const Language lang) noexcept
    {
        if (lang == Language::None || lang == Language::Markdown) return nullptr;
        for (const AdapterSpec& spec : kAdapterSpecs)
        {
            if (spec.m_lang == lang) return spec.m_langFn();
        }
        return nullptr;
    }

    const TSLanguage* Workspace::resolveTreeSitterLanguageForPath(const std::string_view filePath) noexcept
    {
        const std::string ext{ std::filesystem::path{ filePath }.extension().string() };
        if (ext == ".c") return resolveTreeSitterLanguage(Language::C);
        if (ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".cpp" || ext == ".cc" || ext == ".cxx")
        {
            return resolveTreeSitterLanguage(Language::Cpp);
        }
        if (ext == ".go") return resolveTreeSitterLanguage(Language::Go);
        if (ext == ".js" || ext == ".jsx" || ext == ".mjs") return resolveTreeSitterLanguage(Language::JavaScript);
        if (ext == ".rs") return resolveTreeSitterLanguage(Language::Rust);
        if (ext == ".java") return resolveTreeSitterLanguage(Language::Java);
        if (ext == ".cs") return resolveTreeSitterLanguage(Language::CSharp);
        if (ext == ".py") return resolveTreeSitterLanguage(Language::Python);
        if (ext == ".proto") return resolveTreeSitterLanguage(Language::Proto);
        if (ext == ".ts" || ext == ".tsx") return resolveTreeSitterLanguage(Language::TypeScript);
        return nullptr;
    }

    void Workspace::syncWindowMetrics(Window& window)
    {
        const Buffer& doc{ window.getDocument() };

        if (!m_repoAnalysis || !m_repoAnalysis->m_valid || isVirtualBufferPath(doc.m_filePath))
        {
            window.m_duplicatePercent = 0.0f;
            window.m_cyclomaticComplexity = 0U;
            window.m_inFunction = false;
            window.m_currentFunctionName.clear();
            window.m_functionComplexity = 0U;
            window.m_functionCallDepth = 0U;
            window.m_functionCallDepthInfinite = false;
            window.m_metricsBuffer = &doc;
            window.m_metricsCursorOffset = window.m_cursorIndex;
            window.m_metricsGeneration = m_repoAnalysis ? m_repoAnalysis->m_generation : 0ULL;
            return;
        }

        if (window.m_metricsGeneration == m_repoAnalysis->m_generation &&
            window.m_metricsBuffer == &doc &&
            window.m_metricsCursorOffset == window.m_cursorIndex)
        {
            return;
        }

        window.m_metricsGeneration = m_repoAnalysis->m_generation;
        window.m_metricsBuffer = &doc;
        window.m_metricsCursorOffset = window.m_cursorIndex;

        const FileAnalysisResult* fileMetrics{ m_repoAnalysis->findFile(doc.m_filePath) };
        if (!fileMetrics)
        {
            window.m_duplicatePercent = 0.0f;
            window.m_cyclomaticComplexity = 0U;
            window.m_inFunction = false;
            window.m_currentFunctionName.clear();
            window.m_functionComplexity = 0U;
            window.m_functionCallDepth = 0U;
            window.m_functionCallDepthInfinite = false;
            return;
        }

        window.m_duplicatePercent = static_cast<float>(fileMetrics->duplicationRatio() * 100.0);
        window.m_cyclomaticComplexity = fileMetrics->m_totalComplexity;

        const uint32_t cursorLine{ window.getCursorLineNumber() };
        if (const FunctionMetrics* fn{ m_repoAnalysis->findEnclosingFunction(doc.m_filePath, cursorLine) })
        {
            window.m_inFunction = true;
            window.m_currentFunctionName = fn->m_name;
            window.m_functionComplexity = fn->m_cyclomaticComplexity;
            window.m_functionCallDepth = fn->m_maxCallDepth;
            window.m_functionCallDepthInfinite = fn->hasInfiniteCallDepth();
        }
        else
        {
            window.m_inFunction = false;
            window.m_currentFunctionName.clear();
            window.m_functionComplexity = 0U;
            window.m_functionCallDepth = 0U;
            window.m_functionCallDepthInfinite = false;
        }
    }

    LayoutNode* Workspace::getFirstLeaf(LayoutNode* node) noexcept
    {
        while (node && !node->isLeaf())
        {
            node = node->m_first ? node->m_first.get() : node->m_second.get();
        }
        return node;
    }

    LayoutNode* Workspace::getNextLeaf(LayoutNode* curr) noexcept
    {
        while (curr && curr->m_parent)
        {
            LayoutNode* parent{ curr->m_parent };
            if (parent->m_first.get() == curr && parent->m_second) return getFirstLeaf(parent->m_second.get());
            curr = parent;
        }
        return nullptr;
    }

    template <bool IsConst>
    Workspace::IteratorImpl<IsConst>::IteratorImpl(WorkspacePtr ws, NodePtr node, const size_t overlayIdx) noexcept
        : m_workspace(ws), m_node(node), m_overlayIndex(overlayIdx)
    {}

    template <bool IsConst>
    void Workspace::IteratorImpl<IsConst>::advanceToValidOverlay() noexcept
    {
        if (m_workspace && m_overlayIndex > m_workspace->m_overlays.size())
        {
            m_overlayIndex = m_workspace->m_overlays.size();
        }
    }

    template <bool IsConst>
    typename Workspace::IteratorImpl<IsConst>::reference Workspace::IteratorImpl<IsConst>::operator*() const noexcept
    {
        if (m_node && m_node->m_window) return m_node->m_window;
        if (m_workspace && m_overlayIndex < m_workspace->m_overlays.size())
        {
            return const_cast<Window*>(&m_workspace->m_overlays[m_overlayIndex]);
        }
        return nullptr;
    }

    template <bool IsConst>
    Workspace::IteratorImpl<IsConst>& Workspace::IteratorImpl<IsConst>::operator++() noexcept
    {
        if (m_node)
        {
            m_node = getNextLeaf(const_cast<LayoutNode*>(m_node));
            if (!m_node) m_overlayIndex = 0ULL;
        }
        else if (m_workspace && m_overlayIndex < m_workspace->m_overlays.size())
        {
            ++m_overlayIndex;
        }
        return *this;
    }

    template <bool IsConst>
    Workspace::IteratorImpl<IsConst> Workspace::IteratorImpl<IsConst>::operator++(int) noexcept
    {
        IteratorImpl tmp{ *this };
        ++(*this);
        return tmp;
    }

    template class Workspace::IteratorImpl<false>;
    template class Workspace::IteratorImpl<true>;

    Workspace::iterator Workspace::begin() noexcept              { return iterator{ this, getFirstLeaf(m_root), 0ULL }; }
    Workspace::iterator Workspace::end() noexcept                { return iterator{ this, nullptr, m_overlays.size() }; }
    Workspace::const_iterator Workspace::begin() const noexcept  { return cbegin(); }
    Workspace::const_iterator Workspace::end() const noexcept    { return cend(); }
    Workspace::const_iterator Workspace::cbegin() const noexcept { return const_iterator{ this, getFirstLeaf(m_root), 0ULL }; }
    Workspace::const_iterator Workspace::cend() const noexcept   { return const_iterator{ this, nullptr, m_overlays.size() }; }

    Workspace::Workspace() : Workspace(".") {}

    Workspace::Workspace(const std::string_view workingDirectory, JjCommandRunner jjRunner)
        : m_jjClient(workingDirectory.empty() ? "." : workingDirectory, std::move(jjRunner))
        , m_activeDirectory(workingDirectory.empty() ? "." : workingDirectory)
        , m_rootWindow(m_defaultBuffer)
    {
        m_defaultBuffer.setFilePath("[Help - Keybindings]");
        m_defaultBuffer.m_isDirty = false;
        m_openBuffers.push_back(&m_defaultBuffer);

        m_rootWindow.m_gutterWidth = 6U;
        m_rootWindow.m_depth = 0U;
        m_rootNode.m_window = &m_rootWindow;
        m_root = &m_rootNode;
        m_activeWindow = &m_rootWindow;
    }

    Workspace::~Workspace()
    {
        for (const Buffer* buf : m_openBuffers)
        {
            if (buf && !isVirtualBufferPath(buf->m_filePath))
            {
                m_history.saveFileHistory(m_activeDirectory, historyKeyFor(*buf));
            }
        }

        dismissCompletionPopup();
        clearParameterHints();
        m_backgroundIndexer.stop();
        if (!m_backgroundIndexer.cachePath().empty() &&
            (m_backgroundIndexer.isCacheDirty() || m_symbolIndex.hasPendingCompaction()))
        {
            m_symbolIndex.compact();
            m_backgroundIndexer.saveCache();
        }
    }

    void Workspace::setActiveDirectory(const std::string_view path)
    {
        m_activeDirectory = path.empty() ? "." : std::string{ path };
        m_jjClient.setWorkingDirectory(m_activeDirectory);
    }
    
    void Workspace::setName(const std::string_view name)
    {
        size_t start{ 0ULL };
        while (start < name.size() && std::isspace(static_cast<unsigned char>(name[start]))) ++start;
        size_t end{ name.size() };
        while (end > start && std::isspace(static_cast<unsigned char>(name[end - 1ULL]))) --end;
        m_name = std::string{ name.substr(start, end - start) };
    }

    std::string Workspace::displayName() const
    {
        if (!m_name.empty()) return m_name;

        std::error_code ec{};
        std::filesystem::path p{ m_activeDirectory };
        if (p.empty() || p == ".")
        {
            const std::filesystem::path cwd{ std::filesystem::current_path(ec) };
            if (!ec && !cwd.empty()) p = cwd;
        }

        std::filesystem::path norm{ p.lexically_normal() };
        std::string leaf{ norm.filename().string() };
        if (leaf.empty() && norm.has_parent_path())
        {
            leaf = norm.parent_path().filename().string();
        }
        return leaf.empty() ? std::string{ "workspace" } : leaf;
    }

    bool Workspace::startSymbolIndexing(
        const std::filesystem::path& workspaceRoot,
        FileEnumerator enumerator,
        const std::filesystem::path& cachePathOverride)
    {
        const std::filesystem::path resolvedRoot{ workspaceRoot.empty() ? std::filesystem::path(m_activeDirectory) : workspaceRoot };
        if (resolvedRoot.empty()) return false;

        const std::filesystem::path cachePath{ cachePathOverride.empty() ? resolveIndexCachePath(resolvedRoot) : cachePathOverride };
        return m_backgroundIndexer.startIndexing(
            resolvedRoot,
            enumerator ? std::move(enumerator) : FileEnumerator{ defaultEnumerateWorkspaceFiles },
            cachePath);
    }

    void Workspace::refreshBufferSymbols(const Buffer& buffer)
    {
        if (isVirtualBufferPath(buffer.m_filePath)) return;
        int64_t mtimeNs{ 0LL };
        uint64_t fileSize{ 0ULL };
        readFileMetadata(std::filesystem::path(buffer.m_filePath), mtimeNs, fileSize);
        m_backgroundIndexer.refreshBuffer(buffer, "", mtimeNs);
    }

    TreeSitterAdapter* Workspace::getOrInitializeAdapter(const Language lang)
    {
        for (size_t i{ 0ULL }; i < kAdapterSpecs.size(); ++i)
        {
            if (kAdapterSpecs[i].m_lang != lang) continue;
            if (!m_adapterInitialized[i])
            {
                m_adapters[i].initializeLanguage(kAdapterSpecs[i].m_langFn(), kAdapterSpecs[i].m_query);
                m_adapterInitialized[i] = true;
            }
            return &m_adapters[i];
        }
        return nullptr;
    }

    void Workspace::syncUserTags()
    {
        if (m_user) m_user->syncTagsWithBuffers(m_openBuffers, &m_defaultBuffer);
    }

    void Workspace::highlightBuffer(Buffer& buffer)
    {
        if (buffer.m_language == Language::None)
        {
            buffer.m_isDirty = false;
            return;
        }
        if (TreeSitterAdapter* adapter{ getOrInitializeAdapter(buffer.m_language) })
        {
            adapter->parse(buffer);
            adapter->applyHighlighting(buffer);
            buffer.m_isDirty = false;
        }
    }

    void Workspace::updateDirtyBuffers()
    {
        if (m_defaultBuffer.m_isDirty) highlightBuffer(m_defaultBuffer);
        for (Buffer* b : m_openBuffers)
        {
            if (b && b->m_isDirty) highlightBuffer(*b);
        }
        m_backgroundIndexer.tickCompaction(kCompactionIdleInterval);
    }

    void Workspace::handOffToAgent() noexcept
    {
        if (m_agent)
        {
            m_lease.yieldToAgent();
            m_agent->m_state = AgentState::Running;
        }
    }

    void Workspace::requestUserControl() noexcept
    {
        m_lease.requestUserControl();
        if (m_agent && m_lease.canAgentEdit()) m_agent->m_state = AgentState::Yielding;
    }

    void Workspace::completeAgentHandBack()
    {
        m_lease.returnToUser();
        if (m_agent) m_agent->m_state = AgentState::Idle;
        reconcileCursors();
        syncUserTags();
    }

    Buffer& Workspace::createBuffer(const std::string_view filePath)
    {
        if (!filePath.empty() && !isVirtualBufferPath(filePath))
        {
            if (Buffer* existing{ findBufferByPath(filePath) })
            {
                return *existing;
            }
        }
        Buffer& buf{ m_buffers.emplace_back() };
        if (!filePath.empty())
        {
            buf.setFilePath(normalizeBufferFilePath(filePath));
        }
        m_openBuffers.push_back(&buf);
        return buf;
    }

    Buffer* Workspace::findBufferByPath(const std::string_view filePath) noexcept
    {
        if (filePath.empty()) return nullptr;
        for (Buffer* b : m_openBuffers)
        {
            if (b && pathsReferToSameFile(b->m_filePath, filePath, m_activeDirectory)) return b;
        }
        return nullptr;
    }

    bool Workspace::closeBuffer(Buffer* target)
    {
        if (!target || target == &m_defaultBuffer) return false;
        if (std::find(m_openBuffers.begin(), m_openBuffers.end(), target) == m_openBuffers.end()) return false;

        if (m_pendingEdit.m_active && m_pendingEdit.m_buffer == target) commitEditCapture(*target);
        autoSaveBuffer(*target);
        if (!isVirtualBufferPath(target->m_filePath))
        {
            m_history.saveFileHistory(m_activeDirectory, historyKeyFor(*target));
        }
        std::erase(m_openBuffers, target);

        Buffer& fallback{ m_openBuffers.empty() ? m_defaultBuffer : *m_openBuffers.back() };
        for (Window* w : *this)
        {
            if (w && &w->getDocument() == target)
            {
                w->setDocument(fallback);
                w->m_cursorIndex = std::min(fallback.m_savedCursorOffset, fallback.m_data.logicalSize());
                w->m_scrollOffset = fallback.m_savedScrollOffset;
                w->m_preferredColumn = fallback.m_savedPreferredColumn;
            }
        }

        if (m_user)
        {
            m_user->clearHistoryFor(target);
            syncUserTags();
        }
        
        std::erase_if(m_terminals, [target](const TerminalSession& s) { return s.m_buffer == target; });
        return true;
    }

    bool Workspace::autoSaveBuffer(Buffer& buffer)
    {
        if (!buffer.m_modified || isVirtualBufferPath(buffer.m_filePath)) return false;

        std::ofstream out{ buffer.m_filePath, std::ios::binary | std::ios::trunc };
        if (!out.is_open()) return false;

        const std::string_view prefix{ buffer.m_data.prefix() };
        const std::string_view suffix{ buffer.m_data.suffix() };
        if (!prefix.empty()) out.write(prefix.data(), static_cast<std::streamsize>(prefix.size()));
        if (!suffix.empty()) out.write(suffix.data(), static_cast<std::streamsize>(suffix.size()));
        out.flush();
        if (!out.good()) return false;

        buffer.m_modified = false;
        if (m_repoAnalysis) m_repoAnalysis->m_dirty = true;
        return true;
    }

    void Workspace::autoSaveIfOpen(const Buffer& buffer)
    {
        for (Buffer* openBuf : m_openBuffers)
        {
            if (openBuf == &buffer) { autoSaveBuffer(*openBuf); return; }
        }
    }

    void Workspace::autoSaveAllBuffers()
    {
        for (Buffer* buf : m_openBuffers)
        {
            if (!buf) continue;
            autoSaveBuffer(*buf);
            if (!isVirtualBufferPath(buf->m_filePath))
            {
                m_history.saveFileHistory(m_activeDirectory, historyKeyFor(*buf));
            }
        }
    }

    void Workspace::reanchorTrackedBuffers(const bool reloadFromDisk)
    {
        for (Buffer* buf : m_openBuffers)
        {
            if (!buf || isVirtualBufferPath(buf->m_filePath)) continue;
            if (reloadFromDisk)
            {
                std::ifstream in{ buf->m_filePath, std::ios::binary | std::ios::ate };
                if (!in.is_open()) continue;

                std::string diskText;
                if (const std::streampos endPos{ in.tellg() }; endPos > 0)
                {
                    diskText.resize(static_cast<size_t>(endPos));
                    in.seekg(0, std::ios::beg);
                    in.read(diskText.data(), static_cast<std::streamsize>(diskText.size()));
                    diskText.resize(static_cast<size_t>(in.gcount()));
                    std::erase(diskText, '\r');
                }
                buf->replaceText(diskText);
                buf->m_modified = false;
                refreshBufferSymbols(*buf);
            }
            m_history.discardFileHistory(historyKeyFor(*buf), buf->m_data.toString());
        }
    }

    bool Workspace::jjNew(const std::string_view message)
    {
        autoSaveAllBuffers();
        if (!m_jjClient.createNewChange(message)) return false;
        reanchorTrackedBuffers(false);
        return true;
    }

    bool Workspace::jjUndo()
    {
        autoSaveAllBuffers();
        if (!m_jjClient.undoOperation()) return false;
        reanchorTrackedBuffers(true);
        reconcileCursors();
        syncUserTags();
        return true;
    }

    void Workspace::resetLayoutToSingleWindow(Buffer& buffer)
    {
        m_windows.clear();
        m_rootNode.m_first.reset();
        m_rootNode.m_second.reset();
        m_rootNode.m_parent = nullptr;
        m_rootNode.m_window = &m_rootWindow;
        m_rootWindow.setDocument(buffer);
        m_root = &m_rootNode;
        m_activeWindow = &m_rootWindow;
    }

    Window& Workspace::emplaceLayoutWindow(Buffer& buffer)
    {
        Window& win{ m_windows.emplace_back(buffer) };
        win.m_gutterWidth = m_rootWindow.m_gutterWidth;
        win.m_depth = 0U;
        return win;
    }

    std::string Workspace::historyKeyFor(const Buffer& buffer) const
    {
        if (!buffer.m_filePath.empty() && buffer.m_filePath != "[No Name]") return buffer.m_filePath;
        return "[Buffer@" + std::to_string(reinterpret_cast<uintptr_t>(&buffer)) + "]";
    }

    void Workspace::anchorBufferHistory(const Buffer& buffer, const bool captureDiskAnchor)
    {
        const std::string fileKey{ historyKeyFor(buffer) };
        const std::string text{ buffer.m_data.toString() };
        if (captureDiskAnchor && !isVirtualBufferPath(buffer.m_filePath))
        {
            m_history.loadFileHistory(m_activeDirectory, fileKey, text);
        }
        else
        {
            m_history.discardFileHistory(fileKey, text);
        }
    }

    std::string Workspace::prepareEditCapture(const Buffer& buffer, const std::string_view beforeText)
    {
        if (m_pendingEdit.m_active && m_pendingEdit.m_buffer) commitEditCapture(*m_pendingEdit.m_buffer);
        std::string fileKey{ historyKeyFor(buffer) };
        if (!m_history.subtreeFor(fileKey))
        {
            if (!isVirtualBufferPath(buffer.m_filePath))
            {
                m_history.loadFileHistory(m_activeDirectory, fileKey, beforeText);
            }
            else
            {
                m_history.registerFile(fileKey, beforeText);
            }
        }
        return fileKey;
    }

    void Workspace::beginEditCapture(const Buffer& buffer, const uint32_t beginOffset, std::vector<char> initialCommands)
    {
        std::string beforeText{ buffer.m_data.toString() };
        std::string fileKey{ prepareEditCapture(buffer, beforeText) };
        m_pendingEdit = PendingEditCapture{ true, &buffer, std::move(fileKey), std::move(beforeText), beginOffset, std::move(initialCommands), {} };
    }

    void Workspace::beginMultiCursorEditCapture(
        const Buffer& buffer, std::string beforeText, std::vector<CursorEditSpan> spans, std::vector<char> initialCommands)
    {
        std::string fileKey{ prepareEditCapture(buffer, beforeText) };
        coalesceCursorEditSpans(spans);
        const uint32_t begin{ spans.empty() ? 0U : static_cast<uint32_t>(spans.front().m_origBegin) };
        m_pendingEdit = PendingEditCapture{ true, &buffer, std::move(fileKey), std::move(beforeText), begin, std::move(initialCommands), std::move(spans) };
    }

    void Workspace::notifyMultiCursorInsert(const size_t spanIndex, const size_t insertLength) noexcept
    {
        if (!m_pendingEdit.m_active || insertLength == 0ULL || spanIndex >= m_pendingEdit.m_spans.size()) return;
        m_pendingEdit.m_spans[spanIndex].m_curEnd += insertLength;
        for (size_t j{ spanIndex + 1ULL }; j < m_pendingEdit.m_spans.size(); ++j)
        {
            m_pendingEdit.m_spans[j].m_curBegin += insertLength;
            m_pendingEdit.m_spans[j].m_curEnd += insertLength;
        }
    }

    void Workspace::notifyMultiCursorEraseBehind(const size_t spanIndex, const size_t eraseBegin, const size_t eraseLength) noexcept
    {
        if (!m_pendingEdit.m_active || eraseLength == 0ULL || spanIndex >= m_pendingEdit.m_spans.size()) return;
        CursorEditSpan& sp{ m_pendingEdit.m_spans[spanIndex] };
        if (eraseBegin < sp.m_curBegin)
        {
            sp.m_origBegin = saturatingSub(sp.m_origBegin, sp.m_curBegin - eraseBegin);
            sp.m_curBegin = eraseBegin;
        }
        sp.m_curEnd = (sp.m_curEnd >= sp.m_curBegin + eraseLength) ? (sp.m_curEnd - eraseLength) : sp.m_curBegin;
        shiftTrailingSpansAfterErase(m_pendingEdit.m_spans, spanIndex + 1ULL, eraseLength);
    }

    void Workspace::notifyMultiCursorEraseAt(const size_t spanIndex, const size_t eraseBegin, const size_t eraseLength) noexcept
    {
        if (!m_pendingEdit.m_active || eraseLength == 0ULL || spanIndex >= m_pendingEdit.m_spans.size()) return;
        CursorEditSpan& sp{ m_pendingEdit.m_spans[spanIndex] };
        if (const size_t eraseEnd{ eraseBegin + eraseLength }; eraseEnd > sp.m_curEnd)
        {
            sp.m_origEnd = std::min(sp.m_origEnd + (eraseEnd - sp.m_curEnd), m_pendingEdit.m_beforeText.size());
            sp.m_curEnd = eraseBegin;
        }
        else
        {
            sp.m_curEnd -= eraseLength;
        }
        shiftTrailingSpansAfterErase(m_pendingEdit.m_spans, spanIndex + 1ULL, eraseLength);
    }

    void Workspace::appendEditCommand(const char cmd)
    {
        if (m_pendingEdit.m_active) m_pendingEdit.m_commands.push_back(cmd);
    }

    uint32_t Workspace::commitMultiCursorEditCapture(const Buffer& buffer, std::optional<uint64_t>* outLastNodeId)
    {
        if (outLastNodeId) *outLastNodeId = std::nullopt;
        if (!m_pendingEdit.m_active || m_pendingEdit.m_buffer != &buffer) return 0U;

        PendingEditCapture captured{ std::move(m_pendingEdit) };
        m_pendingEdit = PendingEditCapture{};

        const auto nodeId{ commitBufferChange(buffer, captured.m_beforeText, std::move(captured.m_commands)) };
        if (outLastNodeId) *outLastNodeId = nodeId;
        return nodeId.has_value() ? 1U : 0U;
    }

    std::optional<uint64_t> Workspace::commitEditCapture(const Buffer& buffer)
    {
        if (!m_pendingEdit.m_active || m_pendingEdit.m_buffer != &buffer) return std::nullopt;
        std::optional<uint64_t> lastId{ std::nullopt };
        const uint32_t count{ commitMultiCursorEditCapture(buffer, &lastId) };
        if (count > 1U && m_activeWindow && &m_activeWindow->getDocument() == &buffer)
        {
            m_activeWindow->recordUndoBatch(count);
        }
        return lastId;
    }

    std::optional<uint64_t> Workspace::commitBufferChange(
        const Buffer& buffer, const std::string_view beforeText, std::vector<char> commands)
    {
        const std::string afterText{ buffer.m_data.toString() };
        if (beforeText == afterText) return std::nullopt;

        const std::string fileKey{ historyKeyFor(buffer) };
        if (!m_history.subtreeFor(fileKey))
        {
            if (!isVirtualBufferPath(buffer.m_filePath))
            {
                m_history.loadFileHistory(m_activeDirectory, fileKey, beforeText);
            }
            else
            {
                m_history.registerFile(fileKey, beforeText);
            }
        }

        const TextDiff diff{ computeTextDiff(beforeText, afterText) };
        const auto recordedId{ m_history.recordChange(
            fileKey, beforeText, static_cast<uint32_t>(diff.m_prefix),
            static_cast<uint32_t>(diff.m_erasedCount), std::string{ diff.m_replacement }, commands) };

        if (recordedId.has_value()) autoSaveIfOpen(buffer);
        return recordedId;
    }

    bool Workspace::applyHistoryStep(const bool isRedo, const std::optional<size_t> childBranchIdx)
    {
        Window& activeWin{ getActiveWindow() };
        Buffer& buf{ activeWin.getDocument() };
        if (m_pendingEdit.m_active && m_pendingEdit.m_buffer == &buf) commitEditCapture(buf);

        const std::string fileKey{ historyKeyFor(buf) };
        const std::string currentText{ buf.m_data.toString() };
        const auto preHeadId{ m_history.currentNodeOfFile(fileKey) };

        auto restored{ isRedo ? m_history.redo(fileKey, currentText, childBranchIdx)
                              : m_history.undo(fileKey, currentText) };
        if (!restored.has_value()) return false;

        buf.replaceText(*restored);
        autoSaveBuffer(buf);

        const size_t maxBytes{ buf.m_data.logicalSize() };
        if (activeWin.hasMultipleCursors())
        {
            const auto stepNodeId{ isRedo ? m_history.currentNodeOfFile(fileKey) : preHeadId };
            if (stepNodeId.has_value() && *stepNodeId < m_history.m_nodes.size())
            {
                const Change& ch{ m_history.m_nodes[*stepNodeId] };
                const size_t oldLen{ isRedo ? static_cast<size_t>(ch.m_erasedCount) : ch.m_replacement.size() };
                const size_t newLen{ isRedo ? ch.m_replacement.size() : static_cast<size_t>(ch.m_erasedCount) };
                activeWin.m_cursorIndex = shiftOffsetForDelta(activeWin.m_cursorIndex, ch.m_begin, oldLen, newLen, maxBytes);
                activeWin.m_visualAnchor = shiftOffsetForDelta(activeWin.m_visualAnchor, ch.m_begin, oldLen, newLen, maxBytes);
                for (SecondaryCursor& sc : activeWin.m_secondaryCursors)
                {
                    sc.m_offset = shiftOffsetForDelta(sc.m_offset, ch.m_begin, oldLen, newLen, maxBytes);
                    sc.m_visualAnchor = shiftOffsetForDelta(sc.m_visualAnchor, ch.m_begin, oldLen, newLen, maxBytes);
                }
            }
        }
        else if (const auto headId{ m_history.currentNodeOfFile(fileKey) };
                 headId.has_value() && *headId < m_history.m_nodes.size())
        {
            activeWin.m_cursorIndex = std::min<size_t>(m_history.m_nodes[*preHeadId].m_begin, maxBytes);
        }

        reconcileCursors();
        buf.m_data.moveCursor(activeWin.m_cursorIndex);
        syncUserTags();
        return true;
    }

    bool Workspace::undoActiveBuffer() { return applyHistoryStep(false, std::nullopt); }
    bool Workspace::redoActiveBuffer(const std::optional<size_t> childBranchIdx) { return applyHistoryStep(true, childBranchIdx); }

    LayoutNode* Workspace::findNodeForWindow(LayoutNode* current, const Window* target)
    {
        if (!current) return nullptr;
        if (current->isLeaf() && current->m_window == target) return current;
        if (auto* found{ findNodeForWindow(current->m_first.get(), target) }) return found;
        return findNodeForWindow(current->m_second.get(), target);
    }

    Window* Workspace::splitActiveWindow(const SplitDirection direction)
    {
        return splitActiveWindow(direction, getActiveWindow().getDocument());
    }

    Window* Workspace::splitActiveWindow(const SplitDirection direction, Buffer& newBuffer)
    {
        LayoutNode* targetNode{ findNodeForWindow(m_root, m_activeWindow) };
        if (!targetNode) return nullptr;

        Window* oldWindow{ targetNode->m_window };
        Window& newWindow{ emplaceLayoutWindow(newBuffer) };
        newWindow.m_gutterWidth = oldWindow->m_gutterWidth;
        newWindow.m_scrollOffset = oldWindow->m_scrollOffset;
        newWindow.m_cursorIndex = std::min(oldWindow->m_cursorIndex, newBuffer.m_data.logicalSize());
        newWindow.m_preferredColumn = oldWindow->m_preferredColumn;

        targetNode->m_split = direction;
        targetNode->m_ratio = 0.5f;
        targetNode->m_first = std::make_unique<LayoutNode>(LayoutNode{ SplitDirection::Vertical, 0.5f, oldWindow, nullptr, nullptr, targetNode });
        targetNode->m_second = std::make_unique<LayoutNode>(LayoutNode{ SplitDirection::Vertical, 0.5f, &newWindow, nullptr, nullptr, targetNode });
        targetNode->m_window = nullptr;
        m_activeWindow = &newWindow;

		rebalanceLayoutRatios(m_root);
        if (m_layoutWidth > 0U && m_layoutHeight > 0U) calculateLayout(m_layoutX, m_layoutY, m_layoutWidth, m_layoutHeight);
        return &newWindow;
    }

    bool Workspace::closeWindow(Window* target)
    {
        if (!m_root || !target) return false;
        LayoutNode* leafNode{ findNodeForWindow(m_root, target) };
        if (!leafNode || !leafNode->m_parent) return false;

        const bool closingActive{ m_activeWindow == target };
        LayoutNode* parent{ leafNode->m_parent };
        LayoutNode* grandParent{ parent->m_parent };

        std::unique_ptr<LayoutNode>& sibling{ (parent->m_first.get() == leafNode) ? parent->m_second : parent->m_first };
        sibling->m_parent = grandParent;

        LayoutNode* promotedRoot{ nullptr };
        if (!grandParent)
        {
            auto promoted{ std::move(sibling) };
            m_rootNode = std::move(*promoted);
            m_rootNode.m_parent = nullptr;
            if (m_rootNode.m_first) m_rootNode.m_first->m_parent = &m_rootNode;
            if (m_rootNode.m_second) m_rootNode.m_second->m_parent = &m_rootNode;
            m_root = &m_rootNode;
            promotedRoot = m_root;
        }
        else
        {
            promotedRoot = sibling.get();
            ((grandParent->m_first.get() == parent) ? grandParent->m_first : grandParent->m_second) = std::move(sibling);
        }

        if (closingActive || !m_activeWindow)
        {
            LayoutNode* nextLeaf{ getFirstLeaf(promotedRoot) };
            m_activeWindow = nextLeaf ? nextLeaf->m_window : &m_rootWindow;
        }
        if (m_root->isLeaf() && m_root->m_window == &m_rootWindow) m_windows.clear();
        rebalanceLayoutRatios(m_root);
        if (m_layoutWidth > 0U && m_layoutHeight > 0U) calculateLayout(m_layoutX, m_layoutY, m_layoutWidth, m_layoutHeight);
        return true;
    }

    void Workspace::reconcileCursors()
    {
        for (Buffer* buf : m_openBuffers)
        {
            if (!buf || buf->m_pendingSiblingDeltas.empty()) continue;

            const size_t maxBytes{ buf->m_data.logicalSize() };
            for (Window* window : *this)
            {
                if (!window || window == m_activeWindow || window->m_depth != 0U || &window->getDocument() != buf)
                {
                    continue;
                }

                for (const BufferEditDelta& d : buf->m_pendingSiblingDeltas)
                {
                    window->m_cursorIndex = shiftOffsetForDelta(window->m_cursorIndex, d.m_begin, d.m_oldLen, d.m_newLen, maxBytes);
                    window->m_visualAnchor = shiftOffsetForDelta(window->m_visualAnchor, d.m_begin, d.m_oldLen, d.m_newLen, maxBytes);
                    for (SecondaryCursor& sc : window->m_secondaryCursors)
                    {
                        sc.m_offset = shiftOffsetForDelta(sc.m_offset, d.m_begin, d.m_oldLen, d.m_newLen, maxBytes);
                        sc.m_visualAnchor = shiftOffsetForDelta(sc.m_visualAnchor, d.m_begin, d.m_oldLen, d.m_newLen, maxBytes);
                    }
                }
            }
            buf->m_pendingSiblingDeltas.clear();
        }

        const bool userInMcMode{ m_user && m_user->m_mode == Mode::MultiCursor };
        const bool userInVisualMode{ m_user && m_user->m_mode == Mode::Visual };
        for (Window* window : *this)
        {
            if (!window || window->m_depth != 0U) continue;
            const bool winInMcMode{ (window == m_activeWindow) && userInMcMode };
            window->m_isMultiCursorMode = winInMcMode;
            if (m_user)
            {
                if (window == m_activeWindow && userInVisualMode) window->m_isVisualMode = true;
                else window->exitVisualMode();
            }
            window->normalizeCursors(!winInMcMode);
        }
    }

    void Workspace::renderWindows()
    {
        reconcileCursors();
        updateDirtyBuffers();

        const bool isRec{ m_user && m_user->m_macros.m_isRecording };
        const uint32_t recSlot{ m_user ? m_user->m_macros.m_activeSlot : 0U };

        for (Window* window : *this)
        {
            if (!window || window->m_depth != 0U) continue;
            window->m_isRecordingMacro = isRec;
            window->m_recordingSlot = recSlot;
            syncWindowMetrics(*window);
            window->snapScrollOffset(window->m_cursorIndex);
            window->render(window->m_scrollOffset, window->m_cursorIndex, window == m_activeWindow);
        }

        if (m_activeWindow)
        {
            m_completionPopup.m_parameterHints.syncWithBufferAndCursor(
                m_activeWindow->getDocument(),
                m_activeWindow->m_cursorIndex);
        }

        // Precedence: auto-complete popup -> nested function -> root function
        if (m_completionPopup.m_active)
        {
            syncCompletionOverlay();
        }
        else
        {
            syncParameterHintOverlay();
        }
    }

    void Workspace::collectRenderRegions(std::vector<RenderRegion>& outRegions) const
    {
        outRegions.reserve(outRegions.size() + 1ULL + m_windows.size() + m_overlays.size());
        for (const Window* win : *this)
        {
            if (!win || win->m_width == 0U || win->m_height == 0U) continue;
            outRegions.push_back(RenderRegion{
                &win->getDocument(), win->m_x, win->m_y, win->m_width, win->m_height,
                win->m_depth, win->m_scrollOffset, win->m_cursorIndex, win->m_gutterWidth, win == m_activeWindow
            });
        }
    }

    void Workspace::layoutNodeRecursive(LayoutNode* node, const uint32_t x, const uint32_t y, const uint32_t width, const uint32_t height)
    {
        if (!node) return;
        if (node->isLeaf())
        {
            if (node->m_window) node->m_window->setBounds(x, y, width, height, node->m_window->m_depth);
            return;
        }
        if (node->m_split == SplitDirection::Vertical)
        {
            const SplitSizes s{ computeSplitSizes(width, node->m_ratio) };
            layoutNodeRecursive(node->m_first.get(), x, y, s.m_first, height);
            layoutNodeRecursive(node->m_second.get(), x + s.m_first + 1U, y, s.m_second, height);
        }
        else
        {
            const SplitSizes s{ computeSplitSizes(height, node->m_ratio) };
            layoutNodeRecursive(node->m_first.get(), x, y, width, s.m_first);
            layoutNodeRecursive(node->m_second.get(), x, y + s.m_first + 1U, width, s.m_second);
        }
    }

    void Workspace::calculateLayout(const uint32_t x, const uint32_t y, const uint32_t width, const uint32_t height)
    {
        m_layoutX = x;
        m_layoutY = y;
        m_layoutWidth = width;
        m_layoutHeight = height;
        layoutNodeRecursive(m_root, x, y, width, height);
        renderWindows();
    }

    void Workspace::renderSeparators(ViewBuffer& physicalBack, const uint32_t screenCols, const uint32_t screenRows) const
    {
        if (!m_root || m_root->isLeaf()) return;
        renderSeparatorsRecursive(m_root, physicalBack, screenCols, screenRows, m_layoutX, m_layoutY, m_layoutWidth, m_layoutHeight);
    }

    void Workspace::renderSeparatorsRecursive(
        const LayoutNode* node, ViewBuffer& physicalBack, const uint32_t screenCols, const uint32_t screenRows,
        const uint32_t x, const uint32_t y, const uint32_t width, const uint32_t height) const
    {
        if (!node || node->isLeaf()) return;

        if (node->m_split == SplitDirection::Vertical)
        {
            const SplitSizes s{ computeSplitSizes(width, node->m_ratio) };
            const uint32_t sepCol{ x + s.m_first };
            if (height > 0U && sepCol < screenCols && y < screenRows)
            {
                const uint32_t count{ std::min(height, screenRows - y) };
                drawSeparatorLine(
                    physicalBack, (y * screenCols) + sepCol, screenCols, count, U'|', U'-',
                    y > m_layoutY && (y - 1U) < screenRows,
                    (y + height) < (m_layoutY + m_layoutHeight) && (y + height) < screenRows);
            }
            renderSeparatorsRecursive(node->m_first.get(), physicalBack, screenCols, screenRows, x, y, s.m_first, height);
            renderSeparatorsRecursive(node->m_second.get(), physicalBack, screenCols, screenRows, sepCol + 1U, y, s.m_second, height);
        }
        else
        {
            const SplitSizes s{ computeSplitSizes(height, node->m_ratio) };
            const uint32_t sepRow{ y + s.m_first };
            if (width > 0U && sepRow < screenRows && x < screenCols)
            {
                const uint32_t count{ std::min(width, screenCols - x) };
                drawSeparatorLine(
                    physicalBack, (sepRow * screenCols) + x, 1U, count, U'-', U'|',
                    x > m_layoutX && (x - 1U) < screenCols,
                    (x + width) < (m_layoutX + m_layoutWidth) && (x + width) < screenCols);
            }
            renderSeparatorsRecursive(node->m_first.get(), physicalBack, screenCols, screenRows, x, y, width, s.m_first);
            renderSeparatorsRecursive(node->m_second.get(), physicalBack, screenCols, screenRows, x, sepRow + 1U, width, s.m_second);
        }
    }

    size_t Workspace::countBufferInstances(const Buffer* buf) const
    {
        if (!buf) return 0ULL;
        size_t count{ 0ULL };
        for (const Window* win : *this)
        {
            if (win && &win->getDocument() == buf) ++count;
        }
        return count;
    }

    size_t Workspace::countBufferInstances(const Buffer& buf) const { return countBufferInstances(&buf); }

    void Workspace::getWindowsSortedByZ(std::vector<const Window*>& outList) const
    {
        outList.clear();
        outList.reserve(1ULL + m_windows.size() + m_overlays.size());
        for (const Window* win : *this)
        {
            if (win) outList.push_back(win);
        }
        std::stable_sort(outList.begin(), outList.end(), [](const Window* a, const Window* b) { return a->m_depth < b->m_depth; });
    }

    Window* Workspace::findWindowInDirection(
        const Window* fromWin, const uint32_t cursorScreenX, const uint32_t cursorScreenY, const Direction direction) const
    {
        if (!fromWin) return nullptr;

        const bool horiz{ direction == Direction::Left || direction == Direction::Right };
        const bool forward{ direction == Direction::Right || direction == Direction::Down };
        const uint32_t fromStart{ horiz ? fromWin->m_x : fromWin->m_y };
        const uint32_t fromEnd{ fromStart + (horiz ? fromWin->m_width : fromWin->m_height) };
        const uint32_t curOff{
            horiz ? std::clamp(cursorScreenY, fromWin->m_y, fromWin->m_y + (fromWin->m_height > 0U ? fromWin->m_height - 1U : 0U))
                  : std::clamp(cursorScreenX, fromWin->m_x, fromWin->m_x + (fromWin->m_width > 0U ? fromWin->m_width - 1U : 0U))
        };

        Window* bestCandidate{ nullptr };
        uint32_t bestOffAxis{ UINT32_MAX };
        uint32_t bestOnAxis{ UINT32_MAX };

        for (Window* w : *const_cast<Workspace*>(this))
        {
            if (!w || w == fromWin || w->m_depth > 0U || w->m_width == 0U || w->m_height == 0U) continue;

            const uint32_t wOnStart{ horiz ? w->m_x : w->m_y };
            const uint32_t wOnEnd{ wOnStart + (horiz ? w->m_width : w->m_height) };
            if (forward ? (wOnStart < fromEnd) : (wOnEnd > fromStart)) continue;

            const uint32_t wOffStart{ horiz ? w->m_y : w->m_x };
            const uint32_t wOffEnd{ wOffStart + (horiz ? w->m_height : w->m_width) };
            const uint32_t onAxisDist{ forward ? (wOnStart - fromEnd) : (fromStart - wOnEnd) };
            const uint32_t offAxisDist{ rangeDistance(curOff, wOffStart, wOffEnd) };

            if (offAxisDist < bestOffAxis || (offAxisDist == bestOffAxis && onAxisDist < bestOnAxis))
            {
                bestOffAxis = offAxisDist;
                bestOnAxis = onAxisDist;
                bestCandidate = w;
            }
        }
        return bestCandidate;
    }

    void Workspace::populateDefaultHelpBuffer()
    {
        const auto savedTags{ m_defaultBuffer.m_taggedLines };
        const auto savedCursor{ m_defaultBuffer.m_savedCursorOffset };
        const auto savedScroll{ m_defaultBuffer.m_savedScrollOffset };
        const auto savedPrefCol{ m_defaultBuffer.m_savedPreferredColumn };

        m_defaultBuffer.clear();
        m_defaultBuffer.setFilePath("[Help - Keybindings]");
        m_defaultBuffer.m_isDirty = false;
        m_defaultBuffer.m_modified = false;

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
    g|G           Top|bottom of file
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

        m_defaultBuffer.m_data.insert(kHelpText);
        m_defaultBuffer.m_data.moveCursor(0ULL);
        m_defaultBuffer.m_taggedLines = savedTags;
        m_defaultBuffer.m_snapshotText = m_defaultBuffer.m_data.toString();
        m_defaultBuffer.m_savedCursorOffset = std::min(savedCursor, m_defaultBuffer.m_data.logicalSize());
        m_defaultBuffer.m_savedScrollOffset = savedScroll;
        m_defaultBuffer.m_savedPreferredColumn = savedPrefCol;
        m_defaultBuffer.applyTagBackgrounds();
        anchorBufferHistory(m_defaultBuffer, false);
    }

    void Workspace::clearParameterHints() noexcept
    {
        m_completionPopup.m_parameterHints.clear();
        if (!m_overlays.empty())
        {
            std::erase_if(m_overlays, [this](const Window& o) { return &o.getDocument() == &m_parameterHintBuffer; });
        }
        m_parameterHintBuffer.clear();
    }

    bool Workspace::triggerCompletionPopup(const bool allowEmptyPrefix)
    {
        Window& win{ getActiveWindow() };
        Buffer& buf{ win.getDocument() };
        if (win.hasMultipleCursors() || isVirtualBufferPath(buf.m_filePath) || !SymbolExtractor::supportsLanguage(buf.m_language))
        {
            dismissCompletionPopup();
            return false;
        }

        const std::string relPath{ makeWorkspaceRelativePath(std::filesystem::path(m_activeDirectory), std::filesystem::path(buf.m_filePath)) };
        CompletionResult res{ generateCompletionsForBuffer(buf, win.m_cursorIndex, &m_symbolIndex, relPath) };

        if (res.m_items.empty() || (!allowEmptyPrefix && res.m_trigger == CompletionTrigger::Untyped && res.m_prefix.empty()))
        {
            dismissCompletionPopup();
            return false;
        }

        openCompletionPopup(m_completionPopup, std::move(res));
        m_completionOverlayDirty = true;
        syncCompletionOverlay();
        return true;
    }

    void Workspace::dismissCompletionPopup()
    {
        const bool wasActive{ m_completionPopup.m_active };
        rogue::dismissCompletionPopup(m_completionPopup);
        m_completionOverlayDirty = false;
        if (wasActive || !m_overlays.empty())
        {
            std::erase_if(m_overlays, [this](const Window& o) { return &o.getDocument() == &m_completionOverlayBuffer; });
            m_completionOverlayBuffer.clear();
        }
        syncParameterHintOverlay();
    }

    bool Workspace::moveCompletionPopupSelection(const int32_t delta)
    {
        if (!moveCompletionSelection(m_completionPopup, delta)) return false;
        m_completionOverlayDirty = true;
        syncCompletionOverlay();
        return true;
    }

    bool Workspace::acceptCompletionPopup()
    {
        if (!m_completionPopup.m_active) return false;
        Window& win{ getActiveWindow() };
        const bool applied{ applyCompletionToBuffer(win.getDocument(), win.m_cursorIndex, m_completionPopup) };
        dismissCompletionPopup();
        if (applied) win.snapScrollOffset(win.m_cursorIndex);
        syncParameterHintOverlay();
        return applied;
    }

    void Workspace::syncCompletionOverlay()
    {
        auto removeOverlay = [&]() {
            if (!m_overlays.empty())
            {
                std::erase_if(m_overlays, [this](const Window& o) { return &o.getDocument() == &m_completionOverlayBuffer; });
            }
            m_completionOverlayDirty = false;
        };

        if (!m_completionPopup.m_active || m_completionPopup.m_result.m_items.empty()) { removeOverlay(); return; }

        if (!m_overlays.empty())
        {
            std::erase_if(m_overlays, [this](const Window& o) { return &o.getDocument() == &m_parameterHintBuffer; });
        }

        const Window& win{ getActiveWindow() };
        uint32_t cursorVisualRow{ 0U };
        uint32_t cursorVisualCol{ 0U };
        win.getCursorVisualPosition(win.m_cursorIndex, cursorVisualRow, cursorVisualCol);

        const uint32_t visibleLine{
            (cursorVisualRow >= win.m_scrollOffset)
                ? (cursorVisualRow - win.m_scrollOffset)
                : 0U
        };
        const uint32_t headerOffset{ win.m_showHeader ? 1U : 0U };

        size_t maxContentWidth{ 28ULL };
        for (const CompletionItem& item : m_completionPopup.m_result.m_items)
        {
            const size_t badgeLen{ formatCompletionKindBadge(item.m_kind).size() };
            const size_t detailLen{ item.m_detail.empty() ? 0ULL : (2ULL + item.m_detail.size()) };
            maxContentWidth = std::max<size_t>(maxContentWidth, 4ULL + badgeLen + item.m_label.size() + detailLen);
        }

        const uint32_t cursorScreenX{ win.m_x + win.m_gutterWidth + cursorVisualCol };
        const uint32_t cursorScreenY{ win.m_y + headerOffset + visibleLine };

        const PopupRect rect{ computeCompletionPopupRect(
            cursorScreenX + 1U,
            cursorScreenY,
            m_layoutX, m_layoutY, m_layoutWidth, m_layoutHeight,
            m_completionPopup.m_result.m_items.size(), maxContentWidth, m_completionPopup.m_maxVisibleRows) };
        if (rect.m_width == 0U || rect.m_height == 0U) { removeOverlay(); return; }

        const bool directionChanged{ m_completionPopup.m_growUpward != rect.m_growUpward };
        m_completionPopup.m_growUpward = rect.m_growUpward;

        Window* overlay{ nullptr };
        for (Window& o : m_overlays)
        {
            if (&o.getDocument() == &m_completionOverlayBuffer) { overlay = &o; break; }
        }

        const bool boundsChanged{
            !overlay ||
            overlay->m_x != rect.m_x ||
            overlay->m_y != rect.m_y ||
            overlay->m_width != rect.m_width ||
            overlay->m_height != rect.m_height
        };
        if (!m_completionOverlayDirty && !boundsChanged && !directionChanged) return;

        renderCompletionPopupBuffer(m_completionPopup, rect.m_width, rect.m_height, m_completionOverlayBuffer);

        if (!overlay)
        {
            overlay = &m_overlays.emplace_back(m_completionOverlayBuffer);
            overlay->m_gutterWidth = 0U;
            overlay->m_depth = 1U;
            overlay->m_showHeader = false;
        }
        overlay->m_showHeader = false;
        overlay->setBounds(rect.m_x, rect.m_y, rect.m_width, rect.m_height, 1U);
        overlay->render(0U, static_cast<size_t>(-1), false);
        m_completionOverlayDirty = false;
    }

    void Workspace::syncParameterHintOverlay()
    {
        auto removeHintOverlay = [&]() {
            if (!m_overlays.empty())
            {
                std::erase_if(m_overlays, [this](const Window& o) { return &o.getDocument() == &m_parameterHintBuffer; });
            }
            m_parameterHintBuffer.clear();
        };

        if (m_completionPopup.m_active || !m_activeWindow || m_layoutWidth == 0U || m_layoutHeight == 0U)
        {
            removeHintOverlay();
            return;
        }

        const Window& win{ getActiveWindow() };
        m_completionPopup.m_parameterHints.syncWithBufferAndCursor(win.getDocument(), win.m_cursorIndex);
        const ParameterHintFrame* frame{ m_completionPopup.m_parameterHints.activeFrame() };
        if (!frame)
        {
            removeHintOverlay();
            return;
        }

        uint32_t cursorVisualRow{ 0U };
        uint32_t cursorVisualCol{ 0U };
        win.getCursorVisualPosition(win.m_cursorIndex, cursorVisualRow, cursorVisualCol);

        const uint32_t visibleLine{
            (cursorVisualRow >= win.m_scrollOffset)
                ? (cursorVisualRow - win.m_scrollOffset)
                : 0U
        };
        const uint32_t headerOffset{ win.m_showHeader ? 1U : 0U };
        const uint32_t cursorScreenX{ win.m_x + win.m_gutterWidth + cursorVisualCol };
        const uint32_t cursorScreenY{ win.m_y + headerOffset + visibleLine };

        const PopupRect rect{ computeParameterHintPopupRect(
            *frame,
            cursorScreenX + 1U,
            cursorScreenY,
            m_layoutX, m_layoutY, m_layoutWidth, m_layoutHeight) };
        if (rect.m_width == 0U || rect.m_height == 0U)
        {
            removeHintOverlay();
            return;
        }

        renderParameterHintPopupBuffer(*frame, rect.m_width, rect.m_height, m_parameterHintBuffer);

        Window* overlay{ nullptr };
        for (Window& o : m_overlays)
        {
            if (&o.getDocument() == &m_parameterHintBuffer) { overlay = &o; break; }
        }

        if (!overlay)
        {
            overlay = &m_overlays.emplace_back(m_parameterHintBuffer);
            overlay->m_gutterWidth = 0U;
            overlay->m_depth = 1U;
            overlay->m_showHeader = false;
        }
        overlay->m_showHeader = false;
        overlay->setBounds(rect.m_x, rect.m_y, rect.m_width, rect.m_height, 1U);
        overlay->render(0U, static_cast<size_t>(-1), false);
    }
    
    TerminalSession* Workspace::findTerminalSession(const Buffer* buffer) noexcept
    {
        if (!buffer || !buffer->m_isTerminal) return nullptr;
        for (TerminalSession& session : m_terminals)
        {
            if (session.m_buffer == buffer) return &session;
        }
        return nullptr;
    }

    const TerminalSession* Workspace::findTerminalSession(const Buffer* buffer) const noexcept
    {
        if (!buffer || !buffer->m_isTerminal) return nullptr;
        for (const TerminalSession& session : m_terminals)
        {
            if (session.m_buffer == buffer) return &session;
        }
        return nullptr;
    }

    void Workspace::syncTerminalBuffer(TerminalSession& session)
    {
        if (!session.m_buffer) return;
        Buffer& buf{ *session.m_buffer };

        size_t cursorOffset{ 0ULL };
        const std::string rendered{ session.m_screen.renderToText(cursorOffset) };
        buf.replaceText(rendered);
        buf.m_modified = false;
        buf.m_savedCursorOffset = cursorOffset;

        const bool inInsert{ m_user && m_user->m_mode == Mode::Insert };
        const size_t maxBytes{ buf.m_data.logicalSize() };

        for (Window* w : *this)
        {
            if (!w || w->m_depth != 0U || &w->getDocument() != &buf) continue;
            if (w != m_activeWindow || inInsert)
            {
                w->m_cursorIndex = std::min(cursorOffset, maxBytes);
                w->snapScrollOffset(w->m_cursorIndex);
            }
            else
            {
                w->m_cursorIndex = std::min(w->m_cursorIndex, maxBytes);
            }
        }
    }

    Buffer& Workspace::createTerminalBuffer(const std::string_view name)
    {
        const std::string resolvedName{
            name.empty() ? std::to_string(m_terminals.size() + 1ULL) : std::string{ name }
        };

        Buffer& buf{ createBuffer() };
        buf.setTerminalName(resolvedName);

        uint32_t rows{ 24U };
        uint32_t cols{ 80U };
        if (m_activeWindow && m_activeWindow->m_height > 2U && m_activeWindow->m_width > m_activeWindow->m_gutterWidth + 4U)
        {
            const uint32_t headerRows{ m_activeWindow->m_showHeader ? 1U : 0U };
            rows = std::max(4U, m_activeWindow->m_height - headerRows);
            cols = std::max(20U, m_activeWindow->m_width - m_activeWindow->m_gutterWidth);
        }
        else if (m_layoutHeight > 2U && m_layoutWidth > 10U)
        {
            rows = std::max(4U, m_layoutHeight - 1U);
            cols = std::max(20U, m_layoutWidth - 6U);
        }

        TerminalSession& session{ m_terminals.emplace_back() };
        session.m_buffer = &buf;
        session.m_workingDir = m_activeDirectory;
        session.m_screen = TerminalScreen{ rows, cols, kDefaultMaxTerminalLines };
        session.m_screen.setPrompt(formatTerminalPrompt(session.m_workingDir));
        
        if (!session.m_process.start(m_activeDirectory, rows, cols))
        {
            session.m_screen.feed("[Failed to start shell process]\n");
            session.m_exitedNotified = true;
        }

        syncTerminalBuffer(session);

        if (m_activeWindow)
        {
            m_activeWindow->setDocument(buf);
            m_activeWindow->m_cursorIndex = buf.m_savedCursorOffset;
            m_activeWindow->m_scrollOffset = 0U;
            m_activeWindow->m_preferredColumn = 0U;
            m_activeWindow->snapScrollOffset(m_activeWindow->m_cursorIndex);
        }

        return buf;
    }

    bool Workspace::renameTerminalBuffer(Buffer& buffer, const std::string_view newName)
    {
        if (!buffer.m_isTerminal) return false;
        buffer.setTerminalName(newName);
        return true;
    }

    bool Workspace::sendTerminalChar(Buffer& buffer, const char32_t cp)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.appendPendingInput(cp);
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalText(Buffer& buffer, const std::string_view text)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;

        size_t start{ 0ULL };
        while (start < text.size())
        {
            const size_t nl{ text.find_first_of("\r\n", start) };
            if (nl == std::string_view::npos)
            {
                session->m_screen.appendPendingInputText(text.substr(start));
                break;
            }
            session->m_screen.appendPendingInputText(text.substr(start, nl - start));
            const bool isPosix{
                session->m_process.shellCommand() != "pwsh.exe" &&
                session->m_process.shellCommand() != "powershell.exe"
            };
            const std::string payload{ session->m_screen.commitPendingInputLine(isPosix) };
            (void)session->m_process.writeInput(payload);

            start = nl + 1ULL;
            if (text[nl] == '\r' && start < text.size() && text[start] == '\n')
            {
                ++start;
            }
        }

        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalBackspace(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.backspacePendingInput();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalDelete(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.deletePendingInput();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalMoveLeft(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.movePendingCursorLeft();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalMoveRight(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.movePendingCursorRight();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalLineStart(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.movePendingCursorHome();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalLineEnd(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.movePendingCursorEnd();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::sendTerminalNewline(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;

        const std::string rawCmd{ session->m_screen.pendingInput() };
        const bool isPosix{
            session->m_process.shellCommand() != "pwsh.exe" &&
            session->m_process.shellCommand() != "powershell.exe"
        };
        const std::string payload{ session->m_screen.commitPendingInputLine(isPosix) };
        const bool ok{ session->m_process.writeInput(payload) };

        // Keep prompt working directory in sync for simple `cd <path>` commands
        std::string_view trimmed{ rawCmd };
        while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.remove_prefix(1ULL);
        while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.remove_suffix(1ULL);
        if (trimmed == "cd" || trimmed.starts_with("cd "))
        {
            std::string_view arg{ (trimmed.size() > 2ULL) ? trimmed.substr(2ULL) : std::string_view{} };
            while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t')) arg.remove_prefix(1ULL);

            std::error_code ec{};
            std::filesystem::path nextDir{};
            if (arg.empty() || arg == "~")
            {
#ifdef _WIN32
                if (const char* home{ std::getenv("USERPROFILE") }) nextDir = home;
#else
                if (const char* home{ std::getenv("HOME") }) nextDir = home;
#endif
            }
            else
            {
                const std::filesystem::path base{
                    (session->m_workingDir.empty() || session->m_workingDir == ".")
                        ? std::filesystem::current_path(ec)
                        : std::filesystem::path{ session->m_workingDir }
                };
                const std::filesystem::path target{ arg };
                nextDir = target.is_absolute() ? target : (base / target);
            }

            if (!nextDir.empty())
            {
                const std::filesystem::path canon{ std::filesystem::weakly_canonical(nextDir, ec) };
                if (!ec && std::filesystem::is_directory(canon, ec) && !ec)
                {
                    session->m_workingDir = canon.string();
                    session->m_screen.setPrompt(formatTerminalPrompt(session->m_workingDir));
                }
            }
        }

        syncTerminalBuffer(*session);
        return ok;
    }

    bool Workspace::sendTerminalInterrupt(Buffer& buffer)
    {
        TerminalSession* session{ findTerminalSession(&buffer) };
        if (!session) return false;
        session->m_screen.clearPendingInput();
        session->m_screen.feed("^C\n");
        (void)session->m_process.sendInterrupt();
        syncTerminalBuffer(*session);
        return true;
    }

    bool Workspace::pollTerminals()
    {
        bool anyUpdated{ false };

        for (TerminalSession& session : m_terminals)
        {
            if (!session.m_buffer) continue;

            // Keep virtual screen dimensions aligned with any window displaying this terminal
            for (const Window* w : *this)
            {
                if (!w || w->m_depth != 0U || &w->getDocument() != session.m_buffer) continue;
                const uint32_t headerRows{ w->m_showHeader ? 1U : 0U };
                const uint32_t rows{ (w->m_height > headerRows) ? (w->m_height - headerRows) : 1U };
                const uint32_t cols{ (w->m_width > w->m_gutterWidth) ? (w->m_width - w->m_gutterWidth) : 1U };
                if (rows != session.m_screen.rows() || cols != session.m_screen.cols())
                {
                    session.m_screen.resize(rows, cols);
                    anyUpdated = true;
                }
                break;
            }

            session.m_rawReadBuffer.clear();
            const size_t bytesRead{ session.m_process.readOutput(session.m_rawReadBuffer) };
            if (bytesRead > 0ULL)
            {
                session.m_screen.feed(session.m_rawReadBuffer);
                syncTerminalBuffer(session);
                anyUpdated = true;
            }

            if (!session.m_exitedNotified && session.m_process.isStarted() && !session.m_process.isAlive())
            {
                session.m_exitedNotified = true;
                session.m_screen.feed("\n[Process exited]\n");
                syncTerminalBuffer(session);
                anyUpdated = true;
            }
        }

        return anyUpdated;
    }
} 