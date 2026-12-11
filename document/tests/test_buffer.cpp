#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "document/appearance.h"
#include "document/buffer.h"

namespace rogue
{
    // =========================================================================
    // 1. Free Functions
    // =========================================================================

    TEST(BufferTest, DetectLanguageFromPath)
    {
        // Empty, no extension, dotfiles, unknown extensions
        EXPECT_EQ(detectLanguageFromPath(""), Language::None);
        EXPECT_EQ(detectLanguageFromPath("Makefile"), Language::None);
        EXPECT_EQ(detectLanguageFromPath(".gitignore"), Language::None);
        EXPECT_EQ(detectLanguageFromPath("dir/file.unknown"), Language::None);

        EXPECT_EQ(detectLanguageFromPath("dir.cpp/noext"), Language::None);

        // Supported languages (case-insensitive & nested paths)
        EXPECT_EQ(detectLanguageFromPath("a.c"), Language::C);
        EXPECT_EQ(detectLanguageFromPath("a.h"), Language::Cpp);
        EXPECT_EQ(detectLanguageFromPath("src/main.cpp"), Language::Cpp);
        EXPECT_EQ(detectLanguageFromPath("src\\MAIN.HPP"), Language::Cpp);

        EXPECT_EQ(detectLanguageFromPath("cmd/app.go"), Language::Go);
        EXPECT_EQ(detectLanguageFromPath("web/index.js"), Language::JavaScript);
        EXPECT_EQ(detectLanguageFromPath("web/app.ts"), Language::TypeScript);
        EXPECT_EQ(detectLanguageFromPath("src/lib.rs"), Language::Rust);

        EXPECT_EQ(detectLanguageFromPath("App.java"), Language::Java);
        EXPECT_EQ(detectLanguageFromPath("Program.cs"), Language::CSharp);
        EXPECT_EQ(detectLanguageFromPath("script.py"), Language::Python);
        EXPECT_EQ(detectLanguageFromPath("api/service.proto"), Language::Proto);

        EXPECT_EQ(detectLanguageFromPath("README.md"), Language::Markdown);
    }

    TEST(BufferTest, ComputeBufferDisplayName)
    {
        EXPECT_EQ(computeBufferDisplayName(""), "[No Name]");
        EXPECT_EQ(computeBufferDisplayName("main.cpp"), "main.cpp");
        EXPECT_EQ(computeBufferDisplayName("src/document/buffer.cpp"), "buffer.cpp (src/document)");
        EXPECT_EQ(computeBufferDisplayName("C:\\repo\\src\\buffer.h"), "buffer.h (C:/repo/src)");

        EXPECT_EQ(computeBufferDisplayName("/a/b/c/"), "c (/a/b)");
        EXPECT_EQ(computeBufferDisplayName("/"), "/");
    }

    TEST(BufferTest, CountNewlinesInSpan)
    {
        EXPECT_EQ(countNewlinesInSpan(""), 0U);
        EXPECT_EQ(countNewlinesInSpan("single line without newline"), 0U);
        EXPECT_EQ(countNewlinesInSpan("\n"), 1U);
        EXPECT_EQ(countNewlinesInSpan("a\nb\nc\n"), 3U);

        EXPECT_EQ(countNewlinesInSpan("a\r\nb\r\n"), 2U);
        EXPECT_EQ(countNewlinesInSpan("\n\n\n\n\n"), 5U);
    }

    TEST(BufferTest, ToggleStyleBitRange)
    {
        std::vector<uint64_t> words{};

        // Invalid / empty ranges are no-ops
        toggleStyleBitRange(words, 0U, 0U);
        EXPECT_TRUE(words.empty());
        toggleStyleBitRange(words, 10U, 5U);
        EXPECT_TRUE(words.empty());

        // Single bit at index 0
        toggleStyleBitRange(words, 0U, 1U);
        ASSERT_EQ(words.size(), 1ULL);
        EXPECT_EQ(words[0], 1ULL);

        // Cross uint64_t word boundary [62, 66) -> bits 62, 63 in word 0 and bits 0, 1 in word 1
        toggleStyleBitRange(words, 62U, 66U);
        ASSERT_EQ(words.size(), 2ULL);
        EXPECT_EQ(words[0], 1ULL | (1ULL << 62U) | (1ULL << 63U));
        EXPECT_EQ(words[1], 0b11ULL);

        // Toggle same range again clears those bits
        toggleStyleBitRange(words, 62U, 66U);
        EXPECT_EQ(words[0], 1ULL);
        EXPECT_EQ(words[1], 0ULL);

        // Full word + multi-word span [64, 192)
        toggleStyleBitRange(words, 64U, 192U);
        ASSERT_EQ(words.size(), 3ULL);
        EXPECT_EQ(words[1], std::numeric_limits<uint64_t>::max());
        EXPECT_EQ(words[2], std::numeric_limits<uint64_t>::max());
    }

