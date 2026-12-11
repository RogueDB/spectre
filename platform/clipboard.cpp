#include "platform/clipboard.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdio>
#include <cstdlib>
#endif

namespace rogue
{
#ifdef _WIN32
    bool setSystemClipboardText(const std::string_view utf8Text) noexcept
    {
        if(utf8Text.empty()) return false;

        const int wideLen{ MultiByteToWideChar(
            CP_UTF8,
            0U,
            utf8Text.data(),
            static_cast<int>(utf8Text.size()),
            nullptr,
            0) };
        if(wideLen <= 0) return false;

        const size_t bytes{ (static_cast<size_t>(wideLen) + 1ULL) * sizeof(wchar_t) };
        HGLOBAL hMem{ GlobalAlloc(GMEM_MOVEABLE, bytes) };
        if(!hMem) return false;

        wchar_t* dst{ static_cast<wchar_t*>(GlobalLock(hMem)) };
        if(!dst)
        {
            GlobalFree(hMem);
            return false;
        }

        MultiByteToWideChar(CP_UTF8, 0U, utf8Text.data(), static_cast<int>(utf8Text.size()), dst, wideLen);
        dst[wideLen] = L'\0';

        GlobalUnlock(hMem);

        if(!OpenClipboard(nullptr))
        {
            GlobalFree(hMem);
            return false;
        }

        EmptyClipboard();
        if(!SetClipboardData(CF_UNICODETEXT, hMem))
        {
            CloseClipboard();
            GlobalFree(hMem);
            return false;
        }

        CloseClipboard();
        return true;
    }
#else
    static bool writePipeCommand(const char* cmd, const std::string_view text) noexcept
    {
        FILE* pipe{ popen(cmd, "w") };
        if(!pipe) return false;

        const size_t written{ std::fwrite(text.data(), 1ULL, text.size(), pipe) };
        const int rc{ pclose(pipe) };
        return written == text.size() && rc == 0;
    }

    bool setSystemClipboardText(const std::string_view utf8Text) noexcept
    {
        if(utf8Text.empty()) return false;

#ifdef __APPLE__
        return writePipeCommand("pbcopy 2>/dev/null", utf8Text);
#else
        // Redirect stdout/stderr to /dev/null so backgrounded clipboard daemons don't block pclose()
        if(std::getenv("WAYLAND_DISPLAY") != nullptr)
        {
            if(writePipeCommand("wl-copy >/dev/null 2>&1", utf8Text)) return true;
        }

        if(writePipeCommand("xclip -selection clipboard -in >/dev/null 2>&1", utf8Text)) return true;

        return writePipeCommand("xsel --clipboard --input >/dev/null 2>&1", utf8Text);
#endif
    }
#endif
}