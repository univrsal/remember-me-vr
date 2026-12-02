#pragma once

#include <cstdint>
#include <type_traits>

namespace vrcore::hot_reload {

// True when this build is a reloadable module behind the hot-reload loader
// (VRMOD_HOT_RELOAD); false in release builds, where everything is one DLL.
bool Active();

// 0 in release builds; 1 for the first load, +1 for every reload.
uint32_t Generation();

// State that survives a reload: raw bytes kept by the loader under `key`.
// No-ops (false / 0) in release builds. Only store plain data: pointers into
// this module's code or heap are dangling in the next generation.
bool Store(const char* key, const void* data, uint32_t size);
uint32_t Fetch(const char* key, void* out, uint32_t capacity);  // stored size, 0 if none

template <typename T>
bool Store(const char* key, const T& value) {
  static_assert(std::is_trivially_copyable_v<T>);
  return Store(key, &value, sizeof(T));
}

template <typename T>
bool Fetch(const char* key, T& value) {
  static_assert(std::is_trivially_copyable_v<T>);
  T copy{};
  if (Fetch(key, &copy, sizeof(T)) != sizeof(T)) return false;
  value = copy;
  return true;
}

}  // namespace vrcore::hot_reload
