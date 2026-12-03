#include "vrcore/scene_tap.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "vrcore/hook.h"
#include "vrcore/log.h"

namespace vrcore::scene_tap {
namespace {

// IDirect3DDevice9 vtable slots (d3d9.h declaration order).
constexpr size_t kGetBackBuffer = 18;
constexpr size_t kCreateTexture = 23;
constexpr size_t kSetRenderTarget = 37;
constexpr size_t kClear = 43;
constexpr size_t kSetViewport = 47;
constexpr size_t kGetViewport = 48;
constexpr size_t kSetRenderState = 57;
constexpr size_t kGetRenderState = 58;
constexpr size_t kGetTexture = 64;
constexpr size_t kDrawPrimitive = 81;
constexpr size_t kDrawIndexedPrimitive = 82;
constexpr size_t kDrawPrimitiveUP = 83;
constexpr size_t kDrawIndexedPrimitiveUP = 84;

using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using DrawPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexedPrimitive_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT,
                                                           UINT, UINT);
using DrawPrimitiveUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedPrimitiveUP_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT,
                                                             const void*, D3DFORMAT, const void*, UINT);

SetRenderTarget_t g_origSetRenderTarget = nullptr;
DrawPrimitive_t g_origDrawPrimitive = nullptr;
DrawIndexedPrimitive_t g_origDrawIndexedPrimitive = nullptr;
DrawPrimitiveUP_t g_origDrawPrimitiveUP = nullptr;
DrawIndexedPrimitiveUP_t g_origDrawIndexedPrimitiveUP = nullptr;

// All state is touched only by the thread issuing D3D9 calls (UE3: render thread).
bool g_enabled = false;
bool g_uiEnabled = false;
UiLayout g_uiLayout = UiLayout::LeftView;
bool g_sceneDrawn = false;  // FullFrame: a scene draw went into the backbuffer this frame

// Diagnostic: a pixel shader's float4 constants by name (CTAB), for the trace.
struct NamedConstant {
  std::string name;
  int reg = 0, count = 0;
};
std::vector<NamedConstant> PixelConstants(IDirect3DPixelShader9* shader) {
  std::vector<NamedConstant> out;
  UINT size = 0;
  if (FAILED(shader->GetFunction(nullptr, &size)) || size < 8 || size > (1u << 20)) return out;
  std::vector<DWORD> code((size + 3) / 4);
  if (FAILED(shader->GetFunction(code.data(), &size))) return out;
  for (size_t i = 1; i < code.size();) {
    const DWORD token = code[i];
    if ((token & 0xFFFF) != 0xFFFE) break;
    const size_t length = token >> 16;
    if (length >= 1 && i + 1 + length <= code.size() && code[i + 1] == 0x42415443 /* 'CTAB' */) {
      const auto* base = reinterpret_cast<const uint8_t*>(&code[i + 2]);
      const size_t bytes = (length - 1) * 4;
      auto u32 = [&](size_t off) {
        DWORD v = 0;
        if (off + 4 <= bytes) std::memcpy(&v, base + off, 4);
        return v;
      };
      auto u16 = [&](size_t off) {
        WORD v = 0;
        if (off + 2 <= bytes) std::memcpy(&v, base + off, 2);
        return v;
      };
      const DWORD count = u32(12), infos = u32(16);
      for (DWORD c = 0; c < count && c < 64; ++c) {
        const size_t ci = infos + c * 20;
        const DWORD name = u32(ci);
        if (u16(ci + 4) != 2 /* float4 */ || name >= bytes) continue;
        NamedConstant nc;
        const char* n = reinterpret_cast<const char*>(base + name);
        nc.name.assign(n, strnlen(n, bytes - name));
        nc.reg = u16(ci + 6);
        nc.count = u16(ci + 8);
        out.push_back(nc);
      }
      break;
    }
    i += 1 + length;
  }
  return out;
}

IDirect3DSurface9* g_backbuffer = nullptr;  // identity only, refreshed per frame
D3DSURFACE_DESC g_backbufferDesc{};
bool g_backbufferKnown = false;
bool g_targetIsBackbuffer = false;  // what the game last bound as RT0
bool g_watchNextDraw = false;       // backbuffer just bound as RT0, scene not yet recorded
bool g_recorded = false;            // this frame's scene texture already captured
IDirect3DTexture9* g_scene = nullptr;
IDirect3DBaseTexture9* g_sceneIdentity = nullptr;  // for recognising the copy draws

