#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "menus/menu_common.h"

TEST(MenuCommonTest, TrimWhitespaceAndIsWordCharBoundaries)
{
    // trimWhitespace: empty, all whitespace, leading/trailing spaces & tabs, internal whitespace, non-trimmed controls
    EXPECT_EQ(rogue::trimWhitespace(""), "");
    EXPECT_EQ(rogue::trimWhitespace("   \t\t  "), "");
    EXPECT_EQ(rogue::trimWhitespace(" \t hello \t "), "hello");
    EXPECT_EQ(rogue::trimWhitespace("  a \t b  "), "a \t b");
    EXPECT_EQ(rogue::trimWhitespace("plain"), "plain");
    EXPECT_EQ(rogue::trimWhitespace("\r\nkeep\r\n"), "\r\nkeep\r\n");

    // isWordChar: ASCII boundary chars, digits, underscore, punctuation, controls, high-bit bytes
    EXPECT_TRUE(rogue::isWordChar('a'));
    EXPECT_TRUE(rogue::isWordChar('z'));
    EXPECT_TRUE(rogue::isWordChar('A'));
    EXPECT_TRUE(rogue::isWordChar('Z'));
    EXPECT_TRUE(rogue::isWordChar('0'));
    EXPECT_TRUE(rogue::isWordChar('9'));
    EXPECT_TRUE(rogue::isWordChar('_'));

    EXPECT_FALSE(rogue::isWordChar(' '));
    EXPECT_FALSE(rogue::isWordChar('\t'));
    EXPECT_FALSE(rogue::isWordChar('-'));
    EXPECT_FALSE(rogue::isWordChar('.'));
    EXPECT_FALSE(rogue::isWordChar(':'));
    EXPECT_FALSE(rogue::isWordChar('/'));
    EXPECT_FALSE(rogue::isWordChar('\0'));
    EXPECT_FALSE(rogue::isWordChar(static_cast<char>(0xFF)));
}

TEST(MenuCommonTest, ExtractFirstLinePreviewBoundsControlCharsAndUtf8)
{
    // Empty buffer
    rogue::Buffer emptyBuf{};
    EXPECT_EQ(rogue::extractFirstLinePreview(emptyBuf), "");

    // Control chars (\r, \x01, DEL 0x7F) stripped, tabs become spaces, stops at '\n'
    rogue::Buffer ctrlBuf{};
    ctrlBuf.m_data.insert("a\tb\x01\x7F\rc\nsecond line");
    EXPECT_EQ(rogue::extractFirstLinePreview(ctrlBuf), "a bc");

    // maxBytes == 0 returns empty
    EXPECT_EQ(rogue::extractFirstLinePreview(ctrlBuf, 0ULL), "");

    // Multi-byte UTF-8 boundary: "ab€" is 1 + 1 + 3 = 5 bytes; never splits '€' across maxBytes
    rogue::Buffer utf8Buf{};
    utf8Buf.m_data.insert("ab\xE2\x82\xACz");
    EXPECT_EQ(rogue::extractFirstLinePreview(utf8Buf, 2ULL), "ab");
    EXPECT_EQ(rogue::extractFirstLinePreview(utf8Buf, 4ULL), "ab");
    EXPECT_EQ(rogue::extractFirstLinePreview(utf8Buf, 5ULL), "ab\xE2\x82\xAC");
    EXPECT_EQ(rogue::extractFirstLinePreview(utf8Buf, 6ULL), "ab\xE2\x82\xACz");

    // Default 120-byte cap
    rogue::Buffer longBuf{};
    longBuf.m_data.insert(std::string(200ULL, 'x'));
    EXPECT_EQ(rogue::extractFirstLinePreview(longBuf).size(), 120ULL);
}

