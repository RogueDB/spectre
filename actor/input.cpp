#include "input.h"

#include <array>
#include <charconv>
#include <span>
#include <utf8proc.h>

namespace rogue
{
    namespace
    {
        constexpr MultiCommand kNoCommand{ Action::None, Operator::None, 1U, 0 };

        struct KeyAction
        {
            char32_t m_key;
            Action m_action;
        };

        struct KeyState
        {
            char32_t m_key;
            InputState m_state;
        };

        struct OperatorKey
        {
            char32_t m_key;
            Operator m_op;
            Action m_visualAction;
        };

        struct RawControlKey
        {
            char m_byte;
            Action m_insertAction;
            Action m_normalAction;
        };

        struct KeyResolution
        {
            Action m_action{ Action::None };
            char32_t m_char{ 0 };
            bool m_handled{ false };
            bool m_resetState{ false };
        };

        constexpr std::array<KeyAction, 6> kCsiNavKeys{{
            { U'A', Action::MoveUp    },
            { U'B', Action::MoveDown  },
            { U'C', Action::MoveRight },
            { U'D', Action::MoveLeft  },
            { U'H', Action::LineStart },
            { U'F', Action::LineEnd   },
        }};

        constexpr std::array<KeyAction, 4> kAltFocusKeys{{
            { U'h', Action::FocusWindowLeft  },
            { U'l', Action::FocusWindowRight },
            { U'k', Action::FocusWindowUp    },
            { U'j', Action::FocusWindowDown  },
        }};

        constexpr std::array<RawControlKey, 6> kRawControlKeys{{
            { '\r',   Action::InsertNewline,   Action::Enter            },
            { '\n',   Action::InsertNewline,   Action::FocusWindowDown  },
            { '\x1B', Action::Escape,          Action::Escape           },
            { '\x08', Action::InsertBackspace, Action::FocusWindowLeft  },
            { '\x0B', Action::None,            Action::FocusWindowUp    },
            { '\x0C', Action::None,            Action::FocusWindowRight },
        }};

        constexpr std::array<KeyState, 2> kLeaderSubStates{{
            { U';', InputState::PendingLeaderGlobal  },
            { U'w', InputState::PendingLeaderWindow  },
        }};

        constexpr std::array<KeyAction, 5> kLeaderDirectKeys{{
            { U'.', Action::SelectMacro     },
            { U't', Action::SelectTag       },
            { U'u', Action::HistoryMenu     },
            { U'h', Action::ShowSymbolInfo  },
            { U'H', Action::ShowDiagnostics },
        }};

        constexpr std::array<KeyAction, 7> kGlobalLeaderKeys{{
            { U'q', Action::Quit           },
            { U'n', Action::NewFile        },
            { U'a', Action::CodeAnalysis   },
            { U'r', Action::RequestLease   },
            { U'R', Action::ReleaseLease   },
            { U't', Action::TerminalCreate },
            { U'T', Action::TerminalRename },
        }};

        constexpr std::array<KeyAction, 10> kWindowLeaderKeys{{
            { U'v', Action::WindowSplitVertical     },
            { U'h', Action::WindowSplitHorizontal   },
            { U'c', Action::WindowClose             },
            { U'b', Action::BufferClose             },
            { U'n', Action::WorkspaceCreate         },
            { U'N', Action::WorkspaceDelete         },
            { U'r', Action::WorkspaceRename         },
            { U'w', Action::WorkspaceTogglePrevious },
            { U'[', Action::WorkspacePrevious       },
            { U']', Action::WorkspaceNext           },
        }};

        constexpr std::array<KeyAction, 5> kSearchLeaderKeys{{
            { U's', Action::SearchBuffer       },
            { U'f', Action::FindFile           },
            { U'b', Action::FindBuffer         },
            { U'a', Action::FindContentFiles   },
            { U'c', Action::FindContentBuffers },
        }};

        constexpr std::array<KeyAction, 3> kReplaceLeaderKeys{{
            { U'a', Action::ReplaceInFiles   },
            { U'c', Action::ReplaceInBuffers },
            { U's', Action::ReplaceInBuffer  },
        }};