DrawObserver g_observer = nullptr;
bool g_uiMirror = false;  // also draw redirected UI into the backbuffer
thread_local bool t_inObserver = false;  // no re-entry while an observer adds draws
thread_local int t_bypass = 0;           // the mod's own drawing (Bypass): hooks pass through

IDirect3DTexture9* g_ui = nullptr;  // our render target (D3DPOOL_DEFAULT)
IDirect3DSurface9* g_uiSurface = nullptr;
UINT g_uiWidth = 0, g_uiHeight = 0;
bool g_uiRedirected = false;   // RT0 currently swapped to g_uiSurface
bool g_uiDrawnThisFrame = false;

// Diagnostic (TraceFrames): the next frames' render-target switches and every
// draw into the backbuffer, logged; offscreen draws are counted per target.
int g_traceFrames = 0;        // frames still to trace (render thread)
bool g_traceActive = false;   // tracing the current frame
int g_traceLines = 0;
uint32_t g_traceDraw = 0;     // draws this frame
uint32_t g_traceTargetDraws = 0;  // draws into the current target
IDirect3DSurface9* g_traceTarget = nullptr;  // identity only

const char* FormatName(D3DFORMAT f) {
  switch (f) {
    case D3DFMT_A8R8G8B8: return "A8R8G8B8";
    case D3DFMT_X8R8G8B8: return "X8R8G8B8";
    case D3DFMT_A16B16G16R16F: return "A16B16G16R16F";
    case D3DFMT_A32B32G32R32F: return "A32B32G32R32F";
    case D3DFMT_R32F: return "R32F";
    case D3DFMT_G16R16F: return "G16R16F";
    case D3DFMT_R16F: return "R16F";
    case D3DFMT_A2R10G10B10: return "A2R10G10B10";
    case D3DFMT_A2B10G10R10: return "A2B10G10R10";
    case D3DFMT_A8: return "A8";
    case D3DFMT_L8: return "L8";
    case D3DFMT_DXT1: return "DXT1";
    case D3DFMT_DXT5: return "DXT5";
    default: break;
  }
  static thread_local char buf[16];
  if (static_cast<DWORD>(f) > 0xFFFF) {
    const DWORD c = static_cast<DWORD>(f);
    snprintf(buf, sizeof(buf), "%c%c%c%c", static_cast<char>(c), static_cast<char>(c >> 8),
             static_cast<char>(c >> 16), static_cast<char>(c >> 24));
  } else {
    snprintf(buf, sizeof(buf), "fmt%u", static_cast<unsigned>(f));
  }
  return buf;
}

bool TraceLine() {
  if (!g_traceActive) return false;
  if (++g_traceLines == 600) VR_LOG_INFO("scene tap trace: line limit reached for this frame");
  return g_traceLines < 600;
}

void TraceTargetEnd() {
  if (g_traceTarget && !g_targetIsBackbuffer && g_traceTargetDraws && TraceLine()) {
    VR_LOG_INFO("scene tap trace:   ...%u draw(s) into it", g_traceTargetDraws);
  }
  g_traceTargetDraws = 0;
}

void TraceSetRenderTarget(IDirect3DSurface9* surface) {
  TraceTargetEnd();
  g_traceTarget = surface;
  if (!TraceLine()) return;
  D3DSURFACE_DESC d{};
  if (surface) surface->GetDesc(&d);
  VR_LOG_INFO("scene tap trace: RT0 = %p %ux%u %s%s (draw #%u)", static_cast<void*>(surface), d.Width, d.Height,
              FormatName(d.Format), surface && surface == g_backbuffer ? " [BACKBUFFER]" : "", g_traceDraw);
}

