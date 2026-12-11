#include <gtest/gtest.h>
#include <string>
#include <string_view>

#include "document/gap_buffer.h"

class GapBufferTest : public ::testing::Test
{
protected:
    rogue::GapBuffer m_gapBuffer{ 4ULL };
};

TEST_F(GapBufferTest, InitialAndClearedStateIsEmpty)
{
    EXPECT_EQ(m_gapBuffer.logicalSize(), 0ULL);
    EXPECT_TRUE(m_gapBuffer.empty());

    m_gapBuffer.insert("hello");
    EXPECT_FALSE(m_gapBuffer.empty());

    m_gapBuffer.clear();
    EXPECT_EQ(m_gapBuffer.logicalSize(), 0ULL);
    EXPECT_TRUE(m_gapBuffer.empty());
}

TEST_F(GapBufferTest, InsertTriggersExpansionAndPreservesPrefixSuffix)
{
    m_gapBuffer.insert("ABCDEF");
    EXPECT_EQ(m_gapBuffer.logicalSize(), 6ULL);
    EXPECT_EQ(m_gapBuffer.toString(), "ABCDEF");

    m_gapBuffer.moveCursor(3ULL);
    EXPECT_EQ(m_gapBuffer.prefix(), "ABC");
    EXPECT_EQ(m_gapBuffer.suffix(), "DEF");
}

TEST_F(GapBufferTest, Utf8CodepointInsertionDecodingAndBoundarySteps)
{
    // 'a' (1B) + '€' (3B) + '🚀' (4B) = 8 bytes
    m_gapBuffer.insertCodepoint(U'a');
    m_gapBuffer.insertCodepoint(U'€');
    m_gapBuffer.insertCodepoint(U'🚀');

    ASSERT_EQ(m_gapBuffer.logicalSize(), 8ULL);
    EXPECT_EQ(m_gapBuffer.toString(), "a€🚀");

    size_t next{ 0ULL };
    EXPECT_EQ(m_gapBuffer.codepointAt(0ULL, &next), U'a');
    EXPECT_EQ(next, 1ULL);
    EXPECT_EQ(m_gapBuffer.codepointAt(1ULL, &next), U'€');
    EXPECT_EQ(next, 4ULL);
    EXPECT_EQ(m_gapBuffer.codepointAt(4ULL, &next), U'🚀');
    EXPECT_EQ(next, 8ULL);

    // Out-of-bounds offset returns NUL and clamps next to logicalSize
    EXPECT_EQ(m_gapBuffer.codepointAt(99ULL, &next), U'\0');
    EXPECT_EQ(next, 8ULL);

    // Backward codepoint stepping across multi-byte boundaries
    EXPECT_EQ(m_gapBuffer.prevCodepointOffset(8ULL), 4ULL);
    EXPECT_EQ(m_gapBuffer.prevCodepointOffset(4ULL), 1ULL);
    EXPECT_EQ(m_gapBuffer.prevCodepointOffset(1ULL), 0ULL);
    EXPECT_EQ(m_gapBuffer.prevCodepointOffset(0ULL), 0ULL);
}

TEST_F(GapBufferTest, InvalidSurrogatesAndTruncatedUtf8YieldReplacementChar)
{
    m_gapBuffer.insertCodepoint(static_cast<char32_t>(0xD800U)); // Surrogate -> U+FFFD
    m_gapBuffer.insertCodepoint(static_cast<char32_t>(0x110000U)); // > U+10FFFF -> U+FFFD

    size_t next{ 0ULL };
    EXPECT_EQ(m_gapBuffer.codepointAt(0ULL, &next), static_cast<char32_t>(0xFFFDU));
    EXPECT_EQ(m_gapBuffer.codepointAt(next, nullptr), static_cast<char32_t>(0xFFFDU));

    // Truncated 3-byte UTF-8 sequence
    m_gapBuffer.clear();
    m_gapBuffer.insert('\xE2');
    m_gapBuffer.insert('\x82');
    EXPECT_EQ(m_gapBuffer.codepointAt(0ULL, &next), static_cast<char32_t>(0xFFFDU));
}

TEST_F(GapBufferTest, CodepointAwareDeletionsAndRangeDeleteClampSafely)
{
    m_gapBuffer.insert("a€🚀b");

    // Delete '🚀' at offset 4
    m_gapBuffer.moveCursor(4ULL);
    m_gapBuffer.deleteAtCursor();
    EXPECT_EQ(m_gapBuffer.toString(), "a€b");

    // Backspace '€' before offset 4
    m_gapBuffer.deleteBeforeCursor();
    EXPECT_EQ(m_gapBuffer.toString(), "ab");

    // Edge cases: deleteAtCursor at EOF, deleteBeforeCursor at 0, inverted/oversized deleteBytes
    m_gapBuffer.moveCursor(2ULL);
    m_gapBuffer.deleteAtCursor();
    m_gapBuffer.moveCursor(0ULL);
    m_gapBuffer.deleteBeforeCursor();
    m_gapBuffer.deleteBytes(2ULL, 1ULL);
    EXPECT_EQ(m_gapBuffer.toString(), "ab");

    m_gapBuffer.deleteBytes(1ULL, 999ULL);
    EXPECT_EQ(m_gapBuffer.toString(), "a");
}
