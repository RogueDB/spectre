#include "view/view_buffer.h"

#include <algorithm>

#include "document/appearance.h"

namespace rogue
{
    void setCellStyleBit(std::vector<uint64_t>& bitset, const uint32_t cellIndex, const bool enabled) noexcept
    {
        const size_t word{ static_cast<size_t>(cellIndex) >> 6ULL };
        if(word >= bitset.size()) return;

        const uint64_t mask{ 1ULL << (cellIndex & 63U) };
        if(enabled) bitset[word] |= mask;
        else bitset[word] &= ~mask;
    }

    void ViewBuffer::resize(const size_t cellCount)
    {
        const size_t wordCount{ (cellCount + 63ULL) / 64ULL };
        m_codepoints.assign(cellCount, U' ');
        m_foreground.assign(cellCount, FOREGROUND);
        m_background.assign(cellCount, BACKGROUND);

        m_bold.assign(wordCount, 0ULL);
        m_italic.assign(wordCount, 0ULL);
        m_underline.assign(wordCount, 0ULL);
    }

    void ViewBuffer::clear(const uint32_t backgroundColor) noexcept
    {
        std::fill(m_codepoints.begin(), m_codepoints.end(), U' ');
        std::fill(m_foreground.begin(), m_foreground.end(), FOREGROUND);
        std::fill(m_background.begin(), m_background.end(), backgroundColor);
        std::fill(m_bold.begin(), m_bold.end(), 0ULL);

        std::fill(m_italic.begin(), m_italic.end(), 0ULL);
        std::fill(m_underline.begin(), m_underline.end(), 0ULL);
    }
}