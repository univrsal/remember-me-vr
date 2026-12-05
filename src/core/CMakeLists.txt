# vrcore: game-independent pieces shared by every mod built from this repo.
# An OBJECT library, so DllMain and other unreferenced-but-needed objects are
# always linked into the final DLL (a static library would drop them).
add_library(vrcore OBJECT
  src/command_line.cpp
  src/config.cpp
  src/d3d9_hooks.cpp
  src/dllmain.cpp
  src/dxvk_interop.cpp
  src/gamepad.cpp
  src/hook.cpp
  src/input_capture.cpp
  src/log.cpp
  src/math.cpp
  src/memory.cpp
  src/menu.cpp
  src/process.cpp
  src/scene_tap.cpp
  src/ue3/free_cam.cpp
  src/ue3/motion_blur.cpp
  src/ue3/reflection.cpp
  src/ue3/render_size.cpp
  src/ue3/space.cpp
  src/ue3/stereo.cpp
  src/ue3/types.cpp
  src/vk.cpp
  src/vk_extensions.cpp
  src/watchdog.cpp
  src/xr/runtime_loader.cpp
  src/xr/compositor.cpp
  src/xr/xr_context.cpp
  src/xr/xr_input.cpp)

target_include_directories(vrcore PUBLIC include)
target_link_libraries(vrcore PUBLIC minhook vulkan_headers openxr_headers imgui)
target_compile_definitions(vrcore PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
# -Wno-missing-field-initializers: `VkFoo foo{VK_STRUCTURE_TYPE_FOO}` zero-fills the rest by design.
target_compile_options(vrcore PUBLIC -Wall -Wextra -Wno-missing-field-initializers)
if(VRMOD_HOT_RELOAD)
  target_compile_definitions(vrcore PUBLIC VRCORE_HOT_RELOAD)
endif()
