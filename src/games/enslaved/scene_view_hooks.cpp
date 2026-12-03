#include "scene_view_hooks.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdint>

#include "input_capture.h"
#include "vrcore/compositor.h"
#include "vrcore/hook.h"
#include "vrcore/log.h"
#include "vrcore/math.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"
#include "vrcore/ue3_space.h"

namespace ens::scene_views {
namespace {

struct FVector {
  float x, y, z;
};
struct FRotator {
  int32_t pitch, yaw, roll;  // 65536 units = 360 degrees
};
struct FVector2D {
  float x, y;
};

// ULocalPlayer::CalcSceneView(Family, FVector* loc, FRotator* rot, FViewport*,
// FViewElementDrawer*), __thiscall, ret 0x14; returns the new FSceneView* or null.
constexpr uint32_t kCalcSceneView = 0x00984AB0;
// push ebp; mov ebp,esp; and esp,-16; push -1 (then a relocated push imm32)
constexpr uint8_t kCalcSceneViewPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x6A, 0xFF};
// Return address of the call in UGameViewportClient::Draw (0x00987D90).
constexpr uint32_t kCalcSceneViewMainReturn = 0x00988412;

// APlayerController::eventGetPlayerViewPoint(FVector*, FRotator*), __thiscall, ret 8.
constexpr uint32_t kGetPlayerViewPoint = 0x005D7930;
constexpr uint8_t kGetPlayerViewPointPrologue[] = {0x83, 0xEC, 0x18, 0x53, 0x55, 0x56, 0x8B, 0x74, 0x24, 0x28};

// FPerspectiveMatrix(HalfFOV, Width, Height, MinZ), __thiscall on the output 4x4, ret 0x10.
constexpr uint32_t kPerspectiveMatrix = 0x0096A370;
constexpr uint8_t kPerspectiveMatrixPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0,
                                                  0x83, 0xEC, 0x10, 0xD9, 0x45, 0x08};

// AllocateViewState() = new FSceneViewState; checked only (bytes 3..6 are a relocated SEH handler).
constexpr uint32_t kAllocateViewState = 0x00C84330;
constexpr uint8_t kAllocateViewStatePrologueA[] = {0x6A, 0xFF, 0x68};
constexpr uint32_t kAllocateViewStatePrologueBOffset = 7;
constexpr uint8_t kAllocateViewStatePrologueB[] = {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x51};

// Debug (free) camera: when set, CalcSceneView takes the view point from globals.
constexpr uint32_t kDebugCameraActive = 0x0243D35C;

// Layouts (types dump).
constexpr uint32_t kLocalPlayerActor = 0x3C;
constexpr uint32_t kLocalPlayerOrigin = 0x64;
constexpr uint32_t kLocalPlayerSize = 0x6C;
constexpr uint32_t kLocalPlayerViewState = 0x84;
constexpr uint32_t kControllerPlayerCamera = 0x3D4;
constexpr uint32_t kCameraDefaultFov = 0x240;
constexpr uint32_t kCameraFlags = 0x244;  // bConstrainAspectRatio = 0x2
constexpr uint32_t kCameraConstrainedAspect = 0x24C;
constexpr uint32_t kFamilyViewsNum = 0x4;
constexpr uint32_t kViewState = 0x4;  // FSceneView::State (as in Remember Me; to confirm)

using CalcSceneViewFn = void*(__thiscall*)(void* localPlayer, void* family, FVector* loc, FRotator* rot,
                                           void* viewport, void* drawer);
using GetPlayerViewPointFn = void(__thiscall*)(void* controller, FVector* loc, FRotator* rot);
using PerspectiveMatrixFn = float*(__thiscall*)(float* out, float halfFov, float width, float height, float minZ);
using AllocateViewStateFn = void* (*)();

CalcSceneViewFn g_origCalcSceneView = nullptr;
GetPlayerViewPointFn g_origGetPlayerViewPoint = nullptr;
PerspectiveMatrixFn g_origPerspectiveMatrix = nullptr;
AllocateViewStateFn g_allocateViewState = nullptr;

