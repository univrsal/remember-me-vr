#pragma once

#include <windows.h>
#include <xinput.h>

namespace ens::pad {

// The game reads Xbox controllers through xinput1_3's XInputGetState
// (imported by ordinal 2). Hooked so the mod's config menu can read player
// 0's pad while the game gets a neutral one (input_capture::SwallowPad).
//
// early: from DllMain (xinput1_3 must already be loaded: the game imports it;
// no LoadLibrary there); otherwise loads it if needed. Installs once.
void Install(bool early);
// Player 0's real pad. False if none is connected or the hook isn't installed.
bool ReadPad(XINPUT_GAMEPAD& pad);

}  // namespace ens::pad
