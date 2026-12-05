# Enslaved — engine map

What we know about Enslaved: Odyssey to the West Premium Edition's UE3 build (Steam, PE file-header timestamp `0x52b0847e`), for porting Remember Me's stereo hooks ([08-engine-map.md](08-engine-map.md), `src/games/rememberme/scene_view_hooks.cpp`).

Sources:
- Static analysis of `Enslaved.exe` (no SteamStub, so the file on disk is the code that runs; no Ghidra project yet). Found by following the `GetPlayerViewPoint` event name from its wide string to its thunk and the thunk's callers.
- The mod's runtime discovery (`EnslavedVR_objects.txt`, `EnslavedVR_types.txt` in `Binaries/Win32`; F9 refreshes them).

**Status:** `CalcSceneView`, the view-point thunk, `FPerspectiveMatrix` and the per-frame caller are confirmed in game by the logging hook (`src/games/enslaved/scene_view_hooks.cpp`, 2026-12-03). The rest is static analysis.

VAs are at the preferred base `0x00400000`. Sections: `.text 0x00401000`, `.rdata 0x01A73000`, `.data 0x02312000`.

## Reflection (runtime-discovered, from the log)

| Item | Value |
|---|---|
| `GNames` | `0x0242B954`; ~56.9k names; string at entry `+0x10` |
| `GObjects` | `0x0242B984`; ~108k slots at startup |
| UObject | `Index +0x4`, `Outer +0x24`, `Name +0x28`, `Class +0x30`, `ObjectArchetype +0x34`; size `0x38` (RM: `0x3C`) |
| UStruct / UProperty | `Super +0x38`, `Children +0x48`, `Size +0x4C`; `ArrayDim +0x48`, `ElementSize +0x4C`, `Offset +0x74` |

## Script-visible properties used by the view setup

| Class.Property | Offset | Notes |
|---|---|---|
| `Player.Actor` | `+0x3C` | PlayerController (RM `+0x40`) |
| `LocalPlayer.Origin` / `Size` | `+0x64` / `+0x6C` | Vector2D, viewport fractions |
| `LocalPlayer.ViewState` | `+0x84` | `FSceneViewState*` (RM `+0x8C`) |
| `LocalPlayer.ActorVisibilityHistory` | `+0x88` | passed to the `FSceneView` ctor |
| `LocalPlayer.CurrentPPInfo` | `+0x9C` | |
| `PlayerController.PlayerCamera` | `+0x3D4` | `UCamera*` |
| `PlayerController.DefaultFOV` | `+0x410` | FOV fallback without a camera |
| `PlayerController.LODDistanceFactor` | `+0x414` | written by `CalcSceneView` |
| `Camera.DefaultFOV` | `+0x240` | |
| `Camera` flags | `+0x244` | `bConstrainAspectRatio` = `0x2`, `bEnableFading` = `0x4`, `bEnableColorScaling` = `0x10` |
| `Camera.ConstrainedAspectRatio` | `+0x24C` | |
| `Camera.CameraCache.POV` | `+0x364` | stock `TPOV {Location, Rotation, FOV}` (`0x1C`) |
| `Camera.ViewTarget` | `+0x380` | `TViewTarget`, POV at `+0x8` |

The camera is **stock UE3**: there is no `TargetLocation` in `TPOV`, and no look-at in `CalcSceneView`. The view matrix comes from the rotation (`FInverseRotationMatrix`, `0x0060D8A0`), so RM's `PovLookAt` workaround is not needed.

## Functions

