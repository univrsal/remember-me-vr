#pragma once

// The C ABI between the hot-reload loader (the proxy DLL the game loads, see
// src/core/loader/) and a reloadable mod module (<ModName>.dll). Only used in
// VRMOD_HOT_RELOAD builds; release builds link everything into the proxy DLL.
//
// Kept to plain C types so the loader and the module never share C++ objects:
// either side can be rebuilt without the other.

#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VRMOD_HOST_VERSION 1

typedef struct VrModHost {
  uint32_t size;        // sizeof(VrModHost)
  uint32_t version;     // VRMOD_HOST_VERSION
  HMODULE loader;       // the proxy DLL; the mod's .ini and .log sit next to it
  uint32_t generation;  // 1 for the first load, +1 for every reload
  int64_t logStart;     // QueryPerformanceCounter() at process attach: one log timeline

  // Appends one finished log line (with its newline) to the mod's log. Any thread.
  void (*logWrite)(const char* line);

  // Non-zero once a reload is requested: the module tears itself down at its
  // next safe point (the render thread, right after a Present) and then calls
  // unloaded(). Cheap; polled every Present.
  int (*reloadPending)(void);
  void (*unloaded)(void);

  // Key/value bytes that outlive the module, for handing state to the next
  // generation. store() replaces the value (size 0 erases it); fetch() copies up
  // to `capacity` bytes and returns the stored size (0 if absent). Any thread.
  int (*store)(const char* key, const void* data, uint32_t size);
  uint32_t (*fetch)(const char* key, void* out, uint32_t capacity);
} VrModHost;

// Exported by the module (undecorated names):
//   int vrmod_load(const VrModHost* host)
//     Attaches the mod. Called under the loader lock for generation 1 (from the
//     proxy's DllMain, as early as release builds attach), from the loader's
//     reload thread afterwards. Non-zero: the mod is active.
//   int vrmod_request_unload(void)
//     Called by the reload thread once reloadPending() is set. Returns non-zero
//     if the module tore itself down right away (nothing render-thread-bound
//     exists yet); zero if it will do so at its next Present and call unloaded().
typedef int (*VrModLoadFn)(const VrModHost* host);
typedef int (*VrModRequestUnloadFn)(void);

#ifdef __cplusplus
}
#endif