    // =========================================================================
    // 2. Buffer Lifecycle, Revision, Path, Terminal & Cold Eviction
    // =========================================================================

    TEST(BufferTest, ClearClearStylesBumpRevisionAndReplaceText)
    {
        Buffer buf{};
        EXPECT_EQ(buf.m_revision, 1ULL);
        EXPECT_FALSE(buf.m_modified);

        // bumpRevision(false) increments revision without setting modified
        buf.bumpRevision(false);
        EXPECT_EQ(buf.m_revision, 2ULL);
        EXPECT_FALSE(buf.m_modified);

        // bumpRevision(true) sets modified
        buf.bumpRevision(true);
        EXPECT_EQ(buf.m_revision, 3ULL);
        EXPECT_TRUE(buf.m_modified);

        // replaceText resets styles & pendingDeltas
        buf.toggleBoldSpan(0U, 4U);
        buf.m_foregroundOffset = { 0U };
        buf.m_foreground = { ACCENT_RED };
        buf.m_pendingDeltas.push_back(BufferEditDelta{});

        buf.replaceText("hello\nworld", false);
        EXPECT_EQ(buf.m_data.toString(), "hello\nworld");
        EXPECT_FALSE(buf.m_modified);
        EXPECT_EQ(buf.m_revision, 4ULL);

        EXPECT_TRUE(buf.m_bold.empty());
        EXPECT_TRUE(buf.m_foreground.empty());
        EXPECT_TRUE(buf.m_pendingDeltas.empty());

        // clearStyles only clears style layers, keeping text and tags
        buf.setLineTagged(1U, true);
        buf.toggleItalicSpan(0U, 5U);
        buf.clearStyles();
        EXPECT_EQ(buf.m_data.toString(), "hello\nworld");

        EXPECT_TRUE(buf.isLineTagged(1U));
        EXPECT_FALSE(buf.isItalic(0U));

        // clear() wipes text, styles, tags, and modified flag
        buf.clear();
        EXPECT_TRUE(buf.m_data.empty());
        EXPECT_TRUE(buf.m_taggedLines.empty());
        EXPECT_TRUE(buf.m_pendingDeltas.empty());

        EXPECT_FALSE(buf.m_modified);
    }

    TEST(BufferTest, EvictAndHydrateColdPayload)
    {
        Buffer buf{};
        buf.replaceText("cached content", false);
        buf.toggleUnderlineSpan(0U, 6U);
        buf.m_pendingDeltas.push_back(BufferEditDelta{});

        buf.evictColdPayload();
        EXPECT_TRUE(buf.m_isColdEvicted);
        EXPECT_TRUE(buf.m_data.empty());
        EXPECT_TRUE(buf.m_underline.empty());

        EXPECT_TRUE(buf.m_pendingDeltas.empty());

        buf.hydrateColdPayload("restored content");
        EXPECT_FALSE(buf.m_isColdEvicted);
        EXPECT_EQ(buf.m_data.toString(), "restored content");
    }

    TEST(BufferTest, SetFilePathAndTerminalName)
    {
        Buffer buf{};
        buf.setFilePath("src/core/engine.cpp");
        EXPECT_EQ(buf.m_filePath, "src/core/engine.cpp");
        EXPECT_EQ(buf.m_displayName, "engine.cpp (src/core)");

        EXPECT_EQ(buf.m_language, Language::Cpp);

        buf.setFilePath("");
        EXPECT_EQ(buf.m_filePath, "");
        EXPECT_EQ(buf.m_displayName, "[No Name]");
        EXPECT_EQ(buf.m_language, Language::None);

        buf.m_isTerminal = true;
        buf.setTerminalName("build-shell");
        EXPECT_EQ(buf.m_terminalName, "build-shell");
        EXPECT_FALSE(buf.m_displayName.empty());

        buf.setTerminalName("");
        EXPECT_EQ(buf.m_terminalName, "terminal");
    }

