// Hot-reload loader: the proxy DLL the game loads in VRMOD_HOT_RELOAD builds.
// It holds no mod code. It loads <ModName>.dll (vrcore + the game module, built
// as a reloadable module) from a shadow copy, and when that file is rebuilt (or
// the reload key is pressed) has the running generation tear itself down at
// its next Present and loads the new one in its place.
//
// What outlives a generation lives here: the log file (one timeline across
// reloads), a small key/value store for handing state over (see
// vrcore/hot_reload.h), and the reload thread.
//
// Old generations are not freed right away: a game thread may still be inside
// one of their (disabled) detours. They're freed [HotReload] FreeDelayMs later,
// once no thread's instruction pointer is inside them.

#include <windows.h>

#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "vrcore/hot_reload_abi.h"

#ifndef VRMOD_MODULE_NAME
#error "VRMOD_MODULE_NAME (the module's base name, a wide string literal) must be defined"
#endif

namespace {

struct Settings {
  bool watchFile = true;     // reload when <ModName>.dll changes
  int key = 0x7A;            // F11; 0 = none
  bool freeOld = true;       // FreeLibrary old generations once idle
  DWORD freeDelayMs = 5000;  // ...but not before this long after they unloaded
};

struct Generation {
  HMODULE module = nullptr;
  std::wstring path;  // the shadow copy
  uint32_t number = 0;
  VrModRequestUnloadFn requestUnload = nullptr;
  ULONGLONG freeAt = 0;
};

Settings g_settings;
std::wstring g_dir;     // the proxy's directory, with a trailing backslash
std::wstring g_source;  // <dir><ModName>.dll: what the build produces
std::wstring g_shadowDir;
FILETIME g_loadedWriteTime{};
uint32_t g_generations = 0;
Generation g_current;
std::vector<Generation> g_retired;  // reload thread only
std::atomic<int> g_reloadPending{0};
HANDLE g_unloadedEvent = nullptr;

SRWLOCK g_logLock = SRWLOCK_INIT;
FILE* g_log = nullptr;
LARGE_INTEGER g_start{}, g_freq{};

std::mutex g_storeMutex;
std::map<std::string, std::vector<uint8_t>> g_store;

// --- Host interface --------------------------------------------------------

void HostLogWrite(const char* line) {
  AcquireSRWLockExclusive(&g_logLock);
  if (g_log) {
    fputs(line, g_log);
    fflush(g_log);  // keep the log useful when the game crashes
  }
  ReleaseSRWLockExclusive(&g_logLock);
  OutputDebugStringA(line);
}

int HostReloadPending() { return g_reloadPending.load(); }

void HostUnloaded() { SetEvent(g_unloadedEvent); }

int HostStore(const char* key, const void* data, uint32_t size) {
  if (!key) return 0;
  std::lock_guard<std::mutex> lock(g_storeMutex);
  if (size == 0 || !data) {
    g_store.erase(key);
  } else {
    const auto* bytes = static_cast<const uint8_t*>(data);
    g_store[key].assign(bytes, bytes + size);
  }
  return 1;
}

uint32_t HostFetch(const char* key, void* out, uint32_t capacity) {
  if (!key) return 0;
  std::lock_guard<std::mutex> lock(g_storeMutex);
  const auto it = g_store.find(key);
  if (it == g_store.end()) return 0;
  if (out) std::memcpy(out, it->second.data(), std::min<size_t>(capacity, it->second.size()));
  return static_cast<uint32_t>(it->second.size());
}

// --- Helpers ---------------------------------------------------------------

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
  char message[1024];
  va_list args;
  va_start(args, fmt);
  vsnprintf(message, sizeof(message), fmt, args);
  va_end(args);
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  const double seconds = g_freq.QuadPart ? double(now.QuadPart - g_start.QuadPart) / double(g_freq.QuadPart) : 0.0;
  char line[1200];
  snprintf(line, sizeof(line), "[%10.3f] [%5lu] INFO  hot reload: %s\n", seconds, GetCurrentThreadId(), message);
  HostLogWrite(line);
}

std::string Narrow(const std::wstring& s) {
  if (s.empty()) return {};
  const int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
  std::string out(len, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len, nullptr, nullptr);
  return out;
}

std::wstring IniString(const std::wstring& ini, const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
  wchar_t buffer[256];
  GetPrivateProfileStringW(section, key, fallback, buffer, 256, ini.c_str());
  return buffer;
}

bool IniBool(const std::wstring& ini, const wchar_t* section, const wchar_t* key, bool fallback) {
  const std::wstring value = IniString(ini, section, key, fallback ? L"true" : L"false");
  for (const wchar_t* t : {L"1", L"true", L"yes", L"on"}) {
    if (lstrcmpiW(value.c_str(), t) == 0) return true;
  }
  return false;
}

