#include "gpu.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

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

float4 ps(VO i) : SV_Target {
  float3 A = hasA ? fetch(tA, i.uv, aDst, aSrc).rgb : float3(0, 0, 0);
  float3 c = A;
  if (trans) {
    float3 B = hasB ? fetch(tB, i.uv, bDst, bSrc).rgb : float3(0, 0, 0);
    c = (type == 0) ? lerp(A, B, progress) : ((i.uv.x < progress) ? B : A);
  }
  if (hasKey) {
    float4 k = fetch(tK, i.uv, kDst, kSrc);
    float a = inRect(i.uv, kDst) ? (keyAlpha ? k.a : 1.0) : 0.0;
    c = lerp(c, k.rgb, a * keyLevel);
  }
  if (hasLt) {
    float4 l = fetch(tL, i.uv, lDst, float4(0, 0, 1, 1));
    float la = inRect(i.uv, lDst) ? (ltKeyed ? l.a : 1.0) : 0.0;
    c = lerp(c, l.rgb, la * ltAlpha);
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
};
static_assert(sizeof(CB) % 16 == 0, "constant buffer must be 16-byte aligned");

static void fitRects(int sw, int sh, int dw, int dh, int mode, float* dst, float* src) {
  dst[0] = 0; dst[1] = 0; dst[2] = 1; dst[3] = 1;
  src[0] = 0; src[1] = 0; src[2] = 1; src[3] = 1;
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

struct Gpu::Impl {
  struct Tex {
    ComPtr<ID3D11Texture2D> t;
    ComPtr<ID3D11ShaderResourceView> srv;
    int w = 0, h = 0;
    uint64_t id = 0;
  };

  Format fmt;
  std::mutex m;
  bool ok = false;
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  ComPtr<ID3D11SamplerState> smp;
  ComPtr<ID3D11Buffer> cb;
  Tex in[kSlots];
  Tex lt;
  ComPtr<ID3D11Texture2D> rt[kMixes], stage[kMixes];
  ComPtr<ID3D11RenderTargetView> rtv[kMixes];

  explicit Impl(const Format& f) : fmt(f) { ok = init(); }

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
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                             D3D11_SDK_VERSION, &dev, &fl, &ctx);
    }
    if (FAILED(hr)) {
      std::fprintf(stderr, "[gpu] D3D11 device creation failed (0x%08lx)\n", (unsigned long)hr);
      return false;
    }
    auto vsb = compile("vs", "vs_5_0");
    auto psb = compile("ps", "ps_5_0");
    if (!vsb || !psb) return false;
    if (FAILED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs))) return false;
    if (FAILED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev->CreateSamplerState(&sd, &smp))) return false;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(CB);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &cb))) return false;

    for (int i = 0; i < kMixes; i++) {
      D3D11_TEXTURE2D_DESC d{};
      d.Width = fmt.w; d.Height = fmt.h; d.MipLevels = 1; d.ArraySize = 1;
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
    }
    return true;
  }

  bool makeTex(Tex& t, int w, int h) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    t.t.Reset();
    t.srv.Reset();
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.t))) return false;
    if (FAILED(dev->CreateShaderResourceView(t.t.Get(), nullptr, &t.srv))) return false;
    t.w = w; t.h = h; t.id = 0;
    return true;
  }

  // Creates/resizes the texture and uploads the frame if it is new.
  bool ensure(Tex& t, int w, int h, uint64_t id, const uint8_t* px) {
    if (w <= 0 || h <= 0 || !px) return false;
    if (!t.t || t.w != w || t.h != h)
      if (!makeTex(t, w, h)) return false;
    if (t.id != id) {
      D3D11_MAPPED_SUBRESOURCE ms;
      if (FAILED(ctx->Map(t.t.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
      for (int y = 0; y < h; y++)
        std::memcpy((uint8_t*)ms.pData + (size_t)y * ms.RowPitch, px + (size_t)y * w * 4, (size_t)w * 4);
      ctx->Unmap(t.t.Get(), 0);
      t.id = id;
    }
    return true;
  }

  bool render(int mix, const GpuParams& p, Frame& out) {
    if (!ok || mix < 0 || mix >= kMixes) return false;
    std::lock_guard<std::mutex> lock(m);
    const int W = fmt.w, H = fmt.h;
    CB c{};
    ID3D11ShaderResourceView* srv[4] = {nullptr, nullptr, nullptr, nullptr};

    auto bind = [&](const GpuSource& s, int ti, float* dst, float* src, int& has) {
      has = 0;
      if (!s.f || s.slot < 1 || s.slot > kSlots) return;
      Tex& t = in[s.slot - 1];
      if (!ensure(t, s.f->w, s.f->h, s.f->id, s.f->px.data())) return;
      fitRects(s.f->w, s.f->h, W, H, s.fit, dst, src);
      srv[ti] = t.srv.Get();
      has = 1;
    };
    bind(p.a, 0, c.aDst, c.aSrc, c.hasA);
    if (p.trans) bind(p.b, 1, c.bDst, c.bSrc, c.hasB);
    if (p.keyLevel > 0.001f) {
      GpuSource k = p.key;
      k.fit = 2;
      bind(k, 2, c.kDst, c.kSrc, c.hasKey);
      c.keyAlpha = (c.hasKey && p.key.f && p.key.f->alpha) ? 1 : 0;
    }
    if (p.ltAlpha > 0.001f) {
      if (p.ltSrc.f && p.ltSrc.slot >= 1 && p.ltSrc.slot <= kSlots) {  // lower third supplied by a video input
        Tex& t = in[p.ltSrc.slot - 1];
        if (ensure(t, p.ltSrc.f->w, p.ltSrc.f->h, p.ltSrc.f->id, p.ltSrc.f->px.data())) {
          c.hasLt = 1;
          c.lDst[0] = 0; c.lDst[1] = 0; c.lDst[2] = 1; c.lDst[3] = 1;
          c.ltKeyed = p.ltSrc.f->alpha ? 1 : 0;  // no alpha: the picture is shown opaque
          srv[3] = t.srv.Get();
        }
      } else if (p.lt && ensure(lt, p.lt->w, p.lt->h, p.ltVer, p.lt->px.data())) {
        c.hasLt = 1;
        std::memcpy(c.lDst, p.ltRect, sizeof(c.lDst));
        c.ltKeyed = 1;
        srv[3] = lt.srv.Get();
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
    ctx->OMSetRenderTargets(1, rtv[mix].GetAddressOf(), nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(), nullptr, 0);
    ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
    ctx->PSSetSamplers(0, 1, smp.GetAddressOf());
    ctx->PSSetShaderResources(0, 4, srv);
    ctx->Draw(3, 0);

    ctx->CopyResource(stage[mix].Get(), rt[mix].Get());
    if (FAILED(ctx->Map(stage[mix].Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    for (int y = 0; y < H; y++)
      std::memcpy(out.px.data() + (size_t)y * W * 4, (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch, (size_t)W * 4);
    ctx->Unmap(stage[mix].Get(), 0);
    return true;
  }
};

Gpu::Gpu(const Format& fmt) : p_(new Impl(fmt)) {}
Gpu::~Gpu() = default;
bool Gpu::ok() const { return p_ && p_->ok; }
bool Gpu::render(int mix, const GpuParams& p, Frame& out) { return p_->render(mix, p, out); }
