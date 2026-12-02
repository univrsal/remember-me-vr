# Hot reload

A development build that swaps in a rebuilt mod while the game keeps running: no restart, no reloading a save, no waiting for intro screens.

```sh
cmake --preset mingw-i686-hotreload                 # once
meta/tools/deploy.sh install --preset mingw-i686-hotreload

# edit, then:
cmake --build --preset mingw-i686-hotreload && meta/tools/deploy.sh install --preset mingw-i686-hotreload
```

Within about half a second the running game unloads the old mod and loads the new one. The log (`RememberMeVR.log`) runs on across reloads, with `hot reload:` lines at each step. INI changes apply on reload too, since every generation reads the config afresh.

Release builds (`mingw-i686-release`, CI, the zips) are unaffected and stay a single DLL.

## How it works

With `-DVRMOD_HOT_RELOAD=ON`, `vrcore_add_mod` builds two DLLs instead of one:

| File | Contents |
|---|---|
| `dinput8.dll` | The proxy, plus the loader (`src/core/loader/loader.cpp`). No mod code; rarely changes. |
| `RememberMeVR.dll` | vrcore and the game module: everything that a release build's `dinput8.dll` has, apart from the proxy. |

The loader copies the module to `RememberMeVR.hot/` and loads that copy, so the build can overwrite the original. Generation 1 attaches from the proxy's `DllMain`, as early as a release build does. A thread then watches the module file and the reload key. On a trigger:

1. The loader sets a flag. At the end of its next `Present`, on the render thread, the running module:
   - disables all its hooks (MinHook; the trampolines stay valid for threads still inside a detour);
   - stores the D3D9 device for the next generation;
   - calls `Game::OnUnload(device)`;
   - releases vrcore's D3D9 resources and stops the hang watchdog;
   - tells the loader it's done.

   If the game has no device yet, the module does this right away on the loader's thread.
2. The loader loads the new copy. Its `Attach` installs the usual hooks and adopts the existing device: it hooks Present/Reset straight away (this only reads vtables). The rest of device setup runs at the next `Present`, on the render thread: the `CreateDevice` hook, the scene tap, then `Game::OnDirect3DCreated` and `Game::OnDeviceCreated`, as at startup. The game module sees its first frame one Present later.
3. The old module stays mapped. After `FreeDelayMs`, once no thread's instruction pointer is inside it, the loader unloads it and deletes its copy.

OpenXR is torn down and set up again on every reload: the session restarts and the headset briefly shows the runtime's waiting screen.

State that should survive a reload goes through `vrcore/hot_reload.h` (`Store`/`Fetch`: bytes kept by the loader). vrcore uses it for the device and the Vulkan instance extensions it added. Never store pointers into the module itself; the next generation is a different module.

## Settings

Read by the loader from `[HotReload]` in the mod's INI (only in hot-reload builds):

| Key | Default | Meaning |
|---|---|---|
| `WatchFile` | `true` | Reload when `<ModName>.dll` changes (after the build has finished writing it). |
| `Key` | `0x7A` (F11) | Virtual-key code that reloads while the game window has focus; `0` = none. |
| `FreeOldModules` | `true` | Unload old generations once idle; `false` keeps them all mapped. |
| `FreeDelayMs` | `5000` | Minimum time before an old generation is unloaded. |

## What a game module must do

- Name its `vrcore_add_mod` target after `GameInfo::modName` (the loader looks for `<target>.dll`).
- Implement `Game::OnUnload(device)`. It must release what the next generation can't take over or would create again: D3D9 resources, ImGui contexts, `Compositor::Shutdown(device)`, and writes to game memory (put back the game's value). Hooks are disabled before it runs.
- Expect `OnAttach`, `OnDirect3DCreated` and `OnDeviceCreated` to run again with the game already in progress (e.g. hooks that size the viewport go in after it exists; Remember Me's `render_size` then asks for a resize).

## Limits

- Changes to the loader, `hot_reload_abi.h` or the proxy need a game restart. The loader rejects a module built against another `VRMOD_HOST_VERSION`.
- If the game stops presenting (minimised, paused on a dialog), the reload waits for the next frame.
- A reload in the moment the game creates its device (startup only) leaves that device unseen by both generations (the old one no longer hooks anything); restart the game.
- Each reload leaves a few small things behind for good: MinHook's trampoline pages and a little per-thread TLS.
- `smoke_host.exe [frames] [ms per frame]` under Wine exercises reloads without the game: run it with e.g. `600 20` and touch the module in the run folder.
