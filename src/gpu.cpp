#include "gpu.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

static const char* kHlsl = R"HLSL(
cbuffer CB : register(b0) {
  float4 aDst; float4 aSrc;
  float4 bDst; float4 bSrc;
  float4 kDst; float4 kSrc;
  float4 lDst;
  float progress; float ftb; float keyLevel; float ltAlpha;
  int trans; int type; int hasA; int hasB;
  int hasKey; int hasLt; int keyAlpha; int ltKeyed;
  float4 aBg; float4 bBg;
  float aLod; float bLod; int aBlur; int bBlur;
  int keyPremul; int ltPremul; int2 pad;
};
Texture2D tA : register(t0);
Texture2D tB : register(t1);
Texture2D tK : register(t2);
Texture2D tL : register(t3);
SamplerState smp : register(s0);

struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

VO vs(uint id : SV_VertexID) {
  VO o;
  float2 uv = float2((id << 1) & 2, id & 2);
  o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
  o.uv = uv;
  return o;
}

bool inRect(float2 uv, float4 d) {
  return !(uv.x < d.x || uv.x >= d.z || uv.y < d.y || uv.y >= d.w);
}

float4 fetch(Texture2D t, float2 uv, float4 dst, float4 src) {
  if (!inRect(uv, dst)) return float4(0, 0, 0, 0);
  float2 l = (uv - dst.xy) / (dst.zw - dst.xy);
  return t.SampleLevel(smp, src.xy + l * (src.zw - src.xy), 0);
}

// "Fit + blurred background": the whole picture sharp inside its fit rectangle, and outside it an enlarged,
// blurred, slightly darkened copy of the same picture. The blur comes from the picture's mipmaps (lod) with a
// 3x3 tap pattern to smooth the blockiness of the low mip levels.
float4 fetchBlur(Texture2D t, float2 uv, float4 dst, float4 src, float4 bg, float lod) {
  if (inRect(uv, dst)) {
    float2 l = (uv - dst.xy) / (dst.zw - dst.xy);
    return t.SampleLevel(smp, src.xy + l * (src.zw - src.xy), 0);
  }
  float2 p = bg.xy + uv * (bg.zw - bg.xy);
  uint w, h, lv;
  t.GetDimensions(0, w, h, lv);
  float2 texel = exp2(lod) / float2(w, h);
  float3 c = float3(0, 0, 0);
  [unroll] for (int y = -1; y <= 1; y++) {
    [unroll] for (int x = -1; x <= 1; x++) {
      c += t.SampleLevel(smp, p + float2(x, y) * texel, lod).rgb;
    }
  }
  return float4(c * (0.6 / 9.0), 1.0);
}

float4 ps(VO i) : SV_Target {
  float3 A = float3(0, 0, 0);
  if (hasA) {
    if (aBlur) A = fetchBlur(tA, i.uv, aDst, aSrc, aBg, aLod).rgb;
    else A = fetch(tA, i.uv, aDst, aSrc).rgb;
  }
  float3 c = A;
  if (trans) {
    float3 B = float3(0, 0, 0);
    if (hasB) {
      if (bBlur) B = fetchBlur(tB, i.uv, bDst, bSrc, bBg, bLod).rgb;
      else B = fetch(tB, i.uv, bDst, bSrc).rgb;
    }
    c = (type == 0) ? lerp(A, B, progress) : ((i.uv.x < progress) ? B : A);
  }
  if (hasKey) {
    float4 k = fetch(tK, i.uv, kDst, kSrc);
    float a = inRect(i.uv, kDst) ? (keyAlpha ? k.a : 1.0) : 0.0;
    c = keyPremul ? c * (1.0 - a * keyLevel) + k.rgb * keyLevel : lerp(c, k.rgb, a * keyLevel);
  }
  if (hasLt) {
    float4 l = fetch(tL, i.uv, lDst, float4(0, 0, 1, 1));
    float la = inRect(i.uv, lDst) ? (ltKeyed ? l.a : 1.0) : 0.0;
    c = ltPremul ? c * (1.0 - la * ltAlpha) + l.rgb * ltAlpha : lerp(c, l.rgb, la * ltAlpha);
  }
  c *= (1.0 - ftb);
  return float4(c, 1.0);
}
)HLSL";

