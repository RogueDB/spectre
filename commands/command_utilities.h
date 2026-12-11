#ifndef MENUS_COMMAND_UTILITIES_H
#define MENUS_COMMAND_UTILITIES_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "actor/input.h"
#include "actor/user.h"
#include "document/buffer.h"
#include "view/menu_model.h"
#include "view/window.h"
#include "workspace/workspace.h"

namespace rogue
{
    [[nodiscard]] std::vector<char> encodeCommandMnemonic(const MultiCommand& cmd);
    [[nodiscard]] std::string formatMacroCommand(const MultiCommand& cmd);
    [[nodiscard]] bool isMacroControlAction(Action action) noexcept;

    void ensureDefaultHelpPopulated(Workspace& ws);
    void saveBufferViewport(Buffer& buf, const Window& win) noexcept;
    void finalizeCursorAndScroll(Buffer& buf, Window& win, bool updatePreferredCol = true);
    void recordIfRepeatable(User& user, const MultiCommand& cmd);

    // Dispatches a motion against an arbitrary (cursorOffset, preferredCol) pair
    bool tryDispatchMotionAt(
        Buffer& buf,
        size_t& cursorOffset,
        uint32_t& preferredCol,
        const MultiCommand& cmd,
        bool allowEnterAsDown,
        bool& outUpdatePreferredCol) noexcept;
    void dispatchMotionOnlyAt(
        Buffer& buf,
        size_t& cursorOffset,
        uint32_t& preferredCol,
        const MultiCommand& cmd) noexcept;

    // Returns true if cmd was a motion action; writes whether preferred column should update
    bool tryDispatchMotion(
        Buffer& buf,
        Window& win,
        const MultiCommand& cmd,
        bool allowEnterAsDown,
        bool& outUpdatePreferredCol) noexcept;
    bool tryDispatchMotionForMode(
        Buffer& buf,
        Window& win,
        Mode mode,
        const MultiCommand& cmd,
        bool allowEnterAsDown,
        bool& outUpdatePreferredCol) noexcept;
    void dispatchMotionOnly(Buffer& buf, Window& win, const MultiCommand& cmd) noexcept;

    // Applies Shift + H/J/K/L cursor placement / source-deletion step(s)
    bool applyAddCursorStep(
        Buffer& buf,
        Window& win,
        Action dirAction,
        uint32_t count,
        Mode mode);

    [[nodiscard]] bool stepMenuSelection(MenuModel& model, Action action) noexcept;
    void appendQueryCodepoint(std::string& targetQuery, char32_t cp);
    void backspaceQueryCodepoint(std::string& targetQuery) noexcept;

    void loadFileIntoBuffer(Buffer& buf, const std::string& path);
    void writeTextToDisk(const std::string& path, std::string_view text);
    void previewTargetPath(
        Workspace& ws,
        MenuModel& model,
        const std::string& targetPath,
        Buffer& scratchPreview);
}

#endif // MENUS_COMMAND_UTILITIES_H
