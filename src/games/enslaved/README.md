# Enslaved VR

VR mod for Enslaved: Odyssey to the West Premium Edition (Ninja Theory, 2013), Steam app 245280.

## Features

- Stereo rendering and head tracking at the headset's resolution, independent of the game window
- HUD, hints, subtitles and menus on their own floating panel; HUD elements in the screen corners are pulled into view
- Title cards and other 2D-only screens on a flat panel
- Runs in a window (the game itself is fullscreen-only), with the mouse locked to it for mouse look
- VR controllers as the game's gamepad, with a button layout for Enslaved (remappable in the INI); a real gamepad still works alongside
- Free camera (Camera tab of the config menu): fly the view around with mouse and keyboard, a gamepad or the VR controllers
- Config UI for most settings (panels, world size, render scale, HUD pull-in, free camera); in VR it's operated with a laser from either controller
- Turns off motion blur (can be switched back on)
- Skips the intro movies

### Hotkeys

| Key | Action |
|---|---|
| F6 (or both analog stick clicks) | Open/close the config menu |
| F7 | Log the next frame's draws (development) |
| F8 | Recenter the view |
| F9 | Dump the engine's object list (development) |
| F10 | Toggle the flat side-by-side test (development) |

Keys and all other options are in `EnslavedVR.ini`, which documents each of them.

### VR controller layout (Index)

| Controller | Game action (gamepad button) |
|---|---|
| Right A | Jump/climb (A) |
| Right B | Attack (X) |
| Right grip | Grab/counter (B) |
| Left A | Heavy attack (Y) |
| Left B | Distract (RB) |
| Left grip | Look at Trip (LB) |
| Left / right trigger | Aim (LT) / block (RT) |
| Sticks (+ click) | Move/camera (LS; RS = cloud) |
| Right trackpad press | Pause (Start) |
| Left trackpad press | Centre: Back (skip cutscene); edges: D-pad (Trip commands) |

Every button can be remapped in `EnslavedVR.ini` (`[Input]`).

## Install

1. Extract the release zip into the game's install folder (the one with `Binaries/`, `Engine/` and `MonkeyGame/`). It puts `dinput8.dll` and `EnslavedVR.ini` in `Binaries/Win32`.
2. Start SteamVR (or another OpenXR runtime) **before** the game.
3. **Linux/Proton:** set the launch option `WINEDLLOVERRIDES="dinput8=n,b" %command%` and create the one-time 32-bit OpenXR manifest, as for [Remember Me](../../../meta/docs/installing-linux.md#3-32-bit-openxr-runtime-manifest-once-per-user). **Windows** needs [DXVK](https://github.com/doitsujin/dxvk/releases)'s 32-bit `d3d9.dll` next to the game's exe.

## Known limitations

- The render scale only applies at the next start.
- HUD text has a fixed pixel size; the HUD panel is placed close (`UiDistance`, `UiWidth`) to keep it readable.

## Development

Research notes: [engine map](../../../meta/docs/enslaved-engine-map.md) (view setup, render size, UI, HUD, mouse). Building, testing and packaging are shared by all games: see the [main README](../../../README.md).
