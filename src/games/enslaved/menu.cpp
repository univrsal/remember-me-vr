#include "menu.h"

#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "vrcore/input_capture.h"
#include "vrcore/gamepad.h"
#include "render_size.h"
#include "scene_view_hooks.h"
#include "window.h"
#include "vrcore/log.h"
#include "vrcore/process.h"
#include "vrcore/scene_tap.h"
#include "vrcore/xr_math.h"

namespace ens::menu {
namespace {

constexpr UINT kWidth = 1280;  // menu texture (VR panel aspect follows it)
constexpr UINT kHeight = 960;

Targets g_targets;
float g_cursorSpeed = 3.3f;  // [Menu] CursorSpeed: menu pixels per mouse count
constexpr float kWorldSizeReference = 50.0f;  // Unreal units per metre shown as world size 1
bool g_imguiReady = false;
bool g_backendReady = false;
IDirect3DDevice9* g_device = nullptr;  // identity only
IDirect3DTexture9* g_texture = nullptr;  // D3DPOOL_DEFAULT render target
IDirect3DSurface9* g_surface = nullptr;
bool g_renderedThisFrame = false;
bool g_wasOpen = false;
ImVec2 g_cursor{kWidth * 0.5f, kHeight * 0.5f};
LARGE_INTEGER g_lastTick{};
int g_laserHand = 1;            // controller whose laser drives the cursor (last to click)
bool g_laserOnPanel = false;
bool g_keysDown[8] = {};
bool g_padButtonsDown[16] = {};
char g_status[128] = "";
bool g_dumpPending = false;
int g_selectTab = -1;  // [Debug] DumpMenuTab: tab selected on the first frame
int g_windowSize[2] = {1280, 720};  // Rendering tab: [Window] size being edited
uint64_t g_statusUntilMs = 0;

// --- Setup -----------------------------------------------------------------
void InitImGui() {
  if (g_imguiReady) return;
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;  // no imgui.ini next to the game
  io.LogFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
  io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
  io.MouseDrawCursor = true;  // software cursor: the OS one is hidden in game and absent in VR
  io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));

  // Big enough to read on the VR panel. A Windows TTF if there is one (Wine
  // prefixes usually have some), else ImGui's bitmap font scaled up.
  constexpr float kFontSize = 28.0f;
  wchar_t windows[MAX_PATH] = L"";
  GetWindowsDirectoryW(windows, MAX_PATH);
  bool font = false;
  for (const wchar_t* name : {L"\\Fonts\\segoeui.ttf", L"\\Fonts\\arial.ttf", L"\\Fonts\\tahoma.ttf",
                              L"\\Fonts\\verdana.ttf"}) {
    char path[MAX_PATH * 2];
    std::snprintf(path, sizeof(path), "%ls%ls", windows, name);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
    if (io.Fonts->AddFontFromFileTTF(path, kFontSize)) {
      VR_LOG_INFO("menu: font %s", path);
      font = true;
      break;
    }
  }
  if (!font) {
    ImFontConfig config;
    config.SizePixels = kFontSize;
    io.Fonts->AddFontDefault(&config);
    VR_LOG_INFO("menu: no TTF font found; ImGui's default font scaled up");
  }
  ImGui::StyleColorsDark();
  ImGuiStyle& style = ImGui::GetStyle();
  style.ScaleAllSizes(2.0f);
  style.WindowRounding = 8.0f;
  style.FrameRounding = 6.0f;
  style.GrabMinSize = 24.0f;
  style.Colors[ImGuiCol_WindowBg].w = 0.94f;
  g_imguiReady = true;
}