TEST(MenuCommonTest, EqualsIgnoreCaseAtBoundsAndCaseBranches)
{
    bool exactCase{ true };

    // Out-of-bounds pos and overflow-length pattern
    EXPECT_FALSE(rogue::equalsIgnoreCaseAt("abc", 4ULL, "a", exactCase));
    EXPECT_FALSE(exactCase);

    exactCase = true;
    EXPECT_FALSE(rogue::equalsIgnoreCaseAt("abc", 2ULL, "cd", exactCase));
    EXPECT_FALSE(exactCase);

    // Empty pattern at valid positions (including end)
    EXPECT_TRUE(rogue::equalsIgnoreCaseAt("abc", 0ULL, "", exactCase));
    EXPECT_TRUE(exactCase);
    EXPECT_TRUE(rogue::equalsIgnoreCaseAt("abc", 3ULL, "", exactCase));
    EXPECT_TRUE(exactCase);

    // Exact case vs case-insensitive vs mismatch
    EXPECT_TRUE(rogue::equalsIgnoreCaseAt("Window::Render", 8ULL, "Render", exactCase));
    EXPECT_TRUE(exactCase);

    EXPECT_TRUE(rogue::equalsIgnoreCaseAt("Window::Render", 8ULL, "render", exactCase));
    EXPECT_FALSE(exactCase);

    exactCase = true;
    EXPECT_FALSE(rogue::equalsIgnoreCaseAt("Window::Render", 8ULL, "rendex", exactCase));
    EXPECT_FALSE(exactCase);
}

TEST(MenuCommonTest, ScoreBestSubstringMatchTiersPenaltiesAndBestOccurrence)
{
    int32_t score{ 123 };
    size_t pos{ 0ULL };

    // Invalid inputs reset out params
    EXPECT_FALSE(rogue::scoreBestSubstringMatch("", "anything", score, pos));
    EXPECT_EQ(score, 0);
    EXPECT_EQ(pos, std::string_view::npos);

    EXPECT_FALSE(rogue::scoreBestSubstringMatch("toolong", "short", score, pos));
    EXPECT_EQ(score, 0);
    EXPECT_EQ(pos, std::string_view::npos);

    // Indented text shorter than pattern after skipping indentation
    EXPECT_FALSE(rogue::scoreBestSubstringMatch("abcd", "    ab", score, pos));
    EXPECT_EQ(score, 0);
    EXPECT_EQ(pos, std::string_view::npos);

    // Non-matching text
    EXPECT_FALSE(rogue::scoreBestSubstringMatch("xyz", "abcdef", score, pos));
    EXPECT_EQ(score, 0);
    EXPECT_EQ(pos, std::string_view::npos);

    // Exact full-line match (ignoring indentation) hits maximum score (2100)
    int32_t fullLineScore{ 0 };
    size_t fullLinePos{ 0ULL };
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "    \trender", fullLineScore, fullLinePos));
    EXPECT_EQ(fullLinePos, 5ULL);
    EXPECT_EQ(fullLineScore, 2100);

    // Tier ordering: full-line > whole-word > prefix / camelCase > suffix > mid-word
    int32_t wholeWordScore{ 0 };
    int32_t prefixScore{ 0 };
    int32_t camelScore{ 0 };
    int32_t suffixScore{ 0 };
    int32_t midWordScore{ 0 };
    size_t tmpPos{ 0ULL };

    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "win.render()", wholeWordScore, tmpPos));
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "win.renderAll()", prefixScore, tmpPos));
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("Render", "doRenderAll()", camelScore, tmpPos));
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "prerender()", suffixScore, tmpPos));
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "prerenderer()", midWordScore, tmpPos));

    EXPECT_GT(fullLineScore, wholeWordScore);
    EXPECT_GT(wholeWordScore, prefixScore);
    EXPECT_GT(prefixScore, suffixScore);
    EXPECT_GT(camelScore, suffixScore);
    EXPECT_GT(suffixScore, midWordScore);

    // Exact case beats case-insensitive at identical position and boundaries
    int32_t exactScore{ 0 };
    int32_t lowerScore{ 0 };
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("Render", "win.Render()", exactScore, tmpPos));
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "win.Render()", lowerScore, tmpPos));
    EXPECT_EQ(exactScore - lowerScore, 200);

    // Scans all occurrences and picks the better later occurrence (whole-word beats earlier mid-word)
    int32_t bestOccScore{ 0 };
    size_t bestOccPos{ 0ULL };
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "prerenderer(); win.render();", bestOccScore, bestOccPos));
    EXPECT_EQ(bestOccPos, 19ULL);

    // Bounded length/position penalties: long line whole-word match still beats short mid-word match
    const std::string longLine{ std::string(400ULL, 'x') + " render " + std::string(400ULL, 'y') };
    int32_t longWholeWordScore{ 0 };
    int32_t shortMidWordScore{ 0 };
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", longLine, longWholeWordScore, tmpPos));
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", "xrenderx", shortMidWordScore, tmpPos));
    EXPECT_GT(longWholeWordScore, shortMidWordScore);

    // Minimum possible valid score is strictly positive (1000 - 80 - 80 = 840)
    const std::string worstCaseLine{ std::string(400ULL, 'X') + "RENDER" + std::string(400ULL, 'Y') };
    int32_t worstScore{ 0 };
    EXPECT_TRUE(rogue::scoreBestSubstringMatch("render", worstCaseLine, worstScore, tmpPos));
    EXPECT_EQ(worstScore, 840);
}

