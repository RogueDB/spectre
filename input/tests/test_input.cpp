#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

#include "input/input.h"
#include "protocol/types.h"

namespace rogue
{
    namespace
    {
        StepOutcome stepDelta1(EditorState&, OutboxSet&, const CommandArgs&)
        {
            return StepOutcome{ nullptr, DamageCursor, false };
        }

        StepOutcome stepDeltaNeg1(EditorState&, OutboxSet&, const CommandArgs&)
        {
            return StepOutcome{ nullptr, DamageCursor, false };
        }

        StepOutcome stepDelta42(EditorState&, OutboxSet&, const CommandArgs&)
        {
            return StepOutcome{ nullptr, DamageViewport, false };
        }

        StepOutcome stepDelta7(EditorState&, OutboxSet&, const CommandArgs&)
        {
            return StepOutcome{ nullptr, DamageNone, false };
        }

        StepOutcome stepDelta100(EditorState&, OutboxSet&, const CommandArgs&)
        {
            return StepOutcome{ nullptr, DamageFull, false };
        }

        static constexpr std::array<StepFn, 1> kSteps1{{ &stepDelta1 }};
        static constexpr std::array<StepFn, 1> kStepsNeg1{{ &stepDeltaNeg1 }};
        static constexpr std::array<StepFn, 1> kSteps42{{ &stepDelta42 }};
        static constexpr std::array<StepFn, 1> kSteps7{{ &stepDelta7 }};

        static constexpr std::array<StepFn, 1> kSteps100{{ &stepDelta100 }};
    }

    // =========================================================================
    // 1. KeyBits, ChordContext & Table Lookup Helpers
    // =========================================================================

    TEST(InputTest, KeyBitsAndChordContextReset)
    {
        EXPECT_NE(KeyModShift, 0U);
        EXPECT_NE(KeyModAlt, 0U);
        EXPECT_NE(KeyModCtrl, 0U);
        EXPECT_NE(KeySpecialBit, 0U);

        EXPECT_NE(KeyCodeMask, 0U);

        const std::array<uint32_t, 12> specials{{
            KeyEscape, KeyEnter, KeyLineFeed, KeyBackspace, KeyDelete, KeyTab,
            KeyUp, KeyDown, KeyLeft, KeyRight, KeyHome, KeyEnd
        }};

        for(const uint32_t k : specials)
        {
            EXPECT_NE(k & KeySpecialBit, 0U);
            EXPECT_EQ(k & ~KeyCodeMask, 0U);
        }

        ChordContext ctx{};
        ctx.m_activePrefixKey = static_cast<uint32_t>('g');
        ctx.m_op = OperatorKind::Delete;
        ctx.m_opCount = 5U;

        ctx.m_numPrefix = 12U;
        ctx.m_hasNum = true;
        ctx.reset();

        EXPECT_EQ(ctx.m_activePrefixKey, 0U);
        EXPECT_EQ(ctx.m_op, OperatorKind::None);
        EXPECT_EQ(ctx.m_opCount, 0U);
        EXPECT_EQ(ctx.m_numPrefix, 0U);

        EXPECT_FALSE(ctx.m_hasNum);
        EXPECT_TRUE(ctx.m_pendingTable.empty());
    }

    TEST(InputTest, FindRecipeAndFindSubTable)
    {
        static constexpr std::array<KeyEntry, 3> kEntries{{
            KeyEntry{ static_cast<uint32_t>('a'), kSteps1 },
            KeyEntry{ KeyUp, kStepsNeg1 },
            KeyEntry{ static_cast<uint32_t>('z'), kSteps42 }
        }};

        EXPECT_TRUE(findRecipe({}, static_cast<uint32_t>('a')).empty());
        EXPECT_TRUE(findRecipe(kEntries, 0U).empty());
        EXPECT_TRUE(findRecipe(kEntries, static_cast<uint32_t>('q')).empty());
        EXPECT_TRUE(findRecipe(kEntries, std::numeric_limits<uint32_t>::max()).empty());

        const ActionRecipe rA{ findRecipe(kEntries, static_cast<uint32_t>('a')) };
        ASSERT_EQ(rA.size(), 1ULL);
        EXPECT_EQ(rA[0], &stepDelta1);

        const ActionRecipe rUp{ findRecipe(kEntries, KeyUp) };
        ASSERT_EQ(rUp.size(), 1ULL);
        EXPECT_EQ(rUp[0], &stepDeltaNeg1);

        const ActionRecipe rZ{ findRecipe(kEntries, static_cast<uint32_t>('z')) };
        ASSERT_EQ(rZ.size(), 1ULL);
        EXPECT_EQ(rZ[0], &stepDelta42);

        static constexpr std::array<PrefixEntry, 2> kPrefixes{{
            PrefixEntry{ static_cast<uint32_t>('g'), kEntries },
            PrefixEntry{ static_cast<uint32_t>('['), std::span<const KeyEntry>{ kEntries.data(), 1ULL } }
        }};

        EXPECT_TRUE(findSubTable({}, static_cast<uint32_t>('g')).empty());
        EXPECT_TRUE(findSubTable(kPrefixes, static_cast<uint32_t>('x')).empty());
        EXPECT_EQ(findSubTable(kPrefixes, static_cast<uint32_t>('g')).size(), 3ULL);
        EXPECT_EQ(findSubTable(kPrefixes, static_cast<uint32_t>('[')).size(), 1ULL);
    }

