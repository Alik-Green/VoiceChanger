#include "ConsoleOutput.h"

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <cstdio>
#endif

namespace vc::console {

#if defined(_WIN32)

namespace {

HANDLE getOutputHandle()
{
    static HANDLE handle = []
    {
        HANDLE h = GetStdHandle (STD_OUTPUT_HANDLE);

        // A GUI-subsystem exe started from a console has no valid stdout unless
        // it was redirected; attach to the parent's console in that case.
        if (h == nullptr || h == INVALID_HANDLE_VALUE || GetFileType (h) == FILE_TYPE_UNKNOWN)
        {
            if (AttachConsole (ATTACH_PARENT_PROCESS))
                h = CreateFileW (L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, 0, nullptr);
            else
                h = INVALID_HANDLE_VALUE;
        }
        return h;
    }();

    return handle;
}

} // namespace

void write (const std::string& text)
{
    HANDLE h = getOutputHandle();
    if (h == nullptr || h == INVALID_HANDLE_VALUE)
        return;

    // Normalise to CRLF for consoles and Windows text files.
    std::string out;
    out.reserve (text.size() + text.size() / 16);
    for (char c : text)
    {
        if (c == '\n')
            out.push_back ('\r');
        out.push_back (c);
    }

    DWORD written = 0;
    WriteFile (h, out.data(), (DWORD) out.size(), &written, nullptr);
    FlushFileBuffers (h);
}

#else

void write (const std::string& text)
{
    std::fwrite (text.data(), 1, text.size(), stdout);
    std::fflush (stdout);
}

#endif

} // namespace vc::console