TEST(MenuCommonTest, ScoreBestFuzzyTokenMatchIdentifierTightnessAndAcronyms)
{
    int32_t score{ 99 };
    size_t pos{ 0ULL };

    // Invalid bounds: empty, 1-char (handled by substring tier), or longer than text
    EXPECT_FALSE(rogue::scoreBestFuzzyTokenMatch("", "nodiscard", score, pos));
    EXPECT_EQ(score, 0);
    EXPECT_EQ(pos, std::string_view::npos);

    EXPECT_FALSE(rogue::scoreBestFuzzyTokenMatch("n", "nodiscard", score, pos));
    EXPECT_FALSE(rogue::scoreBestFuzzyTokenMatch("nodiscard_extra", "nodiscard", score, pos));

    const std::string_view line{ "[[nodiscard]] size_t shiftOffsetForDelta(" };

    // Dense intra-word subsequences match cleanly
    int32_t nodcardScore{ 0 };
    int32_t nocardScore{ 0 };
    EXPECT_TRUE(rogue::scoreBestFuzzyTokenMatch("nodcard", line, nodcardScore, pos));
    EXPECT_EQ(pos, 2ULL);
    EXPECT_TRUE(rogue::scoreBestFuzzyTokenMatch("nocard", line, nocardScore, pos));
    EXPECT_EQ(pos, 2ULL);
    EXPECT_GT(nodcardScore, nocardScore); // Fewer skipped chars ranks higher

    // CamelCase & underscore acronym jumps match cleanly
    int32_t camelScore{ 0 };
    EXPECT_TRUE(rogue::scoreBestFuzzyTokenMatch("sofd", line, camelScore, pos));
    EXPECT_EQ(pos, 21ULL); // Starts at 's' of shiftOffsetForDelta

    int32_t acronym2Score{ 0 };
    EXPECT_TRUE(rogue::scoreBestFuzzyTokenMatch("fb", "find_buffer", acronym2Score, pos));
    EXPECT_EQ(pos, 0ULL);

    // Non-word pattern matches within a single non-whitespace token
    int32_t qualScore{ 0 };
    EXPECT_TRUE(rogue::scoreBestFuzzyTokenMatch("win::rnd", "void Window::render()", qualScore, pos));

    // Rejects cross-word scattered letters and non-boundary 2-char noise
    EXPECT_FALSE(rogue::scoreBestFuzzyTokenMatch("cat", "const auto& text", score, pos));
    EXPECT_FALSE(rogue::scoreBestFuzzyTokenMatch("fb", "xxfxxbxxxxx", score, pos));
    EXPECT_FALSE(rogue::scoreBestFuzzyTokenMatch("cat", "circumstantial", score, pos));
}

TEST(MenuCommonTest, FuzzyMatchLineAndQueryTiersExactBeatsFuzzyAndMultiTokenFuzzy)
{
    const std::string_view line{ "[[nodiscard]] size_t shiftOffsetForDelta(" };
    int32_t nodiScore{ 0 };
    int32_t cardScore{ 0 };
    int32_t nodcardScore{ 0 };
    int32_t nocardScore{ 0 };

    EXPECT_TRUE(rogue::matchQueryAgainstLine("nodi", line, nodiScore));
    EXPECT_TRUE(rogue::matchQueryAgainstLine("card", line, cardScore));
    EXPECT_TRUE(rogue::matchQueryAgainstLine("nodcard", line, nodcardScore));
    EXPECT_TRUE(rogue::matchQueryAgainstLine("nocard", line, nocardScore));

    // Exact substrings (Tier 1: 10000+) always outscore tight fuzzy matches (Tier 3: 4000+)
    EXPECT_GE(nodiScore, 10000);
    EXPECT_GE(cardScore, 10000);
    EXPECT_LT(nodcardScore, 10000);
    EXPECT_GT(nodcardScore, nocardScore);

    // Exact substring beats fuzzy match for the same query across different lines
    int32_t exactLineScore{ 0 };
    int32_t fuzzyLineScore{ 0 };
    EXPECT_TRUE(rogue::fuzzyMatchLine("nodcard", "// literal nodcard here", exactLineScore));
    EXPECT_TRUE(rogue::fuzzyMatchLine("nodcard", line, fuzzyLineScore));
    EXPECT_GT(exactLineScore, fuzzyLineScore);

    // Multi-token query mixing exact + fuzzy tokens works and ranks below all-exact multi-token
    int32_t exactMultiScore{ 0 };
    int32_t fuzzyMultiScore{ 0 };
    EXPECT_TRUE(rogue::matchQueryAgainstLine("nodiscard shift", line, exactMultiScore));
    EXPECT_TRUE(rogue::matchQueryAgainstLine("nodcard shift", line, fuzzyMultiScore));
    EXPECT_GT(exactMultiScore, fuzzyMultiScore);

    // Cross-word false positives remain rejected
    int32_t rejectedScore{ 0 };
    EXPECT_FALSE(rogue::fuzzyMatchLine("", "anything", rejectedScore));
    EXPECT_FALSE(rogue::fuzzyMatchLine("cat", "const auto& text", rejectedScore));
    EXPECT_FALSE(rogue::fuzzyMatchLine("fb", "xxfxxbxxxxx", rejectedScore));
}

