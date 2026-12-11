#include "input/input.h"

#include <charconv>
#include <utf8proc.h>

namespace rogue
{
    namespace
    {
        [[nodiscard]] uint32_t modifierBitsFromCsiParam(const uint32_t rawMods) noexcept
        {
            const uint32_t mods{ (rawMods > 1U) ? (rawMods - 1U) : 0U };
            uint32_t bits{ 0U };
            if((mods & 1U) != 0U) bits |= KeyModShift;

            if((mods & 2U) != 0U) bits |= KeyModAlt;

            if((mods & 4U) != 0U) bits |= KeyModCtrl;

            return bits;
        }

        [[nodiscard]] bool parseTrailingCsiMods(const std::string_view body, uint32_t& outMods) noexcept
        {
            outMods = 1U;
            const size_t semi{ body.find(';') };
            if(semi == std::string_view::npos) return true;

            const std::string_view modField{ body.substr(semi + 1ULL) };
            const std::string_view modStr{ modField.substr(0ULL, modField.find(':')) };
            if(modStr.empty()) return false;

            uint32_t parsed{ 0U };
            const auto [ptr, ec]{ std::from_chars(modStr.data(), modStr.data() + modStr.size(), parsed) };
            if(ec != std::errc{} || ptr != (modStr.data() + modStr.size())) return false;

            outMods = (parsed == 0U) ? 1U : parsed;
            return true;
        }
    }

    ActionRecipe findRecipe(const std::span<const KeyEntry> table, const uint32_t key) noexcept
    {
        for(const KeyEntry& e : table)
        {
            if(e.m_key == key) return e.m_recipe;
        }

        return {};
    }

    std::span<const KeyEntry> findSubTable(const std::span<const PrefixEntry> table, const uint32_t key) noexcept
    {
        for(const PrefixEntry& e : table)
        {
            if(e.m_key == key) return e.m_subTable;
        }

        return {};
    }

    ResolvedRecipe finalizeChordRecipe(ChordContext& ctx, const ActionRecipe recipe, const char32_t ch) noexcept
    {
        if(recipe.empty())
        {
            ctx.reset();
            return {};
        }

        const uint32_t mCount{ ctx.m_hasNum ? (ctx.m_numPrefix == 0U ? 1U : ctx.m_numPrefix) : 1U };
        const uint32_t oCount{ (ctx.m_opCount == 0U) ? 1U : ctx.m_opCount };
        const ResolvedRecipe out{ recipe, CommandArgs{ ctx.m_op, oCount * mCount, ch } };
        ctx.reset();

        return out;
    }

    uint32_t mapCsiLetter(const char ch) noexcept
    {
        switch(ch)
        {
        case 'A': return KeyUp;
        case 'B': return KeyDown;
        case 'C': return KeyRight;
        case 'D': return KeyLeft;

        case 'H': return KeyHome;
        case 'F': return KeyEnd;
        default:  return 0U;
        }
    }

    uint32_t normalizeKittyCode(const uint32_t cp, const uint32_t rawMods) noexcept
    {
        const bool isSpecialKey{ cp >= KeyEscape && cp <= KeyEnd };
        if(!isSpecialKey && cp > 0x10FFFFU) return 0U;

        const uint32_t mods{ (rawMods > 0U) ? (rawMods - 1U) : 0U };
        uint32_t modBits{ 0U };
        if((mods & 2U) != 0U) modBits |= KeyModAlt;

        if((mods & 4U) != 0U) modBits |= KeyModCtrl;

        if((mods & 1U) != 0U && ((modBits != 0U) || isSpecialKey)) modBits |= KeyModShift;

        switch(cp)
        {
        case 27U:    return KeyEscape | modBits;
        case 10U:
        case 13U:    return KeyEnter | modBits;
        case 8U:

        case 127U:   return KeyBackspace | modBits;
        case 9U:     return KeyTab | modBits;
        case 57349U: return KeyDelete | modBits;
        default:     break;
        }

        if(cp >= 57344U && cp <= 63743U) return 0U;

        const bool isUpperAscii{ (modBits != 0U) && cp >= 'A' && cp <= 'Z' };
        const uint32_t normCp{ isUpperAscii ? (cp + 32U) : cp };
        if(isUpperAscii) modBits |= KeyModShift;

        return normCp | modBits;
    }

