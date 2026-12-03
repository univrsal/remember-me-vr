#pragma once

namespace rm::pad_registration {

// Registers player 0's gamepad with the game's input device list, so the VR
// controllers (vrcore/gamepad.h) drive gameplay. The game only treats a
// controller as a gamepad for gameplay (stick axes, triggers) once
// DirectInput enumeration found it and its WMI check said it is an XInput
// device (UWindowsClient init and every WM_DEVICECHANGE); the VR controllers
// exist only at the XInput level, so a virtual Xbox 360 pad is fed to the
// game's enumeration callback whenever no XInput pad is registered (checked
// on the game's XInputGetState polls while the VR controllers are active).
// Known build only; call once the exe is unpacked, after gamepad::Configure.
void Install();

}  // namespace rm::pad_registration