    TEST(InputTest, FinalizeChordRecipeCountAndReset)
    {
        ChordContext ctx{};
        ctx.m_numPrefix = 7U;
        ctx.m_hasNum = true;

        const ResolvedRecipe res{ finalizeChordRecipe(ctx, kStepsNeg1, U'k') };
        ASSERT_EQ(res.m_steps.size(), 1ULL);
        EXPECT_EQ(res.m_steps[0], &stepDeltaNeg1);
        EXPECT_EQ(res.m_args.m_count, 7U);

        EXPECT_EQ(res.m_args.m_char, U'k');
        EXPECT_FALSE(ctx.m_hasNum);
        EXPECT_EQ(ctx.m_numPrefix, 0U);

        const ResolvedRecipe plain{ finalizeChordRecipe(ctx, kSteps1, 0) };
        ASSERT_EQ(plain.m_steps.size(), 1ULL);
        EXPECT_EQ(plain.m_steps[0], &stepDelta1);
        EXPECT_EQ(plain.m_args.m_count, 1U);

        EXPECT_EQ(plain.m_args.m_char, 0);
    }

    // =========================================================================
    // 2. CSI, Kitty & Escape Sequence Decoders
    // =========================================================================

    TEST(InputTest, MapCsiLetterAndNormalizeKittyCode)
    {
        EXPECT_EQ(mapCsiLetter('A'), KeyUp);
        EXPECT_EQ(mapCsiLetter('B'), KeyDown);
        EXPECT_EQ(mapCsiLetter('C'), KeyRight);
        EXPECT_EQ(mapCsiLetter('D'), KeyLeft);

        EXPECT_EQ(mapCsiLetter('H'), KeyHome);
        EXPECT_EQ(mapCsiLetter('F'), KeyEnd);

        EXPECT_EQ(mapCsiLetter('\0'), 0U);
        EXPECT_EQ(mapCsiLetter('Z'), 0U);
        EXPECT_EQ(mapCsiLetter('~'), 0U);

        const uint32_t codeA{ static_cast<uint32_t>('a') };
        EXPECT_EQ(normalizeKittyCode(codeA, 0U), codeA);
        EXPECT_EQ(normalizeKittyCode(codeA, 1U), codeA);

        // Shift-only (rawMods=2) on plain 'a' leaves cp without KeyModShift;
        // Shift+Alt (rawMods=4) sets both KeyModShift and KeyModAlt.
        EXPECT_EQ(normalizeKittyCode(codeA, 2U), codeA);
        const uint32_t shiftAltA{ normalizeKittyCode(codeA, 4U) };
        EXPECT_NE(shiftAltA & KeyModShift, 0U);
        EXPECT_NE(shiftAltA & KeyModAlt, 0U);

        // Shift on special key (KeyUp) sets KeyModShift.
        const uint32_t shiftUp{ normalizeKittyCode(KeyUp, 2U) };
        EXPECT_NE(shiftUp & KeyModShift, 0U);

        const uint32_t alted{ normalizeKittyCode(codeA, 3U) };
        EXPECT_NE(alted & KeyModAlt, 0U);

        const uint32_t ctrled{ normalizeKittyCode(codeA, 5U) };
        EXPECT_NE(ctrled & KeyModCtrl, 0U);

        const uint32_t allMods{ normalizeKittyCode(codeA, 8U) };
        EXPECT_NE(allMods & KeyModShift, 0U);
        EXPECT_NE(allMods & KeyModAlt, 0U);
        EXPECT_NE(allMods & KeyModCtrl, 0U);

        // Out-of-range Unicode scalars and undefined special keys are rejected
        EXPECT_EQ(normalizeKittyCode(0x110000U, 2U), 0U);
        EXPECT_EQ(normalizeKittyCode(0x200000U, 2U), 0U);
        EXPECT_EQ(normalizeKittyCode(KeyEnd + 1U, 2U), 0U);
    }

