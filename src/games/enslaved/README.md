# Enslaved VR

VR mod for Enslaved: Odyssey to the West Premium Edition (Ninja Theory, 2013), Steam app 245280. Early, but playable.

## Features

- Stereo rendering and head tracking at the headset's resolution, independent of the game window
- HUD, hints, subtitles and menus on their own floating panel; HUD elements in the screen corners are pulled into view
- Title cards and other 2D-only screens on a flat panel
- Runs in a window (the game itself is fullscreen-only), with the mouse locked to it for mouse look
- Config UI for most settings (panels, world size, render scale, HUD pull-in)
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

## Install

1. Extract the release zip into the game's install folder (the one with `Binaries/`, `Engine/` and `MonkeyGame/`). It puts `dinput8.dll` and `EnslavedVR.ini` in `Binaries/Win32`.
2. Start SteamVR (or another OpenXR runtime) **before** the game.
3. **Linux/Proton:** set the launch option `WINEDLLOVERRIDES="dinput8=n,b" %command%` and create the one-time 32-bit OpenXR manifest, as for [Remember Me](../../../meta/docs/installing-linux.md#3-32-bit-openxr-runtime-manifest-once-per-user). **Windows** needs [DXVK](https://github.com/doitsujin/dxvk/releases)'s 32-bit `d3d9.dll` next to the game's exe.

## Known limitations

- The render scale only applies at the next start.
- HUD text has a fixed pixel size; the HUD panel is placed close (`UiDistance`, `UiWidth`) to keep it readable.
- No VR controller input yet: play with a gamepad or mouse and keyboard.

## To do

- VR controllers as the game's gamepad (as in Remember Me).
- Free camera option in the config menu (as in Remember Me).
- Move the code shared with Remember Me (config menu shell, input capture) into `vrcore`.

## Development

Research notes: [engine map](../../../meta/docs/enslaved-engine-map.md) (view setup, render size, UI, HUD, mouse). Building, testing and packaging are shared by all games: see the [main README](../../../README.md).