bool g_enabled = true;  // [Stereo] EngineHooks
bool g_log = true;      // [Debug] LogSceneViews
bool g_installed = false;
int g_toggleKey = 0x79;  // F10
int g_logFirst = 6;      // full log of the first calls...
int g_logPerCaller = 3;  // ...and of each new caller's first calls
DWORD g_summaryMs = 10000;

// Game thread only (CalcSceneView and what it calls).
struct Caller {
  uintptr_t ret = 0;
  uint64_t calls = 0;
  uint64_t views = 0;  // calls that returned a view
};
Caller g_callers[16];
int g_callerCount = 0;
uint64_t g_calls = 0;
DWORD g_lastSummary = 0;
int g_depth = 0;
bool g_logThis = false;  // the current CalcSceneView call is logged in full
int g_viewPointCalls = 0;
bool g_sampleNext = false;  // log the next per-frame call in full (summary sample)
int g_changeLogs = 200;     // cap on state-change logs

// Side-by-side test (flat screen): the per-frame view becomes two views in the
// same family, left and right halves of the viewport, with the camera shifted
// along its (level) right axis per eye. The toggle is written from the
// render thread; everything else is game thread.
std::atomic<bool> g_sideBySide{false};
bool g_lastSideBySide = false;
std::atomic<float> g_eyeSeparation{6.4f};  // Unreal units
void* g_rightViewState = nullptr;  // allocated once like the engine's own, never freed
bool g_shareViewState = false;     // AllocateViewState not found: the right eye shares the left's
uint64_t g_stereoFrames = 0;
// While the pair is built: the first view point of the frame is used for both
// eyes (and handed back to the caller), so the eyes can't disagree.
struct StereoCall {
  bool active = false;
  bool haveViewPoint = false;
  FVector loc{};
  FRotator rot{};
  float eyeOffset = 0.0f;  // side-by-side test: along the view's level right axis (uu)
  bool vr = false;         // VR: eye pose and projection from OpenXR
  XrPosef pose{};
  XrFovf fov{};
};
StereoCall g_stereo;

// VR: eye poses and FOVs from the compositor (game thread).
vrcore::Compositor* g_compositor = nullptr;
std::atomic<float> g_unitsPerMeter{50.0f};
std::atomic<vrcore::ue3::BaseOrientation> g_base{vrcore::ue3::BaseOrientation::YawOnly};
bool g_lastVr = false;
uint64_t g_vrFrames = 0;

// What the per-frame view depends on; a change is logged in full (cutscenes,
// letterboxing, menus, level changes).
struct ViewInputs {
  uintptr_t controller = 0, camera = 0;
  bool constrainAspect = false, debugCamera = false;
  int fovTenths = 0;
  float origin[2] = {}, size[2] = {};
  bool operator==(const ViewInputs& o) const {
    return controller == o.controller && camera == o.camera && constrainAspect == o.constrainAspect &&
           debugCamera == o.debugCamera && fovTenths == o.fovTenths && origin[0] == o.origin[0] &&
           origin[1] == o.origin[1] && size[0] == o.size[0] && size[1] == o.size[1];
  }
};
ViewInputs g_lastMain;
bool g_haveLastMain = false;
int g_projectionCalls = 0;

template <typename T>
T& Field(void* object, uint32_t offset) {
  return *reinterpret_cast<T*>(static_cast<char*>(object) + offset);
}

template <typename T>
T ReadAt(uintptr_t base, uint32_t offset, T fallback = T{}) {
  T value = fallback;
  if (base) vrcore::mem::Read(base + offset, value);
  return value;
}

int32_t ViewCount(void* family) { return ReadAt<int32_t>(reinterpret_cast<uintptr_t>(family), kFamilyViewsNum, -1); }

uintptr_t Rva(uintptr_t address) {
  // As a preferred-base VA, so it matches the addresses in the docs.
  return address - reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(0x00400000)) + 0x00400000;
}

Caller* FindCaller(uintptr_t ret, bool* isNew) {
  *isNew = false;
  for (int i = 0; i < g_callerCount; ++i)
    if (g_callers[i].ret == ret) return &g_callers[i];
  if (g_callerCount == static_cast<int>(sizeof(g_callers) / sizeof(g_callers[0]))) return nullptr;
  *isNew = true;
  g_callers[g_callerCount].ret = ret;
  return &g_callers[g_callerCount++];
}

