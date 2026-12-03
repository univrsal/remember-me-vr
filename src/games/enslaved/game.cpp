// Enslaved: Odyssey to the West Premium Edition (Ninja Theory, PC 2013; UE3).
// Steam app 245280.
//
// First step: run the game windowed at a set size (window.h) and map UE3's reflection
// (object/type dumps for finding the engine's camera and view setup), and log the
// view setup, and render it as a flat side-by-side pair (scene_view_hooks.h).
// No VR yet.

#include <cinttypes>
#include <string>

#include "vrcore/command_line.h"
#include "vrcore/game.h"
#include "vrcore/hot_reload.h"
#include "vrcore/log.h"
#include "vrcore/process.h"
#include "vrcore/ue3.h"
#include "scene_view_hooks.h"
#include "window.h"

namespace {

// PE file-header timestamp (IMAGE_FILE_HEADER::TimeDateStamp) of the Steam build
// the module is written against (Dec 17 2013).
constexpr uint32_t kKnownTimestamp = 0x52b0847e;

class Enslaved final : public vrcore::Game {
 public:
  vrcore::GameInfo Info() const override { return {"Enslaved", L"EnslavedVR", L"Enslaved.exe", kKnownTimestamp}; }

  void OnAttach(const vrcore::Config& config, bool knownBuild) override {
    // Before engine init creates the viewport (no SteamStub: the code is final already).
    ens::window::Configure(config);
    ens::window::Install(knownBuild);
    // View setup: logging and the flat side-by-side stereo test.
    ens::scene_views::Configure(config);
    ens::scene_views::Install(knownBuild);
    // DllMain: before the exe's CRT reads its command line.
    if (config.GetBool("Game", "SkipIntroMovies", true)) vrcore::command_line::Append(L"-nostartupmovies");

    ue3Discover_ = config.GetBool("UE3", "Discover", true);
    ue3DumpOnStart_ = config.GetBool("UE3", "DumpObjectsOnStart", true);
    ue3DumpKey_ = config.GetInt("UE3", "DumpObjectsKey", 0x78);  // F9
  }

  void OnDeviceCreated(IDirect3DDevice9*, const D3DPRESENT_PARAMETERS& params, const vrcore::DxvkInterop* dxvk) override {
    VR_LOG_INFO("game device: backbuffer %ux%u, %s, %u buffer(s), swap effect %d, %s", params.BackBufferWidth,
                params.BackBufferHeight, params.Windowed ? "windowed" : "fullscreen", params.BackBufferCount,
                params.SwapEffect, dxvk ? "DXVK interop available" : "no DXVK interop");
    // The engine is initialised by now (its device comes from the viewport).
    if (ue3Discover_ && !reflection_.Valid() && reflection_.Discover()) {
      reflection_.DiscoverTypes();
      // Not again on every hot reload: the dump takes a moment on the render thread.
      if (ue3DumpOnStart_ && vrcore::hot_reload::Generation() <= 1) DumpObjects("start");
    }
  }

  void OnPresent(IDirect3DDevice9*) override {
    if (ue3DumpKey_) {
      const bool down = (GetAsyncKeyState(ue3DumpKey_) & 0x8000) != 0;
      if (down && !dumpKeyDown_ && reflection_.Valid()) DumpObjects("hotkey");
      dumpKeyDown_ = down;
    }
    if (const int key = ens::scene_views::ToggleKey()) {
      const bool down = (GetAsyncKeyState(key) & 0x8000) != 0;
      if (down && !toggleKeyDown_) ens::scene_views::ToggleSideBySide();
      toggleKeyDown_ = down;
    }
    ++frames_;
  }

  void OnUnload(IDirect3DDevice9*) override { VR_LOG_INFO("frames presented: %" PRIu64, frames_); }
  void OnDetach() override { VR_LOG_INFO("frames presented: %" PRIu64, frames_); }

 private:
  void DumpObjects(const char* why) {
    const std::wstring path = vrcore::ModDirectory() + L"EnslavedVR_objects.txt";
    const int count = reflection_.DumpObjects(path.c_str());
    VR_LOG_INFO("ue3: dumped %d objects (%s) to %s", count, why, vrcore::Narrow(path).c_str());
    if (reflection_.TypesValid()) {
      const std::wstring typesPath = vrcore::ModDirectory() + L"EnslavedVR_types.txt";
      const int structs = reflection_.DumpTypes(typesPath.c_str());
      VR_LOG_INFO("ue3: dumped %d classes/structs (%s) to %s", structs, why, vrcore::Narrow(typesPath).c_str());
    }
  }

  bool ue3Discover_ = true;
  bool ue3DumpOnStart_ = true;
  int ue3DumpKey_ = 0;
  bool dumpKeyDown_ = false;
  bool toggleKeyDown_ = false;
  vrcore::ue3::Reflection reflection_;
  uint64_t frames_ = 0;
};

}  // namespace

vrcore::Game& vrcore::GetGame() {
  static Enslaved game;
  return game;
}