bool EnsureTarget(IDirect3DDevice9* device) {
  if (device != g_device) {
    // A new device: the old one's objects are gone with it.
    if (g_backendReady) ImGui_ImplDX9_Shutdown();
    g_backendReady = false;
    g_texture = nullptr;
    g_surface = nullptr;
    g_device = device;
  }
  if (!g_backendReady) {
    if (!ImGui_ImplDX9_Init(device)) return false;
    g_backendReady = true;
  }
  if (g_texture) return true;
  if (FAILED(device->CreateTexture(kWidth, kHeight, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                   &g_texture, nullptr)) ||
      !g_texture || FAILED(g_texture->GetSurfaceLevel(0, &g_surface))) {
    VR_LOG_ERROR("menu: creating the %ux%u render target failed", kWidth, kHeight);
    ReleaseDeviceResources();
    return false;
  }
  return true;
}

// Debug ([Debug] DumpMenu): the menu texture as EnslavedVR_menu.bmp next to the DLL.
void DumpTexture(IDirect3DDevice9* device) {
  IDirect3DSurface9* copy = nullptr;
  if (FAILED(device->CreateOffscreenPlainSurface(kWidth, kHeight, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, nullptr)) ||
      !copy) {
    return;
  }
  D3DLOCKED_RECT lock{};
  if (SUCCEEDED(device->GetRenderTargetData(g_surface, copy)) && SUCCEEDED(copy->LockRect(&lock, nullptr, D3DLOCK_READONLY))) {
    const std::wstring path = vrcore::ModDirectory() + L"EnslavedVR_menu.bmp";
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (f) {
      BITMAPFILEHEADER fh{};
      BITMAPINFOHEADER ih{};
      ih.biSize = sizeof(ih);
      ih.biWidth = kWidth;
      ih.biHeight = -static_cast<LONG>(kHeight);  // top-down
      ih.biPlanes = 1;
      ih.biBitCount = 32;
      fh.bfType = 0x4D42;
      fh.bfOffBits = sizeof(fh) + sizeof(ih);
      fh.bfSize = fh.bfOffBits + kWidth * kHeight * 4;
      fwrite(&fh, sizeof(fh), 1, f);
      fwrite(&ih, sizeof(ih), 1, f);
      for (UINT y = 0; y < kHeight; ++y) fwrite(static_cast<const char*>(lock.pBits) + y * lock.Pitch, 4, kWidth, f);
      fclose(f);
      VR_LOG_INFO("menu: dumped to %s", vrcore::Narrow(path).c_str());
    }
    copy->UnlockRect();
  }
  copy->Release();
}

// --- Input -----------------------------------------------------------------
// Where the controller's aim ray hits the panel, in menu pixels.
bool LaserHit(const XrPosef& aim, const XrPosef& panel, const XrExtent2Df& size, ImVec2& out) {
  const XrQuaternionf inv = vrcore::xr_math::Conjugate(panel.orientation);
  const XrVector3f rel{aim.position.x - panel.position.x, aim.position.y - panel.position.y,
                       aim.position.z - panel.position.z};
  const XrVector3f o = vrcore::xr_math::Rotate(inv, rel);
  const XrVector3f d =
      vrcore::xr_math::Rotate(inv, vrcore::xr_math::Rotate(aim.orientation, {0.0f, 0.0f, -1.0f}));
  if (d.z >= -1e-4f || o.z <= 0.0f) return false;  // pointing away, or behind the panel
  const float t = -o.z / d.z;
  const float u = (o.x + t * d.x) / size.width + 0.5f;
  const float v = 0.5f - (o.y + t * d.y) / size.height;
  if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return false;
  out = ImVec2(u * kWidth, v * kHeight);
  return true;
}

void KeyEdge(ImGuiIO& io, int slot, bool down, ImGuiKey key) {
  if (down != g_keysDown[slot]) io.AddKeyEvent(key, down);
  g_keysDown[slot] = down;
}

