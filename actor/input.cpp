#include "input.h"
#include <charconv>
#include <utf8proc.h>

namespace rogue
{
    namespace
    {
        // Parses Kitty CSI-u (\033[<cp>[;modifiers]u) and xterm modifyOtherKeys (\033[27;<modifiers>;<cp>~)
        [[nodiscard]] bool parseExtendedKeyCsi(const std::string_view seq, KittyKey& out, size_t& consumed) noexcept
        {
            if (seq.size() < 4ULL || !seq.starts_with("\033["))
            {
                return false;
            }

            // Scan strictly valid CSI parameter bytes ('0'-'9', ';', ':') up to final byte
            size_t endPos{ 2ULL };
            while (endPos < seq.size())
            {
                const char ch{ seq[endPos] };
                if ((ch >= '0' && ch <= '9') || ch == ';' || ch == ':')
                {
                    ++endPos;
                }
                else
                {
                    break;
                }
            }

            if (endPos <= 2ULL || endPos >= seq.size())
            {
                return false;
            }

            const char finalByte{ seq[endPos] };
            const std::string_view body{ seq.substr(2ULL, endPos - 2ULL) };

            if (finalByte == 'u')
            {
                // Kitty CSI-u: <codepoint>[:shifted_cp][:base_cp][;<modifiers>[:event_type]]u
                const size_t semi{ body.find(';') };
                const std::string_view cpField{ body.substr(0ULL, semi) };
                const size_t colonCp{ cpField.find(':') };
                const std::string_view primaryCp{ cpField.substr(0ULL, colonCp) };

                auto res1 = std::from_chars(primaryCp.data(), primaryCp.data() + primaryCp.size(), out.codepoint);
                if (res1.ec != std::errc{} || out.codepoint == 0U) return false;

                if (semi == std::string_view::npos)
                {
                    out.modifiers = 1U;
                }
                else
                {
                    const std::string_view modField{ body.substr(semi + 1ULL) };
                    const size_t colonMod{ modField.find(':') };
                    const std::string_view primaryMod{ modField.substr(0ULL, colonMod) };
                    auto res2 = std::from_chars(primaryMod.data(), primaryMod.data() + primaryMod.size(), out.modifiers);
                    if (res2.ec != std::errc{}) return false;
                }

                consumed = endPos + 1ULL;
                return true;
            }

            if (finalByte == '~' && body.starts_with("27;"))
            {
                // Xterm modifyOtherKeys: 27;<modifiers>;<codepoint>~
                const std::string_view rest{ body.substr(3ULL) };
                const size_t semi{ rest.find(';') };
                if (semi == std::string_view::npos) return false;

                auto resMod = std::from_chars(rest.data(), rest.data() + semi, out.modifiers);
                if (resMod.ec != std::errc{}) return false;

                const std::string_view cpStr{ rest.substr(semi + 1ULL) };
                auto resCp = std::from_chars(cpStr.data(), cpStr.data() + cpStr.size(), out.codepoint);
                if (resCp.ec != std::errc{} || out.codepoint == 0U) return false;

                consumed = endPos + 1ULL;
                return true;
            }

            return false;
        }

        // Consumes any standard CSI sequence (\033[ <params> <intermediates> <final>)
        [[nodiscard]] size_t measureCsiSequence(const std::string_view seq) noexcept
        {
            if (seq.size() < 3ULL || !seq.starts_with("\033["))
            {
                return 0ULL;
            }

            size_t idx{ 2ULL };
            while (idx < seq.size() && static_cast<uint8_t>(seq[idx]) >= 0x30U && static_cast<uint8_t>(seq[idx]) <= 0x3FU)
            {
                ++idx;
            }
            while (idx < seq.size() && static_cast<uint8_t>(seq[idx]) >= 0x20U && static_cast<uint8_t>(seq[idx]) <= 0x2FU)
            {
                ++idx;
            }
            if (idx < seq.size() && static_cast<uint8_t>(seq[idx]) >= 0x40U && static_cast<uint8_t>(seq[idx]) <= 0x7EU)
            {
                return idx + 1ULL;
            }
            return 0ULL;
        }

