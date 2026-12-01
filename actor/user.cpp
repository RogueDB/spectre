#include "actor/user.h"

#include <algorithm>
#include <cstring>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#endif

namespace rogue
{
    namespace
    {
        [[nodiscard]] size_t findLineStartByte(const GapBuffer& data, const uint32_t targetLine) noexcept
        {
            const size_t totalBytes{ data.logicalSize() };
            if (totalBytes == 0ULL || targetLine <= 1U) return 0ULL;

            uint32_t currentLine{ 1U };
            size_t idx{ 0ULL };
            while (idx < totalBytes && currentLine < targetLine)
            {
                if (data[idx] == '\n') ++currentLine;
                ++idx;
            }
            return idx;
        }

        [[nodiscard]] uint32_t computeLineNumberAtOffset(const GapBuffer& data, const size_t offset) noexcept
        {
            const size_t clamped{ std::min(offset, data.logicalSize()) };
            uint32_t lineNumber{ 1U };
            for (size_t i{ 0ULL }; i < clamped; ++i)
            {
                if (data[i] == '\n') ++lineNumber;
            }
            return lineNumber;
        }

        [[nodiscard]] size_t findLineStartAtOffset(const GapBuffer& data, const size_t offset) noexcept
        {
            size_t lineStart{ std::min(offset, data.logicalSize()) };
            while (lineStart > 0ULL && data[lineStart - 1ULL] != '\n')
            {
                --lineStart;
            }
            return lineStart;
        }
    }

    // --- BufferHistory ---

    void BufferHistory::push(EditRecord record)
    {
        m_undoStack.push_back(std::move(record));
        m_redoStack.clear();
    }

    bool BufferHistory::undo(Buffer& buffer, size_t& cursorByteOffset)
    {
        if (m_undoStack.empty()) return false;

        EditRecord rec{ std::move(m_undoStack.back()) };
        m_undoStack.pop_back();

        if (!rec.m_insertedText.empty())
        {
            buffer.m_data.deleteBytes(rec.m_byteOffset, rec.m_byteOffset + rec.m_insertedText.size());
        }
        if (!rec.m_removedText.empty())
        {
            buffer.m_data.moveCursor(rec.m_byteOffset);
            buffer.m_data.insert(rec.m_removedText);
        }

        cursorByteOffset = std::min(rec.m_cursorBefore, buffer.m_data.logicalSize());
        buffer.m_data.moveCursor(cursorByteOffset);
        buffer.syncTaggedLinesWithText();
        buffer.markModified();

        m_redoStack.push_back(std::move(rec));
        return true;
    }

    bool BufferHistory::redo(Buffer& buffer, size_t& cursorByteOffset)
    {
        if (m_redoStack.empty()) return false;

        EditRecord rec{ std::move(m_redoStack.back()) };
        m_redoStack.pop_back();

        if (!rec.m_removedText.empty())
        {
            buffer.m_data.deleteBytes(rec.m_byteOffset, rec.m_byteOffset + rec.m_removedText.size());
        }
        if (!rec.m_insertedText.empty())
        {
            buffer.m_data.moveCursor(rec.m_byteOffset);
            buffer.m_data.insert(rec.m_insertedText);
        }

        cursorByteOffset = std::min(rec.m_cursorAfter, buffer.m_data.logicalSize());
        buffer.m_data.moveCursor(cursorByteOffset);
        buffer.syncTaggedLinesWithText();
        buffer.markModified();

        m_undoStack.push_back(std::move(rec));
        return true;
    }

    void BufferHistory::clear() noexcept
    {
        m_undoStack.clear();
        m_redoStack.clear();
    }

    void MacroBank::startRecording(const uint32_t slot) noexcept
    {
        m_activeSlot = slot % static_cast<uint32_t>(kSlotCount);
        m_registers[m_activeSlot].clear();
        m_isRecording = true;
    }

