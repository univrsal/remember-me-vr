#include <windows.h>

#include "internal.h"
#include "vrcore/config.h"
#include "vrcore/game.h"
#include "vrcore/hook.h"
#include "vrcore/hot_reload.h"
#include "vrcore/hot_reload_abi.h"
#include "vrcore/log.h"
#include "vrcore/process.h"

namespace vrcore::detail {
namespace {

bool g_active = false;
const VrModHost* g_host = nullptr;  // hot-reload builds: the loader's interface

}  // namespace

const VrModHost* Host() { return g_host; }

// Release builds: runs under the loader lock (DllMain). Hot-reload builds: the
// same for generation 1, the loader's reload thread for later ones.
// No thread waits, no COM, nothing that could need another DLL's DllMain.
// Hooks are installed here; everything that touches game code waits for
// Game::OnDeviceCreated (SteamStub has decrypted .text by then).
// `dirModule`: the module whose directory holds the .ini/.log (the proxy DLL).
bool Attach(HMODULE dirModule) {
  InitProcessInfo(dirModule);
  Game& game = GetGame();
  const GameInfo info = game.Info();

  const std::wstring base = ModDirectory() + info.modName;
  const Config config(base + L".ini");
  if (!config.GetBool("Core", "Enabled", true)) return false;  // pure proxy, no log, no hooks

  log::Open((base + L".log").c_str());
  log::SetLevel(log::ParseLevel(config.GetString("Log", "Level", "info").c_str(), log::Level::Info));

  const ExeInfo& exe = Exe();
  if (hot_reload::Generation() > 1) {
    VR_LOG_INFO("%s VR mod, built " __DATE__ " " __TIME__ ": hot reload, generation %u", info.name,
                hot_reload::Generation());
  } else {
    VR_LOG_INFO("%s VR mod, built " __DATE__ " " __TIME__, info.name);
    VR_LOG_INFO("config: %s (%s)", Narrow(config.Path()).c_str(), config.Exists() ? "found" : "missing, using defaults");
    VR_LOG_INFO("host: %s base=%p preferred=0x%08x size=0x%08x timestamp=0x%08x", Narrow(exe.path).c_str(),
                static_cast<void*>(exe.base), exe.preferredBase, exe.imageSize, exe.timestamp);
  }

  if (lstrcmpiW(exe.fileName.c_str(), info.exeName) != 0) {
    VR_LOG_WARN("host is not %s; staying inactive (proxy only)", Narrow(info.exeName).c_str());
    return false;
  }
  const bool knownBuild = info.knownTimestamp == 0 || exe.timestamp == info.knownTimestamp;
  if (!knownBuild) {
    VR_LOG_WARN("unknown game build (timestamp 0x%08x, expected 0x%08x): game-code hooks may not match",
                exe.timestamp, info.knownTimestamp);
  }

  if (!hook::Init()) return false;
  InstallVulkanExtensionHooks();
  if (!InstallD3D9Hooks()) VR_LOG_ERROR("D3D9 hooks not installed; mod inactive");
  g_active = true;
  StartHangWatchdog(static_cast<unsigned>(config.GetInt("Debug", "HangDumpSeconds", 5)));
  game.OnAttach(config, knownBuild);
  // A reload: the game's device exists already. Its Present hooks go in now;
  // the rest of the device setup runs on the render thread at the next Present.
  if (hot_reload::Generation() > 1) AdoptDevice();
  return true;
}

void Detach() {
  if (!g_active) return;
  GetGame().OnDetach();
  hook::Shutdown();
  VR_LOG_INFO("detached");
}

bool ReloadPending() { return g_host && g_active && g_host->reloadPending(); }

// Hot reload: tears this generation down so the next one can take over.
// `device` non-null: on the render thread right after a Present, device alive.
// Null: before the game created its device (any thread).
void UnloadForReload(IDirect3DDevice9* device) {
  if (!g_active) return;
  g_active = false;
  VR_LOG_INFO("hot reload: unloading generation %u", hot_reload::Generation());
  // First, so nothing new enters this module. The hooks are only disabled,
  // not removed: a game thread may still be inside a detour, about to call
  // its trampoline. The module and MinHook's trampolines stay mapped for a
  // while after unloaded() (see the loader).
  hook::DisableAll();
  // Let in-flight detours on other threads (game thread) return before their
  // state goes away. Bounded, so it can't deadlock on a thread that waits for us.
  Sleep(20);
  if (device) StoreDeviceForReload(device);
  GetGame().OnUnload(device);
  if (device) ReleaseD3D9Resources();
  StopHangWatchdog();
  VR_LOG_INFO("hot reload: generation %u unloaded", hot_reload::Generation());
  log::Close();
  g_host->unloaded();
}

}  // namespace vrcore::detail

namespace vrcore::hot_reload {

bool Active() { return detail::Host() != nullptr; }
uint32_t Generation() { return detail::Host() ? detail::Host()->generation : 0; }

bool Store(const char* key, const void* data, uint32_t size) {
  return detail::Host() && detail::Host()->store(key, data, size) != 0;
}

uint32_t Fetch(const char* key, void* out, uint32_t capacity) {
  return detail::Host() ? detail::Host()->fetch(key, out, capacity) : 0;
}

}  // namespace vrcore::hot_reload

#ifdef VRCORE_HOT_RELOAD

// Reloadable module: the loader (the proxy DLL) drives the lifetime.
extern "C" __declspec(dllexport) int vrmod_load(const VrModHost* host) {
  using namespace vrcore::detail;
  if (!host || host->size < sizeof(VrModHost) || host->version != VRMOD_HOST_VERSION) return 0;
  g_host = host;
  return Attach(host->loader) ? 1 : 0;
}

extern "C" __declspec(dllexport) int vrmod_request_unload() {
  using namespace vrcore::detail;
  // Device first: the render thread may be unloading right now (it clears
  // g_active), and it signals unloaded() itself when it's done.
  if (HasDevice()) return 0;  // UnloadForReload at the next Present
  if (!g_active) return 1;    // inactive (e.g. wrong exe): nothing to tear down
  // No device yet, so no Present to wait for. (Startup only: a CreateDevice
  // racing with this still completes into the disabled module.)
  UnloadForReload(nullptr);
  return 1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
  return TRUE;
}

#else

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  switch (reason) {
    case DLL_PROCESS_ATTACH:
      DisableThreadLibraryCalls(instance);
      vrcore::detail::Attach(instance);
      break;
    case DLL_PROCESS_DETACH:
      // reserved != nullptr: the process is exiting; other DLLs may already be gone.
      if (!reserved) vrcore::detail::Detach();
      break;
  }
  return TRUE;
}

#endif
