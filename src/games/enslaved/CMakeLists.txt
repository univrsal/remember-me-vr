vrcore_add_mod(EnslavedVR
  PROXY dinput8
  SOURCES game.cpp input_capture.cpp menu.cpp pad.cpp render_size.cpp scene_view_hooks.cpp window.cpp)

# Ship the default config next to the DLL in the build tree.
add_custom_command(TARGET EnslavedVR POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_CURRENT_SOURCE_DIR}/EnslavedVR.ini $<TARGET_FILE_DIR:EnslavedVR>/EnslavedVR.ini)
target_link_libraries(EnslavedVR PRIVATE imgui)