void Summary() {
  char line[512];
  int n = 0;
  for (int i = 0; i < g_callerCount && n < static_cast<int>(sizeof(line)) - 64; ++i) {
    n += snprintf(line + n, sizeof(line) - n, " 0x%08" PRIxPTR "%s: %" PRIu64 " (%" PRIu64 " views)",
                  Rva(g_callers[i].ret), Rva(g_callers[i].ret) == kCalcSceneViewMainReturn ? " [Draw]" : "",
                  g_callers[i].calls, g_callers[i].views);
  }
  VR_LOG_INFO("scene views: %" PRIu64 " CalcSceneView calls (%" PRIu64 " stereo, %" PRIu64 " of them VR); by caller:%s",
              g_calls, g_stereoFrames, g_vrFrames, line);
}

void __fastcall HookGetPlayerViewPoint(void* controller, void*, FVector* loc, FRotator* rot) {
  g_origGetPlayerViewPoint(controller, loc, rot);
  if (g_stereo.active && loc && rot) {
    if (!g_stereo.haveViewPoint) {
      g_stereo.loc = *loc;
      g_stereo.rot = *rot;
      g_stereo.haveViewPoint = true;
    } else {
      *loc = g_stereo.loc;
      *rot = g_stereo.rot;
    }
    if (g_stereo.vr) {
      vrcore::ue3::Vec eyeLoc;
      vrcore::ue3::Rot eyeRot;
      vrcore::ue3::EyeViewPoint({loc->x, loc->y, loc->z}, {rot->pitch, rot->yaw, rot->roll}, g_base.load(), g_stereo.pose,
                                g_unitsPerMeter.load(std::memory_order_relaxed), eyeLoc, eyeRot);
      *loc = {eyeLoc.x, eyeLoc.y, eyeLoc.z};
      *rot = {eyeRot.pitch, eyeRot.yaw, eyeRot.roll};
    } else if (g_stereo.eyeOffset != 0.0f) {
      const vrcore::ue3::Basis axes = vrcore::ue3::RotatorBasis(0.0f, rot->yaw * vrcore::math::kUnitsToRad, 0.0f);
      loc->x += axes.r.x * g_stereo.eyeOffset;
      loc->y += axes.r.y * g_stereo.eyeOffset;
    }
  }
  if (g_depth > 0 && g_logThis && loc && rot) {
    ++g_viewPointCalls;
    VR_LOG_INFO("scene views:   view point (controller %p): loc %.1f,%.1f,%.1f rot %d,%d,%d", controller, loc->x,
                loc->y, loc->z, rot->pitch, rot->yaw, rot->roll);
  }
}

float* __fastcall HookPerspectiveMatrix(float* out, void*, float halfFov, float width, float height, float minZ) {
  float* result = g_origPerspectiveMatrix(out, halfFov, width, height, minZ);
  // Same element layout as Remember Me's: x/y terms replaced, depth kept.
  if (g_stereo.active && g_stereo.vr && result) vrcore::ue3::ApplyAsymmetricFov(result, g_stereo.fov);
  if (g_depth > 0 && g_logThis && result) {
    ++g_projectionCalls;
    VR_LOG_INFO("scene views:   FPerspectiveMatrix(halfFov %.4f rad = %.2f deg, width %.3f, height %.3f, minZ %.2f) "
                "-> M00 %.4f M11 %.4f M22 %.4f M23 %.4f M32 %.4f",
                halfFov, halfFov * 57.29578f, width, height, minZ, result[0], result[5], result[10], result[11],
                result[14]);
  }
  return result;
}

void* RightViewState(void* left) {
  if (g_shareViewState) return left;
  if (!g_rightViewState) {
    // Same call the LocalPlayer's init uses for its own ViewState (game thread).
    g_rightViewState = g_allocateViewState();
    VR_LOG_INFO("scene views: allocated right-eye FSceneViewState %p", g_rightViewState);
  }
  return g_rightViewState ? g_rightViewState : left;
}

