#ifndef VIEW_VIEW_BUFFER_H
#define VIEW_VIEW_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rogue
{
    struct ViewBuffer
    {
        std::vector<char32_t> m_codepoints{};
        std::vector<uint32_t> m_foreground{};
        std::vector<uint32_t> m_background{};
        std::vector<uint64_t> m_bold{};
        std::vector<uint64_t> m_italic{};
        std::vector<uint64_t> m_underline{};

        void resize(size_t totalCells);
        void clear(uint32_t background);
    };
}

#endif // VIEW_VIEW_BUFFER_H
