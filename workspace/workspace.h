#ifndef WORKSPACE_H
#define WORKSPACE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "actor/agent.h"
#include "actor/user.h"
#include "algorithms/history.h"
#include "algorithms/metrics.h"
#include "document/buffer.h"
#include "document/tree_sitter_wrapper.h"
#include "document/terminal_screen.h"
#include "intelligence/background_indexer.h"
#include "intelligence/completion_popup.h"
#include "platform/terminal_process.h"
#include "view/render_region.h"
#include "view/view_buffer.h"
#include "view/window.h"
#include "workspace/control_lease.h"
#include "workspace/jj_client.h"

namespace rogue
{
    enum class SplitDirection : uint8_t
    {
        Vertical,
        Horizontal
    };

    enum class Direction : uint8_t
    {
        Left,
        Right,
        Up,
        Down
    };

    struct LayoutNode
    {
        SplitDirection m_split{ SplitDirection::Vertical };
        float m_ratio{ 0.5f };

        // Non-owning pointer: Window memory is owned by Workspace (inline or deque)
        Window* m_window{ nullptr };
        std::unique_ptr<LayoutNode> m_first{ nullptr };
        std::unique_ptr<LayoutNode> m_second{ nullptr };
        LayoutNode* m_parent{ nullptr };

        [[nodiscard]] bool isLeaf() const noexcept { return m_window != nullptr; }
    };

    struct CursorEditSpan
    {
        size_t m_origBegin{ 0ULL };
        size_t m_origEnd{ 0ULL };
        size_t m_curBegin{ 0ULL };
        size_t m_curEnd{ 0ULL };
    };

    struct PendingEditCapture
    {
        bool m_active{ false };
        const Buffer* m_buffer{ nullptr };
        std::string m_fileKey{};
        std::string m_beforeText{};
        uint32_t m_begin{ 0U };
        std::vector<char> m_commands{};
        std::vector<CursorEditSpan> m_spans{};
    };
    
    struct TerminalSession
    {
        Buffer* m_buffer{ nullptr };
        TerminalProcess m_process{};
        TerminalScreen m_screen{};
        std::string m_workingDir{};
        std::string m_rawReadBuffer{};
        bool m_exitedNotified{ false };
    };

    // Owns 1+ Windows, 0+ Buffers (plus fallback default buffer), BSP layout, HistoryGraph,
    // JjClient, RepoSymbolIndex, BackgroundIndexer, and cooperative ControlLease.
    // Optionally attaches non-owning User* and Agent* actors.
    class Workspace
    {
    public:
        Workspace();
        explicit Workspace(std::string_view workingDirectory, JjCommandRunner jjRunner = runJjProcess);
        ~Workspace();

        Workspace(const Workspace&) = delete;
        Workspace& operator=(const Workspace&) = delete;
        Workspace(Workspace&&) = delete;
        Workspace& operator=(Workspace&&) = delete;

        // --- Repo Analysis Attachment (Non-Owning, Owned by Compositor) ---
        void attachRepoAnalysis(RepoAnalysisState* analysis) noexcept { m_repoAnalysis = analysis; }
        [[nodiscard]] RepoAnalysisState* getRepoAnalysis() noexcept { return m_repoAnalysis; }
        [[nodiscard]] const RepoAnalysisState* getRepoAnalysis() const noexcept { return m_repoAnalysis; }

        [[nodiscard]] static const TSLanguage* resolveTreeSitterLanguage(Language lang) noexcept;
        [[nodiscard]] static const TSLanguage* resolveTreeSitterLanguageForPath(std::string_view filePath) noexcept;

        // --- Optional Actor Attachments (Non-Owning) ---
        void attachUser(User* user) noexcept { m_user = user; }
        void attachAgent(Agent* agent) noexcept { m_agent = agent; }
        [[nodiscard]] User* getUser() noexcept { return m_user; }
        [[nodiscard]] const User* getUser() const noexcept { return m_user; }
        [[nodiscard]] Agent* getAgent() noexcept { return m_agent; }
        [[nodiscard]] const Agent* getAgent() const noexcept { return m_agent; }

