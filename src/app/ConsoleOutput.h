#pragma once

#include <string>

namespace vc::console {

/**
    Writes text to the process's stdout, even though VoiceChanger.exe is a
    Windows GUI-subsystem app (no console of its own).

    - If stdout is redirected (pipe/file, e.g. CI or `| more`), writes there.
    - Otherwise attaches to the parent console (cmd / PowerShell) if any.
    Used only by --version / --selftest / --help, never by the audio thread.
*/
void write (const std::string& text);

} // namespace vc::console
