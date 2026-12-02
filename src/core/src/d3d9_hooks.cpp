// D3D9 entry points: Direct3DCreate9 -> IDirect3D9::CreateDevice -> device
// Present/Reset and swapchain Present. Hooks are vtable-slot inline hooks, so
// they apply to every object of the implementing class (DXVK or native).

#include <atomic>

#include <d3d9.h>

#include "internal.h"
#include "vrcore/dxvk_interop.h"
#include "vrcore/game.h"
#include "vrcore/hook.h"
#include "vrcore/hot_reload.h"
#include "vrcore/letterbox.h"
#include "vrcore/log.h"
#include "vrcore/scene_tap.h"

namespace vrcore::detail {
namespace {

// vtable slots (d3d9.h declaration order)
constexpr size_t kD3D9_CreateDevice = 16;
constexpr size_t kDevice_GetSwapChain = 14;
constexpr size_t kDevice_Reset = 16;
constexpr size_t kDevice_Present = 17;
constexpr size_t kSwapChain_Present = 3;

using Direct3DCreate9_t = IDirect3D9*(WINAPI*)(UINT);
using Direct3DCreate9Ex_t = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                   D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using Reset_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using SwapChainPresent_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND,
                                                       const RGNDATA*, DWORD);

Direct3DCreate9_t g_origCreate9 = nullptr;
Direct3DCreate9Ex_t g_origCreate9Ex = nullptr;
CreateDevice_t g_origCreateDevice = nullptr;
Reset_t g_origReset = nullptr;
Present_t g_origPresent = nullptr;
SwapChainPresent_t g_origSwapChainPresent = nullptr;

// DXVK's device Present may call into the swapchain's Present; only report the outermost one.
thread_local bool t_inPresent = false;
uint64_t g_presentCount = 0;

// The game's device (identity only, not ref-counted), once created or adopted.
IDirect3DDevice9* g_device = nullptr;
// Hot reload: a device taken over from the previous generation whose setup
// (FinishAdopt) still has to run on the render thread. Set (on the loader's
// thread) before the Present hooks go live.
std::atomic<IDirect3DDevice9*> g_adoptPending{nullptr};

constexpr const char* kStoreDevice = "vrcore.d3d9.device";
constexpr const char* kStoreSwapChain = "vrcore.d3d9.swapchain";

// Letterboxing (Game::LetterboxPresent): when the game presents its whole
// backbuffer into a window of another aspect ratio, a destination rect that
// fits it centred. False: present as the game asked.
// `src` may be null or cover the whole backbuffer (UE3's D3D9 RHI passes
// {0, 0, width, height} in windowed mode); `dst` must be null.
bool LetterboxRect(IDirect3DSwapChain9* swapchain, const RECT* src, const RECT* dst, HWND wnd, RECT& out,
                   RECT& client) {
  if (dst || !GetGame().LetterboxPresent()) return false;
  D3DPRESENT_PARAMETERS pp{};
  if (!swapchain || FAILED(swapchain->GetPresentParameters(&pp)) || !pp.Windowed) return false;
  if (src && (src->left != 0 || src->top != 0 || src->right != static_cast<LONG>(pp.BackBufferWidth) ||
              src->bottom != static_cast<LONG>(pp.BackBufferHeight))) {
    return false;
  }
  HWND window = wnd ? wnd : pp.hDeviceWindow;
  if (!window) {
    IDirect3DDevice9* device = nullptr;
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (SUCCEEDED(swapchain->GetDevice(&device)) && device) {
      if (SUCCEEDED(device->GetCreationParameters(&cp))) window = cp.hFocusWindow;
      device->Release();
    }
  }
  client = RECT{};
  if (!window || !GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return false;
  out = FitRect(static_cast<LONG>(pp.BackBufferWidth), static_cast<LONG>(pp.BackBufferHeight), client.right,
                client.bottom);
  // Already the whole client area: nothing to change.
  return out.left != 0 || out.top != 0 || out.right != client.right || out.bottom != client.bottom;
}

// The letterboxed window image is composed in the backbuffer itself, and
// presented with a source rect and no destination rect. A destination rect
// smaller than the window makes DXVK present through GDI whenever the
// swapchain is windowed DISCARD with one backbuffer, as UE3's is: a CPU
// readback of the whole backbuffer every frame, and no DXVK HUD.
// The composed region has the window's aspect ratio (the window size, scaled
// down to fit the backbuffer), with black bars and the image scaled into it
// bilinearly. DXVK's own Present scaling is nearest-pixel, which breaks up
// text and dithering when it shrinks. Present then copies the region to the
// whole window, 1:1 unless the window is larger than the backbuffer. Runs
// after the frame went to the headset (GetGame().OnPresent), so VR is
// unaffected.
IDirect3DSurface9* g_downscale = nullptr;  // D3DPOOL_DEFAULT: released before Reset
LONG g_downscaleWidth = 0, g_downscaleHeight = 0;

void ReleaseDownscale() {
  if (g_downscale) g_downscale->Release();
  g_downscale = nullptr;
  g_downscaleWidth = g_downscaleHeight = 0;
}

// `client` is the window's client area; on success `out` is the source rect to
// present (with no destination rect).
bool ComposeForWindow(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain, const RECT* src, const RECT& client,
                      RECT& out) {
  IDirect3DSurface9* backbuffer = nullptr;
  if (client.right <= 0 || client.bottom <= 0 ||
      FAILED(swapchain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) || !backbuffer) {
    return false;
  }
  D3DSURFACE_DESC desc{};
  backbuffer->GetDesc(&desc);
  const LONG bbw = static_cast<LONG>(desc.Width), bbh = static_cast<LONG>(desc.Height);
  const RECT from = src ? *src : RECT{0, 0, bbw, bbh};
  // The region: the window size, scaled down (aspect kept) until it fits the backbuffer.
  RECT region = FitRect(client.right, client.bottom, bbw, bbh);
  if (client.right <= bbw && client.bottom <= bbh) region = RECT{0, 0, client.right, client.bottom};
  region = RECT{0, 0, region.right - region.left, region.bottom - region.top};
  RECT fit = FitRect(from.right - from.left, from.bottom - from.top, region.right, region.bottom);
  const LONG w = fit.right - fit.left, h = fit.bottom - fit.top;
  bool ok = false;
  if (w > 0 && h > 0 && region.right > 0 && region.bottom > 0) {
    if (!g_downscale || g_downscaleWidth != w || g_downscaleHeight != h) {
      ReleaseDownscale();
      if (SUCCEEDED(device->CreateRenderTarget(static_cast<UINT>(w), static_cast<UINT>(h), desc.Format,
                                               D3DMULTISAMPLE_NONE, 0, FALSE, &g_downscale, nullptr)) &&
          g_downscale) {
        g_downscaleWidth = w;
        g_downscaleHeight = h;
      } else {
        g_downscale = nullptr;
      }
    }
    // Copy the image out first: the region overlaps it in the backbuffer.
    if (g_downscale && SUCCEEDED(device->StretchRect(backbuffer, &from, g_downscale, nullptr, D3DTEXF_LINEAR)) &&
        SUCCEEDED(device->ColorFill(backbuffer, &region, D3DCOLOR_XRGB(0, 0, 0))) &&
        SUCCEEDED(device->StretchRect(g_downscale, nullptr, backbuffer, &fit, D3DTEXF_NONE))) {
      out = region;
      ok = true;
      static bool logged = false;
      if (!logged) {
        logged = true;
        VR_LOG_INFO("present: %ldx%ld image scaled to %ldx%ld (bilinear) in a %ldx%ld region for the %ldx%ld window",
                    from.right - from.left, from.bottom - from.top, w, h, region.right, region.bottom, client.right,
                    client.bottom);
      }
    }
  }
  backbuffer->Release();
  return ok;
}

void LogLetterbox(const RECT& r) {
  static bool logged = false;
  if (logged) return;
  logged = true;
  VR_LOG_INFO("present: backbuffer scaled to fit the window at (%ld,%ld) %ldx%ld (letterboxed)", r.left, r.top,
              r.right - r.left, r.bottom - r.top);
}

void FinishAdopt(IDirect3DDevice9* device);

void NotifyPresent(IDirect3DDevice9* device, const char* via) {
  if (g_adoptPending) {
    // Its draw hooks only just went in: this frame's scene/UI state is partial,
    // so the game module sees its first frame at the next Present.
    FinishAdopt(device);
    NoteHangWatchdogPresent();
    return;
  }
  if (++g_presentCount == 1) VR_LOG_INFO("first Present (via %s)", via);
  NoteHangWatchdogPresent();
  GetGame().OnPresent(device);
}

HRESULT STDMETHODCALLTYPE HookPresent(IDirect3DDevice9* self, const RECT* src, const RECT* dst, HWND wnd,
                                      const RGNDATA* dirty) {
  if (t_inPresent) return g_origPresent(self, src, dst, wnd, dirty);
  t_inPresent = true;
  scene_tap::detail::BeforePresent(self);
  NotifyPresent(self, "IDirect3DDevice9::Present");
  RECT fit{}, client{}, region{};
  if (!dst) {
    IDirect3DSwapChain9* swapchain = nullptr;
    if (SUCCEEDED(self->GetSwapChain(0, &swapchain)) && swapchain) {
      if (LetterboxRect(swapchain, src, dst, wnd, fit, client)) {
        LogLetterbox(fit);
        if (ComposeForWindow(self, swapchain, src, client, region)) {
          src = &region;
        } else {
          dst = &fit;
        }
      }
      swapchain->Release();
    }
  }
  const HRESULT hr = g_origPresent(self, src, dst, wnd, dirty);
  scene_tap::detail::EndFrame();
  t_inPresent = false;
  if (ReloadPending()) UnloadForReload(self);
  return hr;
}

HRESULT STDMETHODCALLTYPE HookSwapChainPresent(IDirect3DSwapChain9* self, const RECT* src, const RECT* dst,
                                               HWND wnd, const RGNDATA* dirty, DWORD flags) {
  if (t_inPresent) return g_origSwapChainPresent(self, src, dst, wnd, dirty, flags);
  t_inPresent = true;
  IDirect3DDevice9* device = nullptr;
  if (SUCCEEDED(self->GetDevice(&device)) && device) {
    scene_tap::detail::BeforePresent(device);
    NotifyPresent(device, "IDirect3DSwapChain9::Present");
    device->Release();
  }
  RECT fit{}, client{}, region{};
  if (LetterboxRect(self, src, dst, wnd, fit, client)) {
    LogLetterbox(fit);
    bool composed = false;
    IDirect3DDevice9* owner = nullptr;
    if (SUCCEEDED(self->GetDevice(&owner)) && owner) {
      composed = ComposeForWindow(owner, self, src, client, region);
      owner->Release();
    }
    if (composed) {
      src = &region;
    } else {
      dst = &fit;
    }
  }
  const HRESULT hr = g_origSwapChainPresent(self, src, dst, wnd, dirty, flags);
  scene_tap::detail::EndFrame();
  t_inPresent = false;
  if (ReloadPending()) {
    IDirect3DDevice9* owner = nullptr;
    if (SUCCEEDED(self->GetDevice(&owner)) && owner) {
      UnloadForReload(owner);
      owner->Release();
    }
  }
  return hr;
}

HRESULT STDMETHODCALLTYPE HookReset(IDirect3DDevice9* self, D3DPRESENT_PARAMETERS* params) {
  VR_LOG_INFO("Reset: %ux%u windowed=%d", params ? params->BackBufferWidth : 0,
              params ? params->BackBufferHeight : 0, params ? params->Windowed : -1);
  GetGame().OnBeforeReset(self);
  if (params) GetGame().AdjustPresentParameters(*params);
  scene_tap::detail::BeforePresent(self);
  scene_tap::detail::EndFrame();
  scene_tap::detail::ReleaseDeviceResources();  // D3DPOOL_DEFAULT must be gone before Reset
  ReleaseDownscale();
  const HRESULT hr = g_origReset(self, params);
  if (FAILED(hr)) VR_LOG_WARN("Reset failed: 0x%08lx", hr);
  if (params) GetGame().OnAfterReset(self, *params, hr);
  return hr;
}

// Present/Reset hooks. Only reads the vtables, so it's safe off the render
// thread (hot reload adopts the device from the loader's thread).
void HookPresentPaths(IDirect3DDevice9* device, IDirect3DSwapChain9* swapchain) {
  if (!g_origPresent) {
    hook::InstallVTable("IDirect3DDevice9::Present", device, kDevice_Present, &HookPresent, &g_origPresent);
    hook::InstallVTable("IDirect3DDevice9::Reset", device, kDevice_Reset, &HookReset, &g_origReset);
  }
  if (!g_origSwapChainPresent && swapchain) {
    hook::InstallVTable("IDirect3DSwapChain9::Present", swapchain, kSwapChain_Present, &HookSwapChainPresent,
                        &g_origSwapChainPresent);
  }
}

// The implicit swapchain, AddRef'd, bypassing our hooks' callers.
IDirect3DSwapChain9* ImplicitSwapChain(IDirect3DDevice9* device) {
  IDirect3DSwapChain9* swapchain = nullptr;
  using GetSwapChain_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, IDirect3DSwapChain9**);
  auto getSwapChain = reinterpret_cast<GetSwapChain_t>((*reinterpret_cast<void***>(device))[kDevice_GetSwapChain]);
  if (FAILED(getSwapChain(device, 0, &swapchain))) return nullptr;
  return swapchain;
}

void HookDevice(IDirect3DDevice9* device) {
  g_device = device;
  scene_tap::detail::InstallHooks(device);
  IDirect3DSwapChain9* swapchain = ImplicitSwapChain(device);
  HookPresentPaths(device, swapchain);
  if (swapchain) swapchain->Release();
}

HRESULT STDMETHODCALLTYPE HookCreateDevice(IDirect3D9* self, UINT adapter, D3DDEVTYPE type, HWND focus,
                                           DWORD flags, D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** out) {
  VR_LOG_INFO("CreateDevice: adapter=%u type=%d flags=0x%08lx %ux%u fmt=%d windowed=%d", adapter, type, flags,
              params ? params->BackBufferWidth : 0, params ? params->BackBufferHeight : 0,
              params ? static_cast<int>(params->BackBufferFormat) : 0, params ? params->Windowed : -1);
  if (params) GetGame().AdjustPresentParameters(*params);
  ReleaseDownscale();  // the previous device's
  const HRESULT hr = g_origCreateDevice(self, adapter, type, focus, flags, params, out);
  if (FAILED(hr) || !out || !*out) {
    VR_LOG_ERROR("CreateDevice failed: 0x%08lx", hr);
    return hr;
  }

  IDirect3DDevice9* device = *out;
  HookDevice(device);
  CaptureDxvkInstanceExtensions(self);

  DxvkInterop interop;
  const bool onDxvk = QueryDxvkInterop(device, interop);
  // The interop interface holds a device reference; release it after the
  // callback so we never keep the game's device alive. Game modules that need
  // it longer must AddRef interop.device themselves.
  GetGame().OnDeviceCreated(device, *params, onDxvk ? &interop : nullptr);
  ReleaseDxvkInterop(interop);
  return hr;
}

void NotifyDirect3DCreated();
void HookDirect3D(IDirect3D9* d3d);

// Hot reload, render thread: the rest of what CreateDevice does for a new
// device, for the one adopted from the previous generation.
void FinishAdopt(IDirect3DDevice9* device) {
  g_adoptPending = nullptr;
  VR_LOG_INFO("hot reload: taking over device %p", static_cast<void*>(device));
  IDirect3D9* d3d = nullptr;
  if (SUCCEEDED(device->GetDirect3D(&d3d)) && d3d) {
    HookDirect3D(d3d);
    CaptureDxvkInstanceExtensions(d3d);
    d3d->Release();
  }
  scene_tap::detail::InstallHooks(device);
  NotifyDirect3DCreated();
  D3DPRESENT_PARAMETERS params{};
  if (IDirect3DSwapChain9* swapchain = ImplicitSwapChain(device)) {
    swapchain->GetPresentParameters(&params);
    swapchain->Release();
  }
  DxvkInterop interop;
  const bool onDxvk = QueryDxvkInterop(device, interop);
  GetGame().OnDeviceCreated(device, params, onDxvk ? &interop : nullptr);
  ReleaseDxvkInterop(interop);
}

// Once, for the first Direct3DCreate9(Ex).
void NotifyDirect3DCreated() {
  static bool notified = false;
  if (notified) return;
  notified = true;
  GetGame().OnDirect3DCreated();
}

void HookDirect3D(IDirect3D9* d3d) {
  if (d3d && !g_origCreateDevice) {
    hook::InstallVTable("IDirect3D9::CreateDevice", d3d, kD3D9_CreateDevice, &HookCreateDevice,
                        &g_origCreateDevice);
  }
}

IDirect3D9* WINAPI HookDirect3DCreate9(UINT sdkVersion) {
  IDirect3D9* d3d = g_origCreate9(sdkVersion);
  VR_LOG_INFO("Direct3DCreate9(%u) -> %p", sdkVersion, static_cast<void*>(d3d));
  HookDirect3D(d3d);
  if (d3d) NotifyDirect3DCreated();
  return d3d;
}

HRESULT WINAPI HookDirect3DCreate9Ex(UINT sdkVersion, IDirect3D9Ex** out) {
  const HRESULT hr = g_origCreate9Ex(sdkVersion, out);
  VR_LOG_INFO("Direct3DCreate9Ex(%u) -> 0x%08lx (CreateDeviceEx is not hooked)", sdkVersion, hr);
  if (SUCCEEDED(hr) && out) {
    HookDirect3D(*out);
    NotifyDirect3DCreated();
  }
  return hr;
}

}  // namespace