struct CB {
  float aDst[4], aSrc[4], bDst[4], bSrc[4], kDst[4], kSrc[4], lDst[4];
  float progress, ftb, keyLevel, ltAlpha;
  int trans, type, hasA, hasB;
  int hasKey, hasLt, keyAlpha, ltKeyed;
  float aBg[4], bBg[4];
  float aLod, bLod;
  int aBlur, bBlur;
  int keyPremul, ltPremul, pad[2];
};
static_assert(sizeof(CB) % 16 == 0, "constant buffer must be 16-byte aligned");

static void fitRects(int sw, int sh, int dw, int dh, int mode, float* dst, float* src) {
  dst[0] = 0; dst[1] = 0; dst[2] = 1; dst[3] = 1;
  src[0] = 0; src[1] = 0; src[2] = 1; src[3] = 1;
  if (mode == 3) mode = 0;  // "fit + blurred background" places the picture like "fit"
  if (mode == 2 || sw <= 0 || sh <= 0) return;
  const float sx = (float)dw / sw, sy = (float)dh / sh;
  if (mode == 0) {  // letterbox / pillarbox
    float s = std::min(sx, sy), w = sw * s / dw, h = sh * s / dh;
    dst[0] = (1 - w) / 2; dst[2] = dst[0] + w;
    dst[1] = (1 - h) / 2; dst[3] = dst[1] + h;
  } else {  // fill: crop the source
    float s = std::max(sx, sy), fu = dw / (sw * s), fv = dh / (sh * s);
    src[0] = (1 - fu) / 2; src[2] = src[0] + fu;
    src[1] = (1 - fv) / 2; src[3] = src[1] + fv;
  }
}

// The blurred background is only drawn where the picture does not fill the frame.
static bool needsBlur(int sw, int sh, int dw, int dh) {
  return sh > 0 && dh > 0 && std::fabs((float)sw / sh - (float)dw / dh) > 0.01f;
}
static int mipCountFor(int w, int h) {
  int n = 1;
  for (int m = std::max(w, h); m > 1; m >>= 1) n++;
  return n;
}
// blur 0..100 -> mip level 2.5 (soft) .. 8 (very soft), never past the smallest mip
static float blurLod(int blur, int mipCount) {
  const float lod = 2.5f + (float)std::clamp(blur, 0, 100) * 0.055f;
  return std::min(lod, (float)(mipCount - 1));
}

struct Gpu::Impl {
  struct Tex {
    ComPtr<ID3D11Texture2D> t;
    ComPtr<ID3D11ShaderResourceView> srv;
    int w = 0, h = 0;
    uint64_t id = 0;
    bool mips = false;  // has a full mip chain (needed by the blurred-background mode)
    int mipCount = 1;
  };

  Format fmt[kMaxMixes];  // output format of each mix
  std::mutex m;
  bool ok = false;
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  ComPtr<ID3D11SamplerState> smp;
  ComPtr<ID3D11Buffer> cb;
  Tex in[kMaxSlots];
  struct Opened {  // an input's picture that is already on the graphics card (GpuImage)
    uint64_t uid = 0;
    ComPtr<ID3D11Texture2D> t;
    ComPtr<IDXGIKeyedMutex> km;
    ComPtr<ID3D11ShaderResourceView> srv;  // null: it cannot be used here, so its pixels are
  };
  std::vector<Opened> opened[kMaxSlots];
  std::vector<Opened> held;  // during render(), whatever happens to `opened` meanwhile
  Tex lt[kMaxMixes];  // lower-third bitmap texture of each mix
  ComPtr<ID3D11Texture2D> rt[kMaxMixes], stage[kMaxMixes];
  ComPtr<ID3D11RenderTargetView> rtv[kMaxMixes];
  struct Tap {  // textures shared with a tap's reader
    std::shared_ptr<GpuTap> to;
    ComPtr<ID3D11Texture2D> t[GpuTap::kPictures];
    ComPtr<IDXGIKeyedMutex> km[GpuTap::kPictures];
    ComPtr<ID3D11RenderTargetView> rtv[GpuTap::kPictures];
    int w = 0, h = 0;
    bool failed = false;
  } tap[kMaxMixes];
  bool warp = false;
  LUID luid{};

  explicit Impl(const std::array<Format, kMaxMixes>& f) {
    for (int i = 0; i < kMaxMixes; i++) fmt[i] = f[i];
    ok = init();
  }