        constexpr std::array<KeyAction, 8> kAgentLeaderKeys{{
            { U'a', Action::AgentAsk         },
            { U'c', Action::AgentComplete    },
            { U'g', Action::AgentSpawn       },
            { U't', Action::AgentTerminate   },
            { U'y', Action::AgentConfirm     },
            { U'n', Action::AgentDeny        },
            { U'r', Action::AgentReviewPanel },
            { U's', Action::AgentSettings },
        }};

        constexpr std::array<KeyAction, 11> kPendingOperatorKeys{{
            { U'w', Action::WordStartNext      },
            { U'W', Action::WordStartPrevious  },
            { U'e', Action::WordEndNext        },
            { U'E', Action::WordEndPrevious    },
            { U'h', Action::MoveLeft           },
            { U'j', Action::MoveDown           },
            { U'k', Action::MoveUp             },
            { U'l', Action::MoveRight          },
            { U'$', Action::LineEnd            },
            { U'%', Action::BlockEnd           },
            { U'i', Action::SelectInnerContext },
        }};

        constexpr std::array<KeyState, 6> kIdleStateKeys{{
            { U' ', InputState::PendingLeader        },
            { U'f', InputState::PendingFindCharFwd   },
            { U'F', InputState::PendingFindCharBwd   },
            { U's', InputState::PendingLeaderSearch  },
            { U'r', InputState::PendingLeaderReplace },
            { U'm', InputState::PendingLeaderAgent   },
        }};
        
        constexpr std::array<OperatorKey, 4> kOperatorKeys{{
            { U'd', Operator::Delete,         Action::VisualDelete },
            { U'c', Operator::ChangeForward,  Action::VisualChange },
            { U'C', Operator::ChangeBackward, Action::VisualChange },
            { U'y', Operator::Yank,           Action::VisualYank   },
        }};

        constexpr std::array<KeyAction, 3> kMenuOnlyKeys{{
            { U'r', Action::GraphReplay },
            { U'm', Action::GraphMerge  },
            { U's', Action::GraphSplit  },
        }};

        constexpr std::array<KeyAction, 31> kIdleSimpleKeys{{
            { U'\n', Action::Enter               },
            { U'\r', Action::Enter               },
            { U'p',  Action::PasteAfter          },
            { U'P',  Action::PasteBefore         },
            { U'x',  Action::DeleteAtCursor      },
            { U'X',  Action::DeleteBehindCursor  },
            { U'u',  Action::Undo                },
            { U'U',  Action::Redo                },
            { U'i',  Action::InsertMode          },
            { U'a',  Action::InsertModeAppend    },
            { U'I',  Action::InsertModeLineStart },
            { U'A',  Action::InsertModeNewLine   },
            { U'v',  Action::VisualMode          },
            { U'V',  Action::VisualLineMode      },
            { U'G',  Action::BottomFile          },
            { U'H',  Action::AddCursorLeft       },
            { U'J',  Action::AddCursorDown       },
            { U'K',  Action::AddCursorUp         },
            { U'L',  Action::AddCursorRight      },
            { U'h',  Action::MoveLeft            },
            { U'j',  Action::MoveDown            },
            { U'k',  Action::MoveUp              },
            { U'l',  Action::MoveRight           },
            { U'w',  Action::WordStartNext       },
            { U'W',  Action::WordStartPrevious   },
            { U'e',  Action::WordEndNext         },
            { U'E',  Action::WordEndPrevious     },
            { U'$',  Action::LineEnd             },
            { U'%',  Action::BlockEnd            },
            { U'/',  Action::SearchBuffer        },
            { U'T',  Action::UntagLine           },
        }};

        [[nodiscard]] constexpr Action lookupAction(const std::span<const KeyAction> table, const char32_t cp) noexcept
        {
            for (const KeyAction& entry : table)
            {
                if(entry.m_key == cp) return entry.m_action;
            }

            return Action::None;
        }

        [[nodiscard]] constexpr InputState lookupState(
            const std::span<const KeyState> table,
            const char32_t cp,
            const InputState fallback) noexcept
        {
            for (const KeyState& entry : table)
            {
                if(entry.m_key == cp) return entry.m_state;
            }

            return fallback;
        }

