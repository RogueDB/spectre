#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "protocol/types.h"
#include "search/fuzzy_match.h"
#include "search/search.h"
#include "view/menu_model.h"

namespace rogue
{
    namespace
    {
        class TempSearchDir
        {
        public:
            TempSearchDir()
            {
                const auto base{ std::filesystem::temp_directory_path() / "rogue_search_tests" };
                std::filesystem::create_directories(base);
                m_root = base / "ws";
                std::filesystem::remove_all(m_root);

                std::filesystem::create_directories(m_root);
            }

            ~TempSearchDir()
            {
                std::error_code ec{};
                std::filesystem::remove_all(m_root, ec);
            }

            [[nodiscard]] const std::filesystem::path& root() const noexcept
            {
                return m_root;
            }

            [[nodiscard]] std::filesystem::path writeFile(const std::string_view relPath, const std::string_view content) const
            {
                const std::filesystem::path full{ m_root / relPath };
                if(full.has_parent_path())
                {
                    std::filesystem::create_directories(full.parent_path());
                }

                std::ofstream out{ full, std::ios::binary };
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
                out.flush();
                return full;
            }

        private:
            std::filesystem::path m_root{};
        };

        void collectWalkCallback(const char* path, void* userData)
        {
            if(path == nullptr || userData == nullptr) return;

            auto* out{ static_cast<std::vector<std::string>*>(userData) };
            out->emplace_back(path);
        }

        void collectMatchCallback(const char* path, const uint64_t lineNumber, const char* lineText, void* userData)
        {
            if(path == nullptr || lineText == nullptr || userData == nullptr) return;

            auto* out{ static_cast<std::vector<SearchResult>*>(userData) };
            out->push_back(SearchResult{ std::string{ path }, static_cast<size_t>(lineNumber), std::string{ lineText } });
        }
    }

    // =========================================================================
    // 1. fuzzy_match.h
    // =========================================================================

    TEST(FuzzyMatchTest, TrimHorizontalWhitespaceAndEqualsIgnoreCaseAt)
    {
        EXPECT_EQ(trimHorizontalWhitespace(""), "");
        EXPECT_EQ(trimHorizontalWhitespace(" \t\t "), "");
        EXPECT_EQ(trimHorizontalWhitespace(" alpha\t "), "alpha");
        EXPECT_EQ(trimHorizontalWhitespace("\t\nkeep_newline\t"), "\nkeep_newline");

        EXPECT_EQ(trimHorizontalWhitespace("no_ws"), "no_ws");

        bool exactCase{ false };
        EXPECT_FALSE(equalsIgnoreCaseAt("abc", 4ULL, "a", exactCase));
        EXPECT_FALSE(equalsIgnoreCaseAt("ab", 0ULL, "abc", exactCase));
        EXPECT_FALSE(equalsIgnoreCaseAt("", 0ULL, "a", exactCase));

        EXPECT_TRUE(equalsIgnoreCaseAt("abc", 0ULL, "", exactCase));

        exactCase = false;
        EXPECT_TRUE(equalsIgnoreCaseAt(" FooBar ", 1ULL, "Foo", exactCase));
        EXPECT_TRUE(exactCase);

        exactCase = true;
        EXPECT_TRUE(equalsIgnoreCaseAt(" FooBar ", 1ULL, "foo", exactCase));
        EXPECT_FALSE(exactCase);

        EXPECT_FALSE(equalsIgnoreCaseAt(" FooBar ", 1ULL, "Fox", exactCase));
    }

