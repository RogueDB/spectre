#include <gtest/gtest.h>
#include <string_view>

#include "document/appearance.h"
#include "document/buffer.h"

class BufferTest : public ::testing::Test
{
protected:
    rogue::Buffer m_buffer{};
};

TEST_F(BufferTest, DefaultsLanguageDetectionAndRevisionCounter)
{
    EXPECT_EQ(m_buffer.getForeground(0U), rogue::FOREGROUND);
    EXPECT_EQ(m_buffer.getBackground(0U), rogue::BACKGROUND);
    EXPECT_FALSE(m_buffer.isBold(0U));
    EXPECT_FALSE(m_buffer.isItalic(0U));
    EXPECT_FALSE(m_buffer.isUnderline(0U));
    EXPECT_EQ(m_buffer.m_version, 0ULL);

    m_buffer.setFilePath("src/main.cpp");
    EXPECT_EQ(m_buffer.m_language, rogue::Language::Cpp);
    m_buffer.setFilePath("cmd/server.go");
    EXPECT_EQ(m_buffer.m_language, rogue::Language::Go);
    m_buffer.setFilePath("web/app.js");
    EXPECT_EQ(m_buffer.m_language, rogue::Language::JavaScript);
    m_buffer.setFilePath("notes.txt");
    EXPECT_EQ(m_buffer.m_language, rogue::Language::None);

    m_buffer.markModified();
    EXPECT_TRUE(m_buffer.m_modified);
    EXPECT_TRUE(m_buffer.m_isDirty);
    EXPECT_EQ(m_buffer.m_version, 1ULL);
}

TEST_F(BufferTest, RleColorLookupAndStyleBitmasks)
{
    m_buffer.m_foregroundOffset = { 10U, 20U };
    m_buffer.m_foreground = { rogue::ACCENT_RED, rogue::ACCENT_BLUE };

    EXPECT_EQ(m_buffer.getForeground(0U), rogue::FOREGROUND);
    EXPECT_EQ(m_buffer.getForeground(9U), rogue::FOREGROUND);
    EXPECT_EQ(m_buffer.getForeground(10U), rogue::ACCENT_RED);
    EXPECT_EQ(m_buffer.getForeground(19U), rogue::ACCENT_RED);
    EXPECT_EQ(m_buffer.getForeground(20U), rogue::ACCENT_BLUE);

    m_buffer.toggleBoldSpan(5U, 15U);
    m_buffer.toggleItalicSpan(10U, 20U);
    m_buffer.toggleUnderlineSpan(12U, 18U);
    m_buffer.toggleBoldSpan(10U, 10U); // Empty span is no-op

    EXPECT_FALSE(m_buffer.isBold(4U));
    EXPECT_TRUE(m_buffer.isBold(5U));
    EXPECT_TRUE(m_buffer.isBold(12U));
    EXPECT_TRUE(m_buffer.isItalic(12U));
    EXPECT_TRUE(m_buffer.isUnderline(12U));
    EXPECT_FALSE(m_buffer.isBold(15U));
}

TEST_F(BufferTest, TagLineHighlightingPersistsAcrossClearStylesAndTracksEdits)
{
    // Line 1: "aaa\n" (0..3), Line 2: "bbb\n" (4..7), Line 3: "ccc\n" (8..11), Line 4: "ddd" (12..14)
    m_buffer.m_data.insert("aaa\nbbb\nccc\nddd");

    // Line 0 is invalid and ignored
    m_buffer.setLineTagged(0U, true);
    EXPECT_TRUE(m_buffer.m_taggedLines.empty());

    // Tag Line 3
    m_buffer.setLineTagged(3U, true);
    EXPECT_TRUE(m_buffer.isLineTagged(3U));
    EXPECT_EQ(m_buffer.getBackground(8U), rogue::TAG_BACKGROUND);
    EXPECT_EQ(m_buffer.getBackground(4U), rogue::BACKGROUND);

    // clearStyles() preserves tag background highlight
    m_buffer.clearStyles();
    EXPECT_EQ(m_buffer.getBackground(8U), rogue::TAG_BACKGROUND);

    // Insert newline at start of Line 1 -> Line 3 shifts to Line 4
    m_buffer.m_data.moveCursor(0ULL);
    m_buffer.m_data.insert('\n');
    m_buffer.syncTaggedLinesWithText();
    EXPECT_FALSE(m_buffer.isLineTagged(3U));
    EXPECT_TRUE(m_buffer.isLineTagged(4U));
    EXPECT_EQ(m_buffer.getBackground(9U), rogue::TAG_BACKGROUND);

    // Delete tagged Line 4 ("ccc\n" at bytes 9..13) -> tag is automatically removed
    m_buffer.m_data.deleteBytes(9ULL, 13ULL);
    m_buffer.syncTaggedLinesWithText();
    EXPECT_FALSE(m_buffer.isLineTagged(4U));
    EXPECT_TRUE(m_buffer.m_taggedLines.empty());
    EXPECT_EQ(m_buffer.getBackground(9U), rogue::BACKGROUND);
}
