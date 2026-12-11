#ifndef VIEW_COMPOSITOR_H
#define VIEW_COMPOSITOR_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <io.h>
#ifndef STDOUT_FILENO
#define STDOUT_FILENO 1
#endif
#else
#include <unistd.h>
#endif

#include "view/menu_model.h"
#include "view/menu_view.h"
#include "view/graph_menu_view.h"
#include "view/view_buffer.h"
#include "view/window.h"

namespace rogue
{
    struct WorkspaceTabView
    {
        std::string_view m_name{};
        std::string_view m_resolvedDirectory{};
    };

    struct SplitSeparator
    {
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_length{ 0U };
        bool m_vertical{ true };
    };

    struct CursorHighlight
    {
        bool m_visible{ false };
        uint32_t m_screenRow{ 0U };
        uint32_t m_screenCol{ 0U };
        uint32_t m_bgColor{ 0U };
    };

    struct FrameSceneView
    {
        std::span<const WorkspaceTabView> m_workspaces{};
        size_t m_activeWorkspaceIndex{ 0ULL };
        std::span<const Window* const> m_windowsByZ{};
        std::span<const SplitSeparator> m_separators{};

        CursorHighlight m_cursor{};
        MenuModel* m_activeMenu{ nullptr };
        GraphMenuModel* m_activeGraphMenu{ nullptr };
    };

    struct EscapeEmitState
    {
        char* m_out{ nullptr };
        uint32_t m_activeFg{ 0xFFFFFFFFU };
        uint32_t m_activeBg{ 0xFFFFFFFFU };
        bool m_activeBold{ false };

        bool m_activeItalic{ false };
        bool m_activeUnderline{ false };
        int32_t m_cursorRow{ -1 };
        int32_t m_cursorCol{ -1 };
    };

    // Pure helpers (declared in header, zero anonymous functions in compositor.cpp)
    [[nodiscard]] char32_t sanitizeTerminalCodepoint(char32_t cp) noexcept;
    [[nodiscard]] size_t encodeUtf8Bytes(char32_t codepoint, char out[4]) noexcept;
    void emitRawBytes(char*& out, const char* source, size_t length) noexcept;
    void emitUintDecimal(char*& out, uint32_t value) noexcept;

    void decodeUtf8ToCodepoints(std::string_view text, std::vector<char32_t>& out);
    void writeToTerminalFd(int32_t fd, const char* data, size_t size) noexcept;

    // Pure on-demand surface compositor & AVX2 terminal diff presenter.
    class Compositor
    {
    public:
        static constexpr uint32_t kWorkspaceBarHeight{ 1U };
        static constexpr char32_t kWideTrailSentinel{ 0xFFFFFFFEU };

        explicit Compositor(int32_t outputFd = STDOUT_FILENO);

        uint32_t m_rows{ 0U };
        uint32_t m_columns{ 0U };
        int32_t m_outputFd{ STDOUT_FILENO };

        ViewBuffer m_physicalFront{};
        ViewBuffer m_physicalBack{};
        std::string m_renderBuffer{};

        [[nodiscard]] constexpr uint32_t contentTopRow() const noexcept
        {
            return (m_rows > kWorkspaceBarHeight) ? kWorkspaceBarHeight : 0U;
        }

        [[nodiscard]] constexpr uint32_t contentHeight() const noexcept
        {
            return (m_rows > kWorkspaceBarHeight) ? (m_rows - kWorkspaceBarHeight) : m_rows;
        }

        [[nodiscard]] constexpr uint32_t getPhysicalIndex(const uint32_t row, const uint32_t col) const noexcept
        {
            return (row * m_columns) + col;
        }

        void resize(uint32_t newRows, uint32_t newColumns);
        void clear(uint32_t backgroundColor) noexcept;
        void presentFrame(const FrameSceneView& scene, uint32_t damageMask);

    private:
        void putBarCell(uint32_t col, char32_t cp, uint32_t fg, uint32_t bg, bool bold) noexcept;
        void renderWorkspaceBar(std::span<const WorkspaceTabView> tabs, size_t activeIndex);
        void renderSeparators(std::span<const SplitSeparator> separators) noexcept;

        void blitWindowSurface(const Window& window) noexcept;
        [[nodiscard]] bool hasAnyPhysicalDiff() const noexcept;
        [[nodiscard]] bool isWideLeadInBack(uint64_t cellIdx, uint64_t totalCells) const noexcept;
        void emitChangedCell(
            EscapeEmitState& st,
            uint32_t index,
            uint32_t row,
            uint32_t column,
            uint64_t totalCells) noexcept;

        void flushToTerminal() noexcept;
    };
}

#endif // VIEW_COMPOSITOR_H