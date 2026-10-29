#include <gtest/gtest.h>
#include "menus/menu_sources.h"
#include "intelligence/symbol_extractor.h"

TEST(MenuSourcesTest, FindFileAndFindBufferSourcesSortAndFilter)
{
    rogue::MenuSession session{};
    session.m_source = rogue::FindFileSource{
        { "src/window.cpp", "main.cpp", "include/window.h" }
    };
    session.refresh();

    ASSERT_EQ(session.m_model.m_options.size(), 3ULL);
    EXPECT_EQ(session.m_model.m_options[0].m_label, "main.cpp");

    session.setQuery("win");
    ASSERT_EQ(session.m_model.m_options.size(), 2ULL);

    rogue::Buffer named{};
    named.m_filePath = "src/editor.cpp";
    rogue::Buffer unnamed{};

    session.m_source = rogue::FindBufferSource{ { &unnamed, &named } };
    session.setQuery("");
    ASSERT_EQ(session.m_model.m_options.size(), 2ULL);
    EXPECT_EQ(session.m_model.m_options[0].m_label, "editor.cpp");
    EXPECT_EQ(session.m_model.m_options[1].m_label, "[No Name]");
}

TEST(MenuSourcesTest, SelectTagAndSelectMacroSourcesPopulateMenuModel)
{
    rogue::Buffer buf{};
    buf.m_filePath = "src/main.cpp";
    buf.m_data.insert("int a = 1;\nint target_fn = 2;\n");

    rogue::MenuSession session{};
    session.m_source = rogue::SelectTagSource{
        { rogue::TagRef{ &buf, buf.m_filePath, 11ULL, 2U } }
    };
    session.refresh();

    ASSERT_EQ(session.m_model.m_options.size(), 1ULL);
    EXPECT_EQ(session.m_model.m_options[0].m_label, "main.cpp:2");
    EXPECT_EQ(session.m_model.m_options[0].m_detail, "int target_fn = 2;");
    EXPECT_TRUE(session.m_model.m_highlightTargetLineBg);

    session.setQuery("nonexistent");
    EXPECT_TRUE(session.m_model.m_options.empty());

    session.m_source = rogue::SelectMacroSource{};
    session.setQuery("");
    ASSERT_EQ(session.m_model.m_options.size(), 10ULL);
    EXPECT_FALSE(session.m_model.m_showPreview);
    EXPECT_EQ(session.m_model.m_options[9].m_label, "Macro @9");

    session.close();
    EXPECT_FALSE(session.isActive());
}

TEST(MenuSourcesTest, SymbolLookupSourceInitialMatchesFilterAndOpenBufferResolution)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;

    index.replaceFileSymbols(extractor.extractFromSource(
        "class Window {\npublic:\n    void render();\n};\n",
        rogue::Language::Cpp,
        "view/window.h"
    ));
    index.replaceFileSymbols(extractor.extractFromSource(
        "void Window::render() {}\n",
        rogue::Language::Cpp,
        "view/window.cpp"
    ));

    rogue::Buffer openHeader;
    openHeader.m_filePath = "/repo/view/window.h";
    openHeader.m_language = rogue::Language::Cpp;

    const std::vector<rogue::Buffer*> openBuffers{ &openHeader };
    auto matches{ rogue::lookupSymbolDefinitions(index, "render", openBuffers, "/repo") };

    rogue::MenuSession session;
    session.m_source = rogue::SymbolLookupSource{
        "render",
        "/repo",
        &index,
        openBuffers,
        std::move(matches)
    };
    session.refresh();

    EXPECT_EQ(session.m_model.m_title, "Symbol: render");
    EXPECT_TRUE(session.m_model.m_showPreview);
    EXPECT_TRUE(session.m_model.m_highlightTargetLineBg);
    ASSERT_EQ(session.m_model.m_options.size(), 2ULL);

    // Def comes first and resolves to the exact open buffer path
    EXPECT_TRUE(session.m_model.m_options[0].m_label.starts_with("[Def]"));
    EXPECT_EQ(session.m_model.m_options[0].m_targetPath, "/repo/view/window.h");
    EXPECT_EQ(session.m_model.m_options[0].m_targetLine, 3ULL);

    // Impl comes second and joins with m_rootDir
    EXPECT_TRUE(session.m_model.m_options[1].m_label.starts_with("[Impl]"));
    EXPECT_EQ(session.m_model.m_options[1].m_targetPath, "/repo/view/window.cpp");
    EXPECT_EQ(session.m_model.m_options[1].m_targetLine, 1ULL);

    // Live filtering narrows to [Impl]
    session.setQuery("window.cpp");
    ASSERT_EQ(session.m_model.m_options.size(), 1ULL);
    EXPECT_TRUE(session.m_model.m_options[0].m_label.starts_with("[Impl]"));

    // Non-matching query yields empty options safely
    session.setQuery("zzzz_no_match");
    EXPECT_TRUE(session.m_model.m_options.empty());
    EXPECT_EQ(session.m_model.m_selectedIndex, 0ULL);
}

TEST(MenuSourcesTest, SymbolLookupSourceEmptyInitialSymbolFallsBackToWorkspaceSearch)
{
    rogue::RepoSymbolIndex index;
    rogue::SymbolExtractor extractor;
    index.replaceFileSymbols(extractor.extractFromSource(
        "void alphaHelper() {}\nvoid betaHelper() {}\n",
        rogue::Language::Cpp,
        "util.cpp"
    ));

    rogue::MenuSession session;
    session.m_source = rogue::SymbolLookupSource{
        "",
        ".",
        &index,
        {},
        {}
    };

    // Empty query shows prompt hint and 0 options
    session.refresh();
    EXPECT_EQ(session.m_model.m_title, "Symbol Lookup");
    EXPECT_EQ(session.m_model.m_emptyHint, "(type a symbol name)");
    EXPECT_TRUE(session.m_model.m_options.empty());

    // Typing a query searches all indexed symbols
    session.setQuery("alpha");
    ASSERT_EQ(session.m_model.m_options.size(), 1ULL);
    EXPECT_EQ(session.m_model.m_options[0].m_targetPath, "util.cpp");
    EXPECT_EQ(session.m_model.m_options[0].m_targetLine, 1ULL);

    // Null index is handled safely
    session.m_source = rogue::SymbolLookupSource{ "", ".", nullptr, {}, {} };
    session.setQuery("alpha");
    EXPECT_TRUE(session.m_model.m_options.empty());
}
