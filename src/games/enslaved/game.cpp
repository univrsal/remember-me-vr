// Enslaved: Odyssey to the West Premium Edition (Ninja Theory, PC 2013; UE3).
// Steam app 245280.
//
// Runs the game windowed at a set size (window.h), maps UE3's reflection
// (object/type dumps), and renders the game's view as a stereo pair: in VR with
// the headset's eye poses and FOVs, submitted through vrcore's OpenXR
// compositor, or as a flat side-by-side test (scene_view_hooks.h).

#include <algorithm>
#include <cinttypes>
#include <string>

#include "vrcore/command_line.h"
#include "vrcore/compositor.h"
#include "vrcore/game.h"
#include "vrcore/gamepad.h"
#include "vrcore/hot_reload.h"
#include "vrcore/input_capture.h"
#include "vrcore/key_edge.h"
#include "vrcore/log.h"
#include "vrcore/menu.h"
#include "vrcore/process.h"
#include "vrcore/scene_tap.h"
#include "vrcore/ue3.h"
#include "vrcore/ue3_free_cam.h"
#include "vrcore/ue3_motion_blur.h"
#include "vrcore/ue3_render_size.h"
#include "menu.h"
#include "render_size.h"
#include "scene_view_hooks.h"
#include "window.h"

namespace {

namespace input_capture = vrcore::input_capture;
namespace menu = vrcore::menu;
namespace gamepad = vrcore::gamepad;

// PE file-header timestamp (IMAGE_FILE_HEADER::TimeDateStamp) of the Steam build
// the module is written against (Dec 17 2013).
constexpr uint32_t kKnownTimestamp = 0x52b0847e;

// GSystemSettings.bAllowMotionBlur (docs/enslaved-engine-map.md "Motion blur").
constexpr uint32_t kAllowMotionBlur = 0x02434474;

class Enslaved final : public vrcore::Game {
 public:
  vrcore::GameInfo Info() const override { return {"Enslaved", L"EnslavedVR", L"Enslaved.exe", kKnownTimestamp}; }

  void OnAttach(const vrcore::Config& config, bool knownBuild) override {
    knownBuild_ = knownBuild;
    // Before engine init creates the viewport (no SteamStub: the code is final already).
    ens::window::Configure(config);
    ens::window::Install(knownBuild);
    ConfigureVr(config);
    vrcore::ue3::free_cam::Configure(config);
    vrcore::ue3::motion_blur::Configure(config, knownBuild ? kAllowMotionBlur : 0);
    instance_ = this;
    // The config menu (F6): reads the pad and the game's keyboard/mouse input
    // while it's open (input hooks: scene_views, once the viewport exists).
    // In VR the controllers are player 0's pad, laid out for Enslaved.
    gamepad::Configure(config, vrEnabled_ ? &compositor_ : nullptr, PadMapping());
    gamepad::Install(/*early=*/true);
    // Enslaved's older UE3 has InputKey / InputAxis one vtable slot earlier
    // than Remember Me's (UGameViewportClient vtable 0x01DFAEA8: +0x10, +0x18).
    input_capture::Options inputOptions;
    inputOptions.inputKeySlot = 0x10;
    inputOptions.inputAxisSlot = 0x18;
    input_capture::Configure(config, inputOptions);
    input_capture::SetNameLookup(&NameOf);
    ens::menu::Configure(config, vrEnabled_ && vrStereo_ ? &compositor_ : nullptr);
    // View setup: VR stereo, the flat side-by-side test, logging.
    ens::scene_views::Configure(config, vrEnabled_ && vrStereo_ ? &compositor_ : nullptr);
    ens::scene_views::Install(knownBuild);
    // DllMain: before the exe's CRT reads its command line.
    if (config.GetBool("Game", "SkipIntroMovies", true)) vrcore::command_line::Append(L"-nostartupmovies");

    ue3Discover_ = config.GetBool("UE3", "Discover", true);
    ue3DumpOnStart_ = config.GetBool("UE3", "DumpObjectsOnStart", true);
    ue3DumpKey_ = config.GetInt("UE3", "DumpObjectsKey", 0x78);  // F9
    traceKey_ = config.GetInt("Debug", "TraceFrameKey", 0x76);     // F7
  }

  // Before the engine creates its viewport (and with it the D3D9 device).
  void OnDirect3DCreated() override { ens::render_size::Install(knownBuild_); }

  bool LetterboxPresent() const override { return vrcore::render_size::Managed(); }

  void AdjustPresentParameters(D3DPRESENT_PARAMETERS& params) override {
    vrcore::render_size::AdjustPresentParameters(params);
  }

