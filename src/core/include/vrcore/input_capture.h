#pragma once

#include <windows.h>
#include <xinput.h>

#include <cstdint>
#include <string>

#include "vrcore/config.h"

namespace vrcore::input_capture {

// Takes the player's input away from a UE3 game while the mod uses it (the
// config menu is open, or another mod feature such as a free camera captures
// it), and hands it to the mod:
//  - gamepad: the XInputGetState hook (vrcore/gamepad.h) gives the game a
//    neutral pad (SwallowPad); the mod reads the real one with
//    gamepad::ReadPad.
//  - keyboard/mouse: the viewport client's InputKey / InputAxis (vtable slots
//    from Options, of the client at FViewport+0x1C) swallow every event except
//    key releases (so held keys don't stick); mouse movement, buttons and
//    wheel are recorded for the mod.
// Also detects the menu toggle: [Menu] ToggleKey (F6) or the PadToggle combo
// (both stick clicks; the combo stays hidden from the game until released).

struct Options {
  // FViewportClient vtable byte offsets of InputKey(viewport, controllerId,
  // FName key, event, amount, bGamepad) and InputAxis(viewport, controllerId,
  // FName key, delta, deltaTime, bGamepad); both return UBOOL consumed.
  // Remember Me's UE3: 0x14 / 0x1C; Enslaved's (older): 0x10 / 0x18.
  uint32_t inputKeySlot = 0x14;
  uint32_t inputAxisSlot = 0x1C;
  // FViewport (CalcSceneView's argument) -> its FViewportClient interface.
  uint32_t viewportClient = 0x1C;
  // INI section read for ToggleKey / PadToggle when [Menu] has none (older
  // configs); null = none.
  const char* legacySection = nullptr;
};

void Configure(const vrcore::Config& config, const Options& options);
// FName text lookup for the input hooks ("" until reflection is mapped).
void SetNameLookup(std::string (*nameOf)(int32_t index));
// FViewport* (CalcSceneView's argument): hooks the viewport client once.
void InstallInputHooks(void* viewport);
bool InputHooked();

// Presenting thread, once per frame (also when no world is rendered): key /
// pad-combo toggle of the menu.
void Poll();

bool MenuOpen();
void SetMenuOpen(bool open);
// A mod feature other than the menu wants the input (e.g. a free camera:
// while the menu is closed it gets the mouse and pad).
void SetModCapture(bool active);
bool Capturing();

// From the XInputGetState hook: true if the game should see a neutral pad.
bool SwallowPad(const XINPUT_GAMEPAD& pad);

// Recorded mouse input while capturing (any thread). Take* returns and resets.
float TakeMouseX();
float TakeMouseY();
float TakeWheel();  // notches, + = up
bool MouseButton(int index);  // 0 left, 1 right
void ClearMouse();

// The game window has focus (keyboard polling with GetAsyncKeyState).
bool GameWindowFocused();

int ToggleKey();
WORD PadToggle();

}  // namespace vrcore::input_capture