void FeedInput(ImGuiIO& io) {
  const float dx = vrcore::input_capture::TakeMouseX(), dy = vrcore::input_capture::TakeMouseY();
  g_cursor.x = std::clamp(g_cursor.x + dx * g_cursorSpeed, 0.0f, static_cast<float>(kWidth - 1));
  g_cursor.y = std::clamp(g_cursor.y - dy * g_cursorSpeed, 0.0f, static_cast<float>(kHeight - 1));  // MouseY: up = +
  bool click = vrcore::input_capture::MouseButton(0);
  float wheel = vrcore::input_capture::TakeWheel();

  // VR laser.
  g_laserOnPanel = false;
  XrPosef panel{};
  XrExtent2Df size{};
  if (g_targets.compositor && g_targets.compositor->MenuPanel(panel, size)) {
    const vrcore::xr::ControllerState c = g_targets.compositor->Controllers();
    if (c.active) {
      for (int h = 0; h < 2; ++h) {
        if (c.trigger[h] > 0.6f) g_laserHand = h;
      }
      ImVec2 hit;
      for (int h : {g_laserHand, 1 - g_laserHand}) {
        if (!c.aimValid[h] || !LaserHit(c.aim[h], panel, size, hit)) continue;
        g_laserHand = h;
        g_cursor = hit;
        g_laserOnPanel = true;
        click = click || c.trigger[h] > 0.6f;
        wheel += c.stick[h][1] * 0.25f;  // thumbstick scrolls
        break;
      }
    }
  }
  io.AddMousePosEvent(g_cursor.x, g_cursor.y);
  io.AddMouseButtonEvent(0, click);
  io.AddMouseButtonEvent(1, vrcore::input_capture::MouseButton(1));
  if (wheel != 0.0f) io.AddMouseWheelEvent(0.0f, wheel);

  // Keyboard navigation.
  const bool focused = vrcore::input_capture::GameWindowFocused();
  const auto key = [&](int vk) { return focused && (GetAsyncKeyState(vk) & 0x8000) != 0; };
  KeyEdge(io, 0, key(VK_UP), ImGuiKey_UpArrow);
  KeyEdge(io, 1, key(VK_DOWN), ImGuiKey_DownArrow);
  KeyEdge(io, 2, key(VK_LEFT), ImGuiKey_LeftArrow);
  KeyEdge(io, 3, key(VK_RIGHT), ImGuiKey_RightArrow);
  KeyEdge(io, 4, key(VK_RETURN), ImGuiKey_Enter);
  KeyEdge(io, 5, key(VK_SPACE), ImGuiKey_Space);
  KeyEdge(io, 6, key(VK_TAB), ImGuiKey_Tab);
  if (key(VK_ESCAPE) && !g_keysDown[7]) vrcore::input_capture::SetMenuOpen(false);
  g_keysDown[7] = key(VK_ESCAPE);

  // Gamepad navigation.
  XINPUT_GAMEPAD pad{};
  const bool havePad = vrcore::gamepad::ReadPad(pad);
  const struct {
    WORD button;
    ImGuiKey key;
  } buttons[] = {{XINPUT_GAMEPAD_DPAD_UP, ImGuiKey_GamepadDpadUp},
                 {XINPUT_GAMEPAD_DPAD_DOWN, ImGuiKey_GamepadDpadDown},
                 {XINPUT_GAMEPAD_DPAD_LEFT, ImGuiKey_GamepadDpadLeft},
                 {XINPUT_GAMEPAD_DPAD_RIGHT, ImGuiKey_GamepadDpadRight},
                 {XINPUT_GAMEPAD_A, ImGuiKey_GamepadFaceDown},
                 {XINPUT_GAMEPAD_B, ImGuiKey_GamepadFaceRight},
                 {XINPUT_GAMEPAD_X, ImGuiKey_GamepadFaceLeft},
                 {XINPUT_GAMEPAD_Y, ImGuiKey_GamepadFaceUp},
                 {XINPUT_GAMEPAD_LEFT_SHOULDER, ImGuiKey_GamepadL1},
                 {XINPUT_GAMEPAD_RIGHT_SHOULDER, ImGuiKey_GamepadR1}};
  for (size_t i = 0; i < std::size(buttons); ++i) {
    const bool down = havePad && (pad.wButtons & buttons[i].button) != 0;
    if (down != g_padButtonsDown[i]) io.AddKeyEvent(buttons[i].key, down);
    g_padButtonsDown[i] = down;
  }
  // Start closes the menu.
  const bool start = havePad && (pad.wButtons & XINPUT_GAMEPAD_START) != 0;
  if (start && !g_padButtonsDown[15]) vrcore::input_capture::SetMenuOpen(false);
  g_padButtonsDown[15] = start;
  if (!g_laserOnPanel) {
    // Left stick navigates (not while the laser points at the panel: the sticks scroll then).
    const auto axis = [](SHORT v) { return std::clamp(v / 32767.0f, -1.0f, 1.0f); };
    const float lx = havePad ? axis(pad.sThumbLX) : 0.0f, ly = havePad ? axis(pad.sThumbLY) : 0.0f;
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, lx < -0.3f, std::max(0.0f, -lx));
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, lx > 0.3f, std::max(0.0f, lx));
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, ly > 0.3f, std::max(0.0f, ly));
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, ly < -0.3f, std::max(0.0f, -ly));
  }
}