// Both eyes into `family`; returns the left view, `*rightView` the right one.
// `frame`: VR eye poses/FOVs; null for the side-by-side test.
void* StereoPair(void* localPlayer, void* family, FVector* loc, FRotator* rot, void* viewport, void* drawer,
                 const vrcore::StereoFrame* frame, void** rightView) {
  const FVector2D origin = Field<FVector2D>(localPlayer, kLocalPlayerOrigin);
  const FVector2D size = Field<FVector2D>(localPlayer, kLocalPlayerSize);
  void* const viewState = Field<void*>(localPlayer, kLocalPlayerViewState);
  const float half = size.x * 0.5f;

  g_stereo = {};
  g_stereo.active = true;
  g_stereo.vr = frame != nullptr;
  Field<FVector2D>(localPlayer, kLocalPlayerSize).x = half;
  if (frame) {
    g_stereo.pose = frame->pose[0];
    g_stereo.fov = frame->fov[0];
  } else {
    g_stereo.eyeOffset = -0.5f * g_eyeSeparation.load();
  }
  void* left = g_origCalcSceneView(localPlayer, family, loc, rot, viewport, drawer);
  Field<FVector2D>(localPlayer, kLocalPlayerOrigin).x = origin.x + half;
  Field<void*>(localPlayer, kLocalPlayerViewState) = RightViewState(viewState);
  if (frame) {
    g_stereo.pose = frame->pose[1];
    g_stereo.fov = frame->fov[1];
  } else {
    g_stereo.eyeOffset = 0.5f * g_eyeSeparation.load();
  }
  *rightView = g_origCalcSceneView(localPlayer, family, loc, rot, viewport, drawer);

  // Everything after us (HUD, audio listener, ...) sees the normal player and
  // the game's own (centre) view point again.
  Field<FVector2D>(localPlayer, kLocalPlayerOrigin) = origin;
  Field<FVector2D>(localPlayer, kLocalPlayerSize) = size;
  Field<void*>(localPlayer, kLocalPlayerViewState) = viewState;
  if (g_stereo.haveViewPoint) {
    if (loc) *loc = g_stereo.loc;
    if (rot) *rot = g_stereo.rot;
  }
  g_stereo = {};
  ++g_stereoFrames;
  return left;
}

