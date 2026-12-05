#include "menu.h"

#include <algorithm>
#include <cstdint>

#include "imgui.h"
#include "vrcore/ue3_free_cam.h"
#include "vrcore/ue3_motion_blur.h"
#include "vrcore/ue3_render_size.h"
#include "scene_view_hooks.h"
#include "vrcore/menu.h"
#include "window.h"

namespace ens::menu {
namespace {

using vrcore::menu::Help;

constexpr float kWorldSizeReference = 50.0f;  // Unreal units per metre shown as world size 1
int g_windowSize[2] = {1280, 720};  // Rendering tab: [Window] size being edited

void Save(const vrcore::Config& config) {
  scene_views::Save(config);
  vrcore::render_size::Save(config);
  window::Save(config);
  vrcore::ue3::free_cam::Save(config);
  vrcore::ue3::motion_blur::Save(config);
}

void VrTab() {
  if (!vrcore::menu::Compositor()) {
    ImGui::TextDisabled("VR is off ([VR] Enabled=0 or Mode=screen).");
    return;
  }
  vrcore::menu::RecenterButton();
  ImGui::BeginDisabled(!scene_views::Installed());
  // Shown as how big the world looks (1 = 50 Unreal units per metre of head
  // movement); stored as units per metre, which works the other way round.
  float size = kWorldSizeReference / scene_views::Settings().WorldScale();
  // Beyond ~5x the eyes are so close (in game units) that the image only gets flatter, not bigger.
  if (ImGui::SliderFloat("World size", &size, 0.05f, 5.0f, "%.2fx", ImGuiSliderFlags_Logarithmic)) {
    scene_views::Settings().SetWorldScale(kWorldSizeReference / size);
  }
  Help("How big the world looks around you: larger = the world is bigger (you feel smaller).\n"
       "1.00 = 50 Unreal units per metre of head movement ([VR] WorldScale).");
  int orientation = scene_views::Settings().FullOrientation() ? 1 : 0;
  if (ImGui::Combo("Camera orientation", &orientation, "Yaw only (level horizon)\0Full (follow game pitch/roll)\0")) {
    scene_views::Settings().SetFullOrientation(orientation == 1);
  }
  ImGui::EndDisabled();
  vrcore::menu::PanelSettings();
}

void RenderingTab() {
  ImGui::BeginDisabled(!vrcore::render_size::AutoSize());
  float renderScale = vrcore::render_size::RenderScale();
  if (ImGui::SliderFloat("Render scale (next start)", &renderScale, 0.5f, 1.5f, "%.2f")) {
    vrcore::render_size::SetRenderScale(renderScale);
  }
  Help("Resolution relative to the headset's recommended size: lower for speed, higher for sharpness.\n"
       "Takes effect at the next start (Save first).");
  ImGui::EndDisabled();
  if (!vrcore::render_size::AutoSize()) ImGui::TextDisabled("([VR] RenderSize isn't auto)");
  vrcore::menu::CursorSpeedSlider();
  vrcore::ue3::motion_blur::MenuControls();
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
  bool noVSync = vrcore::render_size::DisableVSync();
  if (ImGui::Checkbox("Disable vsync in VR", &noVSync)) vrcore::render_size::SetDisableVSync(noVSync);
  Help("The headset sets the pace; with vsync the monitor's refresh rate (e.g. 60 Hz) would cap it.");
}

void CameraTab() {
  ImGui::BeginDisabled(!scene_views::Installed());
  vrcore::ue3::free_cam::MenuControls();
  ImGui::EndDisabled();
  if (!scene_views::Installed()) ImGui::TextDisabled("(needs the scene view hooks: unknown game build)");
}

void StereoTestTab() {
  ImGui::BeginDisabled(!scene_views::Installed());
  bool sbs = scene_views::Settings().SideBySide();
  if (ImGui::Checkbox("Flat side-by-side test", &sbs)) scene_views::Settings().SetSideBySide(sbs);
  Help("Without a headset: both eyes side by side in the window, the camera shifted per eye (F10).\n"
       "With a headset session the game renders VR instead.");
  float separation = scene_views::Settings().EyeSeparation();
  if (ImGui::SliderFloat("Eye separation (uu)", &separation, 0.0f, 50.0f, "%.1f")) {
    scene_views::Settings().SetEyeSeparation(separation);
  }
  ImGui::EndDisabled();
}

}  // namespace

void Configure(const vrcore::Config& config, vrcore::Compositor* compositor) {
  g_windowSize[0] = static_cast<int>(window::Width());
  g_windowSize[1] = static_cast<int>(window::Height());
  vrcore::menu::Options options;
  options.title = "Enslaved VR";
  options.compositor = compositor;
  options.tabs = {{"VR", VrTab}, {"Camera", CameraTab}, {"Rendering", RenderingTab}, {"Stereo test", StereoTestTab}};
  options.save = &Save;
  options.cursorSpeed = 3.3f;
  // The backbuffer is the VR render size, far larger than the window: scaled to fit.
  options.windowDraw = vrcore::menu::WindowDraw::Scaled;
  // HUD elements in the screen's corners are pulled in (game.cpp).
  options.uiPullIn = true;
  vrcore::menu::Configure(config, options);
}

}  // namespace ens::menu
