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
//   fixed: thumbsticks -> sticks, triggers -> LT/RT, left trackpad press at
//   the edges -> D-pad, Touch menu -> Start;
//   per game (Mapping) and per INI ([Input] LeftA=Y, ...): the face buttons,
//   grips, stick clicks, right trackpad press and left trackpad centre press.

// The VR controller inputs that act as one Xbox button each.
enum class Source { LeftA, LeftB, RightA, RightB, LeftGrip, RightGrip, LeftStick, RightStick, RightPad, LeftPadCentre, Count };

// XINPUT_GAMEPAD_* button per Source (0: none).
struct Mapping {
  WORD button[static_cast<int>(Source::Count)];
};

// right A/B -> A/B, left A/B -> X/Y, grips -> LB/RB, stick clicks -> LS/RS,
// right trackpad press -> Start, left trackpad centre press -> Back.
Mapping DefaultMapping();

// `compositor`: null = no VR controllers (the pad is only read and hidden).
// `mapping`: the game's layout; [Input] keys named after the Source
// (LeftA, RightGrip, LeftPadCentre, ...) override it with A, B, X, Y, LB, RB,
// LS, RS, Start, Back, Up, Down, Left, Right or None.
void Configure(const vrcore::Config& config, vrcore::Compositor* compositor, const Mapping& mapping = DefaultMapping());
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