void TraceDraw(IDirect3DDevice9* device, const char* kind, UINT count) {
  ++g_traceDraw;
  ++g_traceTargetDraws;
  if (!g_traceActive || !(g_targetIsBackbuffer || g_uiRedirected) || !TraceLine()) return;
  D3DVIEWPORT9 vp{};
  device->GetViewport(&vp);
  char tex[96] = "none";
  IDirect3DBaseTexture9* base = nullptr;
  if (SUCCEEDED(device->GetTexture(0, &base)) && base) {
    if (base->GetType() == D3DRTYPE_TEXTURE) {
      D3DSURFACE_DESC d{};
      static_cast<IDirect3DTexture9*>(base)->GetLevelDesc(0, &d);
      snprintf(tex, sizeof(tex), "%p %ux%u %s%s", static_cast<void*>(base), d.Width, d.Height, FormatName(d.Format),
               (d.Usage & D3DUSAGE_RENDERTARGET) ? " RT" : "");
    } else {
      snprintf(tex, sizeof(tex), "%p (type %d)", static_cast<void*>(base), static_cast<int>(base->GetType()));
    }
    base->Release();
  }
  DWORD blend = 0, src = 0, dst = 0, z = 0, colorWrite = 0;
  device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
  device->GetRenderState(D3DRS_SRCBLEND, &src);
  device->GetRenderState(D3DRS_DESTBLEND, &dst);
  device->GetRenderState(D3DRS_ZENABLE, &z);
  device->GetRenderState(D3DRS_COLORWRITEENABLE, &colorWrite);
  IDirect3DVertexShader9* vs = nullptr;
  IDirect3DPixelShader9* ps = nullptr;
  device->GetVertexShader(&vs);
  device->GetPixelShader(&ps);
  DWORD scissorOn = 0;
  RECT sc{};
  device->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissorOn);
  if (scissorOn) device->GetScissorRect(&sc);
  char scissorText[64] = "off";
  if (scissorOn) snprintf(scissorText, sizeof(scissorText), "%ld,%ld-%ld,%ld", sc.left, sc.top, sc.right, sc.bottom);
  VR_LOG_INFO("scene tap trace:   draw #%u %s x%u%s: viewport %lu,%lu %lux%lu; scissor %s; tex0 %s; blend %s %lu/%lu; "
              "z %lu; write 0x%lx; vs %p ps %p",
              g_traceDraw, kind, count, g_uiRedirected ? " [UI redirected]" : "", vp.X, vp.Y, vp.Width, vp.Height,
              scissorText, tex, blend ? "on" : "off", src, dst, z, colorWrite, static_cast<void*>(vs),
              static_cast<void*>(ps));
  // UI draws: the pixel shader's named constants (once per shader per frame).
  static IDirect3DPixelShader9* s_dumped[32];
  static int s_dumpedCount = 0;
  static uint32_t s_dumpFrameDraw = 0;
  if (g_traceDraw < s_dumpFrameDraw) s_dumpedCount = 0;  // new frame
  s_dumpFrameDraw = g_traceDraw;
  bool dumped = false;
  for (int i = 0; i < s_dumpedCount; ++i) dumped = dumped || s_dumped[i] == ps;
  if (ps && !dumped && s_dumpedCount < 32 && TraceLine()) {
    s_dumped[s_dumpedCount++] = ps;
    std::string line;
    for (const NamedConstant& c : PixelConstants(ps)) {
      float v[4 * 4]{};
      const int n = std::min(c.count, 4);
      if (n <= 0 || FAILED(device->GetPixelShaderConstantF(c.reg, v, n))) continue;
      char buf[160];
      snprintf(buf, sizeof(buf), " %s(c%d)=%.4g,%.4g,%.4g,%.4g", c.name.c_str(), c.reg, v[0], v[1], v[2], v[3]);
      line += buf;
    }
    VR_LOG_INFO("scene tap trace:     ps %p constants:%s", static_cast<void*>(ps), line.empty() ? " none" : line.c_str());
  }
  if (vs) vs->Release();
  if (ps) ps->Release();
}

template <typename Fn>
Fn VFn(IDirect3DDevice9* device, size_t slot) {
  return reinterpret_cast<Fn>((*reinterpret_cast<void***>(device))[slot]);
}

