#include "pad_registration.h"

#include <windows.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

#include <cstring>

#include "vrcore/gamepad.h"
#include "vrcore/hook.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"

namespace rm::pad_registration {
namespace {

template <typename T>
T ReadVA(uint32_t va) {
  T v{};
  vrcore::mem::Read(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(va)), v);
  return v;
}

// FUN_00C77850: the game's IDirectInput8::EnumDevices callback (stdcall,
// DIDEVICEINSTANCEW*, ref). It asks FUN_00C73700 (cdecl, const GUID*
// guidProduct; WMI "IG_" VID/PID check) whether the device is an XInput pad
// (0 = yes) and if so registers it as XInput pad number DAT_0166E4E4 (< 5,
// then incremented) in the game's device list. WM_DEVICECHANGE resets the
// count to 0 and re-enumerates.
constexpr uint32_t kEnumCallbackVA = 0x00C77850;
// push -1; push <SEH handler>: the handler address (bytes 3..6) is relocated, so it's checked via FromPreferredVA.
constexpr uint8_t kEnumCallbackPrologue[] = {0x6A, 0xFF, 0x68};
constexpr uint32_t kEnumCallbackSehHandlerVA = 0x011ACEB8;
constexpr uint32_t kIsXInputDeviceVA = 0x00C73700;
constexpr uint8_t kIsXInputDevicePrologue[] = {0x81, 0xEC, 0x8C, 0x00, 0x00, 0x00, 0x53, 0x56, 0x33, 0xDB};
constexpr uint32_t kXInputPadCountVA = 0x0166E4E4;
using EnumCallbackFn = BOOL(WINAPI*)(const DIDEVICEINSTANCEW*, void*);
using IsXInputDeviceFn = int(__cdecl*)(const GUID*);
EnumCallbackFn g_enumCallback = nullptr;
IsXInputDeviceFn g_origIsXInputDevice = nullptr;
bool g_loggedRegistration = false;

// Xbox 360 controller's DirectInput product GUID (VID 045E, PID 028E).
constexpr GUID kVirtualPadProduct = {0x028E045E, 0x0000, 0x0000, {0x00, 0x00, 0x50, 0x49, 0x44, 0x56, 0x49, 0x44}};
// Any instance GUID unique to the virtual pad.
constexpr GUID kVirtualPadInstance = {0x5652504D, 0x4F44, 0x4E54, {0x56, 0x52, 0x50, 0x41, 0x44, 0x00, 0x00, 0x01}};

int __cdecl HookIsXInputDevice(const GUID* product) {
  if (product && std::memcmp(product, &kVirtualPadProduct, sizeof(GUID)) == 0) return 0;  // XInput
  return g_origIsXInputDevice(product);
}

// Game thread (called from XInputGetState): if no XInput pad is registered
// (none found, or a rescan just reset the count), register the virtual pad.
void RegisterVirtualPad() {
  if (!g_enumCallback || !g_origIsXInputDevice) return;
  if (ReadVA<int32_t>(kXInputPadCountVA) != 0) return;
  static DIDEVICEINSTANCEW instance = [] {
    DIDEVICEINSTANCEW d{};
    d.dwSize = sizeof(d);
    d.guidInstance = kVirtualPadInstance;
    d.guidProduct = kVirtualPadProduct;
    d.dwDevType = DI8DEVTYPE_GAMEPAD | (DI8DEVTYPEGAMEPAD_STANDARD << 8) | DIDEVTYPE_HID;
    wcscpy(d.tszInstanceName, L"Controller (XBOX 360 For Windows)");
    wcscpy(d.tszProductName, L"Controller (XBOX 360 For Windows)");
    return d;
  }();
  g_enumCallback(&instance, nullptr);
  const int32_t count = ReadVA<int32_t>(kXInputPadCountVA);
  if (!g_loggedRegistration || count == 0) {
    g_loggedRegistration = true;
    VR_LOG_INFO("vr gamepad: registered player 0's gamepad with the game's device list (%s)",
                count > 0 ? "ok" : "FAILED, count still 0");
  }
}

}  // namespace

void Install() {
  if (!vrcore::gamepad::VrControllers() || g_origIsXInputDevice) return;
  void* callback = vrcore::Exe().FromPreferredVA(kEnumCallbackVA);
  void* isXInput = vrcore::Exe().FromPreferredVA(kIsXInputDeviceVA);
  const uint32_t sehHandler =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(kEnumCallbackSehHandlerVA)));
  if (!vrcore::mem::Matches(reinterpret_cast<uintptr_t>(callback), kEnumCallbackPrologue,
                            sizeof(kEnumCallbackPrologue)) ||
      !vrcore::mem::Matches(reinterpret_cast<uintptr_t>(callback) + sizeof(kEnumCallbackPrologue),
                            reinterpret_cast<const uint8_t*>(&sehHandler), sizeof(sehHandler)) ||
      !vrcore::mem::Matches(reinterpret_cast<uintptr_t>(isXInput), kIsXInputDevicePrologue,
                            sizeof(kIsXInputDevicePrologue))) {
    VR_LOG_WARN("vr gamepad: device enumeration code doesn't match this build; VR sticks need a real gamepad");
    return;
  }
  if (!vrcore::hook::Install("IsXInputDevice", isXInput, reinterpret_cast<void*>(&HookIsXInputDevice),
                             reinterpret_cast<void**>(&g_origIsXInputDevice))) {
    return;
  }
  g_enumCallback = reinterpret_cast<EnumCallbackFn>(callback);
  vrcore::gamepad::SetPollCallback(&RegisterVirtualPad);
  VR_LOG_INFO("vr gamepad: device registration installed");
}

}  // namespace rm::pad_registration