    TEST(InputTest, TryDecodeExtendedCsiAndDecodeCsiOrEsc)
    {
        uint32_t outKey{ 0U };
        size_t consumed{ 0ULL };

        EXPECT_FALSE(tryDecodeExtendedCsi("", outKey, consumed));
        EXPECT_FALSE(tryDecodeExtendedCsi("not_csi", outKey, consumed));
        EXPECT_FALSE(tryDecodeExtendedCsi("\x1b[", outKey, consumed));
        EXPECT_FALSE(tryDecodeExtendedCsi("\x1b[1;", outKey, consumed));

        EXPECT_FALSE(tryDecodeExtendedCsi("\x1b[A", outKey, consumed));
        EXPECT_FALSE(tryDecodeExtendedCsi("\x1b[3~", outKey, consumed));

        // Modified CSI arrow & Kitty sequences
        EXPECT_TRUE(tryDecodeExtendedCsi("\x1b[1;2A", outKey, consumed));
        EXPECT_EQ(outKey, KeyUp | KeyModShift);
        EXPECT_EQ(consumed, 6ULL);

        EXPECT_TRUE(tryDecodeExtendedCsi("\x1b[97;5u", outKey, consumed));
        EXPECT_EQ(outKey, static_cast<uint32_t>('a') | KeyModCtrl);
        EXPECT_EQ(consumed, 7ULL);

        // decodeCsiOrEsc: bare ESC vs incomplete CSI vs complete CSI vs Alt+Backspace
        std::string_view bareEsc{ "\x1b" };
        const DecodedKey dBare{ decodeCsiOrEsc(bareEsc) };
        EXPECT_EQ(dBare.m_status, DecodeStatus::TokenReady);
        EXPECT_EQ(dBare.m_key, KeyEscape);

        EXPECT_TRUE(bareEsc.empty());

        std::string_view incCsi{ "\x1b[1" };
        const DecodedKey dInc{ decodeCsiOrEsc(incCsi) };
        EXPECT_EQ(dInc.m_status, DecodeStatus::NeedMoreBytes);

        std::string_view validCsi{ "\x1b[Bextra" };
        const DecodedKey dVal{ decodeCsiOrEsc(validCsi) };
        EXPECT_EQ(dVal.m_status, DecodeStatus::TokenReady);
        EXPECT_EQ(dVal.m_key, KeyDown);

        EXPECT_EQ(validCsi, "extra");

        std::string_view altBs{ "\x1b\x7f" };
        const DecodedKey dAltBs{ decodeCsiOrEsc(altBs) };
        EXPECT_EQ(dAltBs.m_status, DecodeStatus::TokenReady);
        EXPECT_EQ(dAltBs.m_key, KeyBackspace | KeyModAlt);

        EXPECT_TRUE(altBs.empty());
    }

    TEST(InputTest, DecodeNextKeyAsciiControlAndBracketedPaste)
    {
        bool pasting{ false };

        std::string_view empty{};
        EXPECT_EQ(decodeNextKey(empty, pasting).m_status, DecodeStatus::NeedMoreBytes);

        std::string_view ascii{ "xy" };
        const DecodedKey k1{ decodeNextKey(ascii, pasting) };
        EXPECT_EQ(k1.m_status, DecodeStatus::TokenReady);
        EXPECT_EQ(k1.m_key, static_cast<uint32_t>('x'));

        EXPECT_EQ(ascii, "y");

        std::string_view cr{ "\r" };
        EXPECT_EQ(decodeNextKey(cr, pasting).m_key, KeyEnter);

        std::string_view lf{ "\n" };
        EXPECT_EQ(decodeNextKey(lf, pasting).m_key, KeyLineFeed);

        std::string_view tab{ "\t" };
        EXPECT_EQ(decodeNextKey(tab, pasting).m_key, KeyTab);

        std::string_view pasteStart{ "\x1b[200~hello\x1b[201~" };
        const DecodedKey dStart{ decodeNextKey(pasteStart, pasting) };
        EXPECT_TRUE(pasting || dStart.m_status == DecodeStatus::ConsumedNoKey || dStart.m_status == DecodeStatus::TokenReady);

        pasting = true;
        std::string_view insidePaste{ "abc" };
        const DecodedKey dInside{ decodeNextKey(insidePaste, pasting) };
        EXPECT_NE(dInside.m_status, DecodeStatus::NeedMoreBytes);

        pasting = false;
    }