void RefreshBackbuffer(IDirect3DDevice9* device) {
  if (g_backbufferKnown) return;
  using GetBackBuffer_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, D3DBACKBUFFER_TYPE,
                                                       IDirect3DSurface9**);
  IDirect3DSurface9* bb = nullptr;
  if (SUCCEEDED(VFn<GetBackBuffer_t>(device, kGetBackBuffer)(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
    g_backbuffer = bb;
    bb->GetDesc(&g_backbufferDesc);
    bb->Release();
    g_backbufferKnown = true;
  }
}

IDirect3DBaseTexture9* TextureAtStage0(IDirect3DDevice9* device) {
  using GetTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9**);
  IDirect3DBaseTexture9* base = nullptr;
  if (FAILED(VFn<GetTexture_t>(device, kGetTexture)(device, 0, &base))) return nullptr;
  return base;  // AddRef'd
}

// True if `base` is a texture the game renders into (FullFrame: the scene).
bool IsRenderTargetTexture(IDirect3DBaseTexture9* base) {
  if (!base || base->GetType() != D3DRTYPE_TEXTURE) return false;
  D3DSURFACE_DESC d{};
  return SUCCEEDED(static_cast<IDirect3DTexture9*>(base)->GetLevelDesc(0, &d)) &&
         (d.Usage & D3DUSAGE_RENDERTARGET) != 0;
}

void RecordScene(IDirect3DDevice9* device) {
  g_watchNextDraw = false;
  g_recorded = true;
  IDirect3DBaseTexture9* base = TextureAtStage0(device);
  if (!base) return;
  if (base->GetType() == D3DRTYPE_TEXTURE) {
    g_scene = static_cast<IDirect3DTexture9*>(base);  // keeps GetTexture's reference
    g_sceneIdentity = base;
  } else {
    base->Release();
  }
}

bool EnsureUiTarget(IDirect3DDevice9* device, UINT width, UINT height) {
  if (g_ui && g_uiWidth == width && g_uiHeight == height) return true;
  detail::ReleaseDeviceResources();
  using CreateTexture_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT,
                                                       D3DPOOL, IDirect3DTexture9**, HANDLE*);
  if (FAILED(VFn<CreateTexture_t>(device, kCreateTexture)(device, width, height, 1, D3DUSAGE_RENDERTARGET,
                                                          D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_ui, nullptr)) ||
      !g_ui || FAILED(g_ui->GetSurfaceLevel(0, &g_uiSurface))) {
    VR_LOG_ERROR("scene tap: creating the %ux%u UI target failed", width, height);
    detail::ReleaseDeviceResources();
    g_uiEnabled = false;
    return false;
  }
  g_uiWidth = width;
  g_uiHeight = height;
  VR_LOG_INFO("scene tap: UI redirected into a %ux%u texture", width, height);
  return true;
}

// Called before a draw that targets the backbuffer and isn't the scene copy.
// Returns true if the draw now goes to the UI target.
bool RedirectUi(IDirect3DDevice9* device) {
  if (g_uiRedirected) return true;
  using GetViewport_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DVIEWPORT9*);
  using SetViewport_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
  using Clear_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
  D3DVIEWPORT9 vp{};
  if (FAILED(VFn<GetViewport_t>(device, kGetViewport)(device, &vp))) return false;
  UINT width = g_backbufferDesc.Width;
  if (g_uiLayout == UiLayout::LeftView) {
    // Only stereo frames: UI laid out in the left view's rect (left half).
    const UINT half = g_backbufferDesc.Width / 2;
    if (vp.X != 0 || vp.Y != 0 || vp.Width == 0 || vp.Width > half + 1 || vp.Height > g_backbufferDesc.Height) {
      return false;
    }
    width = vp.Width;
  } else if (!g_sceneDrawn) {
    return false;  // FullFrame: no scene this frame (2D only): leave it alone
  }
  if (!EnsureUiTarget(device, width, g_backbufferDesc.Height)) return false;
  g_origSetRenderTarget(device, 0, g_uiSurface);  // resets the viewport to the full UI target
  VFn<SetViewport_t>(device, kSetViewport)(device, &vp);
  if (!g_uiDrawnThisFrame) {
    VFn<Clear_t>(device, kClear)(device, 0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0);
    g_uiDrawnThisFrame = true;
  }
  g_uiRedirected = true;
  return true;
}