        [[nodiscard]] constexpr Action mapCtrlDirection(const uint32_t cp, const bool shift) noexcept
        {
            if (!shift)
            {
                if (cp == 'h' || cp == 'H') return Action::FocusWindowLeft;
                if (cp == 'l' || cp == 'L') return Action::FocusWindowRight;
                if (cp == 'k' || cp == 'K') return Action::FocusWindowUp;
                if (cp == 'j' || cp == 'J') return Action::FocusWindowDown;
            }
            return Action::None;
        }
    
        [[nodiscard]] constexpr Action mapCtrlCopy(const Mode mode) noexcept
        {
            if (mode == Mode::Visual) return Action::VisualYank;
            if (mode == Mode::Normal || mode == Mode::Insert) return Action::YankLine;
            return Action::None;
        }
    }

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

    MultiCommand Input::parse(std::string_view& sequence, Mode mode) noexcept
    {
        if (sequence.empty())
        {
            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }

        // 0. Bracketed Paste Mode (\033[200~ ... \033[201~)
        if (sequence.starts_with("\033[200~"))
        {
            sequence.remove_prefix(6ULL);
            m_inBracketedPaste = true;
            resetState();
            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }
        if (sequence.starts_with("\033[201~"))
        {
            sequence.remove_prefix(6ULL);
            m_inBracketedPaste = false;
            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }

        if (m_inBracketedPaste)
        {
            // Ignore pasted text outside Insert mode so it never executes accidental Normal/Visual commands
            if (mode != Mode::Insert)
            {
                sequence.remove_prefix(1ULL);
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }

            if (sequence.starts_with("\r\n"))
            {
                sequence.remove_prefix(2ULL);
                return finalizeCommand(Action::InsertNewline, 0);
            }
            if (sequence.starts_with('\r') || sequence.starts_with('\n'))
            {
                sequence.remove_prefix(1ULL);
                return finalizeCommand(Action::InsertNewline, 0);
            }
            if (sequence.starts_with('\t'))
            {
                sequence.remove_prefix(1ULL);
                return finalizeCommand(Action::InsertChar, U'\t');
            }

            utf8proc_int32_t cp{ 0 };
            const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(sequence.data()) };
            const auto bytesRead{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(sequence.size()), &cp) };
            if (bytesRead <= 0)
            {
                sequence.remove_prefix(1ULL);
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
            sequence.remove_prefix(static_cast<size_t>(bytesRead));

            if (cp >= 32 && cp != 127)
            {
                return finalizeCommand(Action::InsertChar, static_cast<char32_t>(cp));
            }
            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }

        // 1. Extended Keyboard Protocols (Kitty CSI-u & xterm modifyOtherKeys)
        KittyKey k{};
        size_t extConsumed{ 0ULL };
        const bool isExtendedCsi{ parseExtendedKeyCsi(sequence, k, extConsumed) };

        if (isExtendedCsi)
        {
            sequence.remove_prefix(extConsumed);

            const uint32_t mods = (k.modifiers > 0U) ? (k.modifiers - 1U) : 0U;
            const bool isShift = (mods & 1U) != 0U;
            const bool isAlt   = (mods & 2U) != 0U;
            const bool isCtrl  = (mods & 4U) != 0U;

            if ((isCtrl || isAlt) && !(isCtrl && isAlt))
            {
                // Uppercase ASCII codepoint with Ctrl also implies Shift in Kitty CSI-u
                const bool effectiveShift = isShift || (k.codepoint >= 'A' && k.codepoint <= 'Z');
                const Action dirAction = mapCtrlDirection(k.codepoint, effectiveShift);
                if (dirAction != Action::None)
                {
                    return finalizeCommand(dirAction, 0);
                }

                // Ctrl+c (without Shift/Alt) -> Copy selection (Visual) or current line (Normal/Insert)
                if (isCtrl && !effectiveShift && k.codepoint == 'c')
                {
                    const Action copyAction{ mapCtrlCopy(mode) };
                    if (copyAction != Action::None)
                    {
                        return finalizeCommand(copyAction, 0);
                    }
                }
            }

            switch (k.codepoint)
            {
                case 27: // Escape
                    return finalizeCommand(Action::Escape, 0);

                case 10:
                case 13: // Enter
                    return (mode == Mode::Insert) 
						? finalizeCommand(Action::InsertNewline, 0)
                        : finalizeCommand(Action::Enter, 0);

                case 8:
                case 127: // Backspace
                    return (mode == Mode::Insert) 
						? finalizeCommand(Action::InsertBackspace, 0)
                        : MultiCommand{ Action::None, Operator::None, 1U, 0 };

                case 57349: // Delete Key (Kitty PUA)
                    return finalizeCommand(Action::InsertDelete, 0);

                case 9: // Tab
                    return (mode == Mode::Insert) 
						? finalizeCommand(Action::InsertChar, U'\t')
                    	: MultiCommand{ Action::None, Operator::None, 1U, 0 };

                default:
                    // Ignore Kitty functional/modifier keys (PUA range 57344..63743)
                    if (k.codepoint >= 57344U && k.codepoint <= 63743U)
                    {
                        return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                    }
                    // Do not leak unbound Ctrl/Alt combinations as plain characters
                    if (isCtrl || isAlt)
                    {
                        resetState();
                        return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                    }
                    break;
            }
        }