    void MacroBank::stopRecording() noexcept
    {
        m_isRecording = false;
    }

    void MacroBank::recordCommand(const MultiCommand& command)
    {
        if (m_isRecording)
        {
            m_registers[m_activeSlot].push_back(command);
        }
    }

    void MacroBank::toggleRecording(const uint32_t slot) noexcept
    {
        const uint32_t normalized{ slot % static_cast<uint32_t>(kSlotCount) };
        if (m_isRecording && m_activeSlot == normalized)
        {
            stopRecording();
        }
        else
        {
            startRecording(normalized);
        }
    }

    const std::vector<MultiCommand>& MacroBank::getSlot(const uint32_t slot) const noexcept
    {
        return m_registers[slot % static_cast<uint32_t>(kSlotCount)];
    }

    void User::toggleTag(Buffer& buffer, const size_t cursorByteOffset)
    {
        buffer.syncTaggedLinesWithText();

        const size_t lineStart{ findLineStartAtOffset(buffer.m_data, cursorByteOffset) };
        const uint32_t lineNumber{ computeLineNumberAtOffset(buffer.m_data, lineStart) };

        auto it = std::find_if(m_tags.begin(), m_tags.end(),
            [&buffer, lineStart, lineNumber](const Tag& tag) {
                return tag.m_buffer == &buffer && (tag.m_line == lineNumber || tag.m_byteOffset == lineStart);
            });

        if (it == m_tags.end())
        {
            m_tags.push_back(Tag{ &buffer, buffer.m_filePath, lineStart, lineNumber });
            buffer.setLineTagged(lineNumber, true);
        }
        else
        {
            m_tags.erase(it);
            buffer.setLineTagged(lineNumber, false);
        }
    }

    void User::untagLine(Buffer& buffer, const size_t cursorByteOffset)
    {
        buffer.syncTaggedLinesWithText();

        const size_t lineStart{ findLineStartAtOffset(buffer.m_data, cursorByteOffset) };
        const uint32_t lineNumber{ computeLineNumberAtOffset(buffer.m_data, lineStart) };

        const size_t removed{ std::erase_if(m_tags,
            [&buffer, lineStart, lineNumber](const Tag& tag) {
                return tag.m_buffer == &buffer && (tag.m_line == lineNumber || tag.m_byteOffset == lineStart);
            }) };

        if (removed > 0ULL || buffer.isLineTagged(lineNumber))
        {
            buffer.setLineTagged(lineNumber, false);
        }
    }

    void User::syncTagsWithBuffers(const std::vector<Buffer*>& openBuffers, const Buffer* defaultBuffer)
    {
        for (Buffer* b : openBuffers)
        {
            if (b) b->syncTaggedLinesWithText();
        }

        if (m_tags.empty()) return;

        std::erase_if(m_tags, [&](Tag& tag) {
            if (!tag.m_buffer) return true;

            bool bufferAlive{ tag.m_buffer == defaultBuffer };
            if (!bufferAlive)
            {
                for (const Buffer* b : openBuffers)
                {
                    if (b == tag.m_buffer)
                    {
                        bufferAlive = true;
                        break;
                    }
                }
            }

            if (!bufferAlive)
            {
                if (!tag.m_filePath.empty() && tag.m_filePath != "[No Name]")
                {
                    tag.m_buffer = nullptr;
                    return false;
                }
                return true;
            }

            if (!tag.m_buffer->m_filePath.empty())
            {
                tag.m_filePath = tag.m_buffer->m_filePath;
            }

            const auto& taggedLines = tag.m_buffer->m_taggedLines;
            if (std::binary_search(taggedLines.begin(), taggedLines.end(), tag.m_line))
            {
                tag.m_byteOffset = findLineStartByte(tag.m_buffer->m_data, tag.m_line);
                return false;
            }

            if (taggedLines.empty()) return true;

            const auto it{ std::lower_bound(taggedLines.begin(), taggedLines.end(), tag.m_line) };
            uint32_t bestLine{ 0U };
            if (it != taggedLines.end()) bestLine = *it;
            else if (it != taggedLines.begin()) bestLine = *std::prev(it);

            if (bestLine != 0U)
            {
                const uint32_t diff{ (bestLine > tag.m_line) ? (bestLine - tag.m_line) : (tag.m_line - bestLine) };
                if (diff <= 4U)
                {
                    tag.m_line = bestLine;
                    tag.m_byteOffset = findLineStartByte(tag.m_buffer->m_data, bestLine);
                    return false;
                }
            }

            return true;
        });

        std::vector<Tag> deduped;
        deduped.reserve(m_tags.size());
        for (Tag& tag : m_tags)
        {
            const bool duplicate = std::any_of(deduped.begin(), deduped.end(), [&tag](const Tag& existing) {
                return existing.m_buffer == tag.m_buffer &&
                       existing.m_filePath == tag.m_filePath &&
                       existing.m_line == tag.m_line;
            });
            if (!duplicate) deduped.push_back(std::move(tag));
        }
        m_tags = std::move(deduped);
    }