void* __fastcall HookCalcSceneView(void* localPlayer, void*, void* family, FVector* loc, FRotator* rot,
                                   void* viewport, void* drawer) {
  const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
  ++g_calls;
  bool isNew = false;
  Caller* caller = FindCaller(ret, &isNew);
  if (caller) ++caller->calls;

  // Only the rendered per-frame view becomes a pair; temporary families
  // (streaming view information during loads, ...) stay one full view.
  const bool mainCall = g_depth == 0 && Rva(ret) == kCalcSceneViewMainReturn;
  // The config menu's input capture: the viewport client, once.
  if (mainCall) input_capture::InstallInputHooks(viewport);
  // VR whenever the headset session runs; otherwise the flat test if it's on.
  vrcore::StereoFrame frame;
  const bool vr = mainCall && g_compositor && g_compositor->BeginStereoFrame(frame);
  const bool sideBySide = mainCall && !vr && g_sideBySide.load(std::memory_order_relaxed);
  bool toggled = false;
  if (mainCall && vr != g_lastVr) {
    g_lastVr = vr;
    toggled = true;
    constexpr float kDeg = 57.29578f;
    if (vr) {
      VR_LOG_INFO("scene views: VR stereo ON (%.0f uu/m, camera orientation %s); eye L pos %.3f,%.3f,%.3f m, "
                  "R pos %.3f,%.3f,%.3f m; FOV (left,right,up,down deg) L %.1f,%.1f,%.1f,%.1f R %.1f,%.1f,%.1f,%.1f",
                  g_unitsPerMeter.load(), g_base.load() == vrcore::ue3::BaseOrientation::Full ? "full" : "yaw only",
                  frame.pose[0].position.x, frame.pose[0].position.y, frame.pose[0].position.z,
                  frame.pose[1].position.x, frame.pose[1].position.y, frame.pose[1].position.z,
                  frame.fov[0].angleLeft * kDeg, frame.fov[0].angleRight * kDeg, frame.fov[0].angleUp * kDeg,
                  frame.fov[0].angleDown * kDeg, frame.fov[1].angleLeft * kDeg, frame.fov[1].angleRight * kDeg,
                  frame.fov[1].angleUp * kDeg, frame.fov[1].angleDown * kDeg);
    } else {
      VR_LOG_INFO("scene views: VR stereo off (no headset frame); rendering mono");
    }
  }
  if (mainCall && sideBySide != g_lastSideBySide) {
    g_lastSideBySide = sideBySide;
    toggled = true;
    VR_LOG_INFO("scene views: side-by-side test %s (eye separation %.1f uu, right view state %s)",
                sideBySide ? "ON" : "off", g_eyeSeparation.load(), g_shareViewState ? "shared" : "own");
  }

  // Nested calls (shouldn't happen) are counted but not logged in full.
  const bool outerLog = g_logThis;
  g_logThis = g_log && g_depth == 0 &&
              (toggled || g_logFirst > 0 || (caller && caller->calls <= static_cast<uint64_t>(g_logPerCaller)));
  if (g_logThis && g_logFirst > 0) --g_logFirst;

  const auto lp = reinterpret_cast<uintptr_t>(localPlayer);
  const int32_t viewsBefore = ViewCount(family);
  const char* why = nullptr;
  if (g_log && mainCall) {
    ViewInputs in;
    in.controller = ReadAt<uintptr_t>(lp, kLocalPlayerActor);
    in.camera = ReadAt<uintptr_t>(in.controller, kControllerPlayerCamera);
    in.constrainAspect = (ReadAt<uint32_t>(in.camera, kCameraFlags) & 0x2) != 0;
    int32_t debugCamera = 0;
    vrcore::mem::Read(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(kDebugCameraActive)), debugCamera);
    in.debugCamera = debugCamera != 0;
    in.fovTenths = static_cast<int>(ReadAt<float>(in.camera, kCameraDefaultFov) * 10.0f + 0.5f);
    in.origin[0] = ReadAt<float>(lp, kLocalPlayerOrigin);
    in.origin[1] = ReadAt<float>(lp, kLocalPlayerOrigin + 4);
    in.size[0] = ReadAt<float>(lp, kLocalPlayerSize);
    in.size[1] = ReadAt<float>(lp, kLocalPlayerSize + 4);
    if (g_haveLastMain && !(in == g_lastMain) && g_changeLogs > 0) {
      --g_changeLogs;
      why = "view inputs changed";
      g_logThis = true;
    } else if (g_sampleNext) {
      why = "sample";
      g_logThis = true;
    }
    g_sampleNext = false;
    g_lastMain = in;
    g_haveLastMain = true;
  }
  if (isNew && g_log) {
    VR_LOG_INFO("scene views: new CalcSceneView caller 0x%08" PRIxPTR "%s", Rva(ret),
                Rva(ret) == kCalcSceneViewMainReturn ? " (UGameViewportClient::Draw)" : "");
  }
  if (g_logThis) {
    const uintptr_t controller = ReadAt<uintptr_t>(lp, kLocalPlayerActor);
    const uintptr_t camera = ReadAt<uintptr_t>(controller, kControllerPlayerCamera);
    const uint32_t cameraFlags = ReadAt<uint32_t>(camera, kCameraFlags);
    int32_t debugCamera = 0;
    vrcore::mem::Read(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(kDebugCameraActive)), debugCamera);
    VR_LOG_INFO("scene views: %scall #%" PRIu64 " from 0x%08" PRIxPTR ": localPlayer %p family %p (views %d) loc %p "
                "rot %p viewport %p drawer %p; origin %.3f,%.3f size %.3f,%.3f viewState 0x%08" PRIxPTR
                "; controller 0x%08" PRIxPTR " camera 0x%08" PRIxPTR " (DefaultFOV %.1f, constrain aspect %s %.3f)%s",
                why ? (why[0] == 's' ? "[sample] " : "[changed] ") : "", g_calls, Rva(ret), localPlayer, family, viewsBefore, static_cast<void*>(loc), static_cast<void*>(rot),
                viewport, drawer, ReadAt<float>(lp, kLocalPlayerOrigin), ReadAt<float>(lp, kLocalPlayerOrigin + 4),
                ReadAt<float>(lp, kLocalPlayerSize), ReadAt<float>(lp, kLocalPlayerSize + 4),
                ReadAt<uintptr_t>(lp, kLocalPlayerViewState), controller, camera,
                ReadAt<float>(camera, kCameraDefaultFov), (cameraFlags & 0x2) ? "on" : "off",
                ReadAt<float>(camera, kCameraConstrainedAspect), debugCamera ? "; debug camera active" : "");
  }

  ++g_depth;
  const int viewPointBefore = g_viewPointCalls;
  const int projectionBefore = g_projectionCalls;
  void* rightView = nullptr;
  void* view = vr           ? StereoPair(localPlayer, family, loc, rot, viewport, drawer, &frame, &rightView)
               : sideBySide ? StereoPair(localPlayer, family, loc, rot, viewport, drawer, nullptr, &rightView)
                            : g_origCalcSceneView(localPlayer, family, loc, rot, viewport, drawer);
  if (vr) {
    // The next Present submits the backbuffer (or scene image) with these poses.
    g_compositor->SubmitStereoFrame(frame);
    ++g_vrFrames;
  }
  --g_depth;

  if (view && caller) ++caller->views;
  if (g_logThis) {
    const uintptr_t viewState = ReadAt<uintptr_t>(reinterpret_cast<uintptr_t>(view), kViewState);
    const uintptr_t lpViewState = ReadAt<uintptr_t>(lp, kLocalPlayerViewState);
    VR_LOG_INFO("scene views:   -> view %p%s, family views %d -> %d; view->State 0x%08" PRIxPTR " (%s ViewState); "
                "view point %.1f,%.1f,%.1f / %d,%d,%d; %d view-point and %d projection call(s)",
                view, !(vr || sideBySide) ? "" : rightView ? " + right view" : " + RIGHT VIEW NULL", viewsBefore,
                ViewCount(family), viewState,
                !view ? "no view" : viewState == lpViewState ? "matches" : "DIFFERS from", loc ? loc->x : 0.f,
                loc ? loc->y : 0.f, loc ? loc->z : 0.f, rot ? rot->pitch : 0, rot ? rot->yaw : 0, rot ? rot->roll : 0,
                g_viewPointCalls - viewPointBefore, g_projectionCalls - projectionBefore);
  }
  g_logThis = outerLog;

  const DWORD now = GetTickCount();
  if (g_log && g_summaryMs && now - g_lastSummary >= g_summaryMs) {
    if (g_lastSummary) {
      Summary();
      g_sampleNext = true;
    }
    g_lastSummary = now;
  }
  return view;
}