  void OnDeviceCreated(IDirect3DDevice9*, const D3DPRESENT_PARAMETERS& params, const vrcore::DxvkInterop* dxvk) override {
    VR_LOG_INFO("game device: backbuffer %ux%u, %s, %u buffer(s), swap effect %d, %s", params.BackBufferWidth,
                params.BackBufferHeight, params.Windowed ? "windowed" : "fullscreen", params.BackBufferCount,
                params.SwapEffect, dxvk ? "DXVK interop available" : "no DXVK interop");
    vrcore::render_size::OnDevice(params.hDeviceWindow, params.BackBufferWidth, params.BackBufferHeight);
    gamepad::Install(/*early=*/false);
    if (vrEnabled_ && !dxvk) {
      VR_LOG_WARN("VR output needs DXVK's d3d9.dll (Proton's default, or dxvk next to the exe on Windows)");
    }
    // The engine is initialised by now (its device comes from the viewport).
    if (ue3Discover_ && !reflection_.Valid() && reflection_.Discover()) {
      reflection_.DiscoverTypes();
      // Not again on every hot reload: the dump takes a moment on the render thread.
      if (ue3DumpOnStart_ && vrcore::hot_reload::Generation() <= 1) {
        vrcore::ue3::DumpToModDirectory(reflection_, "start");
      }
    }
  }

  void OnPresent(IDirect3DDevice9* device) override {
    if (dumpKey_.Pressed(ue3DumpKey_) && reflection_.Valid()) vrcore::ue3::DumpToModDirectory(reflection_, "hotkey");
    if (toggleKey_.Pressed(ens::scene_views::ToggleKey())) ens::scene_views::ToggleSideBySide();
    // Development: a file EnslavedVR.trace next to the DLL traces the next
    // frame like the trace key (and is deleted), checked about once a second.
    if (frames_ % 60 == 0) {
      const std::wstring trigger = vrcore::ModDirectory() + L"EnslavedVR.trace";
      if (GetFileAttributesW(trigger.c_str()) != INVALID_FILE_ATTRIBUTES && DeleteFileW(trigger.c_str()) &&
          vrcore::scene_tap::Enabled()) {
        VR_LOG_INFO("tracing the next frame's draws (EnslavedVR.trace)");
        vrcore::scene_tap::TraceFrames(1);
      }
    }
    if (traceKeyEdge_.Pressed(traceKey_)) {
      if (vrcore::scene_tap::Enabled()) {
        VR_LOG_INFO("tracing the next frame's draws (scene tap)");
        vrcore::scene_tap::TraceFrames(1);
      } else {
        VR_LOG_WARN("frame trace needs the scene tap ([VR] Enabled=1, StereoSource=scene)");
      }
    }
    vrcore::ue3::motion_blur::Update();
    // Config menu: rendered before the compositor, which shows it on its own
    // panel, and drawn into the window afterwards.
    ens::window::Tick();
    input_capture::Poll();
    IDirect3DTexture9* menuTexture = menu::Render(device);
    if (vrEnabled_) {
      // Blocks in xrWaitFrame while the session runs: paces the game to the headset.
      // Full-frame UI layout: no scene texture (the backbuffer holds the scene
      // without UI); frames without a 3D scene (title cards, 2D screens) go
      // on the flat screen.
      IDirect3DTexture9* scene = vrcore::scene_tap::Take();
      IDirect3DTexture9* ui = vrcore::scene_tap::TakeUi();
      const bool stereoAllowed = !vrcore::scene_tap::Enabled() || vrcore::scene_tap::SceneDrawnThisFrame();
      compositor_.OnPresent(device, scene, ui, menuTexture, stereoAllowed);
      // The UI goes to its panel only while the headset shows stereo frames;
      // otherwise it stays in the window (takes effect from the next frame).
      vrcore::scene_tap::EnableUiRedirect(uiPanel_ && compositor_.StereoActive());
      vrcore::render_size::OnEyeSize(compositor_.EyeWidth(), compositor_.EyeHeight());
      if (scene) scene->Release();
      if (ui) ui->Release();
    }
    menu::DrawToWindow(device);
    ++frames_;
  }

  void OnBeforeReset(IDirect3DDevice9*) override {
    compositor_.OnDeviceChanged();
    menu::ReleaseDeviceResources();
  }

  void OnUnload(IDirect3DDevice9* device) override {
    vrcore::ue3::motion_blur::Restore();
    // Hot reload: the next generation starts its own OpenXR session.
    if (device) {
      compositor_.Shutdown(device);
      menu::Shutdown();
    }
    VR_LOG_INFO("frames presented: %" PRIu64, frames_);
  }
  void OnDetach() override { VR_LOG_INFO("frames presented: %" PRIu64, frames_); }

