# 08 — Engine map

What we know about Remember Me's UE3 build (engineVersion 8636, Steam build with PE file-header timestamp `0x69d8a358`).

Sources:
- `re/ghidra/` (Ghidra 12.2 analysis of the Steamless-unpacked exe; `meta/tools/ghidra/query.sh` for terminal queries).
- The mod's runtime discovery (`vrcore::ue3`), with dumps written to `RememberMeVR_objects.txt` and `RememberMeVR_types.txt` in `Binaries/Win32`. Press F9 in game to refresh them.

All code/data addresses are VAs at the preferred image base `0x00400000`. The exe is ASLR-enabled, so at runtime use `base + (VA - 0x400000)` (`ExeInfo::FromPreferredVA`). Wine loads it at `0x00400000`; Windows relocates it (e.g. `0x00640000`) and **rewrites `ImageBase` in the mapped header to the actual base**, so the preferred base is read from the exe file on disk. Byte checks must also skip relocated operands (absolute addresses such as SEH handlers or the security cookie), or compare them against `FromPreferredVA`.

## Reflection (runtime-discovered)

| Item | Value |
|---|---|
| `GNames` (TArray<FNameEntry*>) | `0x016232C8`; 50,711 names; ANSI string at entry `+0x8` |
| `GObjects` (TArray<UObject*>) | `0x0160EEBC`; ~60k objects at startup, ~103k in a level |
| `GNatives` (bytecode dispatch table) | `0x015EE1E0` |
| UObject | vtable `+0x00`, `Index +0x20`, `Outer +0x28`, `Name +0x2C` (FName: index, number), `Class +0x34`, `ObjectArchetype +0x38`; size `0x3C` |
| UField | `Next +0x3C` |
| UStruct | `SuperField +0x48`, `Children +0x4C`, `PropertySize +0x50` |
| UProperty | `ArrayDim +0x40`, `ElementSize +0x44`, `Offset +0x60` |
| UObjectProperty / UStructProperty | `PropertyClass +0x80` / `Struct +0x80` |

