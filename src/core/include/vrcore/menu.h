#pragma once

#include <d3d9.h>

#include <vector>

#include "vrcore/compositor.h"
#include "vrcore/config.h"

namespace vrcore::menu {

// In-game config menu (Dear ImGui). Opened and closed with [Menu] ToggleKey
// (F6) or both stick clicks (vrcore/input_capture.h); the game gets no input
// while it's open. Rendered on the presenting thread into a transparent
// texture, shown on its own panel in VR (placed in front of the head when it
// opens) and drawn into the game window.
//
// Input: mouse (a cursor moved by the swallowed mouse movement), keyboard
// arrows/Enter/Escape, gamepad D-pad/A/B (VR controllers as the pad: left
// trackpad edges, A, B), and in VR a laser from either controller's aim
// pose: point at the panel, trigger clicks, thumbstick scrolls.
//
// The game supplies the tabs; vrcore adds the Save / Close footer and has
// helpers for the parts every game shares (VR panels, cursor speed). Settings
// apply live; "Save" writes them to the INI: [Menu] CursorSpeed, the
// compositor's panel settings, then the game's own (Options::save).

struct Tab {
  const char* name;
  void (*draw)();
};

// How the menu is drawn into the game window.
enum class WindowDraw {
  // At its own size (1280x960), centred: for a backbuffer the window's size.
  Native,
  // Scaled to ~80% of the backbuffer's height: for a backbuffer much larger
  // than the window (the VR render size, shown scaled into the window).
  Scaled,
};

struct Options {
  const char* title = "VR";                  // the menu window's title
  vrcore::Compositor* compositor = nullptr;  // null without VR
  std::vector<Tab> tabs;
  // Writes the game's settings to the INI (Save button).
  void (*save)(const vrcore::Config& config) = nullptr;
  float cursorSpeed = 20.0f;  // [Menu] CursorSpeed default: menu pixels per mouse count
  WindowDraw windowDraw = WindowDraw::Native;
  // The VR panel helpers offer (and Save writes) [VR] UiPullInX / UiPullInY
  // (vrcore::scene_tap::SetUiPullIn; full-frame UI layouts).
  bool uiPullIn = false;
};

// `config`: the INI (Save writes there; also its file name in the status).
void Configure(const vrcore::Config& config, const Options& options);

// Presenting thread, before the compositor: polls input and renders the menu if
// it's open. Returns the menu texture for the compositor (owned by the menu,
// valid until the next call) or null.
IDirect3DTexture9* Render(IDirect3DDevice9* device);
// Presenting thread, after the compositor (and a game's own window mirror):
// draws the menu rendered this frame into the game window.
void DrawToWindow(IDirect3DDevice9* device);

// Before a device Reset (D3DPOOL_DEFAULT resources must be released).
void ReleaseDeviceResources();
// Hot reload: ReleaseDeviceResources, and the ImGui backend and context too.
void Shutdown();

// --- For the game's tabs (presenting thread, inside Tab::draw) ---------------
// The compositor from Options (null without VR).
vrcore::Compositor* Compositor();
// Tooltip for the item just drawn.
void Help(const char* text);
// A message in the footer for a few seconds.
void Status(const char* text);
// "Recenter view" button (F8 hint). Needs a compositor.
void RecenterButton();
// The compositor's panel placement: HUD, flat panel, menu (and the HUD
// pull-in with Options::uiPullIn). Needs a compositor.
void PanelSettings();
// The menu's own cursor speed slider ([Menu] CursorSpeed).
void CursorSpeedSlider();

}  // namespace vrcore::menu
