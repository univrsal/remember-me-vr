#include "menu.h"

#include "free_cam.h"
#include "hide_actors.h"
#include "imgui.h"
#include "mirror.h"
#include "mouse_unlock.h"
#include "render_size.h"
#include "sensen_stereo.h"
#include "vrcore/ue3_render_size.h"
#include "vrcore/input_capture.h"
#include "vrcore/menu.h"
#include "vrcore/scene_tap.h"

namespace rm::menu {
namespace {

using vrcore::menu::Help;

Targets g_targets;

void Save(const vrcore::Config& config) {
  free_cam::Save(config);
  hide_actors::Save(config);
  mouse_unlock::Save(config);
  config.SetBool("Visibility", "HideSensen", sensen_stereo::Hidden());
  if (g_targets.sceneViews) g_targets.sceneViews->Save(config);
  if (g_targets.disableMotionBlur) config.SetBool("VR", "DisableMotionBlur", g_targets.disableMotionBlur->load());
  config.Set("VR", "MirrorView", mirror::GetView() == mirror::View::Stereo ? "stereo" : "left");
  config.SetBool("VR", "MirrorUi", vrcore::scene_tap::UiMirrorEnabled());
  render_size::Save(config);
}

void CameraTab() {
  bool freeCam = free_cam::Active();
  if (ImGui::Checkbox("Free camera", &freeCam)) {
    free_cam::SetActive(freeCam);
    if (freeCam) vrcore::input_capture::SetMenuOpen(false);  // straight into flying
  }
  Help("Fly the view while the game keeps running (the player gets no input).\n"
       "WASD/E/Q + mouse, or sticks + triggers; RB/Shift fast, LB/Ctrl slow.");
  auto& f = free_cam::Tunables();
  ImGui::SliderFloat("Speed (uu/s)", &f.speed, 50.0f, 3000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
  ImGui::SliderFloat("Fast multiplier", &f.fastMultiplier, 1.0f, 10.0f, "%.1f");
  ImGui::SliderFloat("Slow multiplier", &f.slowMultiplier, 0.05f, 1.0f, "%.2f");
  ImGui::SliderFloat("Stick look speed (deg/s)", &f.lookSpeed, 30.0f, 360.0f, "%.0f");
  ImGui::SliderFloat("Mouse sensitivity", &f.mouseSensitivity, 0.01f, 1.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
  ImGui::Checkbox("Invert mouse Y", &f.invertMouseY);
  ImGui::SliderFloat("Stick deadzone", &f.deadzone, 0.0f, 0.9f, "%.2f");
}

void VisibilityTab() {
  ImGui::BeginDisabled(!hide_actors::Available());
  bool player = hide_actors::HidePlayer(), npcs = hide_actors::HideNpcs();
  if (ImGui::Checkbox("Hide player", &player)) hide_actors::SetHidePlayer(player);
  if (ImGui::Checkbox("Hide NPCs and enemies", &npcs)) hide_actors::SetHideNpcs(npcs);
  Help("Pawns and crowd agents, and what's attached to them.");
  bool skeletal = hide_actors::HideSkeletalMeshes();
  if (ImGui::Checkbox("Hide placed skeletal meshes", &skeletal)) hide_actors::SetHideSkeletalMeshes(skeletal);
  Help("Characters placed in the level that aren't NPC pawns (e.g. standing bystanders),\n"
       "but also animated props such as doors or machinery.");
  ImGui::EndDisabled();
  if (!hide_actors::Available()) ImGui::TextDisabled("(needs the engine hooks and reflection)");
  ImGui::BeginDisabled(!sensen_stereo::Available());
  bool sensen = sensen_stereo::Hidden();
  if (ImGui::Checkbox("Hide Sensen hints (in-world prompts)", &sensen)) sensen_stereo::SetHidden(sensen);
  ImGui::EndDisabled();
  if (!sensen_stereo::Available()) ImGui::TextDisabled("(needs VR with StereoSource=scene)");
}

void VrTab() {
  SceneViewHooks* sv = g_targets.sceneViews;
  if (!g_targets.compositor) {
    ImGui::TextDisabled("VR is off ([VR] Enabled=0).");
    return;
  }
  vrcore::menu::RecenterButton();
  if (sv) {
    float scale = sv->WorldScale();
    if (ImGui::SliderFloat("World scale (uu per metre)", &scale, 10.0f, 200.0f, "%.0f")) sv->SetWorldScale(scale);
    Help("Larger = you feel bigger (the world looks smaller).");
    int orientation = sv->FullOrientation() ? 1 : 0;
    if (ImGui::Combo("Camera orientation", &orientation, "Yaw only (level horizon)\0Full (follow game pitch/roll)\0")) {
      sv->SetFullOrientation(orientation == 1);
    }
    bool symmetric = sv->SymmetricProjection();
    if (ImGui::Checkbox("Symmetric projection", &symmetric)) sv->SetSymmetricProjection(symmetric);
    Help("Workaround for effects that assume a centred projection (about 10% more pixels).");
    bool flatLoading = sv->FlatLoadingScreens(), flatMenus = sv->FlatMenus();
    if (ImGui::Checkbox("Loading screens on the flat panel", &flatLoading)) sv->SetFlatLoadingScreens(flatLoading);
    if (ImGui::Checkbox("Game menus on the flat panel", &flatMenus)) sv->SetFlatMenus(flatMenus);
  }
  vrcore::menu::PanelSettings();
}

void DisplayTab() {
  ImGui::BeginDisabled(!mouse_unlock::Available());
  bool freeMouse = mouse_unlock::Enabled();
  if (ImGui::Checkbox("Free the mouse cursor in game menus", &freeMouse)) mouse_unlock::SetEnabled(freeMouse);
  Help("Pause, Sensen and main menu: show the cursor and let it leave the window.");
  ImGui::EndDisabled();
  vrcore::menu::CursorSpeedSlider();
  if (g_targets.disableMotionBlur) {
    bool off = g_targets.disableMotionBlur->load();
    if (ImGui::Checkbox("Disable motion blur", &off)) *g_targets.disableMotionBlur = off;
  }
  if (g_targets.compositor) {
    int view = mirror::GetView() == mirror::View::Stereo ? 1 : 0;
    if (ImGui::Combo("Window shows", &view, "Left eye\0Both eyes\0")) {
      mirror::SetView(view == 1 ? mirror::View::Stereo : mirror::View::Left);
    }
    bool mirrorUi = vrcore::scene_tap::UiMirrorEnabled();
    if (ImGui::Checkbox("Draw the HUD into the window", &mirrorUi)) vrcore::scene_tap::EnableUiMirror(mirrorUi);
  }
  ImGui::SeparatorText("Game window (takes effect at the next start; Save first)");
  bool windowed = render_size::ForceWindowed();
  if (ImGui::Checkbox("Start windowed in VR", &windowed)) render_size::SetForceWindowed(windowed);
  Help("Overrides the game's fullscreen setting while VR runs, with a window that fits the screen:\n"
       "the VR resolution only applies to a window. The game's own config is left as it is.");
  bool noVSync = vrcore::render_size::DisableVSync();
  if (ImGui::Checkbox("Disable vsync in VR", &noVSync)) vrcore::render_size::SetDisableVSync(noVSync);
  Help("The headset sets the pace; with vsync the monitor's refresh rate (e.g. 60 Hz) would cap it.");
}

}  // namespace

void Configure(const vrcore::Config& config, const Targets& targets) {
  g_targets = targets;
  vrcore::menu::Options options;
  options.title = "Remember Me VR";
  options.compositor = targets.compositor;
  options.tabs = {{"Camera", CameraTab}, {"Visibility", VisibilityTab}, {"VR", VrTab}, {"Display", DisplayTab}};
  options.save = &Save;
  options.cursorSpeed = 20.0f;
  // Drawn into the window at its own size, centred (after the mirror).
  options.windowDraw = vrcore::menu::WindowDraw::Native;
  vrcore::menu::Configure(config, options);
}

}  // namespace rm::menu