        // --- Cooperative Control Hand-Off ---
        [[nodiscard]] ControlLease& getLease() noexcept { return m_lease; }
        [[nodiscard]] const ControlLease& getLease() const noexcept { return m_lease; }
        void handOffToAgent() noexcept;
        void requestUserControl() noexcept;
        void completeAgentHandBack();

        // --- Owned Buffer Management ---
        [[nodiscard]] Buffer& getDefaultBuffer() noexcept { return m_defaultBuffer; }
        [[nodiscard]] const Buffer& getDefaultBuffer() const noexcept { return m_defaultBuffer; }
        Buffer& createBuffer(std::string_view filePath = "");
        [[nodiscard]] Buffer* findBufferByPath(std::string_view filePath) noexcept;
        bool closeBuffer(Buffer* target);

        void highlightBuffer(Buffer& buffer);
        void updateDirtyBuffers();

        // --- History Graph & Undo/Redo ---
        [[nodiscard]] std::string historyKeyFor(const Buffer& buffer) const;
        void anchorBufferHistory(const Buffer& buffer, bool captureDiskAnchor = true);

        void beginEditCapture(
            const Buffer& buffer,
            uint32_t beginOffset = 0U,
            std::vector<char> initialCommands = {});
        void beginMultiCursorEditCapture(
            const Buffer& buffer,
            std::string beforeText,
            std::vector<CursorEditSpan> spans,
            std::vector<char> initialCommands = {});
        void notifyMultiCursorInsert(size_t spanIndex, size_t insertLength) noexcept;
        void notifyMultiCursorEraseBehind(size_t spanIndex, size_t eraseBegin, size_t eraseLength) noexcept;
        void notifyMultiCursorEraseAt(size_t spanIndex, size_t eraseBegin, size_t eraseLength) noexcept;
        void appendEditCommand(char cmd);
        std::optional<uint64_t> commitEditCapture(const Buffer& buffer);
        uint32_t commitMultiCursorEditCapture(const Buffer& buffer, std::optional<uint64_t>* outLastNodeId = nullptr);
        std::optional<uint64_t> commitBufferChange(
            const Buffer& buffer,
            std::string_view beforeText,
            std::vector<char> commands = {});

        bool undoActiveBuffer();
        bool redoActiveBuffer(std::optional<size_t> childBranchIdx = std::nullopt);

        // --- Window Accessors (Guaranteed >= 1 Window) ---
        [[nodiscard]] Window& getActiveWindow() noexcept { return *m_activeWindow; }
        [[nodiscard]] const Window& getActiveWindow() const noexcept { return *m_activeWindow; }
        void setActiveWindow(Window& window) noexcept { m_activeWindow = &window; }

        // --- Active Directory & Identity State ---
        [[nodiscard]] const std::string& activeDirectory() const noexcept { return m_activeDirectory; }
        void setActiveDirectory(std::string_view path);
        [[nodiscard]] const std::string& name() const noexcept { return m_name; }
        void setName(std::string_view name);
        [[nodiscard]] std::string displayName() const;
        void populateDefaultHelpBuffer();

        // --- Auto-Save & Jujutsu Integration ---
        bool autoSaveBuffer(Buffer& buffer);
        void autoSaveAllBuffers();

        bool jjNew(std::string_view message = "");
        bool jjUndo();

        // Restores a serialized BSP layout tree (used by Session::load)
        void resetLayoutToSingleWindow(Buffer& buffer);
        Window& emplaceLayoutWindow(Buffer& buffer);

        JjClient m_jjClient{};

        // Public layout, buffer & history state
        Window* m_activeWindow{ nullptr };
        LayoutNode* m_root{ nullptr };
        std::deque<Window> m_overlays{};
        std::vector<Buffer*> m_openBuffers{};
        std::string m_activeDirectory{ "." };
        std::string m_name{};

