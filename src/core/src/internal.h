#pragma once

#include <windows.h>

#include <d3d9.h>

#include <string>
#include <vector>

#include "vrcore/hot_reload_abi.h"

namespace vrcore::detail {

bool Attach(HMODULE dirModule);
void Detach();

// Hot reload (dllmain.cpp). Host() is null in release builds.
const VrModHost* Host();
bool ReloadPending();
void UnloadForReload(IDirect3DDevice9* device);

bool InstallD3D9Hooks();
// d3d9_hooks.cpp, hot reload: whether the game's device has been seen (created
// or adopted); handing the device to the next generation; taking it over from
// the previous one (Present hooks now, the rest at the next Present).
bool HasDevice();
void StoreDeviceForReload(IDirect3DDevice9* device);
void AdoptDevice();
void ReleaseD3D9Resources();

// vk_extensions.cpp: adds OpenXR's Vulkan extensions to DXVK's instance and
// device on native Windows (DXVK only does it under Wine).
void InstallVulkanExtensionHooks();
const std::vector<std::string>& AddedVulkanInstanceExtensions();

// watchdog.cpp: logs all thread stacks when Presents stop for `seconds` (0 = off).
void StartHangWatchdog(unsigned seconds);
void StopHangWatchdog();  // waits for the thread to exit
void NoteHangWatchdogPresent();
// What the render thread is doing (a string literal, or null); shown in hang dumps.
void SetHangNote(const char* note);

}  // namespace vrcore::detail
