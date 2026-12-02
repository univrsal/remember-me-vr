#include "vrcore/command_line.h"

#include <windows.h>

#include <cwctype>
#include <vector>

#include "vrcore/hook.h"
#include "vrcore/log.h"
#include "vrcore/process.h"

namespace vrcore::command_line {
namespace {

using GetCommandLineW_t = LPWSTR(WINAPI*)();
using GetCommandLineA_t = LPSTR(WINAPI*)();
GetCommandLineW_t g_origW = nullptr;
GetCommandLineA_t g_origA = nullptr;
bool g_hooked = false;

// The lines handed to the game. The CRT keeps the pointer it got at startup,
// so they live on the process heap and are never freed: valid even after a
// hot reload unloads this module.
wchar_t* g_lineW = nullptr;
char* g_lineA = nullptr;

LPWSTR WINAPI HookW() { return g_lineW; }
LPSTR WINAPI HookA() { return g_lineA; }

std::wstring Lower(std::wstring s) {
  for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
  return s;
}

// "-ResX=1280" -> "resx"; "\"C:\\x.exe\"" -> "\"c:\\x.exe\"" (no switch, harmless).
std::wstring SwitchName(const std::wstring& token) {
  size_t start = 0;
  while (start < token.size() && (token[start] == L'-' || token[start] == L'/')) ++start;
  return Lower(token.substr(start, token.find(L'=', start) - start));
}

// Whitespace-separated tokens, keeping quoted parts together.
std::vector<std::wstring> Tokens(const std::wstring& line) {
  std::vector<std::wstring> out;
  std::wstring current;
  bool quoted = false;
  for (wchar_t c : line) {
    if (c == L'"') quoted = !quoted;
    if (!quoted && std::iswspace(c)) {
      if (!current.empty()) out.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) out.push_back(current);
  return out;
}

std::wstring Original() {
  GetCommandLineW_t get = g_origW ? g_origW : &GetCommandLineW;
  const wchar_t* line = get();
  return line ? line : L"";
}

template <typename Char>
Char* HeapCopy(const Char* data, size_t length) {
  auto* out = static_cast<Char*>(HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(Char)));
  if (!out) return nullptr;
  CopyMemory(out, data, length * sizeof(Char));
  out[length] = 0;
  return out;
}

}  // namespace

bool Has(const std::wstring& name) {
  const std::wstring wanted = SwitchName(name);
  const auto tokens = Tokens(Original());
  for (size_t i = 1; i < tokens.size(); ++i) {  // [0] is the exe path
    if (SwitchName(tokens[i]) == wanted) return true;
  }
  return false;
}

std::wstring Append(const std::wstring& args) {
  std::wstring added;
  for (const std::wstring& token : Tokens(args)) {
    if (Has(token)) {
      VR_LOG_INFO("command line: %s already given; not adding %s", Narrow(SwitchName(token)).c_str(),
                  Narrow(token).c_str());
      continue;
    }
    added += L' ';
    added += token;
  }
  if (added.empty()) return {};

  // The current line (with earlier additions) plus the new switches.
  const std::wstring line = (g_lineW ? std::wstring(g_lineW) : Original()) + added;
  const int bytes = WideCharToMultiByte(CP_ACP, 0, line.c_str(), -1, nullptr, 0, nullptr, nullptr);
  std::string lineA(bytes > 0 ? bytes - 1 : 0, '\0');
  if (bytes > 0) WideCharToMultiByte(CP_ACP, 0, line.c_str(), -1, lineA.data(), bytes, nullptr, nullptr);
  wchar_t* newW = HeapCopy(line.c_str(), line.size());
  char* newA = HeapCopy(lineA.c_str(), lineA.size());
  if (!newW || !newA) return {};
  // Earlier lines stay allocated: the game may hold their pointers.
  g_lineW = newW;
  g_lineA = newA;

  if (!g_hooked) {
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    void* w = kernel32 ? reinterpret_cast<void*>(GetProcAddress(kernel32, "GetCommandLineW")) : nullptr;
    void* a = kernel32 ? reinterpret_cast<void*>(GetProcAddress(kernel32, "GetCommandLineA")) : nullptr;
    g_hooked = w && a &&
               hook::Install("GetCommandLineW", w, reinterpret_cast<void*>(&HookW), reinterpret_cast<void**>(&g_origW)) &&
               hook::Install("GetCommandLineA", a, reinterpret_cast<void*>(&HookA), reinterpret_cast<void**>(&g_origA));
    if (!g_hooked) {
      VR_LOG_ERROR("command line: hooking GetCommandLine failed; not adding%s", Narrow(added).c_str());
      return {};
    }
  }
  VR_LOG_INFO("command line: added%s", Narrow(added).c_str());
  return added.substr(1);
}

}  // namespace vrcore::command_line