The layout matches the Borderlands 2 era of UE3 (except `FNameEntry`'s string offset), so community UE3 knowledge mostly applies.

## Live objects in a level

| Object | Class | vtable (VA) |
|---|---|---|
| `Transient.AdriftEngine_0` | AdriftEngine | `0x014888D0` |
| `…ExampleGameViewportClient_0` | ExampleGameViewportClient | `0x014882A0`; `FViewportClient` vtable `0x01488228` at `+0x3C`; `FExec` `0x01356C24` at `+0x40` |
| `…AdriftLocalPlayer_0` | AdriftLocalPlayer | `0x01487880` (101 slots) |
| `…ExamplePlayerController_0` | ExamplePlayerController | `0x0148A138` |
| `…ExamplePlayerCamera_0` | ExamplePlayerCamera | `0x01450770` |
| `…ExamplePawn_1` | ExamplePawn | Nilin |

The engine's `GamePlayers` array is at `GEngine + 0x4EC` (`GEngine` = `*(0x01643338)`).

## Key script-visible properties (from the type dump)

| Class.Property | Offset | Notes |
|---|---|---|
| `Player.Actor` | `+0x40` | the PlayerController |
| `LocalPlayer.ViewportClient` | `+0x68` | |
| `LocalPlayer.Origin` / `Size` | `+0x6C` / `+0x74` | viewport fraction (Vector2D each); split-screen rectangles |
| `LocalPlayer.ViewState` | `+0x8C` | native `FSceneViewState*`; per-view temporal state |
| `LocalPlayer.AspectRatioAxisConstraint` | `+0x3B0` | byte |
| `PlayerController.PlayerCamera` | `+0x40C` | (seen in code) |
| `Camera.DefaultFOV` | `+0x2A4` | |
| `Camera.OffAxisYawAngle` / `OffAxisPitchAngle` | `+0x2B8` / `+0x2BC` | **not stock UE3**: DONTNOD off-axis support |
| `Camera.CameraCache.POV` | `+0x474` | TPOV: `Location +0x0`, `Rotation +0xC`, `FOV +0x18`, `TargetLocation +0x1C`, `fRollOverride +0x28` (DNE) |
| `Camera.ViewTarget` | `+0x4D0` | TViewTarget (POV at `+0x8`) |
| `Camera.ModifierList` | `+0x55C` | TArray<CameraModifier*> |
| `Actor.Location` | `+0x54` | |

## Functions

| Function | VA | How identified |
|---|---|---|
| `UObject::ProcessEvent` | `0x00458BA0` | vtable slot 72 (`+0x120`), called with `FindFunctionChecked(FName)` results |
| `FindFunctionChecked(FName)` | `0x00470DC0` | |
| `UGameViewportClient::Draw(FViewport*, FCanvas*)` | `0x0086D7F0` | `FViewportClient` vtable slot 2 (7,813 bytes) |
| `ULocalPlayer::CalcSceneView` | `0x008622B0` | called from Draw's per-player loop; UE3 early-out on `Actor`/`Size` |
| `FSceneView::FSceneView` | `0x00A17F80` | called from CalcSceneView with `this->ViewState`; views are `0x670` bytes |
| `FPerspectiveMatrix(HalfFOVX, HalfFOVY, MultX, MultY, MinZ, MaxZ)` | `0x008092B0` | `__thiscall`, `this` = output 4×4 (row-major), `ret 0x18`. `M00 = MultX/tan(HalfX)`, `M11 = MultY/tan(HalfY)`; with `MinZ == MaxZ` (as CalcSceneView calls it): `M22 = 0.999`, `M23 = 1`, `M32 = -MinZ·0.999` (infinite far plane, **standard depth**, UE3 `Z_PRECISION = 0.001`). Near plane global `0x0154F6B4` = 10.0 |
| `APlayerController::GetPlayerViewPoint` (probably) | `0x006A49F0` | fills view location/rotation in CalcSceneView; **to verify** |
| `AExamplePlayerCamera::UpdateCameraBehaviour` (C++) | camera vtable `+0x494` | from the `exec` thunk |
| DNE camera look-at `TPOV::LookAt(FVector loc, FVector target)` | `0x008091C0` | `__thiscall`, `ret 0x18`. Sets POV location/target and **recomputes pitch/yaw toward the target, keeping roll**. Called in CalcSceneView (return address `0x008625E9`) when `PlayerCamera` (vtable `+0x4AC`, via `0x00699360`) provides a target. Also called from 8 DNE camera functions |
| View matrix from POV (`TPOV` → 4×4) | `0x0040DC60` | builds the view matrix from **(TargetLocation − Location)** (look-at), not from the rotation; roll is applied separately. Overriding only the POV rotation therefore changes roll but not pitch/yaw |
| PlayerCamera target query | `0x00699360` | `__fastcall(controller)`: `PlayerCamera ? PlayerCamera->vtable[0x4AC]() : 0` |
| `ULocalPlayer::ULocalPlayer` (constructor) | `0x008698F0` | sets the LocalPlayer vtables; `ViewState = AllocateViewState()` |
| `AllocateViewState()` | `0x00A22B90` | `new FSceneViewState` (`0x380` bytes, ctor `0x00A1FEE0`); no args, returns the pointer |
| `eventGetPlayerViewPoint` thunk | `0x006A49F0` | `__thiscall(controller, FVector*, FRotator*)`, `ret 8`; calls the script event via `ProcessEvent` (confirmed) |
| 2,657 `Class::execFunction` natives | | labelled by `meta/tools/ghidra/LabelUE3Natives.java` |

### Gamepad input (`UWindowsClient`)

How the game reads Xbox controllers, and why the VR controllers have to be registered as a pad (`src/core/src/gamepad.cpp` for the XInput side, shared with Enslaved; `src/games/rememberme/pad_registration.cpp` for the device registration):

| What | VA | Notes |
|---|---|---|
| Input tick | `0x00C7A1B0` | per joystick entry: XInput slots (`+0x0 == 0`) polled through `0x00C754F0`, DirectInput devices through `0x00C75550` |
| XInput poll | `0x00C754F0` | `XInputGetState` (xinput1_3 ordinal 2) only while the entry's connected flag (`+0x28C`) is set; stores the result there |
| Per-controller processing | `0x00C75600` | `__thiscall(viewport, deltaTime, index, XINPUT_STATE)`; sends buttons (`InputKey`, `FViewportClient` vtable `+0x14`) and axes (`InputAxis`, `+0x1C`, `bGamepad = 1`) for the entry's controller id. Unchanged states are skipped unless the entry is the current controller (`0x0166DCA4`) |
| Joystick table | `0x0166E5B0` / count `0x0166E5B4` | `0x2B8`-byte entries: `+0x0` DirectInput device (0 = XInput slot), `+0x8` controller id, `+0x27C` DirectInput instance GUID, `+0x28C` connected |
| DirectInput enumeration callback | `0x00C77850` | `stdcall(DIDEVICEINSTANCEW*, ref)`, `ret 8`. Called at `UWindowsClient` init (`0x00C7E050`) and on every `WM_DEVICECHANGE` (window proc `0x00C7B430`, which first resets the XInput pad count). XInput pads are registered in the input device list as pad number `0x0166E4E4` (< 5, then incremented) via `0x00ED1510`; other devices become DirectInput joysticks |
| IsXInputDevice | `0x00C73700` | `cdecl(const GUID* guidProduct)`, the WMI `IG_` / VID / PID check from Microsoft's sample; **returns 0 for an XInput device** |
| Input device list | `0x0166D138` | 16 entries of `0xAC` bytes (index = pad number + 1; keyboard/mouse is -1): connected byte, device types, name. Gameplay stick axes and triggers are only accepted (`InputAxis` returns consumed) for a controller registered here; buttons like A/B/X work regardless |
| Viewport | — | `UWindowsViewport`: `+0x4` the `FViewport` the engine passes around (`CalcSceneView`'s argument, `InputKey`'s), `+0x20` the viewport client interface (= `FViewport+0x1C`), `+0x68` HWND |
| Cursor | `0x00C73E60` / `0x00C73F60` / `0x00C741E0` | SetCursorVisible(`FViewport*`, visible), UpdateMouseLock(`UWindowsViewport*`, ClipCursor), UpdateMouseCursor(`FViewport*`, set). DirectInput mouse `*0x0166E498`, cooperative level 6 (non-exclusive, foreground) in `0x00C73590` |

A controller that exists only at the XInput level (the VR controllers) is never enumerated by DirectInput, so its sticks are ignored until a real pad triggers a rescan. `PlayerInput.bUsingGamepad` (`+0xE4`, mask `0x1`) follows gamepad use but is not the gate. `WM_DEVICECHANGE` handling in `0x00F63850` only covers audio devices.

### Render size (`src/games/rememberme/render_size.cpp`; the shared part in `src/core/src/ue3/render_size.cpp`)

How the engine sizes its rendering, and how the mod decouples the VR resolution from the window:

| What | VA | Notes |
|---|---|---|
| Gfx settings | `*0x01606BD8` | `ExampleAdriftGfxConfig.ini` values (read in `0x00D1D6F0`): `ResWinWidth +0x84`, `ResWinHeight +0x8C`, fullscreen sizes `+0x80`/`+0x88`, `SuperSampleCount +0x94` |
| `FViewport::UpdateViewportRHI(bDestroyed, NewSizeX, NewSizeY, bFullscreen)` | `0x006CBA70` | `__thiscall` on the `FViewport` (`UWindowsViewport+0x4`), `ret 0x10`. DONTNOD's version sets `GSuperSampleCount` (`0x0162F18C`) from the settings, then **`SizeX/SizeY` (`+0x50/+0x54`) = NewSize × SuperSampleCount**, and creates (vtable `+0x1C`) or resizes (RHI `+0x128`) the RHI viewport with that. `bIsFullscreen` = `+0x5C` bit 0 |
| `FViewport` vtable | `0x013FF6C0` | `+0x8`/`+0xC` `GetSizeX/Y` (return `+0x50`/`+0x54`), `+0x50` `GetMouseX`, `+0x54` `GetMouseY`, `+0x58` `GetMousePos`, `+0x64` `SetMouse`, `+0x6C` `IsFullscreen` |
| D3D9 RHI device/backbuffer | `0x00C69420` | `D3DPRESENT_PARAMETERS.BackBufferWidth/Height` = largest viewport `SizeX/SizeY` **÷ GSuperSampleCount** |
| Readers of `GSuperSampleCount` | 13 functions | all divide a viewport size by it to get backbuffer pixels: the canvas/UI viewport (`0x00994650`, `0x005670D0`), the Sensen composite (`0x00ECBF70`), `UGameViewportClient::Draw`, the RHI |
| Window size | `0x00C73D70` | `SetWindowPos` from the viewport's `Resize`, separate from `UpdateViewportRHI` |
| `WM_SIZE` handling | `0x00C745D0` | from the window proc (`0x00C7B430`, `WM_SIZE` restored/maximized): in game (`GIsGame`, `0x01604B0C`) resizes the viewport to the **configured** `ResWin*` size (not the client rect), unless fullscreen |
| Mouse position | `0x00C743F0` / `0x00C74420` / `0x00C74450` / `0x00C74490` | `GetMouseX`, `GetMouseY`, `GetMousePos(POINT*)`: `GetCursorPos` + `ScreenToClient` (window `FViewport+0x64`); `SetMouse(x, y)`: `ClientToScreen` + `SetCursorPos`. `WM_MOUSEMOVE` carries no coordinates into the engine |

So **everything follows `NewSize`**: scene buffers and view rects (`CalcSceneView` multiplies `GetSizeX/Y` by `LocalPlayer.Origin/Size`) at `NewSize × SS`, the UI and the backbuffer at `NewSize`. The window is sized on its own. With `[VR] RenderSize`, the mod's `UpdateViewportRHI` hook passes the VR size (÷ SS) instead of the window size (windowed only). The backbuffer then has the VR size, and `Present` scales it into the smaller window: vrcore passes a letterboxed destination rect (`Game::LetterboxPresent`). The four mouse functions are hooked to map client pixels to backbuffer pixels and back.

Game window (`[VR] ForceWindowed`): `UGameEngine::Init` (`0x00751D80`) loads the gfx config through `0x0047E920` (`__fastcall(settings)`, `ECX = *0x01606BD8`). That function loads `DefaultAdriftGfxConfig.ini` into `+0x48` and the user's file into `+0x80`; with no user file, the defaults are copied and saved. Init then fills missing sizes (window 1280×720 at `+0x4C/+0x54`, fullscreen = desktop), saves through `0x0047BBC0` if it had to, and creates the window from `Fullscreen +0xA8` and `ResWin* +0x84/+0x8C` (or `Res*`). The mod hooks the loader to switch to windowed at a size that fits the work area, and hooks the saver to write the player's values back. Settings fields: `ResWidth +0x80, ResWinWidth +0x84, ResHeight +0x88, ResWinHeight +0x8C, RefreshRate +0x90, SuperSampleCount +0x94, AntiAliasing +0x98, EffectQuality +0x9C, TextureQuality +0xA0, ShadowQuality +0xA4, Fullscreen +0xA8, VSync +0xAC, Gamma +0xB0, Version +0xB4`. VSync is overridden at the D3D9 level instead (`D3DPRESENT_INTERVAL_IMMEDIATE` at `CreateDevice`/`Reset`, `Game::AdjustPresentParameters`).

Timing: the viewport, and with it the D3D9 device, is created on the main thread about 1.7 s after `Direct3DCreate9` (log). The game code is unpacked by then, so the hooks go in at the first `Direct3DCreate9` (`Game::OnDirect3DCreated`). For `RenderSize=auto` the eye size is read there through a temporary OpenXR instance (`xr::Context::ProbeRecommendedEyeSize`). If it isn't known until the compositor's session starts, or the hook missed the viewport's creation, the mod posts `WM_SIZE` to the game window: the game thread then re-runs its resize path through the hook (a device `Reset`).

### `ULocalPlayer::CalcSceneView` (`0x008622B0`)

`__thiscall`, `this` = LocalPlayer. Arguments, as read from the decompile (**verify with a logging hook before relying on them**):

1. `FSceneViewFamily*`: its first member is the `Views` TArray (data, num, max).
2. `FVector*` view location (out).
3. `FRotator*` view rotation (out).
4. `FViewport*` (`GetSizeX`/`GetSizeY` via vtable `+0x8`/`+0xC`).
5. `FViewElementDrawer*`.
6. and 7. optional out-pointers. If both are non-null, the projection and view matrices are copied there and the function returns **without** creating a view.

Returns the new `FSceneView*`. Flow:

1. Return if there's no `Actor` or `Size` ≤ 0.
2. Fire a script event on the controller (`ProcessEvent`).
3. Compute the pixel rect from `Origin`/`Size` × viewport size.
4. Get the view point (`0x006A49F0`), or take it from globals when the debug camera is active (`DAT_01646CCC`).
5. FOV from `PlayerCamera.DefaultFOV`. Build the view matrix (UE3 → D3D axis swap). Half-FOV in radians.
6. Aspect-ratio handling via `AspectRatioAxisConstraint`.
7. Projection = `FPerspectiveMatrix(…)` (`0x008092B0`), infinite far plane.
8. Optional override: if `*(0x01647800)+0x1AC → +0x88` is non-null, its vtable slot 10 rewrites the projection matrix (`(proj, FOV, aspect)`). Possibly a stereo/off-axis extension point; investigate.
9. Post-process settings via a controller virtual (`+0x4DC`).
10. `new FSceneView(Family, this->ViewState, …)` (`0x670` bytes, ctor `0x00A17F80`).
11. **`Family->Views.AddItem(View)`**.

## Implications for stereo

**Two views per family through one hook (strategy S2) is now the most direct route.** Hook `CalcSceneView`; for each eye, call the original with:

- `Origin`/`Size` set to that eye's half of the viewport (or a double-wide backbuffer);
- `ViewState` swapped to that eye's own `FSceneViewState` (`this+0x8C`);
- the eye offset and head rotation applied to the view point (hook `0x006A49F0` while inside the call, or adjust the out-params);
- the OpenXR asymmetric projection substituted for `FPerspectiveMatrix` (hook `0x008092B0` while inside the call).

Both views land in the same family, so the renderer draws both eyes in one pass. View-independent work (shadow depths, cubemap blend) is shared, and there's one present per frame. **Open risk:** DONTNOD's custom passes (`DNE*`: half-res translucency/DOF, volume AO, reflections) may assume one full-screen view. That's quick to test: a flat-screen side-by-side image shows it immediately.

**Fallback (strategy S1):** draw the whole viewport twice per tick by hooking `UGameViewportClient::Draw` (or its caller), with the same per-eye overrides in `CalcSceneView`.

## Open questions

- ~~Argument order of `CalcSceneView`~~: confirmed in game by the logging hook (one view per normal frame; `views 0->2` with the side-by-side test).
- ~~How to create the second `FSceneViewState`~~: `AllocateViewState()` at `0x00A22B90`.
- **A null `FSceneView::State` crashes the renderer.** `FSceneView` has `Family +0x0` and `State +0x4`. DONTNOD's motion-blur setup (`0x00A38B60`, reading `State+0x238`) doesn't null-check it, unlike stock UE3 paths, so every view needs a real view state.
- What the projection-override object at `0x01647800+0x1AC+0x88` is, and when it exists.
- ~~Whether any DNE render pass breaks with two views in a family~~: **the 3D scene renders correctly in both views** (side-by-side test, 2026-11-26: lighting, fog, particles, DOF and post-process all per view, ~170 fps at 1880×2090). Only the UI misbehaves:
  - **2D UI (Scaleform menus/HUD) is laid out in the first view's rectangle.** The pause menu was squeezed into the left half. The UI sizes itself from View[0]'s rect, not from `LocalPlayer.Origin/Size` (which we restore after `CalcSceneView`).
  - **World-space AR hints are UI, not scene geometry.** E.g. "Caution: Leapers territory" is drawn in perspective but only in the left view, so it's projected with View[0]'s camera in the UI pass. That's why the GFx pass in the captures (07) runs with depth testing against scene depth.
- **Right-eye reflections** (puddles) show a flat band (`puddle_red_band_stereo.rdc`). Viewport comparison doesn't single out the pass; next step: follow `DNEReflection`/`ImageReflection` shaders in Ghidra as was done for Sensen.
- Where the UI pass gets its viewport and projection. Stereo captures (`pause_menu_stereo`, `in_world_hint_stereo`, 2026-11-26), analysed with `re/scripts/viewports.py`:
  - All 3D and post-process passes run once per view, with left (`x=0`) and right (`x=940`) viewports. Half-res passes are split per view too.
  - **2D UI** (pause menu): one pass of Scaleform draws straight into the backbuffer after the scene copy, with the D3D viewport = **View[0]'s rect** (`0,0 940×2089`). A full-target viewport during the UI phase should un-squeeze it.
  - **AR hints (Sensen)**: one pass of Scaleform draws (same shader set as the menus) into an offscreen BGRA8 target **with scene depth attached**, viewport = View[0]'s rect, before the final copy. A Sensen composite pass then blends it into the post-processed scene over the full frame.
  - Sensen classes and shaders: `ASensenARActor`, `USensenARPlayer` (the movie), `FSensenTextureVertexShader` (type object `0x01676600`), `FSensenTexturePixelShader` (`0x01676888`), `FSensenTextureHudPixelShader` (`0x01676700`). The composite is `FUN_00ECB560`/`FUN_00ECBA30`, called from virtuals `FUN_00ECBE50`/`FUN_00ECBF70` (vtable around `0x01499290`, a render proxy; they take a rect and divide by `SuperSampleCount`). The hints use View[0]'s viewport and translated view-projection (Scaleform `Transform` = movie-to-world × TVP); see 09, "Artifact D", for the passes, the composite tiling and the per-eye redraw.