bool Check(uint32_t va, const uint8_t* bytes, size_t size, const char* name) {
  if (vrcore::mem::Matches(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(va)), bytes, size)) return true;
  VR_LOG_ERROR("scene views: %s at 0x%08x doesn't match this build; not hooking", name, va);
  return false;
}

template <typename Detour, typename Fn>
bool Hook(const char* name, uint32_t va, Detour detour, Fn* original) {
  return vrcore::hook::Install(name, vrcore::Exe().FromPreferredVA(va), reinterpret_cast<void*>(detour),
                               reinterpret_cast<void**>(original));
}

}  // namespace

void Configure(const vrcore::Config& config, vrcore::Compositor* compositor) {
  g_compositor = compositor;
  const float scale = config.GetFloat("VR", "WorldScale", g_unitsPerMeter);
  if (scale >= 10.0f && scale <= 1000.0f) g_unitsPerMeter = scale;
  g_base = config.GetString("VR", "CameraOrientation", "yaw") == "full" ? vrcore::ue3::BaseOrientation::Full
                                                                       : vrcore::ue3::BaseOrientation::YawOnly;
  g_enabled = config.GetBool("Stereo", "EngineHooks", true);
  g_log = config.GetBool("Debug", "LogSceneViews", true);
  g_sideBySide = config.GetBool("Stereo", "TestSideBySide", false);
  g_toggleKey = config.GetInt("Stereo", "ToggleKey", 0x79);
  const float separation = config.GetFloat("Stereo", "EyeSeparation", 6.4f);
  if (separation >= 0.0f && separation <= 1000.0f) g_eyeSeparation = separation;
  input_capture::Configure(config);
  const int seconds = config.GetInt("Debug", "SceneViewSummarySeconds", 10);
  g_summaryMs = seconds > 0 ? static_cast<DWORD>(seconds) * 1000 : 0;
}