    TEST(FuzzyMatchTest, SubstringFuzzyTokenAndLineMatching)
    {
        int32_t subScoreExact{ 0 };
        int32_t subScoreFolded{ 0 };
        size_t bestPos{ 0ULL };

        EXPECT_FALSE(scoreBestSubstringMatch("", "void renderFrame()", subScoreExact, bestPos));
        EXPECT_FALSE(scoreBestSubstringMatch("xyz", "void renderFrame()", subScoreExact, bestPos));
        EXPECT_FALSE(scoreBestSubstringMatch("too_long_pattern", "short", subScoreExact, bestPos));

        EXPECT_TRUE(scoreBestSubstringMatch("render", "void renderFrame()", subScoreExact, bestPos));
        EXPECT_EQ(bestPos, 5ULL);

        EXPECT_TRUE(scoreBestSubstringMatch("RENDER", "void renderFrame()", subScoreFolded, bestPos));
        EXPECT_EQ(bestPos, 5ULL);
        EXPECT_GE(subScoreExact, subScoreFolded);

        int32_t tokCamel{ 0 };
        int32_t tokScatter{ 0 };
        size_t tokPos{ 0ULL };

        EXPECT_FALSE(scoreBestFuzzyTokenMatch("a", "void renderFrame()", tokCamel, tokPos));
        EXPECT_FALSE(scoreBestFuzzyTokenMatch("zzz", "void renderFrame()", tokCamel, tokPos));

        // 2-char camelCase boundary match where 'r' also appears right before 'F'
        EXPECT_TRUE(scoreBestFuzzyTokenMatch("rf", "void renderFrame()", tokCamel, tokPos));
        EXPECT_EQ(tokPos, 5ULL);
        EXPECT_GT(tokCamel, 0);

        // 2-char non-boundary gap is rejected; 3-char within skip budget succeeds
        EXPECT_FALSE(scoreBestFuzzyTokenMatch("rf", "void rxyzf()", tokScatter, tokPos));
        EXPECT_TRUE(scoreBestFuzzyTokenMatch("rfr", "void rxxfr()", tokScatter, tokPos));

        // Line matching & multi-token query matching (spaces and tabs)
        int32_t lineScore{ 0 };
        EXPECT_FALSE(fuzzyMatchLine("nonexistent", "struct RepoSymbolIndex", lineScore));
        EXPECT_TRUE(fuzzyMatchLine("rsi", "struct RepoSymbolIndex", lineScore));

        int32_t qScoreSpace{ 0 };
        int32_t qScoreTab{ 0 };
        int32_t qScoreMiss{ 0 };
        EXPECT_FALSE(matchQueryAgainstLine(" \t ", "struct RepoSymbolIndex final", qScoreMiss));

        EXPECT_TRUE(matchQueryAgainstLine(" Repo Index ", "struct RepoSymbolIndex final", qScoreSpace));
        EXPECT_TRUE(matchQueryAgainstLine("Repo\tIndex", "struct RepoSymbolIndex final", qScoreTab));
        EXPECT_FALSE(matchQueryAgainstLine("Repo MissingToken", "struct RepoSymbolIndex final", qScoreMiss));
    }

    // =========================================================================
    // 2. search.h — Path Splitting, Comparators & File Candidate Ranking
    // =========================================================================

    TEST(SearchTest, SplitSearchPathAndCaseInsensitivePathLess)
    {
        const auto pEmpty{ splitSearchPath("") };
        EXPECT_EQ(pEmpty.first, "");
        EXPECT_EQ(pEmpty.second, "");

        const auto pBare{ splitSearchPath("main.cpp") };
        EXPECT_EQ(pBare.first, "main.cpp");
        EXPECT_EQ(pBare.second, "");

        const auto pNested{ splitSearchPath("src/search/search.cpp") };
        EXPECT_EQ(pNested.first, "search.cpp");
        EXPECT_EQ(pNested.second, "src/search/");

        const auto pWin{ splitSearchPath("src\\search\\search.h") };
        EXPECT_EQ(pWin.first, "search.h");
        EXPECT_EQ(pWin.second, "src\\search\\");

        EXPECT_FALSE(caseInsensitivePathLess("", ""));
        EXPECT_FALSE(caseInsensitivePathLess("src/A.cpp", "src/A.cpp"));
        EXPECT_TRUE(caseInsensitivePathLess("src/alpha.cpp", "src/Beta.cpp"));
        EXPECT_FALSE(caseInsensitivePathLess("src/Beta.cpp", "src/alpha.cpp"));

        EXPECT_TRUE(caseInsensitivePathLess("a", "ab"));
        EXPECT_FALSE(caseInsensitivePathLess("ab", "a"));
    }

