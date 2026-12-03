# vrcore_add_mod(<target> PROXY <dll-name> SOURCES <files...>)
#
# Builds a game mod as a proxy DLL named <dll-name>.dll (e.g. dinput8) that
# links the shared vrcore object library. Supported proxies live in
# src/core/proxy/<dll-name>/ (a .cpp with the forwarding exports and a .def file).
#
# With VRMOD_HOT_RELOAD (development) the mod is split in two instead:
#  - <target>.dll: vrcore + the game sources, a module the loader can replace
#    while the game runs. <target> must be the game's GameInfo::modName.
#  - <dll-name>.dll: the proxy with the hot-reload loader (src/core/loader/).
# Building <target> builds both.
function(vrcore_add_mod target)
  cmake_parse_arguments(ARG "" "PROXY" "SOURCES" ${ARGN})
  if(NOT ARG_PROXY)
    message(FATAL_ERROR "vrcore_add_mod(${target}): PROXY is required")
  endif()
  set(proxy_dir ${PROJECT_SOURCE_DIR}/src/core/proxy/${ARG_PROXY})
  if(NOT EXISTS ${proxy_dir}/${ARG_PROXY}.def)
    message(FATAL_ERROR "vrcore_add_mod(${target}): no proxy implementation in ${proxy_dir}")
  endif()
  # Self-contained DLLs: no libgcc/libstdc++/winpthread DLLs needed next to the game.
  set(static_link -static -static-libgcc -static-libstdc++ -Wl,--enable-stdcall-fixup)

  if(VRMOD_HOT_RELOAD)
    add_library(${target} SHARED ${ARG_SOURCES})
    set_target_properties(${target} PROPERTIES PREFIX "")
    target_link_libraries(${target} PRIVATE vrcore)
    target_link_options(${target} PRIVATE ${static_link})

    set(loader ${target}_loader)
    add_library(${loader} SHARED
      ${PROJECT_SOURCE_DIR}/src/core/loader/loader.cpp
      ${proxy_dir}/${ARG_PROXY}.cpp
      ${proxy_dir}/${ARG_PROXY}.def)
    set_target_properties(${loader} PROPERTIES PREFIX "" OUTPUT_NAME ${ARG_PROXY})
    target_include_directories(${loader} PRIVATE ${PROJECT_SOURCE_DIR}/src/core/include)
    target_compile_definitions(${loader} PRIVATE "VRMOD_MODULE_NAME=L\"${target}\""
                               WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    target_compile_options(${loader} PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_options(${loader} PRIVATE ${static_link})
    add_dependencies(${target} ${loader})
    return()
  endif()

  add_library(${target} SHARED
    ${ARG_SOURCES}
    ${proxy_dir}/${ARG_PROXY}.cpp
    ${proxy_dir}/${ARG_PROXY}.def)
  set_target_properties(${target} PROPERTIES PREFIX "" OUTPUT_NAME ${ARG_PROXY})
  target_link_libraries(${target} PRIVATE vrcore)
  target_link_options(${target} PRIVATE ${static_link})
endfunction()