TEST(MenuCommonTest, MatchQueryAgainstLineTiersMultiTokenAndLongLines)
{
    int32_t score{ 99 };

    // Empty and whitespace-only queries fail
    EXPECT_FALSE(rogue::matchQueryAgainstLine("", "void Window::render()", score));
    EXPECT_EQ(score, 0);
    EXPECT_FALSE(rogue::matchQueryAgainstLine("   \t  ", "void Window::render()", score));
    EXPECT_EQ(score, 0);

    // Single-token non-match
    EXPECT_FALSE(rogue::matchQueryAgainstLine("missing", "void Window::render()", score));
    EXPECT_EQ(score, 0);

    // Tier 1 (exact contiguous phrase) strictly outscores Tier 2 (split multi-token)
    int32_t exactPhraseScore{ 0 };
    int32_t inOrderTokenScore{ 0 };
    int32_t outOfOrderTokenScore{ 0 };
    EXPECT_TRUE(rogue::matchQueryAgainstLine("win render", "call win render now", exactPhraseScore));
    EXPECT_TRUE(rogue::matchQueryAgainstLine("win   render", "void Window::render()", inOrderTokenScore));
    EXPECT_TRUE(rogue::matchQueryAgainstLine("render win", "void Window::render()", outOfOrderTokenScore));

    EXPECT_GE(exactPhraseScore, 10000);
    EXPECT_GT(exactPhraseScore, inOrderTokenScore);
    EXPECT_GT(inOrderTokenScore, outOfOrderTokenScore);
    EXPECT_EQ(inOrderTokenScore - outOfOrderTokenScore, 250);

    // Multi-token fails if any token is absent
    EXPECT_FALSE(rogue::matchQueryAgainstLine("win missing", "void Window::render()", score));
    EXPECT_EQ(score, 0);

    // Regression guard: multi-token matches on very long lines must remain positive and succeed
    const std::string veryLongLine{
        std::string(300ULL, 'a') + " Window " + std::string(300ULL, 'b') + " render " + std::string(300ULL, 'c')
    };
    EXPECT_TRUE(rogue::matchQueryAgainstLine("Window render", veryLongLine, score));
    EXPECT_GT(score, 2000);
}

TEST(MenuCommonTest, CollectBufferMatchesGapSplitsCrlfAndPathResolution)
{
    // Empty buffer produces zero matches
    rogue::Buffer emptyBuf{};
    std::vector<rogue::ScoredContentMatch> matches{};
    rogue::collectBufferMatches(emptyBuf, "foo", "empty.cpp", matches);
    EXPECT_TRUE(matches.empty());

    // CRLF split across gap boundary, indented preview trimming, and final line without trailing '\n'
    rogue::Buffer buf{};
    buf.m_filePath = "";
    buf.m_data.insert("  first target\r\n\tsecond\r\n   third target\r");
    buf.m_data.moveCursor(15ULL); // Split gap right between '\r' and '\n' on line 1

    rogue::collectBufferMatches(buf, "target", "", matches);
    ASSERT_EQ(matches.size(), 2ULL);
    EXPECT_EQ(matches[0].match.m_filePath, "[No Name]");
    EXPECT_EQ(matches[0].match.m_lineNumber, 1ULL);
    EXPECT_EQ(matches[0].match.m_matchPreview, "first target");
    EXPECT_EQ(matches[1].match.m_lineNumber, 3ULL);
    EXPECT_EQ(matches[1].match.m_matchPreview, "third target");

    // Explicit filePath overrides buffer path; empty filePath falls back to buf.m_filePath
    buf.m_filePath = "fallback.cpp";
    matches.clear();
    rogue::collectBufferMatches(buf, "second", "", matches);
    ASSERT_EQ(matches.size(), 1ULL);
    EXPECT_EQ(matches[0].match.m_filePath, "fallback.cpp");

    matches.clear();
    rogue::collectBufferMatches(buf, "second", "override.cpp", matches);
    ASSERT_EQ(matches.size(), 1ULL);
    EXPECT_EQ(matches[0].match.m_filePath, "override.cpp");
}