    const Tag* User::getTagSlot(const uint32_t oneBasedSlot) const noexcept
    {
        if (oneBasedSlot == 0U || oneBasedSlot > m_tags.size()) return nullptr;
        return &m_tags[oneBasedSlot - 1U];
    }

    void User::recordEdit(const Buffer& buffer, EditRecord record)
    {
        m_history[&buffer].push(std::move(record));
    }

    bool User::undo(Buffer& buffer, size_t& cursorByteOffset)
    {
        const auto it{ m_history.find(&buffer) };
        if (it == m_history.end()) return false;
        return it->second.undo(buffer, cursorByteOffset);
    }

    bool User::redo(Buffer& buffer, size_t& cursorByteOffset)
    {
        const auto it{ m_history.find(&buffer) };
        if (it == m_history.end()) return false;
        return it->second.redo(buffer, cursorByteOffset);
    }

    void User::clearHistoryFor(const Buffer* buffer)
    {
        m_history.erase(buffer);
    }

    #ifndef _WIN32
        [[nodiscard]] std::string base64Encode(const std::string_view input)
        {
            static constexpr char kTable[]{
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
            };
            std::string out;
            out.reserve(((input.size() + 2ULL) / 3ULL) * 4ULL);

            size_t i{ 0ULL };
            while (i + 3ULL <= input.size())
            {
                const uint32_t triple{
                    (static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16U) |
                    (static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1ULL])) << 8U) |
                    static_cast<uint32_t>(static_cast<unsigned char>(input[i + 2ULL]))
                };
                out.push_back(kTable[(triple >> 18U) & 0x3FU]);
                out.push_back(kTable[(triple >> 12U) & 0x3FU]);
                out.push_back(kTable[(triple >> 6U) & 0x3FU]);
                out.push_back(kTable[triple & 0x3FU]);
                i += 3ULL;
            }

            const size_t rem{ input.size() - i };
            if (rem == 1ULL)
            {
                const uint32_t triple{ static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16U };
                out.push_back(kTable[(triple >> 18U) & 0x3FU]);
                out.push_back(kTable[(triple >> 12U) & 0x3FU]);
                out.push_back('=');
                out.push_back('=');
            }
            else if (rem == 2ULL)
            {
                const uint32_t triple{
                    (static_cast<uint32_t>(static_cast<unsigned char>(input[i])) << 16U) |
                    (static_cast<uint32_t>(static_cast<unsigned char>(input[i + 1ULL])) << 8U)
                };
                out.push_back(kTable[(triple >> 18U) & 0x3FU]);
                out.push_back(kTable[(triple >> 12U) & 0x3FU]);
                out.push_back(kTable[(triple >> 6U) & 0x3FU]);
                out.push_back('=');
            }
            return out;
        }

        [[nodiscard]] bool pipeToClipboardCmd(const char* cmd, const std::string_view text) noexcept
        {
            FILE* pipe{ ::popen(cmd, "w") };
            if (!pipe) return false;
            const size_t written{ std::fwrite(text.data(), 1ULL, text.size(), pipe) };
            const int rc{ ::pclose(pipe) };
            return (written == text.size()) && (rc == 0);
        }