    bool tryDecodeExtendedCsi(const std::string_view seq, uint32_t& outKey, size_t& consumed) noexcept
    {
        outKey = 0U;
        consumed = 0ULL;

        if(seq.size() < 3ULL || seq[0] != '\033' || seq[1] != '[') return false;

        size_t endPos{ 2ULL };
        while(endPos < seq.size() && ((seq[endPos] >= '0' && seq[endPos] <= '9') || seq[endPos] == ';' || seq[endPos] == ':'))
        {
            ++endPos;
        }

        if(endPos <= 2ULL || endPos >= seq.size()) return false;

        const char finalByte{ seq[endPos] };
        const std::string_view body{ seq.substr(2ULL, endPos - 2ULL) };
        uint32_t cp{ 0U };
        uint32_t mods{ 1U };

        if(finalByte == 'u')
        {
            const size_t semi{ body.find(';') };
            const std::string_view cpField{ body.substr(0ULL, semi) };
            const std::string_view cpStr{ cpField.substr(0ULL, cpField.find(':')) };
            if(cpStr.empty()
                || std::from_chars(cpStr.data(), cpStr.data() + cpStr.size(), cp).ec != std::errc{}
                || cp == 0U
                || cp > 0x10FFFFU)
            {
                return false;
            }

            if(semi != std::string_view::npos)
            {
                const std::string_view modField{ body.substr(semi + 1ULL) };
                const std::string_view modStr{ modField.substr(0ULL, modField.find(':')) };
                if(modStr.empty() || std::from_chars(
                    modStr.data(),
                    modStr.data() + modStr.size(),
                    mods).ec != std::errc{})
                {
                    return false;
                }
            }

            consumed = endPos + 1ULL;
            outKey = normalizeKittyCode(cp, mods);
            return true;
        }

        if(finalByte == '~' && body.starts_with("27;"))
        {
            const std::string_view rest{ body.substr(3ULL) };
            const size_t semi{ rest.find(';') };
            if(semi == std::string_view::npos) return false;

            if(std::from_chars(rest.data(), rest.data() + semi, mods).ec != std::errc{}) return false;

            const std::string_view cpStr{ rest.substr(semi + 1ULL) };
            if(cpStr.empty()
                || std::from_chars(cpStr.data(), cpStr.data() + cpStr.size(), cp).ec != std::errc{}
                || cp == 0U
                || cp > 0x10FFFFU)
            {
                return false;
            }

            consumed = endPos + 1ULL;
            outKey = normalizeKittyCode(cp, mods);
            return true;
        }

        if(body.find(';') == std::string_view::npos) return false;

        if(!parseTrailingCsiMods(body, mods)) return false;

        uint32_t baseKey{ mapCsiLetter(finalByte) };
        if(baseKey == 0U && finalByte == '~')
        {
            const std::string_view firstField{ body.substr(0ULL, body.find(';')) };
            uint32_t keyNum{ 0U };
            if(firstField.empty() || std::from_chars(
                firstField.data(),
                firstField.data() + firstField.size(),
                keyNum).ec != std::errc{})
            {
                return false;
            }

            if(keyNum == 1U || keyNum == 7U) baseKey = KeyHome;
            else if(keyNum == 4U || keyNum == 8U) baseKey = KeyEnd;
            else if(keyNum == 3U) baseKey = KeyDelete;
        }

        if(baseKey == 0U) return false;

        consumed = endPos + 1ULL;
        outKey = baseKey | modifierBitsFromCsiParam(mods);
        return true;
    }

