#pragma once

#include "core/HotkeyBackend.h"

#include <memory>

namespace vc {

/** Windows: RegisterHotKey on a message-only window (create on the message
    thread) + GetAsyncKeyState. Elsewhere: a backend reporting "unsupported". */
std::unique_ptr<IHotkeyBackend> createPlatformHotkeyBackend();

} // namespace vc
