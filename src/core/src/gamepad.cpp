#include "vrcore/gamepad.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include "vrcore/hook.h"
#include "vrcore/input_capture.h"
#include "vrcore/log.h"

namespace vrcore::gamepad {
namespace {

using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using SetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);

GetStateFn g_origGetState = nullptr;
SetStateFn g_origSetState = nullptr;
vrcore::Compositor* g_compositor = nullptr;
bool g_enabled = true;
float g_gripThreshold = 0.5f;
bool g_loggedUse = false;
bool g_loggedConnected = false;
std::atomic<void (*)()> g_pollCallback{nullptr};

std::mutex g_mutex;  // XInput may be polled from more than one thread

XINPUT_GAMEPAD g_last{};
DWORD g_packet = 0;
bool g_grip[2] = {false, false};

SHORT Axis(float v) {
  v = std::clamp(v, -1.0f, 1.0f);
  return static_cast<SHORT>(v >= 0 ? v * 32767.0f : v * 32768.0f);
}

BYTE Trigger(float v) { return static_cast<BYTE>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

XINPUT_GAMEPAD FromControllers(const vrcore::xr::ControllerState& s) {
  XINPUT_GAMEPAD pad{};
  pad.sThumbLX = Axis(s.stick[0][0]);
  pad.sThumbLY = Axis(s.stick[0][1]);
  pad.sThumbRX = Axis(s.stick[1][0]);
  pad.sThumbRY = Axis(s.stick[1][1]);
  pad.bLeftTrigger = Trigger(s.trigger[0]);
  pad.bRightTrigger = Trigger(s.trigger[1]);
  WORD b = 0;
  if (s.primary[1]) b |= XINPUT_GAMEPAD_A;
  if (s.secondary[1]) b |= XINPUT_GAMEPAD_B;
  if (s.primary[0]) b |= XINPUT_GAMEPAD_X;
  if (s.secondary[0]) b |= XINPUT_GAMEPAD_Y;
  // Grips with a little hysteresis (analog squeeze).
  for (int h = 0; h < 2; ++h) {
    if (s.grip[h] > g_gripThreshold) g_grip[h] = true;
    if (s.grip[h] < g_gripThreshold - 0.15f) g_grip[h] = false;
  }
  if (g_grip[0]) b |= XINPUT_GAMEPAD_LEFT_SHOULDER;
  if (g_grip[1]) b |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
  if (s.stickClick[0]) b |= XINPUT_GAMEPAD_LEFT_THUMB;
  if (s.stickClick[1]) b |= XINPUT_GAMEPAD_RIGHT_THUMB;
  if (s.padPress[1] || s.menu[0]) b |= XINPUT_GAMEPAD_START;
  if (s.padPress[0]) {
    const float x = s.pad[0][0], y = s.pad[0][1];
    if (std::hypot(x, y) < 0.5f) {
      b |= XINPUT_GAMEPAD_BACK;
    } else if (std::fabs(x) > std::fabs(y)) {
      b |= x > 0 ? XINPUT_GAMEPAD_DPAD_RIGHT : XINPUT_GAMEPAD_DPAD_LEFT;
    } else {
      b |= y > 0 ? XINPUT_GAMEPAD_DPAD_UP : XINPUT_GAMEPAD_DPAD_DOWN;
    }
  }
  pad.wButtons = b;
  return pad;
}

// Per stick, the one pushed further wins.
void Merge(XINPUT_GAMEPAD& vr, const XINPUT_GAMEPAD& real) {
  vr.wButtons |= real.wButtons;
  vr.bLeftTrigger = std::max(vr.bLeftTrigger, real.bLeftTrigger);
  vr.bRightTrigger = std::max(vr.bRightTrigger, real.bRightTrigger);
  const auto mag = [](SHORT x, SHORT y) { return std::hypot(static_cast<float>(x), static_cast<float>(y)); };
  if (mag(real.sThumbLX, real.sThumbLY) > mag(vr.sThumbLX, vr.sThumbLY)) {
    vr.sThumbLX = real.sThumbLX;
    vr.sThumbLY = real.sThumbLY;
  }
  if (mag(real.sThumbRX, real.sThumbRY) > mag(vr.sThumbRX, vr.sThumbRY)) {
    vr.sThumbRX = real.sThumbRX;
    vr.sThumbRY = real.sThumbRY;
  }
}

// Player 0's state as the VR controllers and a real pad give it (caller holds
// g_mutex). `result`/`state`: the real XInputGetState's. Returns the result
// the game should get.
DWORD Compose(DWORD result, XINPUT_STATE* state) {
  if (!VrControllers()) return result;
  const vrcore::xr::ControllerState controllers = g_compositor->Controllers();
  if (!controllers.active) {
    if (result == ERROR_SUCCESS) return result;  // a real gamepad: as is
    // Report player 0 as connected from the start (the VR controllers only
    // become active once the OpenXR session is focused): neutral state.
    std::memset(state, 0, sizeof(*state));
    if (!g_loggedConnected) {
      g_loggedConnected = true;
      VR_LOG_INFO("gamepad: reporting player 0 as a connected gamepad (VR controllers not active yet)");
    }
    return ERROR_SUCCESS;
  }
  XINPUT_GAMEPAD pad = FromControllers(controllers);
  if (result == ERROR_SUCCESS) Merge(pad, state->Gamepad);
  state->Gamepad = pad;
  if (!g_loggedUse) {
    g_loggedUse = true;
    VR_LOG_INFO("gamepad: VR controllers reported as player 0's gamepad%s",
                result == ERROR_SUCCESS ? " (merged with a connected gamepad)" : "");
  }
  return ERROR_SUCCESS;
}

DWORD WINAPI HookGetState(DWORD user, XINPUT_STATE* state) {
  if (user == 0 && VrControllers()) {
    if (void (*callback)() = g_pollCallback.load()) callback();
  }
  DWORD result = g_origGetState(user, state);
  if (user != 0 || !state) return result;
  std::lock_guard<std::mutex> lock(g_mutex);
  result = Compose(result, state);
  if (result != ERROR_SUCCESS) return result;
  // Menu / free camera: the game gets a neutral pad (the mod uses it).
  if (vrcore::input_capture::SwallowPad(state->Gamepad)) state->Gamepad = XINPUT_GAMEPAD{};
  // Own packet numbers: they change whenever what the game sees changes.
  if (std::memcmp(&state->Gamepad, &g_last, sizeof(g_last)) != 0) {
    g_last = state->Gamepad;
    ++g_packet;
  }
  state->dwPacketNumber = g_packet;
  return result;
}

DWORD WINAPI HookSetState(DWORD user, XINPUT_VIBRATION* vibration) {
  const DWORD result = g_origSetState(user, vibration);
  if (g_enabled && user == 0 && vibration && g_compositor) {
    // Left motor: low frequency, right: high frequency; map to the hands.
    g_compositor->Vibrate(vibration->wLeftMotorSpeed / 65535.0f, vibration->wRightMotorSpeed / 65535.0f);
  }
  if (g_enabled && user == 0 && g_compositor && g_compositor->Controllers().active) return ERROR_SUCCESS;
  return result;
}

}  // namespace

void Configure(const vrcore::Config& config, vrcore::Compositor* compositor) {
  g_compositor = compositor;
  g_enabled = config.GetBool("Input", "VRControllers", true);
  g_gripThreshold = config.GetFloat("Input", "GripThreshold", g_gripThreshold);
}

bool VrControllers() { return g_enabled && g_compositor; }

void SetPollCallback(void (*callback)()) { g_pollCallback = callback; }

bool ReadPad(XINPUT_GAMEPAD& pad) {
  if (!g_origGetState) return false;
  XINPUT_STATE state{};
  DWORD result = g_origGetState(0, &state);
  std::lock_guard<std::mutex> lock(g_mutex);
  result = Compose(result, &state);
  if (result != ERROR_SUCCESS) return false;
  pad = state.Gamepad;
  return true;
}

void Install(bool early) {
  // Always: the menu (and e.g. a free camera) read the pad and hide it from the game.
  if (g_origGetState) return;
  HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
  if (!xinput && early) return;  // DllMain: no LoadLibrary; try again later
  if (!xinput) xinput = LoadLibraryW(L"xinput1_3.dll");
  if (!xinput) {
    VR_LOG_WARN("gamepad: xinput1_3.dll not loaded; the mod can't use a gamepad (nor VR controllers as one)");
    return;
  }
  // Imported by ordinal: 2 = XInputGetState, 3 = XInputSetState.
  auto getState = reinterpret_cast<void*>(GetProcAddress(xinput, MAKEINTRESOURCEA(2)));
  auto setState = reinterpret_cast<void*>(GetProcAddress(xinput, MAKEINTRESOURCEA(3)));
  const bool ok = getState && setState &&
                  vrcore::hook::Install("XInputGetState", getState, reinterpret_cast<void*>(&HookGetState),
                                        reinterpret_cast<void**>(&g_origGetState)) &&
                  vrcore::hook::Install("XInputSetState", setState, reinterpret_cast<void*>(&HookSetState),
                                        reinterpret_cast<void**>(&g_origSetState));
  VR_LOG_INFO("gamepad hooks %s%s", !ok ? "FAILED" : VrControllers() ? "installed (VR controllers act as player 0's gamepad)"
                                                                     : "installed (mod input only)",
              early ? " at attach" : "");
}

}  // namespace vrcore::gamepad