bool HasDevice() { return g_device != nullptr; }

void ReleaseD3D9Resources() {
  scene_tap::detail::ReleaseDeviceResources();
  ReleaseDownscale();
}

void StoreDeviceForReload(IDirect3DDevice9* device) {
  // Identities only: the game owns both, and the device keeps its implicit
  // swapchain alive. The next generation only reads their vtables before it
  // is on the render thread again.
  IDirect3DSwapChain9* swapchain = ImplicitSwapChain(device);
  hot_reload::Store(kStoreDevice, device);
  hot_reload::Store(kStoreSwapChain, swapchain);
  if (swapchain) swapchain->Release();
}

void AdoptDevice() {
  IDirect3DDevice9* device = nullptr;
  IDirect3DSwapChain9* swapchain = nullptr;
  if (!hot_reload::Fetch(kStoreDevice, device) || !device) {
    VR_LOG_INFO("hot reload: no game device yet; waiting for CreateDevice");
    return;
  }
  hot_reload::Fetch(kStoreSwapChain, swapchain);
  VR_LOG_INFO("hot reload: adopting device %p; setup continues at the next Present", static_cast<void*>(device));
  g_device = device;
  g_adoptPending = device;
  HookPresentPaths(device, swapchain);
}

bool InstallD3D9Hooks() {
  // d3d9.dll is a static import of the game, so it's usually loaded already.
  // Loading it by name keeps the normal search order: a DXVK d3d9.dll next to
  // the exe on Windows, Proton's builtin DXVK on Linux.
  HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
  if (!d3d9) d3d9 = LoadLibraryW(L"d3d9.dll");
  if (!d3d9) {
    VR_LOG_ERROR("could not load d3d9.dll (error %lu)", GetLastError());
    return false;
  }

  auto create9 = reinterpret_cast<Direct3DCreate9_t>(reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9")));
  auto create9Ex = reinterpret_cast<Direct3DCreate9Ex_t>(reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9Ex")));
  bool ok = create9 && hook::Install("Direct3DCreate9", create9, &HookDirect3DCreate9, &g_origCreate9);
  if (create9Ex) hook::Install("Direct3DCreate9Ex", create9Ex, &HookDirect3DCreate9Ex, &g_origCreate9Ex);
  return ok;
}

}  // namespace vrcore::detail
