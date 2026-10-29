#include <gtest/gtest.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "algorithms/search.h"

namespace fs = std::filesystem;

class SearchTest : public ::testing::Test
{
protected:
    fs::path m_testDir{};
    fs::path m_ignoreFile{};

    void SetUp() override
    {
        m_testDir = fs::temp_directory_path() / "rogue_search_unit_test";
        fs::remove_all(m_testDir);
        fs::create_directories(m_testDir / "sub");

        createFile(m_testDir / "main.cpp",
            "#include <iostream>\n"
            "int main() {\n"
            "    std::cout << \"Hello Ripgrep!\\n\";\n"
            "    return 0;\n"
            "}\n");

        createFile(m_testDir / "sub" / "readme.txt",
            "Project docs.\n"
            "hello ripgrep on line two.\n");

        createFile(m_testDir / "secret.txt",
            "This has hello ripgrep but should be ignored.\n");

        m_ignoreFile = m_testDir / ".rogueignore";
        createFile(m_ignoreFile, "secret.txt\n");
    }

    void TearDown() override
    {
        std::error_code ec{};
        fs::remove_all(m_testDir, ec);
    }

    static void createFile(const fs::path& path, const std::string& content)
    {
        std::ofstream ofs{ path, std::ios::binary };
        ofs << content;
    }
};

TEST_F(SearchTest, SplitPathHandlesRootNestedAndBareFilenames)
{
    const auto [fn1, dir1] = rogue::splitPath("src/editor/window.cpp");
    EXPECT_EQ(fn1, "window.cpp");
    EXPECT_EQ(dir1, "src/editor/");

    const auto [fn2, dir2] = rogue::splitPath("main.cpp");
    EXPECT_EQ(fn2, "main.cpp");
    EXPECT_TRUE(dir2.empty());

    const auto [fn3, dir3] = rogue::splitPath("");
    EXPECT_TRUE(fn3.empty());
    EXPECT_TRUE(dir3.empty());
}

TEST_F(SearchTest, FuzzySearchPathsRanksFilenameAboveDirectoryAndSupportsCompoundTokens)
{
    const std::vector<std::string> paths{
        "windows/system.cpp",
        "src/editor/window.cpp",
        "include/window.h",
        "src/editor/window.h"
    };

    // Empty query returns all paths sorted alphabetically by filename
    const auto allSorted = rogue::fuzzySearchPaths("", paths);
    ASSERT_EQ(allSorted.size(), 4ULL);
    EXPECT_EQ(allSorted[0].m_filePath, "windows/system.cpp");

    // Unmatched query returns empty
    EXPECT_TRUE(rogue::fuzzySearchPaths("nonexistent_xyz", paths).empty());

    // All 4 paths contain "win"; the 3 filename matches rank above the directory-only match
    const auto winMatches = rogue::fuzzySearchPaths("win", paths);
    ASSERT_EQ(winMatches.size(), 4ULL);
    EXPECT_NE(winMatches[0].m_filePath, "windows/system.cpp");
    EXPECT_NE(winMatches[1].m_filePath, "windows/system.cpp");
    EXPECT_NE(winMatches[2].m_filePath, "windows/system.cpp");
    EXPECT_EQ(winMatches[3].m_filePath, "windows/system.cpp");

    // Compound token "win ed" filters by filename "win" and directory "ed"
    const auto compound = rogue::fuzzySearchPaths("win ed", paths);
    ASSERT_EQ(compound.size(), 2ULL);
    EXPECT_EQ(compound[0].m_filePath, "src/editor/window.h");
    EXPECT_EQ(compound[1].m_filePath, "src/editor/window.cpp");
}

TEST_F(SearchTest, WalkDirectoryRespectsIgnoreRulesAndHandlesMissingDir)
{
    EXPECT_TRUE(rogue::getSearchableFiles((m_testDir / "does_not_exist").string(), "").empty());

    const auto files = rogue::getSearchableFiles(m_testDir.string(), m_ignoreFile.string());
    std::vector<std::string> filenames;
    for (const auto& f : files)
    {
        filenames.push_back(fs::path(f).filename().string());
    }

    EXPECT_NE(std::find(filenames.begin(), filenames.end(), "main.cpp"), filenames.end());
    EXPECT_NE(std::find(filenames.begin(), filenames.end(), "readme.txt"), filenames.end());
    EXPECT_EQ(std::find(filenames.begin(), filenames.end(), "secret.txt"), filenames.end());
}

TEST_F(SearchTest, RipgrepSearchFindsCaseInsensitiveMatchesAndHandlesNoMatches)
{
    EXPECT_TRUE(rogue::ripgrepSearchDirectory(m_testDir.string(), "no_such_symbol_xyz", m_ignoreFile.string()).empty());

    const auto results = rogue::ripgrepSearchDirectory(m_testDir.string(), "hello ripgrep", m_ignoreFile.string());
    ASSERT_EQ(results.size(), 2ULL);

    bool foundMain{ false };
    bool foundReadme{ false };
    for (const auto& res : results)
    {
        const std::string filename{ fs::path(res.m_filePath).filename().string() };
        if (filename == "main.cpp")
        {
            foundMain = true;
            EXPECT_EQ(res.m_lineNumber, 3ULL);
            EXPECT_NE(res.m_matchPreview.find("Hello Ripgrep!"), std::string::npos);
        }
        else if (filename == "readme.txt")
        {
            foundReadme = true;
            EXPECT_EQ(res.m_lineNumber, 2ULL);
            EXPECT_NE(res.m_matchPreview.find("hello ripgrep"), std::string::npos);
        }
    }
    EXPECT_TRUE(foundMain);
    EXPECT_TRUE(foundReadme);
}