    DecodedKey decodeCsiOrEsc(std::string_view& seq) noexcept
    {
        if(seq.starts_with("\033["))
        {
            if(seq.size() < 3ULL) return { DecodeStatus::NeedMoreBytes, 0U };

            uint32_t extKey{ 0U };
            size_t extLen{ 0ULL };
            if(tryDecodeExtendedCsi(seq, extKey, extLen))
            {
                seq.remove_prefix(extLen);
                return (extKey != 0U)
                    ? DecodedKey{ DecodeStatus::TokenReady, extKey }
                    : DecodedKey{ DecodeStatus::ConsumedNoKey, 0U };
            }

            size_t idx{ 2ULL };
            while(idx < seq.size()
                && static_cast<uint8_t>(seq[idx]) >= 0x20U
                && static_cast<uint8_t>(seq[idx]) <= 0x3FU)
            {
                ++idx;
            }
            if(idx >= seq.size()) return { DecodeStatus::NeedMoreBytes, 0U };

            const std::string_view csi{ seq.substr(0ULL, idx + 1ULL) };
            seq.remove_prefix(idx + 1ULL);

            uint32_t mapped{ mapCsiLetter(csi.back()) };
            if(mapped == 0U && csi.back() == '~')
            {
                if(csi == "\033[1~" || csi == "\033[7~") mapped = KeyHome;
                else if(csi == "\033[4~" || csi == "\033[8~") mapped = KeyEnd;
                else if(csi == "\033[3~" || csi.starts_with("\033[3;")) mapped = KeyDelete;
            }

            return (mapped != 0U)
                ? DecodedKey{ DecodeStatus::TokenReady, mapped }
                : DecodedKey{ DecodeStatus::ConsumedNoKey, 0U };
        }

        if(seq.starts_with("\033O"))
        {
            if(seq.size() < 3ULL) return { DecodeStatus::NeedMoreBytes, 0U };

            const uint32_t mapped{ mapCsiLetter(seq[2]) };
            seq.remove_prefix(3ULL);
            return (mapped != 0U)
                ? DecodedKey{ DecodeStatus::TokenReady, mapped }
                : DecodedKey{ DecodeStatus::ConsumedNoKey, 0U };
        }

        if(seq.size() >= 2ULL && static_cast<uint8_t>(seq[1]) == 0x7FU)
        {
            seq.remove_prefix(2ULL);
            return { DecodeStatus::TokenReady, KeyBackspace | KeyModAlt };
        }

        if(seq.size() >= 2ULL && static_cast<uint8_t>(seq[1]) >= 0x20U && seq[1] != 0x7FU)
        {
            const uint32_t ch{ static_cast<uint8_t>(seq[1]) };
            seq.remove_prefix(2ULL);
            return { DecodeStatus::TokenReady, ch | KeyModAlt };
        }

        seq.remove_prefix(1ULL);
        return { DecodeStatus::TokenReady, KeyEscape };
    }

