#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include "document/gap_buffer.h"

namespace rogue
{
    // =========================================================================
    // 1. Free Function: isUtf8Continuation
    // =========================================================================

    TEST(GapBufferTest, IsUtf8ContinuationBoundaries)
    {
        // ASCII range [0x00, 0x7F] -> false
        EXPECT_FALSE(isUtf8Continuation(static_cast<char>(0x00)));
        EXPECT_FALSE(isUtf8Continuation('A'));
        EXPECT_FALSE(isUtf8Continuation(static_cast<char>(0x7F)));

        // Continuation range [0x80, 0xBF] -> true
        EXPECT_TRUE(isUtf8Continuation(static_cast<char>(0x80)));
        EXPECT_TRUE(isUtf8Continuation(static_cast<char>(0x9F)));
        EXPECT_TRUE(isUtf8Continuation(static_cast<char>(0xBF)));

        // Leading multi-byte & invalid bytes [0xC0, 0xFF] -> false
        EXPECT_FALSE(isUtf8Continuation(static_cast<char>(0xC0)));
        EXPECT_FALSE(isUtf8Continuation(static_cast<char>(0xE0)));
        EXPECT_FALSE(isUtf8Continuation(static_cast<char>(0xF0)));
        EXPECT_FALSE(isUtf8Continuation(static_cast<char>(0xFF)));
    }

    // =========================================================================
    // 2. Construction, Capacity, Clear & ReleaseAllocation
    // =========================================================================

    TEST(GapBufferTest, ConstructionClearAndReleaseAllocation)
    {
        GapBuffer defaultBuf{};
        EXPECT_TRUE(defaultBuf.empty());
        EXPECT_EQ(defaultBuf.logicalSize(), 0ULL);
        EXPECT_EQ(defaultBuf.cursorOffset(), 0ULL);

        EXPECT_GE(defaultBuf.allocatedBytes(), 4096ULL);
        EXPECT_EQ(defaultBuf.prefix(), "");
        EXPECT_EQ(defaultBuf.suffix(), "");
        EXPECT_EQ(defaultBuf.toString(), "");

        // Zero initial capacity grows cleanly on first insert
        GapBuffer zeroBuf{ 0ULL };
        EXPECT_TRUE(zeroBuf.empty());
        zeroBuf.insert("hello");
        EXPECT_EQ(zeroBuf.toString(), "hello");

        EXPECT_EQ(zeroBuf.logicalSize(), 5ULL);

        // clear() resets logical content while preserving allocation
        const size_t capBeforeClear{ zeroBuf.allocatedBytes() };
        zeroBuf.clear();
        EXPECT_TRUE(zeroBuf.empty());
        EXPECT_EQ(zeroBuf.logicalSize(), 0ULL);

        EXPECT_EQ(zeroBuf.cursorOffset(), 0ULL);
        EXPECT_EQ(zeroBuf.allocatedBytes(), capBeforeClear);

        // releaseAllocation() frees storage; subsequent inserts still work
        zeroBuf.insert("temp");
        zeroBuf.releaseAllocation();
        EXPECT_TRUE(zeroBuf.empty());
        EXPECT_EQ(zeroBuf.logicalSize(), 0ULL);

        EXPECT_EQ(zeroBuf.cursorOffset(), 0ULL);
        EXPECT_EQ(zeroBuf.allocatedBytes(), 0ULL);

        zeroBuf.insert('Z');
        EXPECT_EQ(zeroBuf.toString(), "Z");
        EXPECT_EQ(zeroBuf.logicalSize(), 1ULL);
    }

    // =========================================================================
    // 3. Insert (Byte, StringView, Codepoint) & Gap Expansion
    // =========================================================================

    TEST(GapBufferTest, InsertByteStringAndExpansion)
    {
        // Tiny initial capacity forces multiple expandGap() calls
        GapBuffer buf{ 4ULL };

        // Empty string insert is a no-op
        buf.insert(std::string_view{});
        EXPECT_TRUE(buf.empty());

        buf.insert('a');
        buf.insert('b');
        buf.insert("cdefghij");
        EXPECT_EQ(buf.toString(), "abcdefghij");

        EXPECT_EQ(buf.logicalSize(), 10ULL);
        EXPECT_EQ(buf.cursorOffset(), 10ULL);

        // Insert at beginning and middle
        buf.moveCursor(0ULL);
        buf.insert("01");
        EXPECT_EQ(buf.toString(), "01abcdefghij");
        EXPECT_EQ(buf.cursorOffset(), 2ULL);

        buf.moveCursor(5ULL);
        buf.insert("---");
        EXPECT_EQ(buf.toString(), "01abc---defghij");
        EXPECT_EQ(buf.prefix(), "01abc---");

        EXPECT_EQ(buf.suffix(), "defghij");
    }

