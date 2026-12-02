#include "vrcore/hook.h"

#include <atomic>

#include <MinHook.h>

#include "vrcore/log.h"

namespace vrcore::hook {

bool Init() {
  const MH_STATUS status = MH_Initialize();
  if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) {
    VR_LOG_ERROR("MinHook init failed: %s", MH_StatusToString(status));
    return false;
  }
  return true;
}

void Shutdown() {
  MH_DisableHook(MH_ALL_HOOKS);
  MH_Uninitialize();
}

namespace {
// Set by DisableAll: this module is being unloaded (hot reload), so a detour
// still running (e.g. CreateDevice) must not hook anything new.
std::atomic<bool> g_retired{false};
}  // namespace

void DisableAll() {
  g_retired = true;
  const MH_STATUS status = MH_DisableHook(MH_ALL_HOOKS);
  if (status != MH_OK) VR_LOG_ERROR("disabling hooks failed: %s", MH_StatusToString(status));
}

bool Install(const char* name, void* target, void* detour, void** original) {
  if (g_retired) return false;
  MH_STATUS status = MH_CreateHook(target, detour, original);
  if (status == MH_OK) status = MH_EnableHook(target);
  if (status != MH_OK) {
    VR_LOG_ERROR("hook %s @ %p failed: %s", name, target, MH_StatusToString(status));
    return false;
  }
  VR_LOG_DEBUG("hooked %s @ %p", name, target);
  return true;
}

}  // namespace vrcore::hook