 private:
  // VR controllers as Enslaved's pad (MonkeyInput.ini: A jump, B grab /
  // counter, X attack, Y heavy attack, LB look at Trip, RB distract, LT aim,
  // RT block, RS click cloud, D-pad Trip commands, Back skips cutscenes).
  // With the left thumb on the move stick, everything that goes with a
  // direction (jump, evade) or is pressed often in a fight (attack, counter)
  // is on the right hand: A = jump, B = attack, grip = grab / counter (a
  // squeeze). Left hand: A = heavy attack, B = distract, grip = look at Trip.
  // Triggers, stick clicks and trackpads as in the default layout.
  static gamepad::Mapping PadMapping() {
    gamepad::Mapping m = gamepad::DefaultMapping();
    const auto set = [&m](gamepad::Source s, WORD button) { m.button[static_cast<int>(s)] = button; };
    set(gamepad::Source::RightA, XINPUT_GAMEPAD_A);
    set(gamepad::Source::RightB, XINPUT_GAMEPAD_X);
    set(gamepad::Source::RightGrip, XINPUT_GAMEPAD_B);
    set(gamepad::Source::LeftA, XINPUT_GAMEPAD_Y);
    set(gamepad::Source::LeftB, XINPUT_GAMEPAD_RIGHT_SHOULDER);
    set(gamepad::Source::LeftGrip, XINPUT_GAMEPAD_LEFT_SHOULDER);
    return m;
  }

  void ConfigureVr(const vrcore::Config& config) {
    vrEnabled_ = config.GetBool("VR", "Enabled", true);
    vrcore::Compositor::Settings defaults;
    // Enslaved's HUD text has a fixed pixel size: a close, fairly large panel
    // keeps it readable at the headset's render resolution.
    defaults.uiDistance = 0.56f;
    defaults.uiWidth = 1.53f;
    defaults.appName = "Enslaved VR";
    vrcore::Compositor::Settings vr = vrcore::Compositor::Settings::FromConfig(config, defaults);
    vrStereo_ = vr.mode == vrcore::Compositor::Mode::Stereo;
    // Render at the headset's resolution whatever the window size (stereo only;
    // the window stays at [Window] Width x Height).
    vrcore::render_size::Configure(config, vrEnabled_ && vrStereo_, vrEnabled_);
    vr.windowSizeHint = false;
    compositor_.Configure(vr);
    // Splits each frame's backbuffer work into scene and UI (hooks D3D9 draws:
    // before the device exists). Enslaved's scene reaches the backbuffer as
    // one post-process draw per view, sampling the HDR scene colour; the UI
    // (HUD, subtitles, menus: UE3 Canvas) follows over the full frame. With
    // the UI panel, stereo frames' UI goes to its own texture, shown on a
    // floating panel; the backbuffer keeps the scene only. Not drawn into the
    // window as well: the eyes are copied from the backbuffer at Present.
    const bool sceneTap = vrEnabled_ && config.GetString("VR", "StereoSource", "scene") == "scene";
    vrcore::scene_tap::Enable(sceneTap);
    vrcore::scene_tap::SetUiLayout(vrcore::scene_tap::UiLayout::FullFrame);
    uiPanel_ = sceneTap && config.GetBool("VR", "UiPanel", true);
    vrcore::scene_tap::EnableUiRedirect(false);  // from the first stereo frame on (OnPresent)
    vrcore::scene_tap::EnableUiMirror(false);
    // HUD elements in the screen's corners are out of view in VR: pull the
    // outer thirds of the UI inwards (menus keep their layout).
    vrcore::scene_tap::SetUiPullIn(config.GetFloat("VR", "UiPullInX", 0.19f), config.GetFloat("VR", "UiPullInY", 0.06f));
    VR_LOG_INFO("VR %s: mode %s, screen fallback %.1f m wide at %.1f m, recenter key 0x%02x",
                vrEnabled_ ? "on" : "off", vrStereo_ ? "stereo" : "screen", vr.screenWidth, vr.screenDistance,
                vr.recenterKey);
  }

  bool ue3Discover_ = true;
  bool ue3DumpOnStart_ = true;
  int ue3DumpKey_ = 0;
  vrcore::KeyEdge dumpKey_;
  vrcore::KeyEdge toggleKey_;
  int traceKey_ = 0;
  vrcore::KeyEdge traceKeyEdge_;
  vrcore::ue3::Reflection reflection_;
  // FName text for the menu's input capture ("" until reflection is mapped).
  static inline Enslaved* instance_ = nullptr;
  static std::string NameOf(int32_t index) {
    return instance_ && instance_->reflection_.Valid() ? instance_->reflection_.Name(index) : std::string();
  }

  bool knownBuild_ = false;
  bool vrEnabled_ = true;
  bool vrStereo_ = true;
  bool uiPanel_ = false;
  vrcore::Compositor compositor_;
  uint64_t frames_ = 0;
};

}  // namespace

vrcore::Game& vrcore::GetGame() {
  static Enslaved game;
  return game;
}
