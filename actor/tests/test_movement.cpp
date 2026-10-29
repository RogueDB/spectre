#include <gtest/gtest.h>
#include "actor/agent.h"
#include "actor/movement.h"

TEST(MovementTest, LineWordBracketAndUtf8MotionsRespectBounds)
{
    rogue::Buffer buf{};
    // 'a' (1B) + '€' (3B) + '🚀' (4B) + "\n{ (x) }"
    buf.m_data.insert("a€🚀\n{ (x) }");
    size_t cursor{ 0ULL };

    // Cannot move left past column 0
    rogue::moveLeft(buf, cursor, 5U);
    EXPECT_EQ(cursor, 0ULL);

    rogue::moveRight(buf, cursor, 1U);
    EXPECT_EQ(cursor, 1ULL); // '€'
    rogue::moveRight(buf, cursor, 1U);
    EXPECT_EQ(cursor, 4ULL); // '🚀'
    rogue::moveRight(buf, cursor, 10U);
    EXPECT_EQ(cursor, 8ULL); // Clamped at '\n'

    rogue::moveToLineStart(buf, cursor);
    EXPECT_EQ(cursor, 0ULL);

    // Move to line 2 '{' at offset 9 and match '}' at offset 15
    cursor = 9ULL;
    rogue::moveToBlockEnd(buf, cursor);
    EXPECT_EQ(cursor, 15ULL);
    rogue::moveToBlockEnd(buf, cursor);
    EXPECT_EQ(cursor, 9ULL);
}

TEST(MovementTest, InsertDeleteAndAgentStepEdit)
{
    rogue::Buffer buf{};
    size_t cursor{ 0ULL };

    rogue::insertText(buf, cursor, "hello world");
    EXPECT_EQ(cursor, 11ULL);

    rogue::deleteBehindCursor(buf, cursor, 6ULL);
    EXPECT_EQ(buf.m_data.toString(), "hello");
    EXPECT_EQ(cursor, 5ULL);

    cursor = 0ULL;
    rogue::deleteAtCursor(buf, cursor, rogue::Mode::Normal, 100U);
    EXPECT_TRUE(buf.m_data.empty());
    EXPECT_EQ(cursor, 0ULL);

    // Cooperative Agent step
    rogue::Agent agent{};
    agent.m_pendingEdits.push_back(rogue::AgentEdit{ &buf, 0ULL, 0ULL, "agent_edit" });
    EXPECT_TRUE(agent.stepOneEdit());
    EXPECT_EQ(buf.m_data.toString(), "agent_edit");
    EXPECT_FALSE(agent.stepOneEdit());
}

TEST(MovementTest, DeleteLinesInsertNewLineBelowAndPasteAfterBefore)
{
    rogue::Buffer buf{};
    buf.m_data.insert("alpha\nbeta\ngamma\n");
    size_t cursor{ 7ULL }; // Inside "beta" on line 2

    // 'I' inserts a newline below current line and positions cursor at the new line
    rogue::insertNewLineBelow(buf, cursor);
    EXPECT_EQ(buf.m_data.toString(), "alpha\nbeta\n\ngamma\n");
    EXPECT_EQ(cursor, 11ULL);

    // Delete line 2 ("beta\n" at bytes 6..11)
    cursor = 7ULL;
    const std::string deleted{ rogue::deleteLines(buf, cursor, 1U) };
    EXPECT_EQ(deleted, "beta\n");
    EXPECT_EQ(buf.m_data.toString(), "alpha\n\ngamma\n");

    // Linewise pasteAfter inserts after current line
    cursor = 0ULL;
    rogue::pasteAfter(buf, cursor, deleted, true, 1U);
    EXPECT_EQ(buf.m_data.toString(), "alpha\nbeta\n\ngamma\n");
    EXPECT_EQ(cursor, 6ULL);

    // Linewise pasteBefore inserts before current line
    rogue::pasteBefore(buf, cursor, "inserted\n", true, 1U);
    EXPECT_EQ(buf.m_data.toString(), "alpha\ninserted\nbeta\n\ngamma\n");
    EXPECT_EQ(cursor, 6ULL);
}