| Function | VA | Notes |
|---|---|---|
| `ULocalPlayer::CalcSceneView` | `0x00984AB0` | `__thiscall(LocalPlayer, Family, FVector* loc, FRotator* rot, FViewport*, FViewElementDrawer*)`, **`ret 0x14`**: 5 args, no projection/view out-pointers (RM has 7). Prologue `55 8B EC 83 E4 F0 6A FF` (then a relocated `push imm32`), same as RM |
| per-frame call | `0x0098840D` | in `UGameViewportClient::Draw` (`0x00987D90`, `FViewportClient` vtable `0x01DFAEA8` slot 2), loop over `GEngine->GamePlayers` (`+0x444`). **Return address `0x00988412`** |
| other callers | `0x007CCFF4`, `0x00985AB0`, `0x00E3162E` | `0x007CCEC0` (32 callers): per player, a temporary family with a null drawer; passes the view's origin (`+0x2D0`) and `SizeX × M00` to `0x007C92D0` on `*0x024391F0`: **streaming view information** (UE3 `AddViewInformation`). Seen in game only while a level loads (254 calls in ~9 s). `0x009859F0` (null drawer: probably `DeProject`-style) and `0x00E31450` (vtable `0x01DF67E8`, another `Draw`): not seen yet |
| `eventGetPlayerViewPoint` thunk | `0x005D7930` | `__thiscall(controller, FVector*, FRotator*)`, `ret 8`; `ProcessEvent` via vtable `+0x100`. Prologue `83 EC 18 53 55 56 8B 74 24 28`, **byte-identical to RM's**. FName global `0x02439FE8` |
| `eventGetFOVAngle` thunk | `0x0096B0A0` | `__thiscall(controller)`, returns `float` in `st(0)`; `ProcessEvent` via vtable `+0x100`, FName global `0x02439F88`. The rendered FOV |
| debug-camera bypass | flag `0x0243D35C` | when set, `CalcSceneView` copies the view point from `0x0243D40C` (loc) / `0x0243D418` (rot) instead of calling the thunk |
| `FPerspectiveMatrix(HalfFOV, Width, Height, MinZ)` | `0x0096A370` | `__thiscall`, `this` = output 4×4, **`ret 0x10`** (older 4-arg UE3 form; RM's has 6). `M00 = 1/tan(HalfFOV)`, `M11 = Width/(Height·tan)`, `M22 = 0.999`, `M23 = 1`, `M32 = −0.999·MinZ`: infinite far plane, standard depth, same elements as RM so `vrcore::ue3::ApplyAsymmetricFov` applies unchanged. Only called from `CalcSceneView` (both branches). Prologue `55 8B EC 83 E4 F0 83 EC 10 D9 45 08` |
| near plane | `0x02312DFC` | float, 10.0 |
| `AllocateViewState()` | `0x00C84330` | `new FSceneViewState` (`0x2A0` bytes, ctor `0x00C83C60`); no args. Prologue matches RM's pattern: `6A FF 68` + relocated SEH handler + at offset 7 `64 A1 00 00 00 00 50 51` |
| LocalPlayer view-state init | `0x0097EEA0` | `ViewState (+0x84) = AllocateViewState()` |
| `new FSceneView` | `0x00985805` | `appMalloc(0x6F0, 8)` (`0x0054A2D0`); ctor `0x00C7FE50` with `(Family, ViewState, -1, 0, &ActorVisibilityHistory, …)` |
| `Family->Views.AddItem` | inline after the ctor | `TArray {data +0x0, num +0x4, max +0x8}`, as in RM |

### `CalcSceneView` flow

1. Return null if `Actor == 0` or `Size.X/Y <= 0`.
2. Pixel rect = `Origin`/`Size` × `FViewport::GetSizeX/Y` (vtable `+0x8`/`+0xC`).
3. View point: debug camera globals, or `eventGetPlayerViewPoint`.
4. FOV = `eventGetFOVAngle` (`0x0096B0A0`, a `ProcessEvent` thunk on the controller, result on the x87 stack). `LODDistanceFactor = FOV / (PlayerCamera ? Camera.DefaultFOV : Controller.DefaultFOV)` (divisor at least 0.01). `DefaultFOV` itself is **not** the rendered FOV.
5. View matrix = translation(−loc) × inverse rotation × UE3→D3D axis swap.
6. Projection = `FPerspectiveMatrix(FOV·π/360, …)`:
   - `bConstrainAspectRatio`: `(…, ConstrainedAspectRatio, 1.0, 10)`, then the rect is letterboxed (`0x007B8F60`). **VR:** must be bypassed, or each eye gets letterboxed (cutscenes?);
   - otherwise `(…, Width, Height, 10)` from the rect.
7. Fade / color-scale from the camera flags, post-process via `GetViewportClient`-side virtuals, visibility of hidden actors.
8. `new FSceneView` with `this->ViewState`, `Family->Views.AddItem(View)`, return the view.

## Porting the stereo hook (strategy S2, as in RM)

The same three hooks carry over, plus the view-state allocator:

| RM | Enslaved | Difference |
|---|---|---|
| `CalcSceneView 0x008622B0` | `0x00984AB0` | 5 args instead of 7 |
| main return `0x0086DEB5` | `0x00988412` | |
| `eventGetPlayerViewPoint 0x006A49F0` | `0x005D7930` | none |
| `FPerspectiveMatrix 0x008092B0` (6 args) | `0x0096A370` (4 args) | signature only; matrix layout the same |
| `PovLookAt 0x008091C0` | — | not needed (stock camera) |
| `AllocateViewState 0x00A22B90` | `0x00C84330` | none |
| `LocalPlayer.ViewState +0x8C`, `Origin +0x6C`, `Size +0x74`, `Actor +0x40` | `+0x84`, `+0x64`, `+0x6C`, `+0x3C` | offsets |

RM's `scene_view_hooks.cpp` mixes the generic stereo logic with RM-only parts (Sensen hints, the DNE look-at, flat-flag controller bits, free camera). The generic part (per-eye `Origin`/`Size`/`ViewState` swap, view-point and projection overrides, shared view point per frame, temporary-family handling) could move to vrcore, with the addresses and offsets passed in by each game.

## Confirmed in game (logging hook, 2026-12-03)

- `UGameViewportClient::Draw` (return `0x00988412`) calls `CalcSceneView` once per frame (~60/s); family views `0 -> 1`; one view-point call and one `FPerspectiveMatrix` call each.
- The returned view's `State` (`FSceneView+0x4`) is `LocalPlayer.ViewState` (`+0x84`), so the per-eye view-state swap works as in RM.
- `FPerspectiveMatrix(0.7854, 1280, 720, 10)` at 1280×720: `HalfFOV` = 45° (FOV 90, horizontal), `Width`/`Height` = the view rect, `M00 = 1`, `M11 = 1.7778`, `M22 = 0.999`, `M23 = 1`, `M32 = −9.99`.
- **The intro cutscene is not letterboxed by the engine:** `bConstrainAspectRatio` stayed off throughout (the second run logged every change of the view inputs). The shots use narrow, changing FOVs: half-FOV 6.4° to 50° (`Camera.DefaultFOV` stays 90), and small camera roll (about −2°). In VR the headset's FOV replaces them, so close-ups will look wider than intended.
- `0x007CCFF9` (streaming view information) runs only during level loads, with its own family each call. Like RM's temporary families, it should get a mono view.

## Side-by-side test (flat screen, 2026-12-03)

`[Stereo] TestSideBySide` / F10 (`src/games/enslaved/scene_view_hooks.cpp`): the per-frame `CalcSceneView` adds two views to the family (left/right halves, the right one with its own `FSceneViewState` from `AllocateViewState`), the camera shifted ±3.2 uu along its level right axis.

- **The 3D scene renders correctly in both views** (lighting, light shafts, fog, emissive effects, post-process), at the same frame rate as mono. Family views `0 -> 2`, two view-point and two projection calls per frame, right view never null.
- **The 2D UI is drawn once over the full backbuffer**, independent of the views: tutorial hints span both halves, the pause menu keeps its full-screen layout. Unlike Remember Me, it is *not* laid out in View[0]'s rect. For VR this is the easy case (draw the UI once into its own panel), but `vrcore::scene_tap`'s UI redirect only triggers when the UI viewport covers the left half (RM's stereo signature), so it needs another trigger for Enslaved (e.g. the module telling it which frames are stereo).

## Render size (`src/games/enslaved/render_size.cpp`; the shared part in `src/core/src/ue3/render_size.cpp`)

| What | VA | Notes |
|---|---|---|
| Viewport resize to the RHI | `0x0158A430` | `__thiscall` on the `FWindowsViewport` `(NewSizeX, NewSizeY, bFullscreen, flag)`, `ret 0x10`; end of `Resize` (`0x0158ACE0`, vtable slot 1 at `0x020AC11C`). Sizes the D3D9 backbuffer to the largest viewport (RHI vtable `+0x1C4`) and calls `FViewport::UpdateViewportRHI` (`0x007C4640`). Hooked: gets the VR size while the window keeps its own |
| `WM_SIZE` handler | `0x01589130` | from the window procedure (`0x0158CE40`, case at `0x0158D676`): resizes the viewport to the client size **only if they differ** (unlike Remember Me's). Hooked: the mod forces a resize through it (posted `WM_SIZE`, game thread), and window size changes are ignored while the render size is managed |
| Mouse | `0x01589030` / `0x01589060` / `0x01589090` / `0x015890D0` | `GetMouseX/Y`, `GetMousePos`, `SetMouse` on the `FViewport`; the same code as Remember Me's |
| `FWindowsViewport` | — | `+0x68` HWND; `FViewport` at `+0x4` (window at `FViewport+0x64`) |

The game sometimes re-applies its viewport's size to its window (a windowed `Resize` at the render size); the window hook keeps `[Window] Width × Height` then.

## Motion blur (`src/core/src/ue3/motion_blur.cpp`)

| What | VA | Notes |
|---|---|---|
| `FSystemSettings` | `0x02434448` | the global object; the `[SystemSettings]` values start at `+0x4` (`0x0243444C`) |
| Name -> field table | `0x0072C490` | `__thiscall` on the values: `DirectionalLightmaps +0x24`, `MotionBlur +0x28`, `MotionBlurPause +0x2C` |
| `bAllowMotionBlur` | `0x02434474` | UBOOL; cleared every frame for `[VR] DisableMotionBlur` |
| `UMotionBlurEffect::IsShown` | `0x008E64F0` | vtable `0x01C54E38` `+0x128`; the only direct reader of the flag (the effect is in `EngineMaterials.DefaultScenePostProcess`) |

## Mouse (`src/games/enslaved/window.cpp`)

- `FWindowsViewport::UpdateMouseLock` (`0x01588BD0`, vtable slot after `Resize`): `ClipCursor` while in the foreground only if fullscreen (`FViewport` vtable `+0x54`) or, windowed, a capture flag (`+0x490`) is set; called only on some events. `CaptureMouse` is `0x01588AD0`. `Resize` hides the OS cursor (`ShowCursor` loop) only on the fullscreen path.
- The DirectInput mouse (`*0x0246C468`) is **non-exclusive** (cooperative level 6) in both modes (`0x015882A4`, `0x0158D508`). Under Wine its motion then follows the cursor and stops at an edge; `[Window] LockMouse` sets Wine's `HKCU\Software\Wine\AppDefaults\Enslaved.exe\DirectInput` `MouseWarpOverride=force` (read at device creation, i.e. the next start), confines the cursor every frame and hides it.

## UI

- The UI (UE3 Canvas: HUD, hints, subtitles, pause menu) is drawn once over the full backbuffer after the scene (one post-process draw per view, sampling the HDR scene colour). vrcore's scene tap redirects it to the VR UI panel (`UiLayout::FullFrame`).
- The Canvas base transform is a **3D projection** (`c6` of the canvas vertex shader: pixels at depth W/2, FOV 90), uploaded transposed (the shader's CTAB says column-major; the values are rows).
- **Menus scale with the resolution; HUD text doesn't.** The pause menu lays out from the viewport size (its draws are in render pixels). Hint text has a fixed pixel size and gets small at the headset resolution. It isn't drawn through `UCanvas::WrappedPrint` (`0x00B6C630`; `UCanvas` natives at `0x02319400`: `execDrawText` `0x00B6CD00`, `execTextSize` `0x00B56C80` → `StringSize` `0x00B4E400`, `execStrLen` `0x00B6F980`): only `TextSize` of score numbers went through those. Shrinking the `UCanvas` layout (`UCanvas::Update` `0x00B53710`: `ClipX/Y = SizeX/Y` at `+0x60/+0x64`) and scaling the UI back up moved the self-scaling menus off-screen. Current answer: a close, fairly large UI panel (`UiDistance=0.7`, `UiWidth=1.2`).
- Text uses UE3's distance-field font shader (`SmoothWidth` ≈ 0.012).
- **Gameplay HUD:** `MonkeyGame.MKGameHUD` (Canvas HUD) with script widgets (`MKHUDWidget`: `Position`, `m_AlignmentX/Y`, `m_WidgetScale`, `bUseWorldToScreen`; positions computed in script, `GetPosition`). No title-safe/safe-region setting is used. Tutorial prompts are a UI scene (`m_PromptScene`). Health etc. are drawn with materials (`DrawPrimitiveUP`, the material's vertex shader with `ViewProjectionMatrix` in `c0`); some of those materials sample the HDR scene buffer while blending, so the scene tap only counts **opaque** render-target copies as scene.
- **HUD pull-in** (`[VR] UiPullInX/Y`, `scene_tap::SetUiPullIn`): UI draws whose centre is in the outer third of the screen are moved inwards by a fraction of the screen (translation added to the draw's `Transform`/`ViewProjectionMatrix`, restored after the draw), so the corner HUD is in view on the panel. A draw covering most of the screen (a menu backdrop) turns it off for the rest of the frame.

## Open questions

- What the other two `CalcSceneView` callers are.
- Whether Ninja Theory's render passes cope with two views per family (RM's did, apart from the UI). Test with the flat side-by-side mode first.
- When `bConstrainAspectRatio` is set, if ever (not in the intro cutscene). The stereo hook should still bypass it.
- Which code draws the HUD hints (not `UCanvas::WrappedPrint`), if their text should be enlarged at the source.
- The render scale only applies at startup: shrinking the viewport live doesn't make the engine reset its D3D9 backbuffer (windowed UE3 backbuffers only grow), so the frame would sit in the top-left of a larger backbuffer.
- A highlight effect on objects (where to go next) differs between the eyes.
- Close-up cutscene shots clip at the 10 uu near plane (`0x02312DFC`).
