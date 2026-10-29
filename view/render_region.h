#ifndef VIEW_RENDER_REGION_H
#define VIEW_RENDER_REGION_H

#include <cstddef>
#include <cstdint>

#include "document/buffer.h"

namespace rogue
{
    // Pre-computed disjoint screen rectangle for parallel layer-based rasterization
    struct RenderRegion
    {
        const Buffer* m_buffer{ nullptr };
        uint32_t m_x{ 0U };
        uint32_t m_y{ 0U };
        uint32_t m_width{ 0U };
        uint32_t m_height{ 0U };
        uint32_t m_zLayer{ 0U };

        uint32_t m_scrollOffset{ 0U };
        size_t m_cursorByteOffset{ SIZE_MAX }; // SIZE_MAX = no cursor rendered
        uint32_t m_gutterWidth{ 0U };
        bool m_isActive{ false };
    };
}

#endif // VIEW_RENDER_REGION_H