void Install(bool knownBuild) {
  if (!g_enabled || g_origCalcSceneView) return;
  if (!knownBuild) {
    VR_LOG_WARN("scene views: unknown game build; not hooking");
    return;
  }
  const bool prologues =
      Check(kCalcSceneView, kCalcSceneViewPrologue, sizeof(kCalcSceneViewPrologue), "CalcSceneView") &&
      Check(kGetPlayerViewPoint, kGetPlayerViewPointPrologue, sizeof(kGetPlayerViewPointPrologue),
            "eventGetPlayerViewPoint") &&
      Check(kPerspectiveMatrix, kPerspectiveMatrixPrologue, sizeof(kPerspectiveMatrixPrologue), "FPerspectiveMatrix");
  // Not hooked: called for the right eye's view state.
  const bool allocator =
      Check(kAllocateViewState, kAllocateViewStatePrologueA, sizeof(kAllocateViewStatePrologueA),
            "AllocateViewState") &&
      Check(kAllocateViewState + kAllocateViewStatePrologueBOffset, kAllocateViewStatePrologueB,
            sizeof(kAllocateViewStatePrologueB), "AllocateViewState");
  if (!prologues) return;
  if (allocator) {
    g_allocateViewState = reinterpret_cast<AllocateViewStateFn>(vrcore::Exe().FromPreferredVA(kAllocateViewState));
  } else {
    g_shareViewState = true;
    VR_LOG_WARN("scene views: the right eye shares the left eye's view state (temporal effects may smear)");
  }
  const bool ok = Hook("ULocalPlayer::CalcSceneView", kCalcSceneView, &HookCalcSceneView, &g_origCalcSceneView) &&
                  Hook("eventGetPlayerViewPoint", kGetPlayerViewPoint, &HookGetPlayerViewPoint,
                       &g_origGetPlayerViewPoint) &&
                  Hook("FPerspectiveMatrix", kPerspectiveMatrix, &HookPerspectiveMatrix, &g_origPerspectiveMatrix);
  g_installed = ok;
  VR_LOG_INFO("scene views: hooks %s; VR stereo %s (%.0f uu/m, camera orientation %s); logging %s; side-by-side "
              "test %s (toggle key 0x%02x, eye separation %.1f uu)",
              ok ? "installed" : "FAILED", g_compositor ? "on" : "off", g_unitsPerMeter.load(),
              g_base.load() == vrcore::ue3::BaseOrientation::Full ? "full" : "yaw only", g_log ? "on" : "off",
              g_sideBySide.load() ? "on" : "off", g_toggleKey, g_eyeSeparation.load());
}

void ToggleSideBySide() {
  if (g_installed) g_sideBySide = !g_sideBySide.load();
}

int ToggleKey() { return g_installed ? g_toggleKey : 0; }

bool Installed() { return g_installed; }
float WorldScale() { return g_unitsPerMeter; }
void SetWorldScale(float unitsPerMeter) { g_unitsPerMeter = std::clamp(unitsPerMeter, 10.0f, 1000.0f); }
bool FullOrientation() { return g_base.load() == vrcore::ue3::BaseOrientation::Full; }
void SetFullOrientation(bool full) {
  g_base = full ? vrcore::ue3::BaseOrientation::Full : vrcore::ue3::BaseOrientation::YawOnly;
}
bool SideBySide() { return g_sideBySide; }
void SetSideBySide(bool on) {
  if (g_installed) g_sideBySide = on;
}
float EyeSeparation() { return g_eyeSeparation; }
void SetEyeSeparation(float uu) { g_eyeSeparation = std::clamp(uu, 0.0f, 1000.0f); }

void Save(const vrcore::Config& config) {
  config.SetFloat("VR", "WorldScale", g_unitsPerMeter);
  config.Set("VR", "CameraOrientation", FullOrientation() ? "full" : "yaw");
  config.SetBool("Stereo", "TestSideBySide", g_sideBySide);
  config.SetFloat("Stereo", "EyeSeparation", g_eyeSeparation);
}

}  // namespace ens::scene_views