    DecodedKey decodeNextKey(std::string_view& seq, bool& inBracketedPaste) noexcept
    {
        if(seq.empty()) return { DecodeStatus::NeedMoreBytes, 0U };

        if(seq.starts_with("\033[200~"))
        {
            seq.remove_prefix(6ULL);
            inBracketedPaste = true;
            return { DecodeStatus::ConsumedNoKey, 0U };
        }

        if(seq.starts_with("\033[201~"))
        {
            seq.remove_prefix(6ULL);
            inBracketedPaste = false;
            return { DecodeStatus::ConsumedNoKey, 0U };
        }

        if(seq.starts_with("\r\n"))
        {
            seq.remove_prefix(2ULL);
            return { DecodeStatus::TokenReady, KeyEnter };
        }

        const unsigned char b{ static_cast<unsigned char>(seq.front()) };
        if(!inBracketedPaste && b == 0x1BU) return decodeCsiOrEsc(seq);

        if(b == '\r')
        { seq.remove_prefix(1ULL); return { DecodeStatus::TokenReady, KeyEnter }; }

        if(b == '\n')
        { seq.remove_prefix(1ULL); return { DecodeStatus::TokenReady, inBracketedPaste ? KeyEnter : KeyLineFeed }; }

        if(b == '\t')
        { seq.remove_prefix(1ULL); return { DecodeStatus::TokenReady, KeyTab }; }

        if(b == 0x7FU)
        { seq.remove_prefix(1ULL); return { DecodeStatus::TokenReady, KeyBackspace }; }

        if(!inBracketedPaste && b >= 1U && b <= 26U)
        {
            seq.remove_prefix(1ULL);
            return { DecodeStatus::TokenReady, static_cast<uint32_t>('a' + (b - 1U)) | KeyModCtrl };
        }

        utf8proc_int32_t cp{ 0 };
        const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(seq.data()) };
        const auto n{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(seq.size()), &cp) };
        if(n <= 0)
        {
            seq.remove_prefix(1ULL);
            return { DecodeStatus::ConsumedNoKey, 0U };
        }

        seq.remove_prefix(static_cast<size_t>(n));
        if(cp < 32) return { DecodeStatus::ConsumedNoKey, 0U };

        return { DecodeStatus::TokenReady, static_cast<uint32_t>(cp) };
    }

    ResolvedRecipe routeDirectStream(const ChordMap& map, ChordContext& ctx, const uint32_t key) noexcept
    {
        ctx.reset();
        if(const ActionRecipe direct{ findRecipe(map.m_direct, key) }; !direct.empty())
        {
            const char32_t ch{ (key == KeyTab) ? U'\t' : 0 };
            return ResolvedRecipe{ direct, CommandArgs{ OperatorKind::None, 1U, ch } };
        }

        const bool hasMods{ (key & (KeyModCtrl | KeyModAlt)) != 0U };
        const uint32_t code{ key & KeyCodeMask };
        if(!hasMods && (code & KeySpecialBit) == 0U && code >= 32U)
        {
            return ResolvedRecipe{
                map.m_onUnmappedPrintable,
                CommandArgs{ OperatorKind::None, 1U, static_cast<char32_t>(code) }
            };
        }

        return {};
    }

    ResolvedRecipe routeModalChord(const ChordMap& map, ChordContext& ctx, const uint32_t key) noexcept
    {
        if(key == KeyEscape)
        {
            const ActionRecipe esc{ findRecipe(map.m_direct, KeyEscape) };
            ctx.reset();
            return ResolvedRecipe{ esc, CommandArgs{} };
        }

        if(!ctx.m_pendingCharRecipe.empty())
        {
            const bool isPlain{ (key & (KeyModCtrl | KeyModAlt | KeySpecialBit)) == 0U };
            const ActionRecipe target{ isPlain ? ctx.m_pendingCharRecipe : ActionRecipe{} };
            const char32_t ch{ isPlain ? static_cast<char32_t>(key & KeyCodeMask) : U'\0' };
            return finalizeChordRecipe(ctx, target, ch);
        }

        if(!ctx.m_pendingTable.empty())
        {
            if(ctx.m_hasNum)
            {
                if(const ActionRecipe counted{ findRecipe(map.m_countedSub, key) }; !counted.empty())
                {
                    return finalizeChordRecipe(ctx, counted);
                }
            }

            if(ctx.m_activePrefixKey == U' ')
            {
                if(const std::span<const KeyEntry> nested{ findSubTable(map.m_subPrefixes, key) }; !nested.empty())
                {
                    ctx.m_pendingTable = nested;
                    ctx.m_activePrefixKey = key;
                    return {};
                }
            }

            return finalizeChordRecipe(ctx, findRecipe(ctx.m_pendingTable, key));
        }

        if(key >= U'0' && key <= U'9')
        {
            if(key == U'0' && !ctx.m_hasNum)
            {
                if(ctx.m_op != OperatorKind::None)
                {
                    return finalizeChordRecipe(ctx, findRecipe(map.m_motions, key));
                }

                return finalizeChordRecipe(ctx, map.m_onZeroNoCount);
            }

            ctx.m_hasNum = true;
            ctx.m_numPrefix = (ctx.m_numPrefix * 10U) + (key - U'0');
            return {};
        }

        if(ctx.m_op != OperatorKind::None)
        {
            if(key == ctx.m_pendingOpKey && !ctx.m_pendingDoubleTap.empty())
            {
                return finalizeChordRecipe(ctx, ctx.m_pendingDoubleTap);
            }

            if(const ActionRecipe charRec{ findRecipe(map.m_charArg, key) }; !charRec.empty())
            {
                ctx.m_pendingCharRecipe = charRec;
                return {};
            }

            return finalizeChordRecipe(ctx, findRecipe(map.m_motions, key));
        }

        if(ctx.m_hasNum)
        {
            if(const ActionRecipe counted{ findRecipe(map.m_countedDirect, key) }; !counted.empty())
            {
                return finalizeChordRecipe(ctx, counted);
            }
        }

        if(const ActionRecipe direct{ findRecipe(map.m_direct, key) }; !direct.empty())
        {
            return finalizeChordRecipe(ctx, direct);
        }

        if(const ActionRecipe charRec{ findRecipe(map.m_charArg, key) }; !charRec.empty())
        {
            ctx.m_pendingCharRecipe = charRec;
            return {};
        }

        if(const std::span<const KeyEntry> sub{ findSubTable(map.m_prefixes, key) }; !sub.empty())
        {
            ctx.m_pendingTable = sub;
            ctx.m_activePrefixKey = key;
            return {};
        }

        for(const OperatorEntry& op : map.m_operators)
        {
            if(op.m_key == key)
            {
                ctx.m_op = op.m_op;
                ctx.m_pendingOpKey = op.m_key;
                ctx.m_pendingDoubleTap = op.m_doubleTap;
                ctx.m_opCount = ctx.m_hasNum ? (ctx.m_numPrefix == 0U ? 1U : ctx.m_numPrefix) : 1U;

                ctx.m_numPrefix = 0U;
                ctx.m_hasNum = false;
                return {};
            }
        }

        ctx.reset();
        return {};
    }
}