TEST(MenuCommonTest, SearchBufferAndBuffersContentSortingTieBreaksAndWhitespaceQueries)
{
    rogue::Buffer bufA{};
    bufA.m_filePath = "a.cpp";
    bufA.m_data.insert("xtargetx\n    target\nsecond target_alpha\ntarget\n");
    bufA.m_data.moveCursor(22ULL); // Split gap inside line 3

    rogue::Buffer bufB{};
    bufB.m_filePath = "";
    bufB.m_data.insert("other target_beta\n    target\n");

    // Single-buffer search ranks exact full-line matches first, breaking ties by line number
    const auto single{ rogue::searchBufferContent(bufA, "target", "a.cpp") };
    ASSERT_EQ(single.size(), 4ULL);
    EXPECT_EQ(single[0].m_lineNumber, 2ULL); // "    target" (full line)
    EXPECT_EQ(single[1].m_lineNumber, 4ULL); // "target" (full line, tie -> later line second)
    EXPECT_EQ(single[2].m_lineNumber, 3ULL); // "second target_alpha" (word prefix)
    EXPECT_EQ(single[3].m_lineNumber, 1ULL); // "xtargetx" (mid-word)

    // Empty query returns line 1 preview; whitespace-only query returns empty (no spurious line 1)
    const auto singleEmpty{ rogue::searchBufferContent(bufA, "", "a.cpp") };
    ASSERT_EQ(singleEmpty.size(), 1ULL);
    EXPECT_EQ(singleEmpty[0].m_lineNumber, 1ULL);
    EXPECT_EQ(singleEmpty[0].m_matchPreview, "xtargetx");
    EXPECT_TRUE(rogue::searchBufferContent(bufA, "   \t ", "a.cpp").empty());

    // Empty filePath delegates to searchBuffersContent
    const auto singleDelegated{ rogue::searchBufferContent(bufA, "target") };
    EXPECT_EQ(singleDelegated.size(), 4ULL);
    EXPECT_EQ(singleDelegated[0].m_filePath, "a.cpp");

    // Multi-buffer search skips nullptr, sorts by score -> filePath -> lineNumber
    const std::vector<rogue::Buffer*> all{ &bufB, nullptr, &bufA };
    const auto multi{ rogue::searchBuffersContent(all, "target") };
    ASSERT_EQ(multi.size(), 6ULL);
    // Exact full-line matches tie in score: "[No Name]" < "a.cpp" lexicographically
    EXPECT_EQ(multi[0].m_filePath, "[No Name]");
    EXPECT_EQ(multi[0].m_lineNumber, 2ULL);
    EXPECT_EQ(multi[1].m_filePath, "a.cpp");
    EXPECT_EQ(multi[1].m_lineNumber, 2ULL);
    EXPECT_EQ(multi[2].m_filePath, "a.cpp");
    EXPECT_EQ(multi[2].m_lineNumber, 4ULL);

    // Multi-buffer empty query returns line-1 previews; whitespace-only and empty buffer list return empty
    const auto initial{ rogue::searchBuffersContent(all, "") };
    ASSERT_EQ(initial.size(), 2ULL);
    EXPECT_EQ(initial[0].m_filePath, "[No Name]");
    EXPECT_EQ(initial[0].m_matchPreview, "other target_beta");
    EXPECT_EQ(initial[1].m_filePath, "a.cpp");
    EXPECT_EQ(initial[1].m_matchPreview, "xtargetx");

    EXPECT_TRUE(rogue::searchBuffersContent(all, "   ").empty());
    EXPECT_TRUE(rogue::searchBuffersContent({}, "target").empty());
    EXPECT_TRUE(rogue::searchBuffersContent({}, "").empty());
}
