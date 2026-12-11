#ifndef APPEARANCE_H
#define APPEARANCE_H

#include <cstdint>

namespace rogue
{
    // Core Canvas & UI Surfaces
    constexpr uint32_t BACKGROUND{ 0x000000 };        // Pure black canvas
    constexpr uint32_t FOREGROUND{ 0xF4EFE0 };        // Crisp, warm white (plain variables / text)
    constexpr uint32_t MUTED_FOREGROUND{ 0x8C9A91 };  // Controlled secondary text
    constexpr uint32_t GUTTER_FOREGROUND{ 0x9BA79E }; // Clear slate line numbers

    constexpr uint32_t BAR_BACKGROUND{ 0x242A2E };    // Distinct panel & selection separation from #000000
    constexpr uint32_t TAG_BACKGROUND{ 0x1E262CU };
    constexpr uint32_t DIFF_ADD_BG{ 0x142618U };      // Subtle dark sage tint behind '+' diff lines
    constexpr uint32_t DIFF_DEL_BG{ 0x2A1518U };      // Subtle dark coral tint behind '-' diff lines

    constexpr uint32_t PREVIEW_HIGHLIGHT_BACKGROUND{ 0x2A353DU };

    // UI Accents
    constexpr uint32_t ACCENT_RED{ 0xFF6B6E };        // Vivid error coral
    constexpr uint32_t ACCENT_YELLOW{ 0xF0C674 };     // Bright amber warning
    constexpr uint32_t ACCENT_GREEN{ 0xA9E076 };      // Punchy lime/sage for active selections
    constexpr uint32_t ACCENT_BLUE{ 0x68DCD0 };       // High-visibility cyan highlight

    constexpr uint32_t ACCENT_GREY{ 0x1A2024 };       // High-visibility charcoal grey paired with ACCENT_GREEN

    // Cursors
    constexpr uint32_t CURSOR_INSERT_BG{ ACCENT_GREEN };  // High-contrast insert cursor background
    constexpr uint32_t CURSOR_INSERT_FG{ BACKGROUND };    // Dark text over bright insert cursor
    constexpr uint32_t CURSOR_NORMAL_BG{ ACCENT_YELLOW }; // Amber cursor highlight in non-insert modes
    constexpr uint32_t CURSOR_NORMAL_FG{ BACKGROUND };

    // Syntax Highlighting Palette (balanced luminance ~68-82% on #000000, distinct hue slices)
    constexpr uint32_t SYNTAX_COMMENT{ 0x7C8A82 };        // Muted sage-grey (italic)
    constexpr uint32_t SYNTAX_KEYWORD{ ACCENT_RED };      // Coral red: control flow (bold)
    constexpr uint32_t SYNTAX_STORAGE{ 0xD88CE8 };        // Soft orchid: declarations, modifiers, storage (bold)
    constexpr uint32_t SYNTAX_DIRECTIVE{ 0xFF9E64 };      // Warm tangerine: preprocessor, attributes, decorators, macros (bold)

    constexpr uint32_t SYNTAX_TYPE{ ACCENT_YELLOW };      // Warm amber: user types, classes, structs, traits
    constexpr uint32_t SYNTAX_TYPE_BUILTIN{ 0xE8D88A };   // Soft lemon: primitive / built-in types (italic)
    constexpr uint32_t SYNTAX_NAMESPACE{ 0x9D8DF1 };      // Periwinkle: namespaces, packages, modules
    constexpr uint32_t SYNTAX_FUNCTION{ ACCENT_GREEN };   // Sage lime: functions & methods

    constexpr uint32_t SYNTAX_MEMBER{ ACCENT_BLUE };      // Aqua cyan: member variables, fields, properties
    constexpr uint32_t SYNTAX_PARAMETER{ 0xD7C4A3 };      // Warm sand: function parameters (italic)
    constexpr uint32_t SYNTAX_STRING{ 0x72B6FF };         // Crisp sky blue: strings, chars, regex
    constexpr uint32_t SYNTAX_ESCAPE{ 0xFFD580 };         // Bright peach-gold: escape sequences (bold)

    constexpr uint32_t SYNTAX_CONSTANT{ 0xF49AC1 };       // Dusty rose: numbers, booleans, null/nil, constants
    constexpr uint32_t SYNTAX_BUILTIN_VAR{ 0xF28B82 };    // Soft salmon: this, self, super, base (italic)
    
    constexpr uint32_t ANALYSIS_CONDITIONAL_BG{ 0x3D1619U }; // Dark red tint for conditional/branch tokens
    constexpr uint32_t ANALYSIS_DUPLICATE_BG{ 0x362C12U };   // Dark yellow tint for duplicated code lines
}

#endif // APPEARANCE_H