        [[nodiscard]] constexpr std::span<const KeyAction> leaderTableForState(const InputState state) noexcept
        {
            switch(state)
            {
            case InputState::PendingLeaderGlobal:  return kGlobalLeaderKeys;
            case InputState::PendingLeaderWindow:  return kWindowLeaderKeys;
            case InputState::PendingLeaderSearch:  return kSearchLeaderKeys;
            case InputState::PendingLeaderReplace: return kReplaceLeaderKeys;

            case InputState::PendingLeaderAgent:   return kAgentLeaderKeys;
            default:                               return {};
            }
        }

        [[nodiscard]] bool decodeUtf8Codepoint(std::string_view& seq, char32_t& outCp) noexcept
        {
            utf8proc_int32_t cp{ 0 };
            const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(seq.data()) };
            const auto bytesRead{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(seq.size()), &cp) };
            if(bytesRead <= 0)
            {
                seq.remove_prefix(1ULL);
                return false;
            }

            seq.remove_prefix(static_cast<size_t>(bytesRead));
            outCp = static_cast<char32_t>(cp);
            return true;
        }

        // Parses Kitty CSI-u (\033[<cp>[;modifiers]u) and xterm modifyOtherKeys (\033[27;<modifiers>;<cp>~)
        [[nodiscard]] bool parseExtendedKeyCsi(const std::string_view seq, KittyKey& out, size_t& consumed) noexcept
        {
            if(seq.size() < 4ULL || !seq.starts_with("\033["))
            {
                return false;
            }

            size_t endPos{ 2ULL };
            while(endPos < seq.size())
            {
                const char ch{ seq[endPos] };
                if((ch >= '0' && ch <= '9') || ch == ';' || ch == ':') ++endPos;
                else break;
            }

            if(endPos <= 2ULL || endPos >= seq.size()) return false;

            const char finalByte{ seq[endPos] };
            const std::string_view body{ seq.substr(2ULL, endPos - 2ULL) };

            if(finalByte == 'u')
            {
                const size_t semi{ body.find(';') };
                const std::string_view cpField{ body.substr(0ULL, semi) };
                const std::string_view primaryCp{ cpField.substr(0ULL, cpField.find(':')) };

                auto res1 = std::from_chars(primaryCp.data(), primaryCp.data() + primaryCp.size(), out.codepoint);
                if(res1.ec != std::errc{} || out.codepoint == 0U) return false;

                if(semi == std::string_view::npos)
                {
                    out.modifiers = 1U;
                }
                else
                {
                    const std::string_view modField{ body.substr(semi + 1ULL) };
                    const std::string_view primaryMod{ modField.substr(0ULL, modField.find(':')) };
                    auto res2 = std::from_chars(
                        primaryMod.data(),
                        primaryMod.data() + primaryMod.size(),
                        out.modifiers);

                    if(res2.ec != std::errc{}) return false;
                }

                consumed = endPos + 1ULL;
                return true;
            }

            if(finalByte == '~' && body.starts_with("27;"))
            {
                const std::string_view rest{ body.substr(3ULL) };
                const size_t semi{ rest.find(';') };
                if(semi == std::string_view::npos) return false;

                auto resMod = std::from_chars(rest.data(), rest.data() + semi, out.modifiers);
                if(resMod.ec != std::errc{}) return false;

                const std::string_view cpStr{ rest.substr(semi + 1ULL) };
                auto resCp = std::from_chars(cpStr.data(), cpStr.data() + cpStr.size(), out.codepoint);
                if(resCp.ec != std::errc{} || out.codepoint == 0U) return false;

                consumed = endPos + 1ULL;
                return true;
            }

            return false;
        }

        // Consumes any standard CSI sequence (\033[ <params> <intermediates> <final>)
        [[nodiscard]] size_t measureCsiSequence(const std::string_view seq) noexcept
        {
            if(seq.size() < 3ULL || !seq.starts_with("\033[")) return 0ULL;

            size_t idx{ 2ULL };
            while(idx < seq.size()
                && static_cast<uint8_t>(seq[idx]) >= 0x30U
                && static_cast<uint8_t>(seq[idx]) <= 0x3FU) ++idx;

            while(idx < seq.size()
                && static_cast<uint8_t>(seq[idx]) >= 0x20U
                && static_cast<uint8_t>(seq[idx]) <= 0x2FU) ++idx;
            if(idx < seq.size() && static_cast<uint8_t>(seq[idx]) >= 0x40U && static_cast<uint8_t>(seq[idx]) <= 0x7EU)
            {
                return idx + 1ULL;
            }

            return 0ULL;
        }

        [[nodiscard]] constexpr Action mapCtrlDirection(const uint32_t cp, const bool shift) noexcept
        {
            if(shift) return Action::None;

            const char32_t lower{ (cp >= 'A' && cp <= 'Z') ? static_cast<char32_t>(cp + 32U) : static_cast<char32_t>(cp) };
            return lookupAction(kAltFocusKeys, lower);
        }

        [[nodiscard]] constexpr Action mapCtrlCopy(const Mode mode) noexcept
        {
            if(mode == Mode::Visual) return Action::VisualYank;

            if(mode == Mode::Normal || mode == Mode::Insert) return Action::YankLine;

            return Action::None;
        }

        [[nodiscard]] KeyResolution resolveBracketedPaste(std::string_view& seq, const Mode mode) noexcept
        {
            if(mode != Mode::Insert)
            {
                seq.remove_prefix(1ULL);
                return KeyResolution{ Action::None, 0, true, false };
            }

            if(seq.starts_with("\r\n"))
            {
                seq.remove_prefix(2ULL);
                return KeyResolution{ Action::InsertNewline, 0, true, false };
            }

            if(seq.starts_with('\r') || seq.starts_with('\n'))
            {
                seq.remove_prefix(1ULL);
                return KeyResolution{ Action::InsertNewline, 0, true, false };
            }

            if(seq.starts_with('\t'))
            {
                seq.remove_prefix(1ULL);
                return KeyResolution{ Action::InsertChar, U'\t', true, false };
            }

            char32_t cp{ 0 };
            if(!decodeUtf8Codepoint(seq, cp)) return KeyResolution{ Action::None, 0, true, false };

            if(cp >= 32U && cp != 127U) return KeyResolution{ Action::InsertChar, cp, true, false };

            return KeyResolution{ Action::None, 0, true, false };
        }

        [[nodiscard]] KeyResolution resolveExtendedCsi(const KittyKey& k, const Mode mode) noexcept
        {
            const uint32_t mods{ (k.modifiers > 0U) ? (k.modifiers - 1U) : 0U };
            const bool isShift{ (mods & 1U) != 0U };
            const bool isAlt{ (mods & 2U) != 0U };
            const bool isCtrl{ (mods & 4U) != 0U };

            if(isCtrl != isAlt)
            {
                const bool effectiveShift{ isShift || (k.codepoint >= 'A' && k.codepoint <= 'Z') };
                if(const Action dir{ mapCtrlDirection(k.codepoint, effectiveShift) }; dir != Action::None)
                {
                    return KeyResolution{ dir, 0, true, false };
                }

                if(isCtrl && !effectiveShift && k.codepoint == 'c')
                {
                    if(const Action copy{ mapCtrlCopy(mode) }; copy != Action::None)
                    {
                        return KeyResolution{ copy, 0, true, false };
                    }
                }
            }

            const bool inInsert{ mode == Mode::Insert };
            switch(k.codepoint)
            {
            case 27U:    return KeyResolution{ Action::Escape, 0, true, false };
            case 10U:
            case 13U:    return KeyResolution{ inInsert ? Action::InsertNewline : Action::Enter, 0, true, false };
            case 8U:

            case 127U:   return KeyResolution{ inInsert ? Action::InsertBackspace : Action::None, 0, true, false };
            case 57349U: return KeyResolution{ Action::InsertDelete, 0, true, false };
            case 9U:     return KeyResolution{ inInsert ? Action::InsertChar : Action::None, U'\t', true, false };
            default:     break;
            }

            if(k.codepoint >= 57344U && k.codepoint <= 63743U)
            {
                return KeyResolution{ Action::None, 0, true, false };
            }

            if(isCtrl || isAlt)
            {
                return KeyResolution{ Action::None, 0, true, true };
            }

            return KeyResolution{ Action::None, 0, false, false };
        }

        [[nodiscard]] KeyResolution resolveEscapeSequence(std::string_view& seq, const Mode mode) noexcept
        {
            // Standard CSI (\033[...)
            if(seq.starts_with("\033["))
            {
                const size_t csiLen{ measureCsiSequence(seq) };
                if(csiLen > 0ULL)
                {
                    const std::string_view csi{ seq.substr(0ULL, csiLen) };
                    seq.remove_prefix(csiLen);

                    const char finalByte{ csi.back() };
                    Action act{ lookupAction(kCsiNavKeys, static_cast<char32_t>(static_cast<unsigned char>(finalByte))) };
                    if(act == Action::None && finalByte == '~')
                    {
                        if(csi == "\033[1~" || csi == "\033[7~") act = Action::LineStart;
                        else if(csi == "\033[4~" || csi == "\033[8~") act = Action::LineEnd;
                        else if(csi == "\033[3~" || csi.starts_with("\033[3;")) act = Action::InsertDelete;
                    }

                    return KeyResolution{ act, 0, true, false };
                }
            }

            // SS3 (\033O...)
            if(seq.size() >= 3ULL && seq.starts_with("\033O"))
            {
                const char32_t code{ static_cast<char32_t>(static_cast<unsigned char>(seq[2])) };
                seq.remove_prefix(3ULL);
                return KeyResolution{ lookupAction(kCsiNavKeys, code), 0, true, false };
            }

            // Alt + Key (\033<char>) in non-Insert modes
            if(mode != Mode::Insert && seq.size() >= 2ULL && seq[0] == '\x1B')
            {
                const unsigned char nextByte{ static_cast<unsigned char>(seq[1]) };
                if(nextByte != '[' && nextByte != 'O' && nextByte != '\x1B')
                {
                    if(const Action focus{ lookupAction(kAltFocusKeys, nextByte) }; focus != Action::None)
                    {
                        seq.remove_prefix(2ULL);
                        return KeyResolution{ focus, 0, true, false };
                    }

                    seq.remove_prefix(1ULL);
                    return KeyResolution{ Action::Escape, 0, true, false };
                }
            }

            return KeyResolution{ Action::None, 0, false, false };
        }

        [[nodiscard]] KeyResolution resolveRawControl(std::string_view& seq, const Mode mode) noexcept
        {
            if(seq.starts_with("\r\n"))
            {
                seq.remove_prefix(2ULL);
                return KeyResolution{ (mode == Mode::Insert) ? Action::InsertNewline : Action::Enter, 0, true, false };
            }

            const char first{ seq.front() };
            if(first == '\x03')
            {
                seq.remove_prefix(1ULL);
                return KeyResolution{ mapCtrlCopy(mode), 0, true, false };
            }

            for (const RawControlKey& entry : kRawControlKeys)
            {
                if(entry.m_byte == first)
                {
                    seq.remove_prefix(1ULL);
                    const Action act{ (mode == Mode::Insert) ? entry.m_insertAction : entry.m_normalAction };
                    return KeyResolution{ act, 0, true, false };
                }
            }

            return KeyResolution{ Action::None, 0, false, false };
        }

        [[nodiscard]] KeyResolution resolveInsertMode(
            std::string_view& seq,
            const bool isExtendedCsi,
            const uint32_t extCodepoint) noexcept
        {
            if(!isExtendedCsi)
            {
                if(seq.starts_with('\x7F'))
                {
                    seq.remove_prefix(1ULL);
                    return KeyResolution{ Action::InsertBackspace, 0, true, false };
                }

                if(seq.starts_with('\t'))
                {
                    seq.remove_prefix(1ULL);
                    return KeyResolution{ Action::InsertChar, U'\t', true, false };
                }
            }

            char32_t cp{ extCodepoint };
            if(!isExtendedCsi && !decodeUtf8Codepoint(seq, cp))
            {
                return KeyResolution{ Action::None, 0, true, false };
            }

            if(cp == 10U || cp == 13U) return KeyResolution{ Action::InsertNewline, 0, true, false };

            if(cp == 27U) return KeyResolution{ Action::Escape, 0, true, false };

            if(cp >= 32U && cp != 127U) return KeyResolution{ Action::InsertChar, cp, true, false };

            return KeyResolution{ Action::None, 0, true, false };
        }
    } // namespace

    MultiCommand Input::finalizeCommand(const Action action, const char32_t targetChar) noexcept
    {
        const uint32_t motionCount{ m_hasNumericPrefix ? (m_numericPrefix == 0U ? 1U : m_numericPrefix) : 1U };
        const uint32_t opCount{ (m_operatorCount == 0U) ? 1U : m_operatorCount };
        const uint32_t totalCount{ opCount * motionCount };

        MultiCommand command{ action, m_pendingOperator, totalCount, targetChar };
        resetState();
        return command;
    }

    void Input::resetState() noexcept
    {
        m_state = InputState::Idle;
        m_pendingOperator = Operator::None;
        m_operatorCount = 0U;
        m_numericPrefix = 0U;

        m_hasNumericPrefix = false;
    }

    MultiCommand Input::parse(std::string_view& sequence, const Mode mode) noexcept
    {
        if(sequence.empty()) return kNoCommand;

        auto finishResolution = [&](const KeyResolution& res) noexcept -> MultiCommand
        {
            if(res.m_action != Action::None) return finalizeCommand(res.m_action, res.m_char);

            if(res.m_resetState) resetState();

            return kNoCommand;
        };

        // 0. Bracketed Paste Mode (\033[200~ ... \033[201~)
        if(sequence.starts_with("\033[200~"))
        {
            sequence.remove_prefix(6ULL);
            m_inBracketedPaste = true;
            resetState();
            return kNoCommand;
        }

        if(sequence.starts_with("\033[201~"))
        {
            sequence.remove_prefix(6ULL);
            m_inBracketedPaste = false;
            return kNoCommand;
        }

        if(m_inBracketedPaste)
        {
            return finishResolution(resolveBracketedPaste(sequence, mode));
        }

        // 1. Extended Keyboard Protocols (Kitty CSI-u & xterm modifyOtherKeys)
        KittyKey k{};
        size_t extConsumed{ 0ULL };
        const bool isExtendedCsi{ parseExtendedKeyCsi(sequence, k, extConsumed) };

        if(isExtendedCsi)
        {
            sequence.remove_prefix(extConsumed);
            const KeyResolution extRes{ resolveExtendedCsi(k, mode) };
            if(extRes.m_handled) return finishResolution(extRes);
        }
        else
        {
            // 2-4. Standard CSI, SS3, and Alt+Key Escape Sequences
            if(const KeyResolution escRes{ resolveEscapeSequence(sequence, mode) }; escRes.m_handled)
            {
                return finishResolution(escRes);
            }

            // 5. Raw Control Characters
            if(const KeyResolution ctrlRes{ resolveRawControl(sequence, mode) }; ctrlRes.m_handled)
            {
                return finishResolution(ctrlRes);
            }
        }

        // --- INSERT MODE ---
        if(mode == Mode::Insert)
        {
            return finishResolution(resolveInsertMode(sequence, isExtendedCsi, k.codepoint));
        }

        // --- NORMAL / VISUAL / MULTICURSOR / MENU MODE ---
        char32_t cp{ k.codepoint };
        if(!isExtendedCsi && !decodeUtf8Codepoint(sequence, cp)) return kNoCommand;

        if(cp == 27U) return finalizeCommand(Action::Escape, 0);

        if(m_state == InputState::PendingFindCharFwd) return finalizeCommand(Action::FindCharForward, cp);

        if(m_state == InputState::PendingFindCharBwd) return finalizeCommand(Action::FindCharBackward, cp);

        // --- Leader & Sub-Leader States ---
        if(m_state == InputState::PendingLeader)
        {
            // Short-circuit: # + Space + w jumps directly to 1-based workspace #
            if(cp == U'w' && m_hasNumericPrefix)
            {
                return finalizeCommand(Action::WorkspaceSwitchNumber, 0);
            }

            if(const InputState sub{ lookupState(kLeaderSubStates, cp, InputState::Idle) }; sub != InputState::Idle)
            {
                m_state = sub;
                return kNoCommand;
            }

            if(const Action act{ lookupAction(kLeaderDirectKeys, cp) }; act != Action::None)
            {
                return finalizeCommand(act, 0);
            }

            resetState();
            return kNoCommand;
        }

        if(const std::span<const KeyAction> subTable{ leaderTableForState(m_state) }; !subTable.empty())
        {
            if(const Action act{ lookupAction(subTable, cp) }; act != Action::None)
            {
                return finalizeCommand(act, 0);
            }

            resetState();
            return kNoCommand;
        }

        // --- Numeric Multiplier Accumulator ---
        if(cp >= U'0' && cp <= U'9')
        {
            if(cp == U'0' && !m_hasNumericPrefix) return finalizeCommand(Action::LineStart, 0);

            m_hasNumericPrefix = true;
            m_numericPrefix = (m_numericPrefix * 10U) + static_cast<uint32_t>(cp - U'0');
            return kNoCommand;
        }

        // --- Operator Pending State ---
        if(m_state == InputState::PendingOperator)
        {
            if(cp == U'd' && m_pendingOperator == Operator::Delete) return finalizeCommand(Action::DeleteLine, 0);

            if(cp == U'y' && m_pendingOperator == Operator::Yank) return finalizeCommand(Action::YankLine, 0);

            if(cp == U'f' || cp == U'F')
            {
                m_state = (cp == U'f') ? InputState::PendingFindCharFwd : InputState::PendingFindCharBwd;
                return kNoCommand;
            }

            if(const Action act{ lookupAction(kPendingOperatorKeys, cp) }; act != Action::None)
            {
                return finalizeCommand(act, 0);
            }

            resetState();
            return kNoCommand;
        }

        // --- Idle State Dispatch ---
        if(cp == U'i' && mode == Mode::Visual)
        {
            return finalizeCommand(Action::SelectInnerContext, 0);
        }

        if(mode == Mode::Menu)
        {
            if(const Action menuAct{ lookupAction(kMenuOnlyKeys, cp) }; menuAct != Action::None)
            {
                return finalizeCommand(menuAct, 0);
            }
        }

        if(const Action simple{ lookupAction(kIdleSimpleKeys, cp) }; simple != Action::None)
        {
            return finalizeCommand(simple, 0);
        }

        if(const InputState next{ lookupState(kIdleStateKeys, cp, InputState::Idle) }; next != InputState::Idle)
        {
            m_state = next;
            return kNoCommand;
        }

        for (const OperatorKey& opKey : kOperatorKeys)
        {
            if(opKey.m_key == cp)
            {
                if(mode == Mode::Visual) return finalizeCommand(opKey.m_visualAction, 0);

                m_pendingOperator = opKey.m_op;
                m_operatorCount = m_hasNumericPrefix ? (m_numericPrefix == 0U ? 1U : m_numericPrefix) : 1U;
                m_numericPrefix = 0U;
                m_hasNumericPrefix = false;

                m_state = InputState::PendingOperator;
                return kNoCommand;
            }
        }

        if(cp == U'o' && mode == Mode::Visual) return finalizeCommand(Action::VisualSwapAnchor, 0);

        if(cp == U'b') return finalizeCommand((mode == Mode::Menu) ? Action::GraphPinB : Action::MultiCursorMode, 0);

        if(cp == U'g') return finalizeCommand((mode == Mode::MultiCursor) ? Action::ToggleCursor : Action::TopFile, 0);

        if(cp == U'.') return finalizeCommand(m_hasNumericPrefix ? Action::ExecuteMacro : Action::RepeatLastAction, 0);

        if(cp == U'>') return m_hasNumericPrefix ? finalizeCommand(Action::StartNumberedMacroRecord, 0) : kNoCommand;

        if(cp == U't') return finalizeCommand(m_hasNumericPrefix ? Action::JumpToTag : Action::ToggleTag, 0);

        resetState();
        return kNoCommand;
    }
}