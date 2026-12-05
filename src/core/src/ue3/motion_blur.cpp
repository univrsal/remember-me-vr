#include "vrcore/ue3_motion_blur.h"

#include <atomic>

#include "imgui.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"

namespace vrcore::ue3::motion_blur {
namespace {

std::atomic<bool> g_disable{true};
uint32_t g_flagAddress = 0;  // preferred base; 0 = unknown
bool g_forced = false;
bool g_logged = false;
uint32_t g_original = 1;

uintptr_t LiveAddress() { return reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(g_flagAddress)); }

void Write(uintptr_t address, uint32_t value) { *reinterpret_cast<volatile uint32_t*>(address) = value; }

}  // namespace

void Configure(const vrcore::Config& config, uint32_t flagAddress) {
  g_disable = config.GetBool("VR", "DisableMotionBlur", true);
  g_flagAddress = flagAddress;
}

void Save(const vrcore::Config& config) { config.SetBool("VR", "DisableMotionBlur", g_disable.load()); }

void Update() {
  if (!g_flagAddress) return;
  const uintptr_t address = LiveAddress();
  uint32_t value = 0;
  if (!vrcore::mem::Read(address, value)) return;
  // Switched off (also from the config menu): the game's value goes back.
  if (!g_disable.load()) {
    if (g_forced) {
      g_forced = false;
      Write(address, g_original);
      VR_LOG_INFO("motion blur: restored the game's setting (%u)", g_original);
    }
    return;
  }
  if (!g_forced) {
    g_forced = true;
    g_original = value;
    if (!g_logged) {
      g_logged = true;
      VR_LOG_INFO("motion blur: GSystemSettings.bAllowMotionBlur was %u; disabled", value);
    }
  } else if (value != 0) {
    g_original = value;  // the game reapplied its settings: remember what it wants
  }
  if (value != 0) Write(address, 0);
}

void Restore() {
  if (!g_forced) return;
  g_forced = false;
  Write(LiveAddress(), g_original);
}

void MenuControls() {
  ImGui::BeginDisabled(!g_flagAddress);
  bool off = g_disable.load();
  if (ImGui::Checkbox("Disable motion blur", &off)) g_disable = off;
  ImGui::EndDisabled();
}

}  // namespace vrcore::ue3::motion_blur
