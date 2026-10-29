#include <gtest/gtest.h>
#include "document/appearance.h"
#include "view/view_buffer.h"

TEST(ViewBufferTest, ResizeAndClearAllocateExactSoAAndBitsetWords)
{
    rogue::ViewBuffer vb{};
    vb.resize(0ULL);
    EXPECT_TRUE(vb.m_codepoints.empty());
    EXPECT_TRUE(vb.m_bold.empty());

    // 65 cells requires ceil(65 / 64) = 2 uint64_t bitset words
    vb.resize(65ULL);
    EXPECT_EQ(vb.m_codepoints.size(), 65ULL);
    EXPECT_EQ(vb.m_foreground.size(), 65ULL);
    EXPECT_EQ(vb.m_background.size(), 65ULL);
    EXPECT_EQ(vb.m_bold.size(), 2ULL);
    EXPECT_EQ(vb.m_italic.size(), 2ULL);
    EXPECT_EQ(vb.m_underline.size(), 2ULL);

    vb.m_codepoints[0] = U'Z';
    vb.m_bold[1] = 1ULL;
    vb.clear(rogue::ACCENT_BLUE);

    EXPECT_EQ(vb.m_codepoints[0], U' ');
    EXPECT_EQ(vb.m_foreground[0], rogue::FOREGROUND);
    EXPECT_EQ(vb.m_background[64], rogue::ACCENT_BLUE);
    EXPECT_EQ(vb.m_bold[1], 0ULL);
}
