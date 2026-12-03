#pragma once

#include <cstdint>

#include "vrcore/config.h"

namespace ens::window {

// Starts the game windowed at [Window] Width x Height.
//
// Enslaved's PC port is fullscreen-only: UGameEngine::Init (0x00864D00) passes
// a constant TRUE as Fullscreen to CreateViewportFrame (sized to the desktop
// with GetSystemMetrics) and to the follow-up Resize to [SystemSettings]
// ResX/ResY. The -windowed switch is parsed but its result discarded.
//
// So FWindowsViewport::Resize (0x0158ACE0, __thiscall: SizeX, SizeY,
// Fullscreen, PosX, PosY), which the viewport's constructor and every later
// size change go through, is hooked: a fullscreen request becomes a window of
// the configured size; windowed requests (e.g. dragging the window border) pass
// through unchanged.
//
// [Window] LockMouse: as in fullscreen, the cursor is confined to the window
// while it's in the foreground (FWindowsViewport::UpdateMouseLock 0x01588BD0
// only does that in a window when a capture flag is set) and the OS cursor is
// hidden after each windowed resize (the fullscreen path hides it). Under Wine
// it also sets DirectInput's MouseWarpOverride=force for Enslaved.exe, so the
// game's non-exclusive DirectInput mouse keeps getting motion at the edges.
//
// Call Configure and Install from Game::OnAttach: the viewport is created
// during engine init, and the exe has no SteamStub, so its code is final then.
void Configure(const vrcore::Config& config);
void Install(bool knownBuild);
// Once per frame (any thread): keeps the cursor confined while the game
// window is in the foreground ([Window] LockMouse).
void Tick();
// The configured window size ([Window] Width x Height), false if the game's
// own settings apply (Windowed=0).
bool ConfiguredSize(uint32_t& width, uint32_t& height);

// Config menu: [Window] settings, taking effect at the next start (the
// window is created during engine init), and writing them to the INI.
bool Enabled();
void SetEnabled(bool on);
uint32_t Width();
uint32_t Height();
void SetSize(uint32_t width, uint32_t height);
void Save(const vrcore::Config& config);

}  // namespace ens::window
