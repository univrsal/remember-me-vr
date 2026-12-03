#pragma once

#include <windows.h>
#include <xinput.h>

#include "vrcore/compositor.h"
#include "vrcore/config.h"

namespace vrcore::gamepad {

// Player 0's Xbox controller, for games that read it through xinput1_3
// (XInputGetState / XInputSetState, imported by ordinal 2 / 3). Hooked so
// that:
//  - the mod can read the real pad (ReadPad) while the game gets a neutral one
//    (input_capture::SwallowPad: config menu open, free camera, ...);
//  - with a compositor and [Input] VRControllers, the VR controllers are
//    player 0's input, merged with a real gamepad if one is connected; player
//    0 is reported as connected from the start, and rumble goes to the
//    controllers' haptics.
// The packet number the game sees changes whenever what it sees changes.
//
// VR controller mapping (Index; Touch analogous: X/Y/A/B, menu = Start):
//   thumbsticks (+click) -> sticks (+LS/RS), triggers -> LT/RT,
//   grips -> LB/RB, right A/B -> A/B, left A/B -> X/Y,
//   right trackpad press -> Start, left trackpad press: centre -> Back,
//   edges -> D-pad.

// `compositor`: null = no VR controllers (the pad is only read and hidden).
void Configure(const vrcore::Config& config, vrcore::Compositor* compositor);
// early: from DllMain (xinput1_3 must already be loaded: the game imports it;
// no LoadLibrary there); otherwise loads it if needed. Installs once.
void Install(bool early);
// Player 0's pad as the game would get it without the mod's capture (VR
// controllers merged with a real pad). False if none / not installed.
bool ReadPad(XINPUT_GAMEPAD& pad);
// The VR controllers act as player 0's pad (configured with a compositor and
// [Input] VRControllers).
bool VrControllers();
// Called on the game's player-0 polls, before the real XInputGetState, while
// VrControllers(): e.g. to register the pad with the game's own device list
// when it only knows pads its DirectInput enumeration found.
void SetPollCallback(void (*callback)());

}  // namespace vrcore::gamepad