        HistoryGraph m_history{};
        PendingEditCapture m_pendingEdit{};

        uint32_t m_layoutX{ 0U };
        uint32_t m_layoutY{ 0U };
        uint32_t m_layoutWidth{ 0U };
        uint32_t m_layoutHeight{ 0U };

        // --- Standard Forward Iterator over tiled leaves + overlays ---
        template <bool IsConst>
        class IteratorImpl
        {
        public:
            using iterator_category = std::forward_iterator_tag;
            using value_type        = std::conditional_t<IsConst, const Window*, Window*>;
            using difference_type   = std::ptrdiff_t;
            using pointer           = value_type*;
            using reference         = value_type;

            using WorkspacePtr      = std::conditional_t<IsConst, const Workspace*, Workspace*>;
            using NodePtr           = std::conditional_t<IsConst, const LayoutNode*, LayoutNode*>;

            constexpr IteratorImpl() noexcept = default;
            IteratorImpl(WorkspacePtr ws, NodePtr node, size_t overlayIdx) noexcept;

            template <bool OtherConst, typename = std::enable_if_t<IsConst && !OtherConst>>
            IteratorImpl(const IteratorImpl<OtherConst>& other) noexcept
                : m_workspace(other.m_workspace)
                , m_node(other.m_node)
                , m_overlayIndex(other.m_overlayIndex)
            {}

            [[nodiscard]] reference operator*() const noexcept;
            [[nodiscard]] value_type operator->() const noexcept { return **this; }

            IteratorImpl& operator++() noexcept;
            IteratorImpl operator++(int) noexcept;

            [[nodiscard]] bool operator==(const IteratorImpl& other) const noexcept = default;

            void advanceToValidOverlay() noexcept;

        private:
            WorkspacePtr m_workspace{ nullptr };
            NodePtr m_node{ nullptr };
            size_t m_overlayIndex{ 0ULL };

            friend class Workspace;
            template <bool> friend class IteratorImpl;
        };

        using iterator       = IteratorImpl<false>;
        using const_iterator = IteratorImpl<true>;

        [[nodiscard]] iterator begin() noexcept;
        [[nodiscard]] iterator end() noexcept;
        [[nodiscard]] const_iterator begin() const noexcept;
        [[nodiscard]] const_iterator end() const noexcept;
        [[nodiscard]] const_iterator cbegin() const noexcept;
        [[nodiscard]] const_iterator cend() const noexcept;