    // =========================================================================
    // 3. Line Numbers, Tagged Lines, Shift & RecordEdit
    // =========================================================================

    TEST(BufferTest, LineNumberAtOffset)
    {
        Buffer buf{};
        // Empty buffer
        EXPECT_EQ(buf.lineNumberAtOffset(0ULL), 1U);
        EXPECT_EQ(buf.lineNumberAtOffset(100ULL), 1U);

        buf.replaceText("ab\ncd\nef", false);
        EXPECT_EQ(buf.lineNumberAtOffset(0ULL), 1U); // 'a'
        EXPECT_EQ(buf.lineNumberAtOffset(2ULL), 1U); // '\n'
        EXPECT_EQ(buf.lineNumberAtOffset(3ULL), 2U); // 'c'

        EXPECT_EQ(buf.lineNumberAtOffset(5ULL), 2U); // '\n'
        EXPECT_EQ(buf.lineNumberAtOffset(6ULL), 3U); // 'e'
        EXPECT_EQ(buf.lineNumberAtOffset(8ULL), 3U); // EOF
        EXPECT_EQ(buf.lineNumberAtOffset(std::numeric_limits<size_t>::max()), 3U);
    }

    TEST(BufferTest, SetAndQueryTaggedLines)
    {
        Buffer buf{};
        // Line 0 is invalid (1-based)
        buf.setLineTagged(0U, true);
        EXPECT_FALSE(buf.isLineTagged(0U));
        EXPECT_TRUE(buf.m_taggedLines.empty());

        // Insert out-of-order + duplicate -> stays sorted & unique
        buf.setLineTagged(10U, true);
        buf.setLineTagged(3U, true);
        buf.setLineTagged(10U, true);
        buf.setLineTagged(7U, true);

        ASSERT_EQ(buf.m_taggedLines.size(), 3ULL);
        EXPECT_EQ(buf.m_taggedLines[0], 3U);
        EXPECT_EQ(buf.m_taggedLines[1], 7U);
        EXPECT_EQ(buf.m_taggedLines[2], 10U);

        EXPECT_TRUE(buf.isLineTagged(7U));
        EXPECT_FALSE(buf.isLineTagged(5U));

        // Remove non-existent is no-op; remove existing erases cleanly
        buf.setLineTagged(99U, false);
        EXPECT_EQ(buf.m_taggedLines.size(), 3ULL);
        buf.setLineTagged(7U, false);
        EXPECT_FALSE(buf.isLineTagged(7U));

        ASSERT_EQ(buf.m_taggedLines.size(), 2ULL);
    }

    TEST(BufferTest, ShiftTaggedLinesAndRecordEdit)
    {
        Buffer buf{};
        buf.setLineTagged(2U, true);
        buf.setLineTagged(5U, true);
        buf.setLineTagged(8U, true);

        // No-op when 0 deleted and 0 inserted
        buf.shiftTaggedLines(2U, true, 0U, 0U);
        EXPECT_EQ(buf.m_taggedLines, (std::vector<uint32_t>{ 2U, 5U, 8U }));

        // Insert 2 newlines mid-line on line 2 -> line 2 stays, 5->7, 8->10
        buf.shiftTaggedLines(2U, false, 0U, 2U);
        EXPECT_EQ(buf.m_taggedLines, (std::vector<uint32_t>{ 2U, 7U, 10U }));

        // Insert 1 newline at start of line 2 -> 2->3, 7->8, 10->11
        buf.shiftTaggedLines(2U, true, 0U, 1U);
        EXPECT_EQ(buf.m_taggedLines, (std::vector<uint32_t>{ 3U, 8U, 11U }));

        // Delete 3 newlines starting at line 6 -> line 8 is inside deleted range, 11->8
        buf.shiftTaggedLines(6U, false, 3U, 0U);
        EXPECT_TRUE(buf.isLineTagged(3U));
        EXPECT_TRUE(buf.isLineTagged(8U));

        // recordEdit appends delta, bumps revision, sets modified, and shifts tags
        const uint64_t revBefore{ buf.m_revision };
        buf.recordEdit(10ULL, 2ULL, 5ULL, 1U, true, 0U, 1U);
        EXPECT_EQ(buf.m_revision, revBefore + 1ULL);
        EXPECT_TRUE(buf.m_modified);

        ASSERT_EQ(buf.m_pendingDeltas.size(), 1ULL);
        EXPECT_EQ(buf.m_pendingDeltas[0].m_begin, 10ULL);
        EXPECT_EQ(buf.m_pendingDeltas[0].m_oldLen, 2ULL);
        EXPECT_EQ(buf.m_pendingDeltas[0].m_newLen, 5ULL);

        EXPECT_TRUE(buf.isLineTagged(4U));
        EXPECT_TRUE(buf.isLineTagged(9U));
    }