    TEST(GapBufferTest, InsertCodepointAllUtf8Widths)
    {
        GapBuffer buf{ 8ULL };

        buf.insertCodepoint(U'A');          // 1 byte  (0x41)
        buf.insertCodepoint(U'\u00E9');     // 2 bytes (é: C3 A9)
        buf.insertCodepoint(U'\u20AC');     // 3 bytes (€: E2 82 AC)
        buf.insertCodepoint(U'\U0001F600'); // 4 bytes (😀: F0 9F 98 80)

        EXPECT_EQ(buf.logicalSize(), 10ULL);
        EXPECT_EQ(buf.toString(), "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");

        // Max valid Unicode scalar value U+10FFFF
        const size_t beforeMax{ buf.logicalSize() };
        buf.insertCodepoint(U'\U0010FFFF');
        EXPECT_EQ(buf.logicalSize(), beforeMax + 4ULL);

        // Out-of-range codepoint does not crash
        buf.insertCodepoint(static_cast<char32_t>(0x110000U));
        EXPECT_GE(buf.logicalSize(), beforeMax + 4ULL);
    }

    // =========================================================================
    // 4. Cursor Movement, Prefix/Suffix & Operator[]
    // =========================================================================

    TEST(GapBufferTest, MoveCursorAndIndexingAcrossGap)
    {
        GapBuffer buf{};
        buf.insert("abcdef");

        // Clamp past end and SIZE_MAX
        buf.moveCursor(100ULL);
        EXPECT_EQ(buf.cursorOffset(), 6ULL);
        buf.moveCursor(std::numeric_limits<size_t>::max());
        EXPECT_EQ(buf.cursorOffset(), 6ULL);

        // Move to every valid position and verify prefix, suffix, and operator[]
        const std::string expected{ "abcdef" };
        for(size_t pos{ 0ULL }; pos <= expected.size(); ++pos)
        {
            buf.moveCursor(pos);
            EXPECT_EQ(buf.cursorOffset(), pos);
            EXPECT_EQ(buf.prefix(), std::string_view{ expected }.substr(0ULL, pos));
            EXPECT_EQ(buf.suffix(), std::string_view{ expected }.substr(pos));

            EXPECT_EQ(buf.toString(), expected);

            for(size_t i{ 0ULL }; i < expected.size(); ++i)
            {
                EXPECT_EQ(buf[i], expected[i]);
            }
        }
    }

    // =========================================================================
    // 5. Deletions: deleteBeforeCursor, deleteAtCursor, deleteBytes
    // =========================================================================

    TEST(GapBufferTest, DeleteBeforeAndAtCursorAsciiAndUtf8)
    {
        GapBuffer buf{};

        // Empty buffer returns 0
        EXPECT_EQ(buf.deleteBeforeCursor(), 0ULL);
        EXPECT_EQ(buf.deleteAtCursor(), 0ULL);

        // "A" (1) + "é" (2) + "€" (3) + "😀" (4) = 10 bytes
        buf.insert("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");

        // At end: deleteAtCursor is 0, deleteBeforeCursor removes 4-byte emoji
        EXPECT_EQ(buf.deleteAtCursor(), 0ULL);
        EXPECT_EQ(buf.deleteBeforeCursor(), 4ULL);
        EXPECT_EQ(buf.logicalSize(), 6ULL);

        // At start: deleteBeforeCursor is 0, deleteAtCursor removes 1-byte 'A' then 2-byte 'é'
        buf.moveCursor(0ULL);
        EXPECT_EQ(buf.deleteBeforeCursor(), 0ULL);
        EXPECT_EQ(buf.deleteAtCursor(), 1ULL);
        EXPECT_EQ(buf.deleteAtCursor(), 2ULL);

        EXPECT_EQ(buf.toString(), "\xE2\x82\xAC");

        // Delete remaining 3-byte '€'
        EXPECT_EQ(buf.deleteAtCursor(), 3ULL);
        EXPECT_TRUE(buf.empty());
    }