// --- Content ---------------------------------------------------------------
void Status(const char* text) {
  std::snprintf(g_status, sizeof(g_status), "%s", text);
  g_statusUntilMs = GetTickCount64() + 4000;
}

void Save() {
  const vrcore::Config& config = g_targets.config;
  scene_views::Save(config);
  render_size::Save(config);
  window::Save(config);
  config.SetFloat("Menu", "CursorSpeed", g_cursorSpeed);
  if (g_targets.compositor) {
    const auto& s = g_targets.compositor->MutableSettings();
    config.SetFloat("VR", "UiDistance", s.uiDistance);
    config.SetFloat("VR", "UiWidth", s.uiWidth);
    config.SetFloat("VR", "UiHeight", s.uiHeight);
    config.SetFloat("VR", "ScreenDistance", s.screenDistance);
    config.SetFloat("VR", "ScreenWidth", s.screenWidth);
    config.SetFloat("VR", "MenuDistance", s.menuDistance);
    config.SetFloat("VR", "MenuWidth", s.menuWidth);
    config.SetFloat("VR", "UiPullInX", vrcore::scene_tap::UiPullInX());
    config.SetFloat("VR", "UiPullInY", vrcore::scene_tap::UiPullInY());
  }
  const bool ok = config.Exists();
  Status(ok ? "Saved to EnslavedVR.ini" : "Saving failed (INI not found)");
  VR_LOG_INFO("menu: settings %s", ok ? "saved" : "NOT saved (INI missing)");
}

void Help(const char* text) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", text);
}