    TEST(SearchTest, FuzzySubsequenceRankCandidateAndComparators)
    {
        int32_t sContig{ 0 };
        int32_t sGap{ 0 };

        EXPECT_FALSE(fuzzySubsequenceScore("abc", "ab", sContig));
        EXPECT_FALSE(fuzzySubsequenceScore("xyz", "search.cpp", sContig));
        EXPECT_TRUE(fuzzySubsequenceScore("srch", "search.cpp", sContig));
        EXPECT_TRUE(fuzzySubsequenceScore("s.p", "search_engine_helper.cpp", sGap));

        EXPECT_GT(sContig, sGap);

        ScoredFileCandidate candDirect{};
        ScoredFileCandidate candDeep{};
        ScoredFileCandidate candMiss{};

        EXPECT_FALSE(rankFileCandidate("zzz_no_match", "src/search.cpp", candMiss));
        EXPECT_TRUE(rankFileCandidate("search", "search/search.cpp", candDirect));
        EXPECT_TRUE(rankFileCandidate("search", "docs/notes/old_search_backup_archive.txt", candDeep));
        EXPECT_EQ(candDirect.m_filename, "search.cpp");

        EXPECT_GT(candDirect.m_score, candDeep.m_score);

        EXPECT_FALSE(compareScoredFileCandidateBetter(candDirect, candDirect));
        EXPECT_TRUE(compareScoredFileCandidateBetter(candDirect, candDeep));
        EXPECT_FALSE(compareScoredFileCandidateBetter(candDeep, candDirect));

        const ScoredFileCandidate tieA{ 100, "a/foo.cpp", "foo.cpp", "a" };
        const ScoredFileCandidate tieB{ 100, "b/foo.cpp", "foo.cpp", "b" };
        EXPECT_NE(compareScoredFileCandidateBetter(tieA, tieB), compareScoredFileCandidateBetter(tieB, tieA));

        const FileReplacementPatch pLow{ "a.cpp", 10ULL, 3ULL };
        const FileReplacementPatch pHigh{ "a.cpp", 40ULL, 5ULL };
        EXPECT_FALSE(compareFilePatchOffsetDesc(pLow, pLow));
        EXPECT_TRUE(compareFilePatchOffsetDesc(pHigh, pLow));

        EXPECT_FALSE(compareFilePatchOffsetDesc(pLow, pHigh));
    }

    // =========================================================================
    // 3. FFI Callbacks, Directory Walk, Ripgrep Search & Fuzzy File Search
    // =========================================================================

    TEST(SearchTest, RustCallbacksDirectoryWalkRipgrepAndFuzzyPaths)
    {
        onRustWalkPath(nullptr, nullptr);
        onRustContentMatch(nullptr, 1ULL, nullptr, nullptr);

        std::vector<std::string> walked{};
        onRustWalkPath("./src\\test.cpp", &walked);
        ASSERT_EQ(walked.size(), 1ULL);
        EXPECT_EQ(walked[0], "src/test.cpp");

        std::vector<SearchResult> matched{};
        onRustContentMatch("src/test.cpp", 42ULL, "int answer = 42;", &matched);
        ASSERT_EQ(matched.size(), 1ULL);
        EXPECT_EQ(matched[0].m_filePath, "src/test.cpp");

        EXPECT_EQ(matched[0].m_lineNumber, 42ULL);
        EXPECT_EQ(matched[0].m_matchPreview, "int answer = 42;");

        TempSearchDir ws{};
        (void)ws.writeFile("src/engine.cpp", "int computeScore() {\n return 1337;\n}\n");
        (void)ws.writeFile("src/ignored_secret.txt", "return 1337;\n");
        const std::filesystem::path ignoreFile{ ws.writeFile(".customignore", "ignored_secret.txt\n") };

        std::vector<std::string> rawWalk{};
        regexWalkDirectory(ws.root().string().c_str(), ignoreFile.string().c_str(), &collectWalkCallback, &rawWalk);
        EXPECT_FALSE(rawWalk.empty());

        std::vector<SearchResult> rawMatches{};
        regexSearchContents(
            ws.root().string().c_str(),
            ignoreFile.string().c_str(),
            "computeScore",
            &collectMatchCallback,
            &rawMatches);
        ASSERT_FALSE(rawMatches.empty());

        EXPECT_EQ(rawMatches[0].m_lineNumber, 1ULL);

        const std::vector<std::string> files{ getSearchableFiles(ws.root().string(), ignoreFile.string()) };
        EXPECT_FALSE(files.empty());
        for(const std::string& f : files)
        {
            EXPECT_EQ(f.find("ignored_secret.txt"), std::string::npos);
        }

        const std::vector<SearchResult> rgHits{
            ripgrepSearchDirectory(ws.root().string(), "1337", ignoreFile.string())
        };
        ASSERT_EQ(rgHits.size(), 1ULL);

        EXPECT_EQ(rgHits[0].m_lineNumber, 2ULL);

        EXPECT_TRUE(ripgrepSearchDirectory(ws.root().string(), "", {}).empty());
        EXPECT_TRUE(getSearchableFiles("/nonexistent/rogue/search/path/xyz").empty());

        const std::vector<std::string> pool{
            "view/menu_model.h",
            "search/fuzzy_match.cpp",
            "search/search.cpp"
        };
        EXPECT_TRUE(fuzzySearchPaths("search", {}).empty());

        const std::vector<SearchResult> emptyQueryRes{ fuzzySearchPaths("", pool) };
        EXPECT_EQ(emptyQueryRes.size(), pool.size());

        const std::vector<SearchResult> fuzzyHits{ fuzzySearchPaths("fzmatch", pool) };
        ASSERT_FALSE(fuzzyHits.empty());
        EXPECT_EQ(fuzzyHits[0].m_filePath, "search/fuzzy_match.cpp");
    }

