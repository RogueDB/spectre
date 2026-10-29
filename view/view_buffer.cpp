#include "view/view_buffer.h"

#include <algorithm>

#include "document/appearance.h"

namespace rogue
{
    void ViewBuffer::resize(const size_t totalCells)
    {
        m_codepoints.assign(totalCells, U' ');
        m_foreground.assign(totalCells, FOREGROUND);
        m_background.assign(totalCells, BACKGROUND);

        const size_t totalWords{ (totalCells + 63ULL) / 64ULL };
        m_bold.assign(totalWords, 0ULL);
        m_italic.assign(totalWords, 0ULL);
        m_underline.assign(totalWords, 0ULL);
    }

    void ViewBuffer::clear(const uint32_t background)
    {
        std::fill(m_codepoints.begin(), m_codepoints.end(), U' ');
        std::fill(m_foreground.begin(), m_foreground.end(), FOREGROUND);
        std::fill(m_background.begin(), m_background.end(), background);
        std::fill(m_bold.begin(), m_bold.end(), 0ULL);
        std::fill(m_italic.begin(), m_italic.end(), 0ULL);
        std::fill(m_underline.begin(), m_underline.end(), 0ULL);
    }
}