    // =========================================================================
    // 3. Stream & Modal Chord Routers
    // =========================================================================

    TEST(InputTest, RouteDirectStreamAndRouteModalChord)
    {
        static constexpr std::array<KeyEntry, 2> kDirectKeys{{
            KeyEntry{ static_cast<uint32_t>('j'), kSteps1 },
            KeyEntry{ static_cast<uint32_t>('k'), kStepsNeg1 }
        }};

        static constexpr std::array<KeyEntry, 1> kSubKeys{{
            KeyEntry{ static_cast<uint32_t>('g'), kSteps100 }
        }};

        static constexpr std::array<PrefixEntry, 1> kPrefixes{{
            PrefixEntry{ static_cast<uint32_t>('g'), kSubKeys }
        }};

        static constexpr std::array<OperatorEntry, 1> kOps{{
            OperatorEntry{ static_cast<uint32_t>('d'), OperatorKind::Delete, kSteps42 }
        }};

        static constexpr std::array<KeyEntry, 1> kMotions{{
            KeyEntry{ static_cast<uint32_t>('w'), kSteps1 }
        }};

        ChordMap map{};
        map.m_onUnmappedPrintable = kSteps7;
        map.m_onZeroNoCount = {};
        map.m_direct = kDirectKeys;

        map.m_prefixes = kPrefixes;
        map.m_operators = kOps;
        map.m_motions = kMotions;

        ChordContext directCtx{};
        const ResolvedRecipe rDirect{ routeDirectStream(map, directCtx, static_cast<uint32_t>('j')) };
        ASSERT_EQ(rDirect.m_steps.size(), 1ULL);
        EXPECT_EQ(rDirect.m_steps[0], &stepDelta1);

        const ResolvedRecipe rUnmapped{ routeDirectStream(map, directCtx, static_cast<uint32_t>('q')) };
        ASSERT_EQ(rUnmapped.m_steps.size(), 1ULL);
        EXPECT_EQ(rUnmapped.m_steps[0], &stepDelta7);

        // Modal chord: prefix 'g' then 'g'
        ChordContext modalCtx{};
        (void)routeModalChord(map, modalCtx, static_cast<uint32_t>('g'));
        const ResolvedRecipe rChord{ routeModalChord(map, modalCtx, static_cast<uint32_t>('g')) };
        ASSERT_EQ(rChord.m_steps.size(), 1ULL);

        EXPECT_EQ(rChord.m_steps[0], &stepDelta100);

        // Numeric count prefix followed by mapped direct key
        ChordContext countedCtx{};
        (void)routeModalChord(map, countedCtx, static_cast<uint32_t>('3'));
        const ResolvedRecipe rCounted{ routeModalChord(map, countedCtx, static_cast<uint32_t>('j')) };
        ASSERT_EQ(rCounted.m_steps.size(), 1ULL);

        EXPECT_EQ(rCounted.m_steps[0], &stepDelta1);
        EXPECT_EQ(rCounted.m_args.m_count, 3U);

        // Operator + motion count: 'd', '2', 'w' -> count == 2
        ChordContext opCountCtx{};
        (void)routeModalChord(map, opCountCtx, static_cast<uint32_t>('d'));
        (void)routeModalChord(map, opCountCtx, static_cast<uint32_t>('2'));
        const ResolvedRecipe rOpCount{ routeModalChord(map, opCountCtx, static_cast<uint32_t>('w')) };

        ASSERT_EQ(rOpCount.m_steps.size(), 1ULL);
        EXPECT_EQ(rOpCount.m_args.m_op, OperatorKind::Delete);
        EXPECT_EQ(rOpCount.m_args.m_count, 2U);
    }
}