    // =========================================================================
    // 4. Patch Application & Live Replace Preview
    // =========================================================================

    TEST(SearchTest, ApplyFileReplacementPatchesAndLivePreview)
    {
        const std::string_view baseText{ "alpha beta\ngamma beta\ndelta\n" };

        EXPECT_EQ(applyFileReplacementPatches(baseText, {}, "OMEGA"), baseText);

        // Unsorted patches + duplicate overlapping patch
        const std::array<FileReplacementPatch, 3> patches{{
            FileReplacementPatch{ "test.txt", 6ULL, 4ULL },
            FileReplacementPatch{ "test.txt", 17ULL, 4ULL },
            FileReplacementPatch{ "test.txt", 17ULL, 4ULL }
        }};
        const std::string patched{ applyFileReplacementPatches(baseText, patches, "BETA_NEW") };

        EXPECT_EQ(patched, "alpha BETA_NEW\ngamma BETA_NEW\ndelta\n");

        const std::string deleted{ applyFileReplacementPatches(baseText, patches, "") };
        EXPECT_EQ(deleted, "alpha \ngamma \ndelta\n");

        const std::array<FileReplacementPatch, 1> badPatch{{
            FileReplacementPatch{ "test.txt", 9999ULL, 10ULL }
        }};
        EXPECT_EQ(applyFileReplacementPatches(baseText, badPatch, "X"), baseText);

        const ReplacePreviewOutput emptyPrev{ buildLiveReplacePreview(baseText, {}, 0ULL, "NEW") };
        EXPECT_EQ(emptyPrev.m_previewText, baseText);
        EXPECT_GE(emptyPrev.m_shiftedTargetLine, 1ULL);

        ReplaceMatchItem m0{};
        m0.m_targetPath = "test.txt";
        m0.m_line = 1ULL;
        m0.m_byteOffset = 6ULL;

        m0.m_matchLength = 4ULL;
        m0.m_enabled = true;

        ReplaceMatchItem m1{};
        m1.m_targetPath = "test.txt";
        m1.m_line = 2ULL;
        m1.m_byteOffset = 17ULL;

        m1.m_matchLength = 4ULL;
        m1.m_enabled = true;

        EXPECT_TRUE(compareReplaceMatchPtrDescending(&m1, &m0));
        EXPECT_FALSE(compareReplaceMatchPtrDescending(&m0, &m1));

        const std::array<ReplaceMatchItem, 2> matches{{ m0, m1 }};
        const ReplacePreviewOutput livePrev{
            buildLiveReplacePreview(baseText, matches, 1ULL, "LINE_A\nLINE_B")
        };

        EXPECT_NE(livePrev.m_previewText.find("alpha LINE_A\nLINE_B"), std::string::npos);
        EXPECT_GE(livePrev.m_shiftedTargetLine, 3ULL);
    }
}