int IniInt(const std::wstring& ini, const wchar_t* section, const wchar_t* key, int fallback) {
  const std::wstring value = IniString(ini, section, key, L"");
  if (value.empty()) return fallback;
  wchar_t* end = nullptr;
  const long parsed = wcstol(value.c_str(), &end, 0);
  return end && end != value.c_str() ? static_cast<int>(parsed) : fallback;
}

bool WriteTime(const std::wstring& path, FILETIME& out) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
  out = data.ftLastWriteTime;
  return true;
}

// False while another process still has the file open for writing (a build or copy in progress).
bool Settled(const std::wstring& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  CloseHandle(file);
  return true;
}

bool OurWindowFocused() {
  DWORD pid = 0;
  HWND window = GetForegroundWindow();
  return window && GetWindowThreadProcessId(window, &pid) && pid == GetCurrentProcessId();
}

// Whether any other thread is executing inside `module` right now.
bool ThreadInside(HMODULE module) {
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(reinterpret_cast<const char*>(module) + dos->e_lfanew);
  const uintptr_t start = reinterpret_cast<uintptr_t>(module);
  const uintptr_t end = start + nt->OptionalHeader.SizeOfImage;
  bool inside = false;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap == INVALID_HANDLE_VALUE) return true;
  THREADENTRY32 entry{sizeof(entry)};
  const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
  for (BOOL ok = Thread32First(snap, &entry); ok && !inside; ok = Thread32Next(snap, &entry)) {
    if (entry.th32OwnerProcessID != pid || entry.th32ThreadID == self) continue;
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, entry.th32ThreadID);
    if (!thread) continue;
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
      CONTEXT context{};
      context.ContextFlags = CONTEXT_CONTROL;
      if (GetThreadContext(thread, &context) && context.Eip >= start && context.Eip < end) inside = true;
      ResumeThread(thread);
    }
    CloseHandle(thread);
  }
  CloseHandle(snap);
  return inside;
}

// --- Generations -----------------------------------------------------------

void Load() {
  const uint32_t number = ++g_generations;
  // Remembered before loading: a build that fails to load isn't retried until it changes again.
  if (!WriteTime(g_source, g_loadedWriteTime)) {
    Log("%s not found; nothing loaded", Narrow(g_source).c_str());
    return;
  }
  CreateDirectoryW(g_shadowDir.c_str(), nullptr);
  const std::wstring shadow = g_shadowDir + VRMOD_MODULE_NAME L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                              std::to_wstring(number) + L".dll";
  if (!CopyFileW(g_source.c_str(), shadow.c_str(), FALSE)) {
    Log("copying %s failed (error %lu)", Narrow(g_source).c_str(), GetLastError());
    return;
  }
  HMODULE module = LoadLibraryW(shadow.c_str());
  if (!module) {
    Log("loading %s failed (error %lu)", Narrow(shadow).c_str(), GetLastError());
    DeleteFileW(shadow.c_str());
    return;
  }
  auto load = reinterpret_cast<VrModLoadFn>(reinterpret_cast<void*>(GetProcAddress(module, "vrmod_load")));
  auto requestUnload =
      reinterpret_cast<VrModRequestUnloadFn>(reinterpret_cast<void*>(GetProcAddress(module, "vrmod_request_unload")));
  if (!load || !requestUnload) {
    Log("%s lacks vrmod_load/vrmod_request_unload; not a reloadable module", Narrow(g_source).c_str());
    FreeLibrary(module);
    DeleteFileW(shadow.c_str());
    return;
  }
  // One per generation and never freed: an old generation may still read its own.
  auto* host = new VrModHost{};
  host->size = sizeof(VrModHost);
  host->version = VRMOD_HOST_VERSION;
  host->loader = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&Load), &host->loader);
  host->generation = number;
  host->logStart = g_start.QuadPart;
  host->logWrite = &HostLogWrite;
  host->reloadPending = &HostReloadPending;
  host->unloaded = &HostUnloaded;
  host->store = &HostStore;
  host->fetch = &HostFetch;
  if (number > 1) Log("loading generation %u", number);
  if (!load(host)) {
    // Inactive (wrong exe, disabled, ...): it installed nothing, so it can go now.
    if (number > 1) Log("generation %u stayed inactive", number);
    FreeLibrary(module);
    DeleteFileW(shadow.c_str());
    return;
  }
  g_current = Generation{module, shadow, number, requestUnload, 0};
}

