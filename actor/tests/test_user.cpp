#include <gtest/gtest.h>
#include "actor/user.h"

TEST(UserTest, TagToggleUntagSyncAndSlotBounds)
{
    rogue::User user{};
    rogue::Buffer bufA{};
    bufA.setFilePath("a.cpp");
    bufA.m_data.insert("line1\nline2\nline3");

    // Slot 0 and out-of-range slots return nullptr
    EXPECT_EQ(user.getTagSlot(0U), nullptr);
    EXPECT_EQ(user.getTagSlot(1U), nullptr);

    user.toggleTag(bufA, 6ULL); // Line 2
    ASSERT_EQ(user.m_tags.size(), 1ULL);
    EXPECT_EQ(user.getTagSlot(1U)->m_line, 2U);
    EXPECT_TRUE(bufA.isLineTagged(2U));

    // Insert newline at start -> Line 2 shifts to Line 3
    bufA.m_data.moveCursor(0ULL);
    bufA.m_data.insert('\n');
    user.syncTagsWithBuffers({ &bufA });
    ASSERT_EQ(user.m_tags.size(), 1ULL);
    EXPECT_EQ(user.getTagSlot(1U)->m_line, 3U);

    user.untagLine(bufA, user.getTagSlot(1U)->m_byteOffset);
    EXPECT_TRUE(user.m_tags.empty());
    EXPECT_FALSE(bufA.isLineTagged(3U));
}

TEST(UserTest, UndoRedoHistoryAndMacroBankRegisters)
{
    rogue::User user{};
    rogue::Buffer buf{};
    size_t cursor{ 0ULL };

    // Undo/redo on empty history returns false
    EXPECT_FALSE(user.undo(buf, cursor));
    EXPECT_FALSE(user.redo(buf, cursor));

    buf.m_data.insert("hello");
    cursor = 5ULL;
    user.recordEdit(buf, rogue::EditRecord{ 0ULL, "", "hello", 0ULL, 5ULL });

    EXPECT_TRUE(user.undo(buf, cursor));
    EXPECT_TRUE(buf.m_data.empty());
    EXPECT_EQ(cursor, 0ULL);

    EXPECT_TRUE(user.redo(buf, cursor));
    EXPECT_EQ(buf.m_data.toString(), "hello");
    EXPECT_EQ(cursor, 5ULL);

    // Macro registers wrap modulo 10
    user.m_macros.startRecording(12U); // Slot 2
    user.m_macros.recordCommand(rogue::MultiCommand{ rogue::Action::MoveRight });
    user.m_macros.stopRecording();
    EXPECT_EQ(user.m_macros.getSlot(2U).size(), 1ULL);
}
