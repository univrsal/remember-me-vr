# Adding another game

1. Create `src/games/<name>/` with:
   - a `game.cpp` implementing `vrcore::Game` and defining `vrcore::GetGame()`;
   - a `CMakeLists.txt` calling `vrcore_add_mod(<Target> PROXY <dll> SOURCES game.cpp)`;
   - a default `.ini`, `deploy.env`, `smoke.env`, `package.env` and `INSTALL.txt` (copy the Remember Me ones);
   - a `README.md` (features, hotkeys, install), linked from the table in the root `README.md`.
2. Pick a proxy DLL the game imports, and that isn't `d3d9.dll` (that would replace DXVK). If `src/core/proxy/<dll>/` doesn't exist yet, add one modelled on `src/core/proxy/dinput8/`.
3. Add the game to the CI matrix. Builds include every module under `src/games/` (`-DVRMOD_GAME=<name>` limits that).

For [hot reload](hot-reload.md), name the target after `GameInfo::modName` and implement `Game::OnUnload` (release the D3D9 resources, call `Compositor::Shutdown(device)`, undo writes to game memory).

`Game::OnDeviceCreated` is the first safe point to hook game code. On SteamStub-protected executables, `.text` is still encrypted while `DllMain` runs.