void FreeRetired() {
  const ULONGLONG now = GetTickCount64();
  for (auto it = g_retired.begin(); it != g_retired.end();) {
    if (now < it->freeAt) {
      ++it;
      continue;
    }
    if (ThreadInside(it->module)) {
      it->freeAt = now + 1000;
      ++it;
      continue;
    }
    FreeLibrary(it->module);
    DeleteFileW(it->path.c_str());
    Log("freed generation %u", it->number);
    it = g_retired.erase(it);
  }
}

void Reload(const char* why) {
  if (g_current.module) {
    Log("%s: unloading generation %u", why, g_current.number);
    ResetEvent(g_unloadedEvent);
    g_reloadPending = 1;
    if (!g_current.requestUnload()) {
      // It unloads on the render thread at its next Present.
      for (int seconds = 1; WaitForSingleObject(g_unloadedEvent, 1000) == WAIT_TIMEOUT; ++seconds) {
        if (seconds == 3) Log("waiting for the game to present a frame (minimised? paused?)");
      }
    }
    g_reloadPending = 0;
    if (g_settings.freeOld) {
      g_current.freeAt = GetTickCount64() + g_settings.freeDelayMs;
      g_retired.push_back(g_current);
    }
    g_current = Generation{};
  } else {
    Log("%s: loading", why);
  }
  Load();
}

DWORD WINAPI ReloadThread(void*) {
  bool keyDown = false;
  FILETIME seen{};
  int stablePolls = 0;
  for (;;) {
    Sleep(100);
    FreeRetired();
    const char* why = nullptr;
    if (g_settings.key) {
      const bool down = (GetAsyncKeyState(g_settings.key) & 0x8000) != 0 && OurWindowFocused();
      if (down && !keyDown) why = "reload key";
      keyDown = down;
    }
    FILETIME now{};
    if (g_settings.watchFile && WriteTime(g_source, now) && CompareFileTime(&now, &g_loadedWriteTime) != 0) {
      // Changed: wait until the build has finished writing it.
      if (CompareFileTime(&now, &seen) != 0) {
        seen = now;
        stablePolls = 0;
      } else if (++stablePolls >= 3 && Settled(g_source)) {
        why = "module rebuilt";
      }
    }
    if (why) Reload(why);
  }
}

void Attach(HMODULE self) {
  QueryPerformanceFrequency(&g_freq);
  QueryPerformanceCounter(&g_start);
  wchar_t path[MAX_PATH];
  const DWORD len = GetModuleFileNameW(self, path, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) return;
  g_dir.assign(path, len);
  g_dir.resize(g_dir.find_last_of(L"\\/") + 1);
  g_source = g_dir + VRMOD_MODULE_NAME L".dll";
  g_shadowDir = g_dir + VRMOD_MODULE_NAME L".hot\\";

  const std::wstring ini = g_dir + VRMOD_MODULE_NAME L".ini";
  if (!IniBool(ini, L"Core", L"Enabled", true)) return;  // pure proxy, no log, nothing loaded
  g_settings.watchFile = IniBool(ini, L"HotReload", L"WatchFile", g_settings.watchFile);
  g_settings.key = IniInt(ini, L"HotReload", L"Key", g_settings.key);
  g_settings.freeOld = IniBool(ini, L"HotReload", L"FreeOldModules", g_settings.freeOld);
  g_settings.freeDelayMs = static_cast<DWORD>(IniInt(ini, L"HotReload", L"FreeDelayMs", 5000));

  g_log = _wfopen((g_dir + VRMOD_MODULE_NAME L".log").c_str(), L"w");
  Log("loader for %s (shadow copies in %s); reload when rebuilt: %s, reload key: 0x%02x", Narrow(g_source).c_str(),
      Narrow(g_shadowDir).c_str(), g_settings.watchFile ? "yes" : "no", g_settings.key);

  // Leftovers of earlier runs (those still mapped by a running instance stay).
  WIN32_FIND_DATAW found{};
  HANDLE find = FindFirstFileW((g_shadowDir + L"*.dll").c_str(), &found);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      DeleteFileW((g_shadowDir + found.cFileName).c_str());
    } while (FindNextFileW(find, &found));
    FindClose(find);
  }

  g_unloadedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  // Generation 1 attaches here, under the loader lock, exactly when a release
  // build would: early hooks (e.g. the command line) must be in before WinMain.
  Load();
  // Starts running once the loader lock is released.
  HANDLE thread = CreateThread(nullptr, 0, &ReloadThread, nullptr, 0, nullptr);
  if (thread) CloseHandle(thread);
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
    Attach(instance);
  }
  // Process exit: nothing to do. The module's state needs no teardown then
  // (release builds do the same), and its DLL may be gone already.
  return TRUE;
}