        // --- Window & Layout Operations ---
        Window* splitActiveWindow(SplitDirection direction);
        Window* splitActiveWindow(SplitDirection direction, Buffer& newBuffer);
        bool closeWindow(Window* target);
        void calculateLayout(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
        void reconcileCursors();
        void renderWindows();
        void collectRenderRegions(std::vector<RenderRegion>& outRegions) const;

        [[nodiscard]] size_t countBufferInstances(const Buffer& buf) const;
        [[nodiscard]] size_t countBufferInstances(const Buffer* buf) const;
        [[nodiscard]] LayoutNode* findNodeForWindow(LayoutNode* current, const Window* target);
        void getWindowsSortedByZ(std::vector<const Window*>& outList) const;

        [[nodiscard]] Window* findWindowInDirection(
            const Window* fromWin,
            uint32_t cursorScreenX,
            uint32_t cursorScreenY,
            Direction direction) const;

        void renderSeparators(ViewBuffer& physicalBack, uint32_t screenCols, uint32_t screenRows) const;

        // --- Symbol Intelligence ---
        bool startSymbolIndexing(
            const std::filesystem::path& workspaceRoot = {},
            FileEnumerator enumerator = {},
            const std::filesystem::path& cachePathOverride = {});
        void refreshBufferSymbols(const Buffer& buffer);
        [[nodiscard]] const RepoSymbolIndex& symbolIndex() const noexcept { return m_symbolIndex; }
        [[nodiscard]] BackgroundIndexer& backgroundIndexer() noexcept { return m_backgroundIndexer; }

        // --- Insert-Mode Completion & Parameter Hint Popups ---
        [[nodiscard]] bool isCompletionPopupActive() const noexcept { return m_completionPopup.m_active; }
        [[nodiscard]] const CompletionPopupState& completionPopup() const noexcept { return m_completionPopup; }
        void clearParameterHints() noexcept;
        bool triggerCompletionPopup(bool allowEmptyPrefix = false);
        void dismissCompletionPopup();
        bool moveCompletionPopupSelection(int32_t delta);
        bool acceptCompletionPopup();

        [[nodiscard]] TreeSitterAdapter* getOrInitializeAdapter(Language lang);
        
        // --- Pipe-Backed Terminal Buffers ---
        Buffer& createTerminalBuffer(std::string_view name = "");
        bool renameTerminalBuffer(Buffer& buffer, std::string_view newName);
        [[nodiscard]] TerminalSession* findTerminalSession(const Buffer* buffer) noexcept;
        [[nodiscard]] const TerminalSession* findTerminalSession(const Buffer* buffer) const noexcept;

        bool sendTerminalChar(Buffer& buffer, char32_t cp);
        bool sendTerminalText(Buffer& buffer, std::string_view text);
        bool sendTerminalBackspace(Buffer& buffer);
        bool sendTerminalDelete(Buffer& buffer);
        bool sendTerminalMoveLeft(Buffer& buffer);
        bool sendTerminalMoveRight(Buffer& buffer);
        bool sendTerminalLineStart(Buffer& buffer);
        bool sendTerminalLineEnd(Buffer& buffer);
        bool sendTerminalNewline(Buffer& buffer);
        bool sendTerminalInterrupt(Buffer& buffer);
        bool pollTerminals();

    private:
        static constexpr size_t kAdapterCount{ 11ULL };

        // Owned document storage (pointer-stable)
        Buffer m_defaultBuffer{};
        std::deque<Buffer> m_buffers{};
        std::array<TreeSitterAdapter, kAdapterCount> m_adapters{};
        std::array<bool, kAdapterCount> m_adapterInitialized{};

        // Base window and root layout node allocated inline
        Window m_rootWindow;
        LayoutNode m_rootNode;
        std::deque<Window> m_windows{};

        // Cooperative actor bindings
        User* m_user{ nullptr };
        Agent* m_agent{ nullptr };
        ControlLease m_lease{};

        // Symbol intelligence (m_symbolIndex must precede m_backgroundIndexer for safe teardown)
        RepoSymbolIndex m_symbolIndex{};
        BackgroundIndexer m_backgroundIndexer{ m_symbolIndex };

        CompletionPopupState m_completionPopup{};
        Buffer m_completionOverlayBuffer{};
        Buffer m_parameterHintBuffer{};
        bool m_completionOverlayDirty{ false };

        RepoAnalysisState* m_repoAnalysis{ nullptr };
        void syncWindowMetrics(Window& window);

        [[nodiscard]] std::string prepareEditCapture(const Buffer& buffer, std::string_view beforeText);
        void autoSaveIfOpen(const Buffer& buffer);
        void syncCompletionOverlay();
        void syncParameterHintOverlay();

        void syncUserTags();
        void reanchorTrackedBuffers(bool reloadFromDisk);
        bool applyHistoryStep(bool isRedo, std::optional<size_t> childBranchIdx);

        void layoutNodeRecursive(LayoutNode* node, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
        [[nodiscard]] static LayoutNode* getFirstLeaf(LayoutNode* node) noexcept;
        [[nodiscard]] static LayoutNode* getNextLeaf(LayoutNode* node) noexcept;

        void renderSeparatorsRecursive(
            const LayoutNode* node, ViewBuffer& physicalBack,
            uint32_t screenCols, uint32_t screenRows,
            uint32_t x, uint32_t y, uint32_t width, uint32_t height) const;
            
        std::deque<TerminalSession> m_terminals{};
        void syncTerminalBuffer(TerminalSession& session);
    };
}

#endif // WORKSPACE_H