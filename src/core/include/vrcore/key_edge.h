#pragma once

#include <windows.h>

namespace vrcore {

// A hotkey polled once per frame (GetAsyncKeyState): Pressed() is true on the
// poll where the key went down. One instance per key and polling thread.
class KeyEdge {
 public:
  // `vk`: virtual-key code; 0 = no key (never pressed).
  bool Pressed(int vk) {
    const bool down = vk != 0 && (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool pressed = down && !down_;
    down_ = down;
    return pressed;
  }

 private:
  bool down_ = false;
};

}  // namespace vrcore
