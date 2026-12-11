#ifndef PLATFORM_CLIPBOARD_H
#define PLATFORM_CLIPBOARD_H

#include <string_view>

namespace rogue
{
    bool setSystemClipboardText(std::string_view utf8Text) noexcept;
}

#endif // PLATFORM_CLIPBOARD_H