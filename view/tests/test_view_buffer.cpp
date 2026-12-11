#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "view/view_buffer.h"

namespace rogue
{
    TEST(ViewBufferTest, SetCellStyleBitBoundariesAndIsolation)
    {
        // Empty bitset: out-of-bounds enable/disable are safe no-ops
        std::vector<uint64_t> empty{};
        setCellStyleBit(empty, 0U, true);
        setCellStyleBit(empty, 64U, false);
        EXPECT_TRUE(empty.empty());

        // 2 words = 128 bits (indices 0..127)
        std::vector<uint64_t> bits(2ULL, 0ULL);

        // Word-0 boundaries: bit 0 and bit 63
        setCellStyleBit(bits, 0U, true);
        setCellStyleBit(bits, 63U, true);
        EXPECT_EQ(bits[0], (1ULL << 0U) | (1ULL << 63U));
        EXPECT_EQ(bits[1], 0ULL);

        // Word-1 boundaries: bit 64 and bit 127
        setCellStyleBit(bits, 64U, true);
        setCellStyleBit(bits, 127U, true);
        EXPECT_EQ(bits[1], (1ULL << 0U) | (1ULL << 63U));

        // Out-of-bounds index (>= 128) does not mutate existing words
        setCellStyleBit(bits, 128U, true);
        setCellStyleBit(bits, 9999U, true);
        EXPECT_EQ(bits[0], (1ULL << 0U) | (1ULL << 63U));
        EXPECT_EQ(bits[1], (1ULL << 0U) | (1ULL << 63U));

        // Disabling one bit leaves all other bits intact
        setCellStyleBit(bits, 63U, false);
        EXPECT_EQ(bits[0], (1ULL << 0U));
        EXPECT_EQ(bits[1], (1ULL << 0U) | (1ULL << 63U));

        // Disabling an already-cleared bit is idempotent
        setCellStyleBit(bits, 63U, false);
        EXPECT_EQ(bits[0], (1ULL << 0U));
    }

    TEST(ViewBufferTest, ResizeWordCountAndClearResetsAllState)
    {
        ViewBuffer vb{};

        // Clearing an empty ViewBuffer is a safe no-op
        vb.clear(0x112233U);
        EXPECT_TRUE(vb.m_codepoints.empty());

        // 1 cell -> 1 bitset word
        vb.resize(1ULL);
        EXPECT_EQ(vb.m_codepoints.size(), 1ULL);
        EXPECT_EQ(vb.m_foreground.size(), 1ULL);
        EXPECT_EQ(vb.m_background.size(), 1ULL);

        EXPECT_EQ(vb.m_bold.size(), 1ULL);
        EXPECT_EQ(vb.m_italic.size(), 1ULL);
        EXPECT_EQ(vb.m_underline.size(), 1ULL);

        // Exact 64-cell boundary -> still 1 bitset word
        vb.resize(64ULL);
        EXPECT_EQ(vb.m_codepoints.size(), 64ULL);
        EXPECT_EQ(vb.m_bold.size(), 1ULL);

        // 65 cells -> crosses into 2 bitset words
        vb.resize(65ULL);
        EXPECT_EQ(vb.m_codepoints.size(), 65ULL);
        EXPECT_EQ(vb.m_foreground.size(), 65ULL);
        EXPECT_EQ(vb.m_background.size(), 65ULL);

        EXPECT_EQ(vb.m_bold.size(), 2ULL);
        EXPECT_EQ(vb.m_italic.size(), 2ULL);
        EXPECT_EQ(vb.m_underline.size(), 2ULL);

        // Mutate cells and style bits across both words, then clear
        vb.m_codepoints[0] = U'A';
        vb.m_codepoints[64] = U'Z';
        vb.m_background[0] = 0xABCDEFU;
        vb.m_background[64] = 0x123456U;

        setCellStyleBit(vb.m_bold, 0U, true);
        setCellStyleBit(vb.m_italic, 64U, true);
        setCellStyleBit(vb.m_underline, 63U, true);

        constexpr uint32_t kClearBg{ 0x223344U };
        vb.clear(kClearBg);

        for(size_t i{ 0ULL }; i < 65ULL; ++i)
        {
            EXPECT_EQ(vb.m_codepoints[i], U' ');
            EXPECT_EQ(vb.m_background[i], kClearBg);
        }
        EXPECT_EQ(vb.m_bold[0], 0ULL);

        EXPECT_EQ(vb.m_bold[1], 0ULL);
        EXPECT_EQ(vb.m_italic[0], 0ULL);
        EXPECT_EQ(vb.m_italic[1], 0ULL);
        EXPECT_EQ(vb.m_underline[0], 0ULL);

        EXPECT_EQ(vb.m_underline[1], 0ULL);

        // Shrink back to 0 clears all backing storage
        vb.resize(0ULL);
        EXPECT_TRUE(vb.m_codepoints.empty());
        EXPECT_TRUE(vb.m_foreground.empty());
        EXPECT_TRUE(vb.m_background.empty());

        EXPECT_TRUE(vb.m_bold.empty());
        EXPECT_TRUE(vb.m_italic.empty());
        EXPECT_TRUE(vb.m_underline.empty());
    }
}