void VrTab() {
  vrcore::Compositor* c = g_targets.compositor;
  if (!c) {
    ImGui::TextDisabled("VR is off ([VR] Enabled=0 or Mode=screen).");
    return;
  }
  if (ImGui::Button("Recenter view")) {
    c->RequestRecenter();
    Status("Recentred");
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(F8)");
  ImGui::BeginDisabled(!scene_views::Installed());
  // Shown as how big the world looks (1 = 50 Unreal units per metre of head
  // movement); stored as units per metre, which works the other way round.
  float size = kWorldSizeReference / scene_views::WorldScale();
  // Beyond ~5x the eyes are so close (in game units) that the image only gets flatter, not bigger.
  if (ImGui::SliderFloat("World size", &size, 0.05f, 5.0f, "%.2fx", ImGuiSliderFlags_Logarithmic)) {
    scene_views::SetWorldScale(kWorldSizeReference / size);
  }
  Help("How big the world looks around you: larger = the world is bigger (you feel smaller).\n"
       "1.00 = 50 Unreal units per metre of head movement ([VR] WorldScale).");
  int orientation = scene_views::FullOrientation() ? 1 : 0;
  if (ImGui::Combo("Camera orientation", &orientation, "Yaw only (level horizon)\0Full (follow game pitch/roll)\0")) {
    scene_views::SetFullOrientation(orientation == 1);
  }
  ImGui::EndDisabled();
  auto& s = c->MutableSettings();
  ImGui::SeparatorText("Panels (metres)");
  ImGui::SliderFloat("HUD distance", &s.uiDistance, 0.3f, 5.0f, "%.2f");
  ImGui::SliderFloat("HUD width", &s.uiWidth, 0.3f, 4.0f, "%.2f");
  ImGui::SliderFloat("HUD height offset", &s.uiHeight, -1.5f, 1.5f, "%.2f");
  Help("The game's HUD, hints, subtitles and menus, on a panel in front of you.");
  float pull[2] = {vrcore::scene_tap::UiPullInX() * 100.0f, vrcore::scene_tap::UiPullInY() * 100.0f};
  if (ImGui::SliderFloat2("HUD pull-in (% of width, height)", pull, 0.0f, 30.0f, "%.0f")) {
    vrcore::scene_tap::SetUiPullIn(pull[0] / 100.0f, pull[1] / 100.0f);
  }
  Help("Moves HUD elements in the outer thirds of the screen (health, objectives, ...) inwards,\n"
       "so they're in view. Their size stays the same; menus aren't moved.");
  ImGui::SliderFloat("Flat panel distance", &s.screenDistance, 0.5f, 10.0f, "%.2f");
  ImGui::SliderFloat("Flat panel width", &s.screenWidth, 0.5f, 10.0f, "%.2f");
  Help("Frames without a 3D scene (title cards, loading) are shown on a flat panel.");
  ImGui::SliderFloat("Menu distance", &s.menuDistance, 0.4f, 3.0f, "%.2f");
  ImGui::SliderFloat("Menu width", &s.menuWidth, 0.3f, 3.0f, "%.2f");
  ImGui::TextDisabled("Headset FOV comes from the headset; it can't be changed here.");
}

void RenderingTab() {
  ImGui::BeginDisabled(!render_size::AutoSize());
  float renderScale = render_size::RenderScale();
  if (ImGui::SliderFloat("Render scale (next start)", &renderScale, 0.5f, 1.5f, "%.2f")) {
    render_size::SetRenderScale(renderScale);
  }
  Help("Resolution relative to the headset's recommended size: lower for speed, higher for sharpness.\n"
       "Takes effect at the next start (Save first).");
  ImGui::EndDisabled();
  if (!render_size::AutoSize()) ImGui::TextDisabled("([VR] RenderSize isn't auto)");
  ImGui::SliderFloat("Menu cursor speed", &g_cursorSpeed, 1.0f, 60.0f, "%.1f");
  ImGui::SeparatorText("Game window (takes effect at the next start; Save first)");
  bool windowed = window::Enabled();
  if (ImGui::Checkbox("Run in a window", &windowed)) window::SetEnabled(windowed);
  Help("The game is fullscreen-only; this turns its fullscreen into a window of this size.\n"
       "In VR the render size doesn't depend on it.");
  ImGui::BeginDisabled(!windowed);
  if (ImGui::InputInt2("Window size", g_windowSize)) {
    window::SetSize(static_cast<uint32_t>(std::max(g_windowSize[0], 0)), static_cast<uint32_t>(std::max(g_windowSize[1], 0)));
  }
  ImGui::EndDisabled();
  bool noVSync = render_size::DisableVSync();
  if (ImGui::Checkbox("Disable vsync in VR", &noVSync)) render_size::SetDisableVSync(noVSync);
  Help("The headset sets the pace; with vsync the monitor's refresh rate (e.g. 60 Hz) would cap it.");
}

void StereoTestTab() {
  ImGui::BeginDisabled(!scene_views::Installed());
  bool sbs = scene_views::SideBySide();
  if (ImGui::Checkbox("Flat side-by-side test", &sbs)) scene_views::SetSideBySide(sbs);
  Help("Without a headset: both eyes side by side in the window, the camera shifted per eye (F10).\n"
       "With a headset session the game renders VR instead.");
  float separation = scene_views::EyeSeparation();
  if (ImGui::SliderFloat("Eye separation (uu)", &separation, 0.0f, 50.0f, "%.1f")) {
    scene_views::SetEyeSeparation(separation);
  }
  ImGui::EndDisabled();
}

void Build() {
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight)));
  ImGui::Begin("Enslaved VR", nullptr,
               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                   ImGuiWindowFlags_NoSavedSettings);
  // Tab contents scroll above the footer (laser: thumbstick, mouse wheel, D-pad).
  const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
  if (ImGui::BeginTabBar("tabs")) {
    const struct {
      const char* name;
      void (*draw)();
    } tabs[] = {{"VR", VrTab}, {"Rendering", RenderingTab}, {"Stereo test", StereoTestTab}};
    for (int i = 0; i < static_cast<int>(std::size(tabs)); ++i) {
      const auto& tab = tabs[i];
      const ImGuiTabItemFlags flags = i == g_selectTab ? ImGuiTabItemFlags_SetSelected : 0;
      if (!ImGui::BeginTabItem(tab.name, nullptr, flags)) continue;
      ImGui::BeginChild("content", ImVec2(0.0f, -footer), ImGuiChildFlags_NavFlattened);
      tab.draw();
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    g_selectTab = -1;
  }
  ImGui::Separator();
  if (ImGui::Button("Save")) Save();
  ImGui::SameLine();
  if (ImGui::Button("Close")) vrcore::input_capture::SetMenuOpen(false);
  ImGui::SameLine();
  if (GetTickCount64() < g_statusUntilMs) {
    ImGui::TextUnformatted(g_status);
  } else {
    ImGui::TextDisabled("F6 / both stick clicks: close   Laser + trigger, mouse, D-pad + A");
  }
  ImGui::End();
}