#endif

    void User::copyToSystemClipboard(const std::string_view text) const noexcept
    {
        if (text.empty()) return;

#ifdef _WIN32
        // Normalize lone '\n' -> "\r\n" for Windows clipboard consumers
        std::string crlfText;
        crlfText.reserve(text.size() + 16ULL);
        for (size_t i{ 0ULL }; i < text.size(); ++i)
        {
            if (text[i] == '\n' && (i == 0ULL || text[i - 1ULL] != '\r'))
            {
                crlfText.push_back('\r');
            }
            crlfText.push_back(text[i]);
        }

        const int wideCount{ MultiByteToWideChar(
            CP_UTF8, 0, crlfText.data(), static_cast<int>(crlfText.size()), nullptr, 0) };
        if (wideCount <= 0) return;

        // Retry briefly in case Windows Clipboard History service momentarily holds the lock
        bool opened{ false };
        for (int attempt{ 0 }; attempt < 5; ++attempt)
        {
            if (OpenClipboard(nullptr))
            {
                opened = true;
                break;
            }
            Sleep(2);
        }
        if (!opened) return;

        EmptyClipboard();
        const SIZE_T byteCount{ static_cast<SIZE_T>(wideCount + 1) * sizeof(wchar_t) };
        HGLOBAL hMem{ GlobalAlloc(GMEM_MOVEABLE, byteCount) };
        if (hMem)
        {
            auto* dst{ static_cast<wchar_t*>(GlobalLock(hMem)) };
            if (dst)
            {
                MultiByteToWideChar(
                    CP_UTF8, 0, crlfText.data(), static_cast<int>(crlfText.size()), dst, wideCount);
                dst[wideCount] = L'\0';
                GlobalUnlock(hMem);
                if (!SetClipboardData(CF_UNICODETEXT, hMem))
                {
                    GlobalFree(hMem);
                }
            }
            else
            {
                GlobalFree(hMem);
            }
        }
        CloseClipboard();
#else
        // Only touch terminal/OS clipboard when running interactively in a real TTY (avoids slowing down unit tests!)
        if (::isatty(STDOUT_FILENO) != 1) return;

        // 1. Emit OSC 52 clipboard sequence directly to the attached terminal (works over SSH, Wayland, X11)
        if (text.size() <= 74994ULL)
        {
            std::string osc52{ "\033]52;c;" };
            osc52.append(base64Encode(text));
            osc52.push_back('\007');

            size_t total{ 0ULL };
            while (total < osc52.size())
            {
                const ssize_t n{ ::write(STDOUT_FILENO, osc52.data() + total, osc52.size() - total) };
                if (n <= 0) break;
                total += static_cast<size_t>(n);
            }
        }

        // 2. Also populate native Wayland / X11 desktop clipboard if available (for terminals with OSC 52 disabled)
        if (std::getenv("WAYLAND_DISPLAY") != nullptr)
        {
            if (pipeToClipboardCmd("wl-copy 2>/dev/null", text)) return;
        }
        if (std::getenv("DISPLAY") != nullptr)
        {
            if (pipeToClipboardCmd("xclip -selection clipboard 2>/dev/null", text)) return;
            (void)pipeToClipboardCmd("xsel --clipboard --input 2>/dev/null", text);
        }
#endif
    }

    void User::yankSpan(const std::string_view text, const bool linewise)
    {
        m_yankRegister.m_text.assign(text.data(), text.size());
        m_yankRegister.m_linewise = linewise;
        copyToSystemClipboard(m_yankRegister.m_text);
    }
}