        // 2. Standard CSI Escape Sequences (\033[...) — Windows VT & POSIX
        if (!isExtendedCsi && sequence.starts_with("\033["))
        {
            const size_t csiLen{ measureCsiSequence(sequence) };
            if (csiLen > 0ULL)
            {
                const std::string_view csi{ sequence.substr(0ULL, csiLen) };
                sequence.remove_prefix(csiLen);

                const char finalByte{ csi.back() };

                // Arrow keys (\033[A..D and modified \033[1;<mod>A..D)
                if (finalByte == 'A') return finalizeCommand(Action::MoveUp, 0);
                if (finalByte == 'B') return finalizeCommand(Action::MoveDown, 0);
                if (finalByte == 'C') return finalizeCommand(Action::MoveRight, 0);
                if (finalByte == 'D') return finalizeCommand(Action::MoveLeft, 0);

                // Home / End (\033[H, \033[F, \033[1~, \033[4~, \033[7~, \033[8~)
                if (finalByte == 'H' || csi == "\033[1~" || csi == "\033[7~")
                {
                    return finalizeCommand(Action::LineStart, 0);
                }
                if (finalByte == 'F' || csi == "\033[4~" || csi == "\033[8~")
                {
                    return finalizeCommand(Action::LineEnd, 0);
                }

                // Physical Delete (\033[3~ or \033[3;<mod>~)
                if (finalByte == '~' && (csi == "\033[3~" || csi.starts_with("\033[3;")))
                {
                    return finalizeCommand(Action::InsertDelete, 0);
                }

                // Ignore Focus In/Out (\033[I, \033[O) and any other unhandled CSI sequences
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // 3. SS3 Sequences (\033O...) — Windows Console VT & Application Cursor Mode
        if (!isExtendedCsi && sequence.size() >= 3ULL && sequence.starts_with("\033O"))
        {
            const char code{ sequence[2] };
            sequence.remove_prefix(3ULL);

            if (code == 'A') return finalizeCommand(Action::MoveUp, 0);
            if (code == 'B') return finalizeCommand(Action::MoveDown, 0);
            if (code == 'C') return finalizeCommand(Action::MoveRight, 0);
            if (code == 'D') return finalizeCommand(Action::MoveLeft, 0);
            if (code == 'H') return finalizeCommand(Action::LineStart, 0);
            if (code == 'F') return finalizeCommand(Action::LineEnd, 0);

            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }

        // 4. Alt + Key Escape Sequences (\033<char>) — Window Focus Fallback (Normal/Menu mode)
        if (!isExtendedCsi && mode != Mode::Insert && sequence.size() >= 2ULL && sequence[0] == '\x1B')
        {
            const unsigned char nextByte{ static_cast<unsigned char>(sequence[1]) };
            if (nextByte != '[' && nextByte != 'O' && nextByte != '\x1B')
            {
                if (nextByte == 'h') { sequence.remove_prefix(2ULL); return finalizeCommand(Action::FocusWindowLeft, 0); }
                if (nextByte == 'l') { sequence.remove_prefix(2ULL); return finalizeCommand(Action::FocusWindowRight, 0); }
                if (nextByte == 'k') { sequence.remove_prefix(2ULL); return finalizeCommand(Action::FocusWindowUp, 0); }
                if (nextByte == 'j') { sequence.remove_prefix(2ULL); return finalizeCommand(Action::FocusWindowDown, 0); }

                // Plain Escape followed by an unbound character in the same read chunk
                sequence.remove_prefix(1ULL);
                return finalizeCommand(Action::Escape, 0);
            }
        }

        // 5. Raw Control Characters (Standard ASCII / Windows VT Input / POSIX Raw Mode)
        if (!isExtendedCsi)
        {
            if (sequence.starts_with("\r\n"))
            {
                sequence.remove_prefix(2ULL);
                return (mode == Mode::Insert) 
                	? finalizeCommand(Action::InsertNewline, 0)
                    : finalizeCommand(Action::Enter, 0);
            }
            if (sequence.starts_with('\r'))
            {
                sequence.remove_prefix(1ULL);
                return (mode == Mode::Insert) 
                	? finalizeCommand(Action::InsertNewline, 0)
                    : finalizeCommand(Action::Enter, 0);
            }
            if (sequence.starts_with('\n'))
            {
                sequence.remove_prefix(1ULL);
                // In raw mode: '\n' (0x0A) is Ctrl+J in Normal/Menu mode, or newline in Insert mode
                return (mode == Mode::Insert) 
                	? finalizeCommand(Action::InsertNewline, 0)
                    : finalizeCommand(Action::FocusWindowDown, 0);
            }
            if (sequence.starts_with('\x1B'))
            {
                sequence.remove_prefix(1ULL);
                return finalizeCommand(Action::Escape, 0);
            }
            if (sequence.starts_with('\x03')) // Ctrl+C
            {
                sequence.remove_prefix(1ULL);
                const Action copyAction{ mapCtrlCopy(mode) };
                return (copyAction != Action::None)
                    ? finalizeCommand(copyAction, 0)
                    : MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
            if (sequence.starts_with('\x08')) // Ctrl+H / Backspace
            {
                sequence.remove_prefix(1ULL);
                return (mode == Mode::Insert) 
                	? finalizeCommand(Action::InsertBackspace, 0)
                    : finalizeCommand(Action::FocusWindowLeft, 0);
            }
            if (sequence.starts_with('\x0B')) // Ctrl+K
            {
                sequence.remove_prefix(1ULL);
                return (mode == Mode::Insert) 
                	? MultiCommand{ Action::None, Operator::None, 1U, 0 }
                    : finalizeCommand(Action::FocusWindowUp, 0);
            }
            if (sequence.starts_with('\x0C')) // Ctrl+L
            {
                sequence.remove_prefix(1ULL);
                return (mode == Mode::Insert) 
                	? MultiCommand{ Action::None, Operator::None, 1U, 0 }
                    : finalizeCommand(Action::FocusWindowRight, 0);
            }
        }

        // --- INSERT MODE ---
        if (mode == Mode::Insert)
        {
            if (!isExtendedCsi)
            {
                if (sequence.starts_with('\x7F'))
                {
                    sequence.remove_prefix(1ULL);
                    return finalizeCommand(Action::InsertBackspace, 0);
                }
                if (sequence.starts_with('\t'))
                {
                    sequence.remove_prefix(1ULL);
                    return finalizeCommand(Action::InsertChar, U'\t');
                }
            }

            utf8proc_int32_t cp{ 0 };
            if (isExtendedCsi)
            {
                cp = static_cast<utf8proc_int32_t>(k.codepoint);
            }
            else
            {
                const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(sequence.data()) };
                const auto bytesRead{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(sequence.size()), &cp) };
                if (bytesRead <= 0)
                {
                    sequence.remove_prefix(1ULL);
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                }
                sequence.remove_prefix(static_cast<size_t>(bytesRead));
            }

            if (cp == 10 || cp == 13)
            {
                return finalizeCommand(Action::InsertNewline, 0);
            }
            if (cp == 27)
            {
                return finalizeCommand(Action::Escape, 0);
            }
            if (cp >= 32 && cp != 127)
            {
                return finalizeCommand(Action::InsertChar, static_cast<char32_t>(cp));
            }
            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }

        // --- NORMAL / VISUAL / MULTICURSOR / MENU MODE ---
        utf8proc_int32_t cp{ 0 };
        if (isExtendedCsi)
        {
            cp = static_cast<utf8proc_int32_t>(k.codepoint);
        }
        else
        {
            const auto* ptr{ reinterpret_cast<const utf8proc_uint8_t*>(sequence.data()) };
            const auto bytesRead{ utf8proc_iterate(ptr, static_cast<utf8proc_ssize_t>(sequence.size()), &cp) };
            if (bytesRead <= 0)
            {
                sequence.remove_prefix(1ULL);
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
            sequence.remove_prefix(static_cast<size_t>(bytesRead));
        }

        // Escape cancels pending operators and numeric prefixes
        if (cp == 27)
        {
            return finalizeCommand(Action::Escape, 0);
        }

        // Consolidated character search payloads
        if (m_state == InputState::PendingFindCharFwd)
        {
            return finalizeCommand(Action::FindCharForward, static_cast<char32_t>(cp));
        }
        if (m_state == InputState::PendingFindCharBwd)
        {
            return finalizeCommand(Action::FindCharBackward, static_cast<char32_t>(cp));
        }

        // --- Leader Sequences (Space + ...) ---
        if (m_state == InputState::PendingLeader)
        {
            switch (cp)
            {
                case ';':
                    m_state = InputState::PendingLeaderGlobal;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                case 'w':
                    m_state = InputState::PendingLeaderWindow;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                case 'r':
                    m_state = InputState::PendingLeaderReplace;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                case 'm':
                    m_state = InputState::PendingLeaderAgent;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                case '.': return finalizeCommand(Action::SelectMacro, 0);
                case 'g': return finalizeCommand(Action::TopFile, 0);
                case 'G': return finalizeCommand(Action::BottomFile, 0);
                case 't': return finalizeCommand(Action::SelectTag, 0);
                case 'u': return finalizeCommand(Action::HistoryMenu, 0);
                case 'h': return finalizeCommand(Action::ShowSymbolInfo, 0);
                case 'H': return finalizeCommand(Action::ShowDiagnostics, 0);
                case 's':
                    m_state = InputState::PendingLeaderSearch;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // --- Global Sub-Leader (Space + ; + ...) ---
        if (m_state == InputState::PendingLeaderGlobal)
        {
            switch (cp)
            {
                case 'q': return finalizeCommand(Action::Quit, 0);
                case 'n': return finalizeCommand(Action::NewFile, 0);
                case 'r': return finalizeCommand(Action::RequestLease, 0);
                case 'R': return finalizeCommand(Action::ReleaseLease, 0);
                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // --- Window Sub-Leader (Space + w + ...) ---
        if (m_state == InputState::PendingLeaderWindow)
        {
            switch (cp)
            {
                case 'v': return finalizeCommand(Action::WindowSplitVertical, 0);
                case 'h': return finalizeCommand(Action::WindowSplitHorizontal, 0);
                case 'c': return finalizeCommand(Action::WindowClose, 0);
                case 'b': return finalizeCommand(Action::BufferClose, 0);
                case 'n': return finalizeCommand(Action::WorkspaceCreate, 0);
                case 'N': return finalizeCommand(Action::WorkspaceDelete, 0);
                case 'r': return finalizeCommand(Action::WorkspaceRename, 0);
                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // --- Search Sub-Leader (Space + s + ...) ---
        if (m_state == InputState::PendingLeaderSearch)
        {
            switch (cp)
            {
                case 's': return finalizeCommand(Action::SearchBuffer, 0);
                case 'f': return finalizeCommand(Action::FindFile, 0);
                case 'b': return finalizeCommand(Action::FindBuffer, 0);
                case 'a': return finalizeCommand(Action::FindContentFiles, 0);
                case 'c': return finalizeCommand(Action::FindContentBuffers, 0);
                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // --- Replace Sub-Leader (Space + r + ...) ---
        if (m_state == InputState::PendingLeaderReplace)
        {
            switch (cp)
            {
                case 'a': return finalizeCommand(Action::ReplaceInFiles, 0);
                case 'c': return finalizeCommand(Action::ReplaceInBuffers, 0);
                case 's': return finalizeCommand(Action::ReplaceInBuffer, 0);
                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // --- Agent Sub-Leader (Space + m + ...) ---
        if (m_state == InputState::PendingLeaderAgent)
        {
            switch (cp)
            {
                case 'a': return finalizeCommand(Action::AgentAsk, 0);
                case 'c': return finalizeCommand(Action::AgentComplete, 0);
                case 'g': return finalizeCommand(Action::AgentSpawn, 0);
                case 't': return finalizeCommand(Action::AgentTerminate, 0);
                case 'y': return finalizeCommand(Action::AgentConfirm, 0);
                case 'n': return finalizeCommand(Action::AgentDeny, 0);
                case 'r': return finalizeCommand(Action::AgentReviewPanel, 0);
                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // Numeric multiplier accumulator (Idle and PendingOperator)
        if (cp >= '0' && cp <= '9')
        {
            if (cp == '0' && !m_hasNumericPrefix)
            {
                return finalizeCommand(Action::LineStart, 0);
            }

            m_hasNumericPrefix = true;
            m_numericPrefix = (m_numericPrefix * 10U) + static_cast<uint32_t>(cp - '0');
            return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }

        // --- OPERATOR PENDING STATE ---
        if (m_state == InputState::PendingOperator)
        {
            if (cp == 'd' && m_pendingOperator == Operator::Delete)
            {
                return finalizeCommand(Action::DeleteLine, 0);
            }
            if (cp == 'y' && m_pendingOperator == Operator::Yank)
            {
                return finalizeCommand(Action::YankLine, 0);
            }

            switch (cp)
            {
                case 'w': return finalizeCommand(Action::WordStartNext, 0);
                case 'W': return finalizeCommand(Action::WordStartPrevious, 0);
                case 'e': return finalizeCommand(Action::WordEndNext, 0);
                case 'E': return finalizeCommand(Action::WordEndPrevious, 0);

                case 'h': return finalizeCommand(Action::MoveLeft, 0);
                case 'j': return finalizeCommand(Action::MoveDown, 0);
                case 'k': return finalizeCommand(Action::MoveUp, 0);
                case 'l': return finalizeCommand(Action::MoveRight, 0);

                case '$': return finalizeCommand(Action::LineEnd, 0);
                case '%': return finalizeCommand(Action::BlockEnd, 0);

                case 'f':
                    m_state = InputState::PendingFindCharFwd;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };

                case 'F':
                    m_state = InputState::PendingFindCharBwd;
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };

                default:
                    resetState();
                    return MultiCommand{ Action::None, Operator::None, 1U, 0 };
            }
        }

        // --- IDLE STATE BASE DISPATCH ---
        switch (cp)
        {
            case 10:
            case 13:
                return finalizeCommand(Action::Enter, 0);

            case ' ':
                m_state = InputState::PendingLeader;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'd':
                if (mode == Mode::Visual) return finalizeCommand(Action::VisualDelete, 0);
                m_pendingOperator = Operator::Delete;
                m_operatorCount = m_hasNumericPrefix ? (m_numericPrefix == 0U ? 1U : m_numericPrefix) : 1U;
                m_numericPrefix = 0U;
                m_hasNumericPrefix = false;
                m_state = InputState::PendingOperator;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'c':
                if (mode == Mode::Visual) return finalizeCommand(Action::VisualChange, 0);
                m_pendingOperator = Operator::ChangeForward;
                m_operatorCount = m_hasNumericPrefix ? (m_numericPrefix == 0U ? 1U : m_numericPrefix) : 1U;
                m_numericPrefix = 0U;
                m_hasNumericPrefix = false;
                m_state = InputState::PendingOperator;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'C':
                if (mode == Mode::Visual) return finalizeCommand(Action::VisualChange, 0);
                m_pendingOperator = Operator::ChangeBackward;
                m_operatorCount = m_hasNumericPrefix ? (m_numericPrefix == 0U ? 1U : m_numericPrefix) : 1U;
                m_numericPrefix = 0U;
                m_hasNumericPrefix = false;
                m_state = InputState::PendingOperator;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'y':
                if (mode == Mode::Visual) return finalizeCommand(Action::VisualYank, 0);
                m_pendingOperator = Operator::Yank;
                m_operatorCount = m_hasNumericPrefix ? (m_numericPrefix == 0U ? 1U : m_numericPrefix) : 1U;
                m_numericPrefix = 0U;
                m_hasNumericPrefix = false;
                m_state = InputState::PendingOperator;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'o':
                if (mode == Mode::Visual) return finalizeCommand(Action::VisualSwapAnchor, 0);
                resetState();
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'p': return finalizeCommand(Action::PasteAfter, 0);
            case 'P': return finalizeCommand(Action::PasteBefore, 0);

            case 'x': return finalizeCommand(Action::DeleteAtCursor, 0);
            case 'X': return finalizeCommand(Action::DeleteBehindCursor, 0);

            case 'u': return finalizeCommand(Action::Undo, 0);
            case 'U': return finalizeCommand(Action::Redo, 0);

            case 'i': return finalizeCommand(Action::InsertMode, 0);
            case 'a': return finalizeCommand(Action::InsertModeAppend, 0);
            case 'I': return finalizeCommand(Action::InsertModeLineStart, 0);
            case 'A': return finalizeCommand(Action::InsertModeNewLine, 0);
            case 'v': return finalizeCommand(Action::VisualMode, 0);
            case 'V': return finalizeCommand(Action::VisualLineMode, 0);

            case 'g': return finalizeCommand(Action::ToggleCursor, 0);
            case 'H': return finalizeCommand(Action::AddCursorLeft, 0);
            case 'J': return finalizeCommand(Action::AddCursorDown, 0);
            case 'K': return finalizeCommand(Action::AddCursorUp, 0);
            case 'L': return finalizeCommand(Action::AddCursorRight, 0);

            case 'h': return finalizeCommand(Action::MoveLeft, 0);
            case 'j': return finalizeCommand(Action::MoveDown, 0);
            case 'k': return finalizeCommand(Action::MoveUp, 0);
            case 'l': return finalizeCommand(Action::MoveRight, 0);

            case 'w': return finalizeCommand(Action::WordStartNext, 0);
            case 'W': return finalizeCommand(Action::WordStartPrevious, 0);
            case 'e': return finalizeCommand(Action::WordEndNext, 0);
            case 'E': return finalizeCommand(Action::WordEndPrevious, 0);

            case '$': return finalizeCommand(Action::LineEnd, 0);
            case '%': return finalizeCommand(Action::BlockEnd, 0);

            case 'f':
                m_state = InputState::PendingFindCharFwd;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'F':
                m_state = InputState::PendingFindCharBwd;
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case '.':
                if (m_hasNumericPrefix) return finalizeCommand(Action::ExecuteMacro, 0);
                return finalizeCommand(Action::RepeatLastAction, 0);

            case '>':
                if (m_hasNumericPrefix) return finalizeCommand(Action::StartNumberedMacroRecord, 0);
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case '/': return finalizeCommand(Action::SearchBuffer, 0);

            case 't':
                if (m_hasNumericPrefix) return finalizeCommand(Action::JumpToTag, 0);
                return finalizeCommand(Action::ToggleTag, 0);

            case 'T': return finalizeCommand(Action::UntagLine, 0);

            case 'b':
                if (mode == Mode::Menu) return finalizeCommand(Action::GraphPinB, 0);
                return finalizeCommand(Action::MultiCursorMode, 0);

            case 'r':
                if (mode == Mode::Menu) return finalizeCommand(Action::GraphReplay, 0);
                resetState();
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 'm':
                if (mode == Mode::Menu) return finalizeCommand(Action::GraphMerge, 0);
                resetState();
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            case 's':
                if (mode == Mode::Menu) return finalizeCommand(Action::GraphSplit, 0);
                resetState();
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };

            default:
                resetState();
                return MultiCommand{ Action::None, Operator::None, 1U, 0 };
        }
    }
}
