#ifndef INPUT_INPUT_H
#define INPUT_INPUT_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "protocol/types.h"

namespace rogue
{
    enum KeyBits : uint32_t
    {
        KeyModShift   = 1U << 24U,
        KeyModAlt     = 1U << 25U,
        KeyModCtrl    = 1U << 26U,

        KeySpecialBit = 1U << 21U,
        KeyEscape     = KeySpecialBit | 1U,
        KeyEnter      = KeySpecialBit | 2U,
        KeyLineFeed   = KeySpecialBit | 3U,

        KeyBackspace  = KeySpecialBit | 4U,
        KeyDelete     = KeySpecialBit | 5U,
        KeyTab        = KeySpecialBit | 6U,
        KeyUp         = KeySpecialBit | 7U,

        KeyDown       = KeySpecialBit | 8U,
        KeyLeft       = KeySpecialBit | 9U,
        KeyRight      = KeySpecialBit | 10U,
        KeyHome       = KeySpecialBit | 11U,

        KeyEnd        = KeySpecialBit | 12U,
        KeyCodeMask   = (1U << 22U) - 1U
    };

    enum class DecodeStatus : uint8_t
    {
        NeedMoreBytes = 0,
        ConsumedNoKey,
        TokenReady
    };

    struct DecodedKey
    {
        DecodeStatus m_status{ DecodeStatus::NeedMoreBytes };
        uint32_t m_key{ 0U };
    };

    struct KeyEntry
    {
        uint32_t m_key{ 0U };
        ActionRecipe m_recipe{};
    };

    struct PrefixEntry
    {
        uint32_t m_key{ 0U };
        std::span<const KeyEntry> m_subTable{};
    };

    struct OperatorEntry
    {
        uint32_t m_key{ 0U };
        OperatorKind m_op{ OperatorKind::None };
        ActionRecipe m_doubleTap{};
    };

    struct ChordMap
    {
        ActionRecipe m_onUnmappedPrintable{};
        ActionRecipe m_onZeroNoCount{};

        std::span<const KeyEntry>      m_direct{};
        std::span<const KeyEntry>      m_countedDirect{};
        std::span<const KeyEntry>      m_charArg{};
        std::span<const PrefixEntry>   m_prefixes{};

        std::span<const PrefixEntry>   m_subPrefixes{};
        std::span<const KeyEntry>      m_countedSub{};
        std::span<const OperatorEntry> m_operators{};
        std::span<const KeyEntry>      m_motions{};
    };

    struct ChordContext
    {
        std::span<const KeyEntry> m_pendingTable{};
        ActionRecipe m_pendingCharRecipe{};
        ActionRecipe m_pendingDoubleTap{};
        uint32_t m_pendingOpKey{ 0U };

        uint32_t m_activePrefixKey{ 0U };
        OperatorKind m_op{ OperatorKind::None };
        uint32_t m_opCount{ 0U };
        uint32_t m_numPrefix{ 0U };

        bool m_hasNum{ false };

        constexpr void reset() noexcept
        { *this = ChordContext{}; }
    };

    using ModeRouterFn = ResolvedRecipe (*)(const ChordMap& map, ChordContext& ctx, uint32_t key) noexcept;

    struct Mode
    {
        std::string_view m_name{};
        uint8_t m_cursorStyle{ 0U };
        uint32_t m_cursorColor{ 0xE5C07BU };
        ModeRouterFn m_route{ nullptr };

        ChordMap m_map{};
    };

    [[nodiscard]] ActionRecipe findRecipe(std::span<const KeyEntry> table, uint32_t key) noexcept;
    [[nodiscard]] std::span<const KeyEntry> findSubTable(std::span<const PrefixEntry> table, uint32_t key) noexcept;
    [[nodiscard]] ResolvedRecipe finalizeChordRecipe(ChordContext& ctx, ActionRecipe recipe, char32_t ch = 0) noexcept;

    [[nodiscard]] uint32_t mapCsiLetter(char ch) noexcept;
    [[nodiscard]] uint32_t normalizeKittyCode(uint32_t cp, uint32_t rawMods) noexcept;
    [[nodiscard]] bool tryDecodeExtendedCsi(std::string_view seq, uint32_t& outKey, size_t& consumed) noexcept;
    [[nodiscard]] DecodedKey decodeCsiOrEsc(std::string_view& seq) noexcept;

    [[nodiscard]] DecodedKey decodeNextKey(std::string_view& seq, bool& inBracketedPaste) noexcept;

    [[nodiscard]] ResolvedRecipe routeDirectStream(const ChordMap& map, ChordContext& ctx, uint32_t key) noexcept;
    [[nodiscard]] ResolvedRecipe routeModalChord(const ChordMap& map, ChordContext& ctx, uint32_t key) noexcept;
}

#endif // INPUT_INPUT_H