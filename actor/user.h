#ifndef ACTOR_USER_H
#define ACTOR_USER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "actor/input.h"
#include "document/buffer.h"

namespace rogue
{
    struct YankRegister
    {
        std::string m_text{};
        bool m_linewise{ false };
    };

    struct Tag
    {
        Buffer* m_buffer{ nullptr };
        std::string m_filePath{};
        size_t m_byteOffset{ 0ULL };
        uint32_t m_line{ 1U };
    };

    struct EditRecord
    {
        size_t m_byteOffset{ 0ULL };
        std::string m_removedText{};
        std::string m_insertedText{};
        size_t m_cursorBefore{ 0ULL };
        size_t m_cursorAfter{ 0ULL };
    };

    struct BufferHistory
    {
        std::vector<EditRecord> m_undoStack{};
        std::vector<EditRecord> m_redoStack{};

        void push(EditRecord record);
        [[nodiscard]] bool undo(Buffer& buffer, size_t& cursorByteOffset);
        [[nodiscard]] bool redo(Buffer& buffer, size_t& cursorByteOffset);
        void clear() noexcept;
    };

    struct MacroBank
    {
        static constexpr size_t kSlotCount{ 10ULL };

        std::array<std::vector<MultiCommand>, kSlotCount> m_registers{};
        bool m_isRecording{ false };
        uint32_t m_activeSlot{ 0U };
        MultiCommand m_lastAction{};

        void startRecording(uint32_t slot) noexcept;
        void stopRecording() noexcept;
        void toggleRecording(uint32_t slot) noexcept;
        void recordCommand(const MultiCommand& command);
        [[nodiscard]] const std::vector<MultiCommand>& getSlot(uint32_t slot) const noexcept;
    };

    class User
    {
    public:
        Input m_input{};
        Mode m_mode{ Mode::Normal };
        std::vector<Tag> m_tags{};
        MacroBank m_macros{};
        std::unordered_map<const Buffer*, BufferHistory> m_history{};
        
        YankRegister m_yankRegister{};

        // Tag operations
        void toggleTag(Buffer& buffer, size_t cursorByteOffset);
        void untagLine(Buffer& buffer, size_t cursorByteOffset);
        void syncTagsWithBuffers(const std::vector<Buffer*>& openBuffers, const Buffer* defaultBuffer = nullptr);
        [[nodiscard]] const Tag* getTagSlot(uint32_t oneBasedSlot) const noexcept;

        // Undo / Redo operations
        void recordEdit(const Buffer& buffer, EditRecord record);
        [[nodiscard]] bool undo(Buffer& buffer, size_t& cursorByteOffset);
        [[nodiscard]] bool redo(Buffer& buffer, size_t& cursorByteOffset);
        void clearHistoryFor(const Buffer* buffer);

        void yankSpan(std::string_view text, bool linewise);
        void copyToSystemClipboard(std::string_view text) const noexcept;
    };
}

#endif // ACTOR_USER_H