    TEST(BufferTest, ApplyTagBackgrounds)
    {
        Buffer buf{};
        buf.replaceText("line1\nline2\nline3", false);

        // No tags -> default background everywhere
        buf.applyTagBackgrounds();
        EXPECT_EQ(buf.getBackground(0U), BACKGROUND);
        EXPECT_EQ(buf.getBackground(6U), BACKGROUND);

        // Tag line 2 (bytes 6..11) and an out-of-bounds line 99
        buf.setLineTagged(2U, true);
        buf.setLineTagged(99U, true);
        buf.applyTagBackgrounds();

        EXPECT_EQ(buf.getBackground(0U), BACKGROUND);
        EXPECT_EQ(buf.getBackground(6U), TAG_BACKGROUND);
        EXPECT_EQ(buf.getBackground(10U), TAG_BACKGROUND);
        EXPECT_EQ(buf.getBackground(12U), BACKGROUND);
    }

    // =========================================================================
    // 4. RLE Colors & Bitmask Style Queries
    // =========================================================================

    TEST(BufferTest, GetForegroundAndBackgroundRleBoundaries)
    {
        Buffer buf{};
        // Empty layers return defaults
        EXPECT_EQ(buf.getForeground(0U), FOREGROUND);
        EXPECT_EQ(buf.getForeground(UINT32_MAX), FOREGROUND);
        EXPECT_EQ(buf.getBackground(0U), BACKGROUND);

        EXPECT_EQ(buf.getBackground(UINT32_MAX), BACKGROUND);

        // RLE spans starting at offset 5 and 12
        buf.m_foregroundOffset = { 5U, 12U };
        buf.m_foreground = { ACCENT_GREEN, ACCENT_BLUE };

        EXPECT_EQ(buf.getForeground(0U), FOREGROUND);       // before first run
        EXPECT_EQ(buf.getForeground(4U), FOREGROUND);       // just before first run
        EXPECT_EQ(buf.getForeground(5U), ACCENT_GREEN);     // exact start of run 0
        EXPECT_EQ(buf.getForeground(11U), ACCENT_GREEN);    // end of run 0

        EXPECT_EQ(buf.getForeground(12U), ACCENT_BLUE);     // exact start of run 1
        EXPECT_EQ(buf.getForeground(UINT32_MAX), ACCENT_BLUE);
    }

    TEST(BufferTest, BoldItalicUnderlineSpansAndQueries)
    {
        Buffer buf{};

        // Empty bitmasks
        EXPECT_FALSE(buf.isBold(0U));
        EXPECT_FALSE(buf.isItalic(0U));
        EXPECT_FALSE(buf.isUnderline(0U));
        EXPECT_FALSE(buf.isBold(UINT32_MAX));

        // Toggle spans across word boundaries
        buf.toggleBoldSpan(2U, 5U);
        EXPECT_FALSE(buf.isBold(1U));
        EXPECT_TRUE(buf.isBold(2U));
        EXPECT_TRUE(buf.isBold(4U));

        EXPECT_FALSE(buf.isBold(5U));

        buf.toggleItalicSpan(63U, 66U);
        EXPECT_FALSE(buf.isItalic(62U));
        EXPECT_TRUE(buf.isItalic(63U));
        EXPECT_TRUE(buf.isItalic(64U));

        EXPECT_TRUE(buf.isItalic(65U));
        EXPECT_FALSE(buf.isItalic(66U));

        buf.toggleUnderlineSpan(10U, 12U);
        EXPECT_TRUE(buf.isUnderline(10U));
        EXPECT_TRUE(buf.isUnderline(11U));
        EXPECT_FALSE(buf.isUnderline(12U));

        // Double-toggle turns off
        buf.toggleUnderlineSpan(10U, 12U);
        EXPECT_FALSE(buf.isUnderline(10U));
        EXPECT_FALSE(buf.isUnderline(11U));
    }
}