// Per draw: record the scene copy, or redirect UI with premultiplied-alpha
// blending (restored afterwards so the game's state is untouched).
struct DrawScope {
  IDirect3DDevice9* device;
  bool blendPatched = false;
  bool ui = false;  // this draw went to the UI target
  DWORD separate = 0, srcAlpha = 0, dstAlpha = 0;

  explicit DrawScope(IDirect3DDevice9* d) : device(d) {
    if (!g_enabled) return;
    if (g_watchNextDraw && g_uiLayout == UiLayout::LeftView) {
      RecordScene(device);
      return;
    }
    if (!(g_targetIsBackbuffer || g_uiRedirected)) return;
    if (g_uiLayout == UiLayout::LeftView && (!g_uiEnabled || !g_sceneIdentity)) return;
    IDirect3DBaseTexture9* stage0 = TextureAtStage0(device);
    const bool sceneCopy = g_uiLayout == UiLayout::LeftView ? stage0 && stage0 == g_sceneIdentity
                                                            : IsRenderTargetTexture(stage0);
    if (stage0) stage0->Release();
    if (sceneCopy && g_uiLayout == UiLayout::FullFrame) g_sceneDrawn = true;
    if (!g_uiEnabled) return;
    if (sceneCopy) {
      if (g_uiRedirected) {  // unexpected order; put the backbuffer back
        g_origSetRenderTarget(device, 0, g_backbuffer);
        g_uiRedirected = false;
      }
      return;
    }
    if (!RedirectUi(device)) return;
    ui = true;
    using GetRenderState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD*);
    using SetRenderState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
    auto get = VFn<GetRenderState_t>(device, kGetRenderState);
    auto set = VFn<SetRenderState_t>(device, kSetRenderState);
    DWORD blend = FALSE;
    get(device, D3DRS_ALPHABLENDENABLE, &blend);
    if (!blend) return;
    // Destination alpha accumulates coverage: A = As + Ad * (1 - As).
    get(device, D3DRS_SEPARATEALPHABLENDENABLE, &separate);
    get(device, D3DRS_SRCBLENDALPHA, &srcAlpha);
    get(device, D3DRS_DESTBLENDALPHA, &dstAlpha);
    set(device, D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    set(device, D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
    set(device, D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
    blendPatched = true;
  }

  ~DrawScope() {
    if (!blendPatched) return;
    using SetRenderState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
    auto set = VFn<SetRenderState_t>(device, kSetRenderState);
    set(device, D3DRS_SEPARATEALPHABLENDENABLE, separate);
    set(device, D3DRS_SRCBLENDALPHA, srcAlpha);
    set(device, D3DRS_DESTBLENDALPHA, dstAlpha);
  }
};

HRESULT STDMETHODCALLTYPE HookSetRenderTarget(IDirect3DDevice9* self, DWORD index, IDirect3DSurface9* surface) {
  if (g_enabled && index == 0 && !t_bypass) {
    RefreshBackbuffer(self);
    if (g_traceActive) TraceSetRenderTarget(surface);
    g_targetIsBackbuffer = surface && surface == g_backbuffer;
    g_uiRedirected = false;  // the game binds its own target now
    g_watchNextDraw = g_targetIsBackbuffer && !g_recorded;
  }
  return g_origSetRenderTarget(self, index, surface);
}

// True if the observer handled the draw (the game's draw is skipped).
bool Notify(IDirect3DDevice9* device, const DrawScope& scope, const DrawCall& call) {
  if (!g_observer || scope.ui || t_inObserver) return false;
  t_inObserver = true;
  const bool handled = g_observer(device, call);
  t_inObserver = false;
  return handled;
}

// A UI draw just went to the UI target: draw it into the backbuffer as well,
// where the game put it (the left view's rect), with the game's own blending,
// so the window shows the UI too. Leaves the UI target bound for the next draw.
void MirrorUi(IDirect3DDevice9* device, DrawScope& scope, const DrawCall& call) {
  using GetViewport_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DVIEWPORT9*);
  using SetViewport_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
  using SetRenderState_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
  if (!g_backbuffer || !g_uiSurface) return;
  D3DVIEWPORT9 vp{};
  if (FAILED(VFn<GetViewport_t>(device, kGetViewport)(device, &vp))) return;
  if (scope.blendPatched) {
    auto set = VFn<SetRenderState_t>(device, kSetRenderState);
    set(device, D3DRS_SEPARATEALPHABLENDENABLE, scope.separate);
    set(device, D3DRS_SRCBLENDALPHA, scope.srcAlpha);
    set(device, D3DRS_DESTBLENDALPHA, scope.dstAlpha);
    scope.blendPatched = false;  // restored now
  }
  auto setViewport = VFn<SetViewport_t>(device, kSetViewport);
  g_origSetRenderTarget(device, 0, g_backbuffer);  // resets the viewport
  setViewport(device, &vp);
  call.Reissue(device);
  g_origSetRenderTarget(device, 0, g_uiSurface);
  setViewport(device, &vp);
}

// Shared by the draw hooks: observer, the game's draw, UI mirror.
template <typename Draw>
HRESULT Dispatch(IDirect3DDevice9* device, const DrawCall& call, Draw&& draw) {
  if (t_bypass) return draw();
  if (g_traceActive) {
    static const char* const kKinds[] = {"DP", "DIP", "DPUP", "DIPUP"};
    TraceDraw(device, kKinds[static_cast<int>(call.kind)], call.count);
  }
  DrawScope scope(device);
  if (g_observer && Notify(device, scope, call)) return D3D_OK;
  const HRESULT hr = draw();
  if (scope.ui && g_uiMirror) MirrorUi(device, scope, call);
  return hr;
}

HRESULT STDMETHODCALLTYPE HookDrawPrimitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT start, UINT count) {
  DrawCall call{DrawCall::Kind::Primitive, type};
  call.start = start;
  call.count = count;
  return Dispatch(self, call, [&] { return g_origDrawPrimitive(self, type, start, count); });
}

HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, INT base,
                                                   UINT minIndex, UINT numVertices, UINT start, UINT count) {
  DrawCall call{DrawCall::Kind::IndexedPrimitive, type};
  call.baseVertex = base;
  call.minIndex = minIndex;
  call.numVertices = numVertices;
  call.start = start;
  call.count = count;
  return Dispatch(self, call,
                  [&] { return g_origDrawIndexedPrimitive(self, type, base, minIndex, numVertices, start, count); });
}

HRESULT STDMETHODCALLTYPE HookDrawPrimitiveUP(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT count,
                                              const void* data, UINT stride) {
  DrawCall call{DrawCall::Kind::PrimitiveUP, type};
  call.count = count;
  call.vertices = data;
  call.stride = stride;
  return Dispatch(self, call, [&] { return g_origDrawPrimitiveUP(self, type, count, data, stride); });
}

HRESULT STDMETHODCALLTYPE HookDrawIndexedPrimitiveUP(IDirect3DDevice9* self, D3DPRIMITIVETYPE type, UINT minIndex,
                                                     UINT numVertices, UINT count, const void* indices,
                                                     D3DFORMAT indexFormat, const void* vertices, UINT stride) {
  DrawCall call{DrawCall::Kind::IndexedPrimitiveUP, type};
  call.minIndex = minIndex;
  call.numVertices = numVertices;
  call.count = count;
  call.indices = indices;
  call.indexFormat = indexFormat;
  call.vertices = vertices;
  call.stride = stride;
  return Dispatch(self, call, [&] {
    return g_origDrawIndexedPrimitiveUP(self, type, minIndex, numVertices, count, indices, indexFormat, vertices,
                                        stride);
  });
}

}  // namespace

void Enable(bool enable) { g_enabled = enable; }
Bypass::Bypass() { ++t_bypass; }
Bypass::~Bypass() { --t_bypass; }
void SetDrawObserver(DrawObserver observer) { g_observer = observer; }

HRESULT DrawCall::Reissue(IDirect3DDevice9* device, const void* otherVertices) const {
  const void* v = otherVertices ? otherVertices : vertices;
  switch (kind) {
    case Kind::Primitive:
      return g_origDrawPrimitive(device, type, start, count);
    case Kind::IndexedPrimitive:
      return g_origDrawIndexedPrimitive(device, type, baseVertex, minIndex, numVertices, start, count);
    case Kind::PrimitiveUP:
      return g_origDrawPrimitiveUP(device, type, count, v, stride);
    case Kind::IndexedPrimitiveUP:
      return g_origDrawIndexedPrimitiveUP(device, type, minIndex, numVertices, count, indices, indexFormat, v,
                                          stride);
  }
  return E_INVALIDARG;
}

