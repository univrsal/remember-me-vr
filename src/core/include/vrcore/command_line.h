#pragma once

#include <string>

namespace vrcore::command_line {

// Adds switches to the command line the game sees: hooks GetCommandLineW/A so
// both return the original line plus `args` (e.g. L"-windowed ResX=1280").
// A switch whose name the line already has (case-insensitive, up to any '=')
// is left out, so the user's own switches win.
//
// The exe reads its command line once, in its CRT startup, which runs after
// the DllMain of its statically imported DLLs: call this from Game::OnAttach.
// Later calls only add to what later GetCommandLine calls return.
// Returns the switches actually added ("" if none, or if hooking failed).
std::wstring Append(const std::wstring& args);

// Whether the original command line has `name` as a switch (case-insensitive,
// with or without a leading '-', up to any '=').
bool Has(const std::wstring& name);

}  // namespace vrcore::command_line
