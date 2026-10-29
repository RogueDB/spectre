#include <gtest/gtest.h>
#include <string>

#include "document/appearance.h"
#include "view/menu_view.h"

class MenuViewTest : public ::testing::Test
{
protected:
    rogue::ViewBuffer m_view{};
    constexpr static uint32_t kCols{ 80U };
    constexpr static uint32_t kRows{ 24U };

    void SetUp() override
    {
        m_view.resize(kCols * kRows);
        m_view.clear(rogue::BACKGROUND);
    }

    [[nodiscard]] std::string rowText(uint32_t r, uint32_t col, uint32_t len) const
    {
        std::string s;
        for (uint32_t c{ 0U }; c < len; ++c)
        {
            s.push_back(static_cast<char>(m_view.m_codepoints[(r * kCols) + col + c]));
        }
        return s;
    }
};

TEST_F(MenuViewTest, DegenerateAndBoundaryClippedDimensionsDoNotCrash)
{
    rogue::MenuModel model{};
    model.m_title = "Test";
    model.m_options.push_back(rogue::MenuOption{ "very_long_option_name.cpp", "dir/", "very_long_option_name.cpp", 0ULL, 0ULL });

    EXPECT_NO_THROW(rogue::renderMenu(model, m_view, 0U, 0U));
    EXPECT_NO_THROW(rogue::renderMenu(model, m_view, kCols, kRows, 0U, 0U, 3U, 3U));
    EXPECT_NO_THROW(rogue::renderMenu(model, m_view, kCols, kRows, 70U, 20U, 30U, 10U));
}

TEST_F(MenuViewTest, NarrowBoxModeHighlightsSelectionAndScrolls)
{
    rogue::MenuModel model{};
    model.m_title = "Macro Registers";
    model.m_mode = rogue::InputMode::Normal;
    model.m_showPreview = false;
    for (int i{ 0 }; i < 6; ++i)
    {
        model.m_options.push_back(rogue::MenuOption{ "Macro @" + std::to_string(i), {}, {}, 0ULL, 0ULL });
    }
    model.m_selectedIndex = 5ULL;

    // Height 6 => 3 visible option rows -> scrolls to @3, @4, @5
    rogue::renderMenu(model, m_view, kCols, kRows, 0U, 0U, 32U, 6U);

    EXPECT_NE(rowText(0U, 0U, 32U).find("[Macro Registers]"), std::string::npos);
    EXPECT_NE(rowText(0U, 0U, 32U).find("-- NORMAL --"), std::string::npos);
    EXPECT_NE(rowText(3U, 0U, 32U).find("@3"), std::string::npos);
    EXPECT_NE(rowText(4U, 0U, 32U).find("@4"), std::string::npos);
    EXPECT_NE(rowText(5U, 0U, 32U).find("> Macro @5"), std::string::npos);
    EXPECT_EQ(m_view.m_background[(5U * kCols) + 0U], rogue::ACCENT_GREEN);
}

TEST_F(MenuViewTest, SplitPaneRendersQueryOptionsAndHighlightedPreviewLine)
{
    rogue::Buffer preview{};
    preview.m_data.insert("line1\nline2_tagged\nline3\n");

    rogue::MenuModel model{};
    model.m_title = "Bookmarks & Tags";
    model.m_query = "€";
    model.m_previewBuffer = &preview;
    model.m_showPreview = true;
    model.m_highlightTargetLineBg = true;
    model.m_options.push_back(rogue::MenuOption{ "app.cpp:2", "line2_tagged", "src/app.cpp", 2ULL, 6ULL });

    rogue::renderMenu(model, m_view, kCols, kRows, 0U, 0U, 70U, 10U);

    EXPECT_EQ(m_view.m_codepoints[(1U * kCols) + 2U], U'€');
    EXPECT_NE(rowText(3U, 0U, 34U).find("app.cpp:2"), std::string::npos);

    const uint32_t previewX{ 36U };
    EXPECT_NE(rowText(0U, previewX, 30U).find("src/app.cpp:2"), std::string::npos);
    EXPECT_EQ(m_view.m_background[(4U * kCols) + previewX], rogue::PREVIEW_HIGHLIGHT_BACKGROUND);
}