// Renders the current draw data into the bound target at (x, y).
void RenderDrawData(float x, float y, float width, float height) {
  ImDrawData* data = ImGui::GetDrawData();
  if (!data) return;
  const ImVec2 pos = data->DisplayPos, size = data->DisplaySize;
  // The backend maps DisplayPos..DisplayPos+DisplaySize onto a viewport at 0,0:
  // shift the origin to draw at (x, y) of a larger target.
  data->DisplayPos = ImVec2(pos.x - x, pos.y - y);
  data->DisplaySize = ImVec2(width, height);
  // Plain (non-sRGB) writes and reads whatever the game left set; the backend
  // doesn't touch these two.
  IDirect3DDevice9* device = g_device;
  DWORD srgbWrite = FALSE, srgbTexture = FALSE;
  device->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgbWrite);
  device->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgbTexture);
  device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
  ImGui_ImplDX9_RenderDrawData(data);
  device->SetRenderState(D3DRS_SRGBWRITEENABLE, srgbWrite);
  device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, srgbTexture);
  data->DisplayPos = pos;
  data->DisplaySize = size;
}

}  // namespace

void Configure(const vrcore::Config& config, const Targets& targets) {
  g_targets = targets;
  g_targets.config = config;
  g_dumpPending = config.GetBool("Debug", "DumpMenu", false);
  g_cursorSpeed = config.GetFloat("Menu", "CursorSpeed", g_cursorSpeed);
  g_selectTab = config.GetInt("Debug", "DumpMenuTab", -1);
  g_windowSize[0] = static_cast<int>(window::Width());
  g_windowSize[1] = static_cast<int>(window::Height());
}