    TEST(GapBufferTest, DeleteBytesValidInvalidAndCrossGap)
    {
        GapBuffer buf{};
        buf.insert("0123456789");

        // Invalid / empty ranges -> 0
        EXPECT_EQ(buf.deleteBytes(5ULL, 5ULL), 0ULL);
        EXPECT_EQ(buf.deleteBytes(7ULL, 3ULL), 0ULL);
        EXPECT_EQ(buf.deleteBytes(10ULL, 15ULL), 0ULL);
        EXPECT_EQ(buf.deleteBytes(SIZE_MAX, SIZE_MAX), 0ULL);

        EXPECT_EQ(buf.toString(), "0123456789");

        // Position gap inside the range [2, 7) and delete across gap
        buf.moveCursor(4ULL);
        EXPECT_EQ(buf.deleteBytes(2ULL, 7ULL), 5ULL);
        EXPECT_EQ(buf.toString(), "01789");
        EXPECT_EQ(buf.cursorOffset(), 2ULL);

        // endByte > logicalSize() clamps cleanly
        EXPECT_EQ(buf.deleteBytes(3ULL, 100ULL), 2ULL);
        EXPECT_EQ(buf.toString(), "017");

        // Delete entire remaining buffer
        EXPECT_EQ(buf.deleteBytes(0ULL, 3ULL), 3ULL);
        EXPECT_TRUE(buf.empty());
    }

    // =========================================================================
    // 6. UTF-8 Navigation: nextCodepointOffset, prevCodepointOffset, codepointAt
    // =========================================================================

    TEST(GapBufferTest, Utf8NavigationAndCodepointAt)
    {
        GapBuffer emptyBuf{};
        EXPECT_EQ(emptyBuf.nextCodepointOffset(0ULL), 0ULL);
        EXPECT_EQ(emptyBuf.prevCodepointOffset(0ULL), 0ULL);
        size_t nextOut{ 99ULL };

        EXPECT_EQ(emptyBuf.codepointAt(0ULL, &nextOut), U'\0');
        EXPECT_EQ(nextOut, 0ULL);

        // "A" (0..1) + "é" (1..3) + "€" (3..6) + "😀" (6..10)
        GapBuffer buf{};
        buf.insert("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
        buf.moveCursor(3ULL); // Place gap right between 'é' and '€'

        // Forward walk via nextCodepointOffset & codepointAt
        EXPECT_EQ(buf.codepointAt(0ULL, &nextOut), U'A');
        EXPECT_EQ(nextOut, 1ULL);
        EXPECT_EQ(buf.nextCodepointOffset(0ULL), 1ULL);

        EXPECT_EQ(buf.codepointAt(1ULL, &nextOut), U'\u00E9');
        EXPECT_EQ(nextOut, 3ULL);
        EXPECT_EQ(buf.nextCodepointOffset(1ULL), 3ULL);

        EXPECT_EQ(buf.codepointAt(3ULL, &nextOut), U'\u20AC');
        EXPECT_EQ(nextOut, 6ULL);
        EXPECT_EQ(buf.nextCodepointOffset(3ULL), 6ULL);

        EXPECT_EQ(buf.codepointAt(6ULL, &nextOut), U'\U0001F600');
        EXPECT_EQ(nextOut, 10ULL);
        EXPECT_EQ(buf.nextCodepointOffset(6ULL), 10ULL);

        // Without outNextOffset pointer
        EXPECT_EQ(buf.codepointAt(6ULL), U'\U0001F600');

        // At/past end clamps safely
        EXPECT_EQ(buf.nextCodepointOffset(10ULL), 10ULL);
        EXPECT_EQ(buf.nextCodepointOffset(SIZE_MAX), 10ULL);
        EXPECT_EQ(buf.codepointAt(10ULL, &nextOut), U'\0');
        EXPECT_EQ(nextOut, 10ULL);

        // Backward walk via prevCodepointOffset
        EXPECT_EQ(buf.prevCodepointOffset(SIZE_MAX), 6ULL);
        EXPECT_EQ(buf.prevCodepointOffset(10ULL), 6ULL);
        EXPECT_EQ(buf.prevCodepointOffset(6ULL), 3ULL);
        EXPECT_EQ(buf.prevCodepointOffset(3ULL), 1ULL);

        EXPECT_EQ(buf.prevCodepointOffset(1ULL), 0ULL);
        EXPECT_EQ(buf.prevCodepointOffset(0ULL), 0ULL);

        // Mid-codepoint continuation byte steps to enclosing codepoint start/end
        EXPECT_EQ(buf.prevCodepointOffset(8ULL), 6ULL);
        EXPECT_EQ(buf.nextCodepointOffset(8ULL), 10ULL);
    }
}