  ComPtr<ID3DBlob> compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> blob, err;
    HRESULT hr = D3DCompile(kHlsl, std::strlen(kHlsl), nullptr, nullptr, nullptr, entry, target, 0, 0, &blob, &err);
    if (FAILED(hr)) {
      std::fprintf(stderr, "[gpu] shader compile error: %s\n",
                   err ? (const char*)err->GetBufferPointer() : "unknown");
      return nullptr;
    }
    return blob;
  }

  bool init() {
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr)) {
      std::fprintf(stderr, "[gpu] no hardware D3D11 device, falling back to WARP (slow)\n");
      warp = true;
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                             D3D11_SDK_VERSION, &dev, &fl, &ctx);
    }
    if (FAILED(hr)) {
      std::fprintf(stderr, "[gpu] D3D11 device creation failed (0x%08lx)\n", (unsigned long)hr);
      return false;
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC ad{};
    if (SUCCEEDED(dev.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&ad)))
      luid = ad.AdapterLuid;
    auto vsb = compile("vs", "vs_5_0");
    auto psb = compile("ps", "ps_5_0");
    if (!vsb || !psb) return false;
    if (FAILED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs))) return false;
    if (FAILED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev->CreateSamplerState(&sd, &smp))) return false;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(CB);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &cb))) return false;

    for (int i = 0; i < nMixes; i++)
      if (!makeTargets(i)) return false;
    return true;
  }

  // (Re)creates the render target and the read-back buffer of one mix at that mix's own size.
  bool makeTargets(int i) {
    rt[i].Reset();
    rtv[i].Reset();
    stage[i].Reset();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = fmt[i].w; d.Height = fmt[i].h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &rt[i]))) return false;
    if (FAILED(dev->CreateRenderTargetView(rt[i].Get(), nullptr, &rtv[i]))) return false;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &stage[i]))) return false;
    return true;
  }

  bool setFormat(int mix, const Format& f) {
    if (!ok || mix < 0 || mix >= nMixes) return false;
    std::lock_guard<std::mutex> lock(m);
    const Format old = fmt[mix];
    fmt[mix] = f;
    if (makeTargets(mix)) return true;
    fmt[mix] = old;  // could not allocate: go back to the previous size
    makeTargets(mix);
    return false;
  }

  bool makeTex(Tex& t, int w, int h, bool mips) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = h; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    if (mips) {  // full mip chain, filled by GenerateMips after every upload
      d.MipLevels = 0;
      d.Usage = D3D11_USAGE_DEFAULT;
      d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    } else {
      d.MipLevels = 1;
      d.Usage = D3D11_USAGE_DYNAMIC;
      d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    }
    t.t.Reset();
    t.srv.Reset();
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.t))) return false;
    if (FAILED(dev->CreateShaderResourceView(t.t.Get(), nullptr, &t.srv))) return false;
    t.w = w; t.h = h; t.id = 0;
    t.mips = mips;
    t.mipCount = mips ? mipCountFor(w, h) : 1;
    return true;
  }

  // Creates/resizes the texture and uploads the frame if it is new. `mips` asks for a mip chain; a texture
  // that has one keeps it (and keeps it up to date) so two users of the same input never fight over it.
  bool ensure(Tex& t, int w, int h, uint64_t id, const uint8_t* px, bool mips = false) {
    if (w <= 0 || h <= 0 || !px) return false;
    if (!t.t || t.w != w || t.h != h || (mips && !t.mips))
      if (!makeTex(t, w, h, mips || t.mips)) return false;
    if (t.id != id) {
      if (t.mips) {
        ctx->UpdateSubresource(t.t.Get(), 0, nullptr, px, (UINT)w * 4, 0);
        ctx->GenerateMips(t.srv.Get());
      } else {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx->Map(t.t.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
        if (ms.RowPitch == (UINT)w * 4) {
          std::memcpy(ms.pData, px, (size_t)w * h * 4);
        } else {
          for (int y = 0; y < h; y++)
            std::memcpy((uint8_t*)ms.pData + (size_t)y * ms.RowPitch, px + (size_t)y * w * 4, (size_t)w * 4);
        }
        ctx->Unmap(t.t.Get(), 0);
      }
      t.id = id;
    }
    return true;
  }

  void setTap(int mix, std::shared_ptr<GpuTap> to) {
    if (mix < 0 || mix >= kMaxMixes) return;
    std::lock_guard<std::mutex> lock(m);
    tap[mix] = Tap();
    tap[mix].to = std::move(to);
  }

  bool makeTap(Tap& t, int w, int h) {
    static std::atomic<uint64_t> sets{0};
    const uint64_t set = ++sets;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)w; d.Height = (UINT)h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    HANDLE handles[GpuTap::kPictures] = {};
    for (int i = 0; i < GpuTap::kPictures; i++) {
      t.t[i].Reset();
      t.km[i].Reset();
      t.rtv[i].Reset();
      ComPtr<IDXGIResource> r;
      if (warp || FAILED(dev->CreateTexture2D(&d, nullptr, &t.t[i])) || FAILED(t.t[i].As(&t.km[i])) ||
          FAILED(dev->CreateRenderTargetView(t.t[i].Get(), nullptr, &t.rtv[i])) ||
          FAILED(t.t[i].As(&r)) || FAILED(r->GetSharedHandle(&handles[i])))
        return false;
    }
    std::lock_guard<std::mutex> l(t.to->m_);
    for (int i = 0; i < GpuTap::kPictures; i++) {
      t.to->st_[i] = GpuTap::Free;
      t.to->pic_[i] = {i, 0, handles[i], set, luid.HighPart, luid.LowPart};
    }
    t.w = w;
    t.h = h;
    return true;
  }

  bool tapWanted(int mix) {
    if (mix < 0 || mix >= kMaxMixes) return false;
    std::lock_guard<std::mutex> lock(m);
    return tap[mix].to && !tap[mix].failed && tap[mix].to->wanted;
  }

  // Takes one of the textures the mix's tap can read, to draw into: its number, or -1 for none. End with endTap().
  int beginTap(int mix) {
    Tap& t = tap[mix];
    if (!t.to || t.failed || !t.to->wanted) return -1;
    if ((t.w != fmt[mix].w || t.h != fmt[mix].h) && !makeTap(t, fmt[mix].w, fmt[mix].h)) {
      t.failed = true;
      std::lock_guard<std::mutex> l(t.to->m_);
      t.to->error_ = warp ? "This PC has no graphics card that EasyAVoIP outputs can use."
                          : "The graphics card could not share the mix's pictures.";
      return -1;
    }
    int i = -1;
    {
      std::lock_guard<std::mutex> l(t.to->m_);
      for (int k = 0; k < GpuTap::kPictures && i < 0; k++)
        if (t.to->st_[k] == GpuTap::Free) i = k;
      for (int k = 0; k < GpuTap::kPictures && i < 0; k++)  // a picture nobody took in time
        if (t.to->st_[k] == GpuTap::Ready) i = k;
      if (i < 0) return -1;
      t.to->st_[i] = GpuTap::Busy;
    }
    if (t.km[i]->AcquireSync(0, 5) == S_OK) return i;  // WAIT_TIMEOUT is not a failure code: compare with S_OK
    std::lock_guard<std::mutex> l(t.to->m_);
    t.to->st_[i] = GpuTap::Free;
    return -1;
  }

  // Hands the picture over, and sends the work to the graphics card at once.
  void endTap(int mix, int i, int64_t tickNs) {
    Tap& t = tap[mix];
    t.km[i]->ReleaseSync(0);
    ctx->Flush();
    {
      std::lock_guard<std::mutex> l(t.to->m_);
      for (auto& s : t.to->st_)
        if (s == GpuTap::Ready) s = GpuTap::Free;  // only the newest counts
      t.to->st_[i] = GpuTap::Ready;
      t.to->pic_[i].ns = tickNs;
    }
    t.to->cv_.notify_one();
  }

  // The input's picture on the graphics card, opened here and held until release(); null if it is not there or cannot
  // be opened.
  Opened* hold(int slot, const Frame& f) {
    auto& list = opened[slot - 1];
    if (!f.gpu) {
      list.clear();  // another kind of source now
      return nullptr;
    }
    auto it = std::find_if(list.begin(), list.end(), [&](const Opened& o) { return o.uid == f.gpu->uid; });
    if (it == list.end()) {
      if (list.size() >= 8) list.erase(list.begin());  // of an earlier source or size
      Opened o;
      o.uid = f.gpu->uid;
      if (warp || FAILED(dev->OpenSharedResource(f.gpu->handle, IID_PPV_ARGS(&o.t))) || FAILED(o.t.As(&o.km)) ||
          FAILED(dev->CreateShaderResourceView(o.t.Get(), nullptr, &o.srv)))
        o.srv.Reset();
      it = list.insert(list.end(), std::move(o));
    }
    if (!it->srv) return nullptr;
    if (std::none_of(held.begin(), held.end(), [&](const Opened& o) { return o.uid == it->uid; })) {
      if (it->km->AcquireSync(0, 50) != S_OK) return nullptr;
      held.push_back(*it);
    }  // else: it is in the mix more than once
    return &*it;
  }
  void release() {
    for (auto& o : held) o.km->ReleaseSync(0);
    held.clear();
  }

  // An input's newest picture as something the shader can read: the texture it came in, or else a copy in `in`.
  // `mips`: as in ensure().
  ID3D11ShaderResourceView* texture(int slot, const Frame& f, bool mips = false) {
    Tex& t = in[slot - 1];
    if (Opened* o = hold(slot, f)) {
      if (!mips) return o->srv.Get();
      if ((!t.t || t.w != f.w || t.h != f.h || !t.mips) && !makeTex(t, f.w, f.h, true)) return nullptr;
      if (t.id != f.id) {
        ctx->CopySubresourceRegion(t.t.Get(), 0, 0, 0, 0, o->t.Get(), 0, nullptr);
        ctx->GenerateMips(t.srv.Get());
        t.id = f.id;
      }
      return t.srv.Get();
    }
    return ensure(t, f.w, f.h, f.id, f.pixels(), mips) ? t.srv.Get() : nullptr;
  }

  bool render(int mix, const GpuParams& p, Frame* out, int64_t tickNs) {
    if (!ok || mix < 0 || mix >= nMixes) return false;
    std::lock_guard<std::mutex> lock(m);
    struct Release {
      Impl& i;
      ~Release() { i.release(); }
    } releaseInputs{*this};
    const int W = fmt[mix].w, H = fmt[mix].h;
    CB c{};
    ID3D11ShaderResourceView* srv[4] = {nullptr, nullptr, nullptr, nullptr};

    // bg / lod / blur are only filled in for a source in "fit + blurred background" mode that needs it
    auto bind = [&](const GpuSource& s, int ti, float* dst, float* src, int& has, float* bg, float* lod, int* blur) {
      has = 0;
      if (blur) *blur = 0;
      if (!s.f || s.slot < 1 || s.slot > nSlots) return;
      Tex& t = in[s.slot - 1];
      const bool wantBlur = bg && s.fit == 3 && needsBlur(s.f->w, s.f->h, W, H);
      ID3D11ShaderResourceView* v = texture(s.slot, *s.f, wantBlur);
      if (!v) return;
      fitRects(s.f->w, s.f->h, W, H, s.fit, dst, src);
      if (wantBlur && t.mips) {
        float unused[4];
        fitRects(s.f->w, s.f->h, W, H, 1, unused, bg);  // the same picture enlarged to cover the whole frame
        *lod = blurLod(s.blur, t.mipCount);
        *blur = 1;
      }
      srv[ti] = v;
      has = 1;
    };
    bind(p.a, 0, c.aDst, c.aSrc, c.hasA, c.aBg, &c.aLod, &c.aBlur);
    if (p.trans) bind(p.b, 1, c.bDst, c.bSrc, c.hasB, c.bBg, &c.bLod, &c.bBlur);
    if (p.keyLevel > 0.001f) {
      GpuSource k = p.key;
      k.fit = 2;
      bind(k, 2, c.kDst, c.kSrc, c.hasKey, nullptr, nullptr, nullptr);
      c.keyAlpha = (c.hasKey && p.key.f && p.key.f->alpha) ? 1 : 0;
      c.keyPremul = (c.keyAlpha && p.key.f->premul) ? 1 : 0;
    }
    if (p.ltAlpha > 0.001f) {
      if (p.ltSrc.f && p.ltSrc.slot >= 1 && p.ltSrc.slot <= nSlots) {  // lower third supplied by a video input
        if (ID3D11ShaderResourceView* v = texture(p.ltSrc.slot, *p.ltSrc.f)) {
          c.hasLt = 1;
          c.lDst[0] = 0; c.lDst[1] = 0; c.lDst[2] = 1; c.lDst[3] = 1;
          c.ltKeyed = p.ltSrc.f->alpha ? 1 : 0;  // no alpha: the picture is shown opaque
          c.ltPremul = (c.ltKeyed && p.ltSrc.f->premul) ? 1 : 0;
          srv[3] = v;
        }
      } else if (p.lt && ensure(lt[mix], p.lt->w, p.lt->h, p.ltVer, p.lt->px.data())) {
        c.hasLt = 1;
        std::memcpy(c.lDst, p.ltRect, sizeof(c.lDst));
        c.ltKeyed = 1;
        srv[3] = lt[mix].srv.Get();
      }
    }
    c.progress = p.progress;
    c.ftb = p.ftb;
    c.keyLevel = p.keyLevel;
    c.ltAlpha = p.ltAlpha;
    c.trans = p.trans ? 1 : 0;
    c.type = p.type;

    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx->Map(cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    std::memcpy(ms.pData, &c, sizeof(CB));
    ctx->Unmap(cb.Get(), 0);

    D3D11_VIEWPORT vp{0.f, 0.f, (float)W, (float)H, 0.f, 1.f};
    const int shared = beginTap(mix);  // drawn straight into a texture the tap can read, if it wants one
    ID3D11Texture2D* to = shared >= 0 ? tap[mix].t[shared].Get() : rt[mix].Get();
    ID3D11RenderTargetView* view = shared >= 0 ? tap[mix].rtv[shared].Get() : rtv[mix].Get();
    ctx->OMSetRenderTargets(1, &view, nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(), nullptr, 0);
    ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
    ctx->PSSetSamplers(0, 1, smp.GetAddressOf());
    ctx->PSSetShaderResources(0, 4, srv);
    ctx->Draw(3, 0);
    ID3D11RenderTargetView* noView = nullptr;
    ID3D11ShaderResourceView* noSrv[4] = {};
    ctx->OMSetRenderTargets(1, &noView, nullptr);
    ctx->PSSetShaderResources(0, 4, noSrv);
    if (out) ctx->CopyResource(stage[mix].Get(), to);
    release();  // before the read-back below, which waits for the graphics card
    if (shared >= 0) endTap(mix, shared, tickNs);
    if (!out) return true;

    if (FAILED(ctx->Map(stage[mix].Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    if (ms.RowPitch == (UINT)W * 4) {
      std::memcpy(out->px.data(), ms.pData, (size_t)W * H * 4);
    } else {
      for (int y = 0; y < H; y++)
        std::memcpy(out->px.data() + (size_t)y * W * 4, (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch, (size_t)W * 4);
    }
    ctx->Unmap(stage[mix].Get(), 0);
    return true;
  }
};

Gpu::Gpu(const std::array<Format, kMaxMixes>& fmt) : p_(new Impl(fmt)) {}
Gpu::~Gpu() = default;
bool Gpu::ok() const { return p_ && p_->ok; }
bool Gpu::setFormat(int mix, const Format& fmt) { return p_->setFormat(mix, fmt); }
void Gpu::setTap(int mix, std::shared_ptr<GpuTap> tap) { p_->setTap(mix, std::move(tap)); }
bool Gpu::tapWanted(int mix) { return p_->tapWanted(mix); }
bool Gpu::render(int mix, const GpuParams& p, Frame* out, int64_t tickNs) { return p_->render(mix, p, out, tickNs); }

bool GpuTap::take(Picture& p, int timeoutMs) {
  std::unique_lock<std::mutex> l(m_);
  int i = -1;
  cv_.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] {
    for (int k = 0; k < kPictures; k++)
      if (st_[k] == Ready) i = k;
    return i >= 0;
  });
  if (i < 0) return false;
  st_[i] = Busy;
  p = pic_[i];
  return true;
}

void GpuTap::done(const Picture& p) {
  std::lock_guard<std::mutex> l(m_);
  if (p.index >= 0 && pic_[p.index].set == p.set) st_[p.index] = Free;
}

std::string GpuTap::error() {
  std::lock_guard<std::mutex> l(m_);
  return error_;
}