IDirect3DTexture9* Render(IDirect3DDevice9* device) {
  g_renderedThisFrame = false;
  const bool open = vrcore::input_capture::MenuOpen();
  if (open && !g_wasOpen) g_cursor = ImVec2(kWidth * 0.5f, kHeight * 0.5f);
  g_wasOpen = open;
  if (!open) return nullptr;
  InitImGui();
  if (!EnsureTarget(device)) return nullptr;

  ImGuiIO& io = ImGui::GetIO();
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  io.DeltaTime = g_lastTick.QuadPart
                     ? std::clamp(static_cast<float>(now.QuadPart - g_lastTick.QuadPart) / freq.QuadPart, 1e-4f, 0.25f)
                     : 1.0f / 60.0f;
  g_lastTick = now;
  FeedInput(io);
  ImGui_ImplDX9_NewFrame();
  ImGui::NewFrame();
  Build();
  ImGui::Render();

  // Into the menu texture, untouched by the scene/UI hooks; the game's render
  // target, depth buffer and viewport are restored afterwards (the backend
  // restores the rest with a state block).
  vrcore::scene_tap::Bypass bypass;
  IDirect3DSurface9* oldTarget = nullptr;
  IDirect3DSurface9* oldDepth = nullptr;
  D3DVIEWPORT9 oldViewport{};
  device->GetRenderTarget(0, &oldTarget);
  device->GetDepthStencilSurface(&oldDepth);
  device->GetViewport(&oldViewport);
  device->SetRenderTarget(0, g_surface);
  device->SetDepthStencilSurface(nullptr);
  device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0);
  RenderDrawData(0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight));
  device->SetRenderTarget(0, oldTarget);
  device->SetDepthStencilSurface(oldDepth);
  device->SetViewport(&oldViewport);
  if (oldTarget) oldTarget->Release();
  if (oldDepth) oldDepth->Release();
  g_renderedThisFrame = true;
  // A few frames in, so the layout has settled.
  static int frames = 0;
  if (g_dumpPending && ++frames == 10) {
    g_dumpPending = false;
    DumpTexture(device);
  }
  return g_texture;
}

void DrawToWindow(IDirect3DDevice9* device) {
  if (!g_renderedThisFrame || !g_surface) return;
  // The backbuffer may be far larger than the window (the VR render size,
  // shown scaled into the window): the menu covers ~80% of its height.
  IDirect3DSurface9* backbuffer = nullptr;
  D3DSURFACE_DESC desc{};
  if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) || !backbuffer ||
      FAILED(backbuffer->GetDesc(&desc))) {
    if (backbuffer) backbuffer->Release();
    return;
  }
  const float scale = std::min(desc.Width * 0.9f / kWidth, desc.Height * 0.8f / kHeight);
  const LONG w = static_cast<LONG>(kWidth * scale), h = static_cast<LONG>(kHeight * scale);
  const LONG x = (static_cast<LONG>(desc.Width) - w) / 2, y = (static_cast<LONG>(desc.Height) - h) / 2;
  const RECT dst{x, y, x + w, y + h};
  vrcore::scene_tap::Bypass bypass;
  device->StretchRect(g_surface, nullptr, backbuffer, &dst, D3DTEXF_LINEAR);
  backbuffer->Release();
}

void ReleaseDeviceResources() {
  if (g_backendReady) ImGui_ImplDX9_InvalidateDeviceObjects();  // recreated by the next NewFrame
  if (g_surface) g_surface->Release();
  if (g_texture) g_texture->Release();
  g_surface = nullptr;
  g_texture = nullptr;
}

void Shutdown() {
  ReleaseDeviceResources();
  if (g_backendReady) ImGui_ImplDX9_Shutdown();
  g_backendReady = false;
  g_device = nullptr;
  if (g_imguiReady) ImGui::DestroyContext();
  g_imguiReady = false;
}

}  // namespace ens::menu
