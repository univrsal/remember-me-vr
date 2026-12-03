# Adding another game

1. Create `src/games/<name>/` with:
   - a `game.cpp` implementing `vrcore::Game` and defining `vrcore::GetGame()`;
   - a `CMakeLists.txt` calling `vrcore_add_mod(<Target> PROXY <dll> SOURCES game.cpp)`;
   - a default `.ini`, `deploy.env`, `smoke.env`, `package.env` and `INSTALL.txt` (copy the Remember Me ones);
   - a `README.md` (features, hotkeys, install), linked from the table in the root `README.md`.
2. Pick a proxy DLL the game imports, and that isn't `d3d9.dll` (that would replace DXVK). If `src/core/proxy/<dll>/` doesn't exist yet, add one modelled on `src/core/proxy/dinput8/`.
3. Add the game to the CI matrix. Builds include every module under `src/games/` (`-DVRMOD_GAME=<name>` limits that).

For [hot reload](hot-reload.md), name the target after `GameInfo::modName` and implement `Game::OnUnload` (release the D3D9 resources, call `Compositor::Shutdown(device)`, undo writes to game memory).

## What vrcore already does for a UE3 game

Remember Me and Enslaved share these; a new UE3 module supplies only the engine-specific addresses and hooks:

- **Config menu** (`vrcore/menu.h`): pass your tabs and a save callback to `menu::Configure`; call `menu::Render` before `Compositor::OnPresent` and `menu::DrawToWindow` after it. The helpers `RecenterButton`, `PanelSettings` and `CursorSpeedSlider` cover the shared settings.
- **Input** (`vrcore/input_capture.h`, `vrcore/gamepad.h`): configure with your engine's FViewportClient InputKey/InputAxis vtable slots, call `InstallInputHooks(viewport)` from your CalcSceneView hook, and `gamepad::Install` early. With a compositor, the VR controllers act as the game's XInput pad. If the game only accepts pads its DirectInput enumeration found, register one through `gamepad::SetPollCallback` (Remember Me's `pad_registration.cpp`).
- **Render size** (`vrcore/ue3_render_size.h`): give `render_size::Install` the UWindowsViewport mouse function addresses and callbacks that check and install your viewport resize hook; that hook calls `render_size::ViewportSize`.
- **Stereo views** (`vrcore/ue3_stereo.h`): `StereoSettings` for world scale, orientation and the side-by-side test, and `ApplyEyeView` in your GetPlayerViewPoint hook. The CalcSceneView hook itself stays per game: it builds the two views (see both games' `scene_view_hooks.cpp`).
- **Free camera** (`vrcore/ue3_free_cam.h`): `free_cam::Update` once per frame from the main CalcSceneView call, `free_cam::Apply` from GetPlayerViewPoint inside it (before the eye offsets), `free_cam::MenuControls` in a menu tab.
- **Boilerplate**: `Compositor::Settings::FromConfig`, `ue3::DumpToModDirectory`, `KeyEdge`.

`Game::OnDeviceCreated` is the first safe point to hook game code. On SteamStub-protected executables, `.text` is still encrypted while `DllMain` runs.
