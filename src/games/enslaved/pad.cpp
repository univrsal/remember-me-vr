#include "pad.h"

#include <cstring>

#include "input_capture.h"
#include "vrcore/hook.h"
#include "vrcore/log.h"

namespace ens::pad {
namespace {

using GetStateFn = DWORD(WINAPI*)(DWORD user, XINPUT_STATE* state);
GetStateFn g_origGetState = nullptr;
// Own packet numbers: they change whenever what the game sees changes.
XINPUT_GAMEPAD g_last{};
DWORD g_packet = 0;

DWORD WINAPI HookGetState(DWORD user, XINPUT_STATE* state) {
  const DWORD result = g_origGetState(user, state);
  if (user != 0 || !state || result != ERROR_SUCCESS) return result;
  // Menu open: the game gets a neutral pad (the menu uses it).
  if (input_capture::SwallowPad(state->Gamepad)) state->Gamepad = XINPUT_GAMEPAD{};
  if (std::memcmp(&state->Gamepad, &g_last, sizeof(g_last)) != 0) {
    g_last = state->Gamepad;
    ++g_packet;
  }
  state->dwPacketNumber = g_packet;
  return result;
}

}  // namespace

bool ReadPad(XINPUT_GAMEPAD& pad) {
  if (!g_origGetState) return false;
  XINPUT_STATE state{};
  if (g_origGetState(0, &state) != ERROR_SUCCESS) return false;
  pad = state.Gamepad;
  return true;
}

void Install(bool early) {
  if (g_origGetState) return;
  HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
  if (!xinput && early) return;  // DllMain: no LoadLibrary; try again later
  if (!xinput) xinput = LoadLibraryW(L"xinput1_3.dll");
  void* getState = xinput ? reinterpret_cast<void*>(GetProcAddress(xinput, MAKEINTRESOURCEA(2))) : nullptr;
  if (!getState) {
    VR_LOG_WARN("pad: xinput1_3.dll not available; the menu can't use a gamepad");
    return;
  }
  const bool ok = vrcore::hook::Install("XInputGetState", getState, reinterpret_cast<void*>(&HookGetState),
                                        reinterpret_cast<void**>(&g_origGetState));
  VR_LOG_INFO("pad: XInputGetState hook %s%s", ok ? "installed" : "FAILED", early ? " at attach" : "");
}

}  // namespace ens::pad