HRESULT DrawPrimitiveUPDirect(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT count, const void* vertices,
                              UINT stride) {
  return g_origDrawPrimitiveUP(device, type, count, vertices, stride);
}
void EnableUiRedirect(bool enable) { g_uiEnabled = enable; }
void TraceFrames(int frames) { g_traceFrames = frames; }
void SetUiLayout(UiLayout layout) { g_uiLayout = layout; }
bool SceneDrawnThisFrame() { return g_sceneDrawn; }
void EnableUiMirror(bool enable) { g_uiMirror = enable; }
bool UiMirrorEnabled() { return g_uiMirror; }
bool Enabled() { return g_enabled; }

IDirect3DTexture9* Take() {
  IDirect3DTexture9* texture = g_scene;
  g_scene = nullptr;
  return texture;
}

IDirect3DTexture9* TakeUi() {
  if (!g_uiDrawnThisFrame || !g_ui) return nullptr;
  g_ui->AddRef();
  return g_ui;
}

namespace detail {

void InstallHooks(IDirect3DDevice9* device) {
  if (!g_enabled || g_origSetRenderTarget) return;
  hook::InstallVTable("IDirect3DDevice9::SetRenderTarget", device, kSetRenderTarget, &HookSetRenderTarget,
                      &g_origSetRenderTarget);
  hook::InstallVTable("IDirect3DDevice9::DrawPrimitive", device, kDrawPrimitive, &HookDrawPrimitive,
                      &g_origDrawPrimitive);
  hook::InstallVTable("IDirect3DDevice9::DrawIndexedPrimitive", device, kDrawIndexedPrimitive,
                      &HookDrawIndexedPrimitive, &g_origDrawIndexedPrimitive);
  hook::InstallVTable("IDirect3DDevice9::DrawPrimitiveUP", device, kDrawPrimitiveUP, &HookDrawPrimitiveUP,
                      &g_origDrawPrimitiveUP);
  hook::InstallVTable("IDirect3DDevice9::DrawIndexedPrimitiveUP", device, kDrawIndexedPrimitiveUP,
                      &HookDrawIndexedPrimitiveUP, &g_origDrawIndexedPrimitiveUP);
  VR_LOG_INFO("scene tap enabled%s", !g_uiEnabled                         ? ""
                                     : g_uiLayout == UiLayout::LeftView ? " (with UI redirect, UI in the left view)"
                                                                        : " (with UI redirect, full-frame UI)");
}

void BeforePresent(IDirect3DDevice9* device) {
  // Leave the device as the game expects it: RT0 = backbuffer.
  if (g_uiRedirected && g_backbuffer) {
    g_origSetRenderTarget(device, 0, g_backbuffer);
    g_uiRedirected = false;
  }
}

void EndFrame() {
  if (g_traceActive) {
    TraceTargetEnd();
    VR_LOG_INFO("scene tap trace: end of frame (%u draws; scene image %s)", g_traceDraw,
                g_sceneIdentity ? "recorded" : "not recorded");
  }
  g_traceActive = g_traceFrames > 0;
  if (g_traceActive) {
    --g_traceFrames;
    g_traceLines = 0;
    g_traceDraw = 0;
    g_traceTargetDraws = 0;
    g_traceTarget = nullptr;
    VR_LOG_INFO("scene tap trace: start of frame");
  }
  if (g_scene) {
    g_scene->Release();
    g_scene = nullptr;
  }
  g_sceneIdentity = nullptr;
  g_recorded = false;
  g_watchNextDraw = false;
  g_uiRedirected = false;
  g_uiDrawnThisFrame = false;
  g_sceneDrawn = false;
  g_backbufferKnown = false;  // the backbuffer surface may change after Reset
}

void ReleaseDeviceResources() {
  if (g_uiSurface) g_uiSurface->Release();
  if (g_ui) g_ui->Release();
  g_uiSurface = nullptr;
  g_ui = nullptr;
  g_uiWidth = g_uiHeight = 0;
}

}  // namespace detail
}  // namespace vrcore::scene_tap
