#include "avoip_media.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixdesc.h>
}

#include "easyavoip/clock.h"
#include "encoder.h"  // EasyAVOIP's encoder, which brings its own gpu.h (namespace enc)
#include "winperf.h"

using enc::ComPtr;

int avoipAutoKbps(const Format& f) {  // the same choice as the EasyAVOIP encoder: 1080p is 10 Mbit/s at 30, 18 at 60
  const double fps = double(f.fpsN) / std::max(1, f.fpsD);
  const double size = std::pow(double(f.w) * f.h / (1920.0 * 1080.0), 0.75);
  const double rate = fps <= 30 ? 10000.0 * fps / 30 : 10000.0 + 8000.0 * (fps - 30) / 30;
  return std::max(2000, int(std::lround(size * rate / 500.0)) * 500);
}

bool avoipVideoFormat(const Format& f, int kbps, eav::VideoFormat& v) {
  bool high = false;
  v.width = f.w;
  v.height = f.h;
  v.frameRate = {f.fpsN, f.fpsD};
  v.bitrateKbps = kbps;
  if (!enc::chooseLevel(f.w, f.h, double(f.fpsN) / std::max(1, f.fpsD), kbps, v.level, high)) return false;
  v.tier = high ? "high" : "main";
  return true;
}

// ---------------------------------------------------------------- a mix out
MixEncoder::MixEncoder(eav::Sender& sender, std::string id, const Format& f, const eav::VideoFormat& v,
                       std::shared_ptr<GpuTap> tap)
    : sender_(sender), id_(std::move(id)), fmt_(f), video_(v), tap_(std::move(tap)) {
  st_.state = "ready";
  t_ = std::thread([this] { run(); });
}

MixEncoder::~MixEncoder() {
  stop_ = true;
  if (t_.joinable()) t_.join();
  tap_->wanted = false;
}

MixEncoder::Status MixEncoder::status() {
  std::lock_guard<std::mutex> l(m_);
  return st_;
}

void MixEncoder::run() {
  winperf::RtScope rt("Playback");
  std::string last;
  while (!stop_) {
    std::string err;
    if (session(err)) break;
    tap_->wanted = false;
    if (err != last) std::fprintf(stderr, "[easyavoip] %s: %s\n", id_.c_str(), err.c_str());
    last = err;
    {
      std::lock_guard<std::mutex> l(m_);
      st_.state = "error";
      st_.error = err;
      st_.fps = 0;
    }
    sender_.setSignal(id_, false);
    for (int i = 0; i < 40 && !stop_; i++) Sleep(50);  // try again in 2 s
  }
}

// Runs until stopped (returns true) or until something fails (returns false with err).
bool MixEncoder::session(std::string& err) {
  enc::Gpu gpu;  // a device of its own, so encoding never holds up the compositor
  enc::Converter conv;
  enc::VideoEncoder video;
  struct Opened {
    ComPtr<ID3D11Texture2D> t;
    ComPtr<IDXGIKeyedMutex> km;
    ComPtr<ID3D11ShaderResourceView> srv;
  } pics[GpuTap::kPictures];
  uint64_t set = 0;

  enc::EncoderParams p;
  p.width = video_.width;
  p.height = video_.height;
  p.fpsNum = fmt_.fpsN;
  p.fpsDen = fmt_.fpsD;
  p.kbps = video_.bitrateKbps;
  p.level = video_.level;
  p.highTier = video_.tier == "high";

  // An IDR frame every 2 seconds (spec 7.2), for the first receiver, and on request
  const int idrEvery = std::max(1, int(std::lround(2.0 * fmt_.fpsN / std::max(1, fmt_.fpsD))));
  std::array<int64_t, 256> captured{};
  std::vector<enc::Packet> packets;
  int64_t pts = 0, idleSince = eav::nowNs(), second = eav::nowNs();
  int sinceIdr = 0, sent = 0;
  bool watched = false;
  double ms = 0;

  while (!stop_) {
    const bool wanted = sender_.wanted(id_);
    tap_->wanted = wanted;
    const int64_t now = eav::nowNs();
    if (now - second >= 1'000'000'000) {
      std::lock_guard<std::mutex> l(m_);
      st_.fps = sent * 1e9 / double(now - second);
      st_.ms = ms;
      second = now;
      sent = 0;
    }
    if (!wanted) {
      if (watched) {
        idleSince = now;
        std::lock_guard<std::mutex> l(m_);
        st_.state = "ready";
      }
      watched = false;
      if (video.isOpen() && now - idleSince > 10'000'000'000LL) video.close();  // free the encoder when unused
      Sleep(20);
      continue;
    }
    if (const std::string e = tap_->error(); !e.empty()) {
      err = e;
      return false;
    }
    GpuTap::Picture pic;
    if (!tap_->take(pic, 100)) continue;
    struct GiveBack {
      GpuTap& t;
      const GpuTap::Picture& p;
      ~GiveBack() { t.done(p); }
    } giveBack{*tap_, pic};
    if (!watched && eav::nowNs() - pic.ns > 500'000'000) continue;  // left over from the last time somebody watched

    if (!gpu.dev) {  // the same graphics card as the compositor, or the textures cannot be shared
      ComPtr<IDXGIFactory1> factory;
      ComPtr<IDXGIAdapter1> adapter, a;
      if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        for (UINT i = 0; factory->EnumAdapters1(i, &a) == S_OK; i++, a.Reset()) {
          DXGI_ADAPTER_DESC1 d{};
          if (SUCCEEDED(a->GetDesc1(&d)) && d.AdapterLuid.HighPart == pic.adapterHigh &&
              d.AdapterLuid.LowPart == pic.adapterLow) {
            adapter = a;
            break;
          }
        }
      if (!gpu.create(adapter.Get(), err) || !conv.init(gpu, p.width, p.height, err)) return false;
    }
    if (set != pic.set) {
      for (auto& o : pics) o = Opened();
      set = pic.set;
    }
    Opened& o = pics[pic.index];
    if (!o.srv) {
      if (FAILED(gpu.dev->OpenSharedResource(HANDLE(pic.handle), IID_PPV_ARGS(&o.t))) || FAILED(o.t.As(&o.km)) ||
          FAILED(gpu.dev->CreateShaderResourceView(o.t.Get(), nullptr, &o.srv))) {
        err = "The encoder could not open the mix's pictures on the graphics card.";
        return false;
      }
    }
    if (!video.isOpen()) {
      if (!video.open(gpu, enc::Backend::Auto, p, err)) return false;
      sender_.setSignal(id_, true);
      std::lock_guard<std::mutex> l(m_);
      st_.encoder = enc::backendName(video.backend());
    }
    if (o.km->AcquireSync(0, 50) != S_OK) continue;  // WAIT_TIMEOUT is not a failure code: compare with S_OK
    conv.run(o.srv.Get(), p.width, p.height, enc::kOpaque, false);
    o.km->ReleaseSync(0);

    const bool asked = key_.exchange(false);
    const bool idr = !watched || asked || sinceIdr >= idrEvery;
    sinceIdr = idr ? 1 : sinceIdr + 1;
    captured[size_t(pts) & 255] = pic.ns;
    packets.clear();
    if (!video.encode(conv.picture(), pts, idr, packets, err)) return false;
    pts++;
    for (const auto& k : packets) {
      const int64_t t = captured[size_t(k.pts) & 255];
      sender_.sendVideo(id_, k.data.data(), k.data.size(), t);
      const double d = double(eav::nowNs() - t) / 1e6;
      ms = ms == 0 ? d : ms * 0.95 + d * 0.05;
      sent++;
    }
    if (!watched) {
      watched = true;
      ms = 0;  // the first picture waited for the encoder to open
      std::lock_guard<std::mutex> l(m_);
      st_.state = "live";
      st_.error.clear();
    }
  }
  return true;
}

// ---------------------------------------------------------------- decoding
namespace {

std::string avText(int e) {
  char b[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(e, b, sizeof b);
  return b;
}

struct FrameFree {
  void operator()(AVFrame* f) const { av_frame_free(&f); }
};
using AvFrame = std::unique_ptr<AVFrame, FrameFree>;

AVPixelFormat pickFormat(AVCodecContext*, const AVPixelFormat* f) {
  for (const AVPixelFormat* k = f; *k != AV_PIX_FMT_NONE; k++)
    if (*k == AV_PIX_FMT_D3D11) return *k;
  for (const AVPixelFormat* k = f; *k != AV_PIX_FMT_NONE; k++) {  // the card cannot take this stream
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*k);
    if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *k;
  }
  return AV_PIX_FMT_NONE;
}

// H.265 with low delay on the graphics card, or on the processor if the card cannot.
class Decoder {
 public:
  Decoder() = default;
  Decoder(const Decoder&) = delete;
  Decoder& operator=(const Decoder&) = delete;
  ~Decoder() { close(); }
  bool open(enc::Gpu& gpu, bool hardware, std::string& err) {
    close();
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
    if (!codec) return err = "This FFmpeg has no H.265 decoder", false;
    ctx_ = avcodec_alloc_context3(codec);
    pkt_ = av_packet_alloc();
    if (!ctx_ || !pkt_) return err = "Out of memory", false;
    // Frame threads are needed for 1080p60 on the processor, and add a few frames of delay; the card needs none.
    if (hardware) ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx_->thread_type = hardware ? FF_THREAD_SLICE : FF_THREAD_FRAME | FF_THREAD_SLICE;
    ctx_->thread_count = hardware ? 1 : 4;
    if (hardware) {
      AVBufferRef* device = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
      if (!device) return err = "Out of memory", false;
      auto* d3d = static_cast<AVD3D11VADeviceContext*>(reinterpret_cast<AVHWDeviceContext*>(device->data)->hwctx);
      d3d->device = gpu.dev.Get();
      d3d->device->AddRef();  // FFmpeg releases it
      d3d->lock = [](void* m) { static_cast<std::recursive_mutex*>(m)->lock(); };
      d3d->unlock = [](void* m) { static_cast<std::recursive_mutex*>(m)->unlock(); };
      d3d->lock_ctx = &gpu.mu;
      const int r = av_hwdevice_ctx_init(device);
      if (r < 0) {
        av_buffer_unref(&device);
        return err = "FFmpeg could not use the graphics card (" + avText(r) + ")", false;
      }
      ctx_->hw_device_ctx = device;
      ctx_->extra_hw_frames = 4;  // pictures waiting for their alpha
      ctx_->get_format = pickFormat;
    }
    const int r = avcodec_open2(ctx_, codec, nullptr);
    if (r < 0) return err = "Could not open the decoder: " + avText(r), false;
    return true;
  }
  void close() {
    avcodec_free_context(&ctx_);
    av_packet_free(&pkt_);
  }
  bool isOpen() const { return ctx_ != nullptr; }
  void flush() {
    if (ctx_) avcodec_flush_buffers(ctx_);
  }
  template <class Fn>
  bool decode(const std::vector<uint8_t>& data, int64_t id, Fn&& out, std::string& err) {
    if (data.empty()) return true;
    if (av_new_packet(pkt_, int(data.size())) < 0) return err = "Out of memory", false;
    std::memcpy(pkt_->data, data.data(), data.size());
    pkt_->pts = pkt_->dts = id;
    int r = avcodec_send_packet(ctx_, pkt_);
    av_packet_unref(pkt_);
    if (r < 0) return err = avText(r), false;
    for (;;) {
      AvFrame f(av_frame_alloc());
      if (!f) return err = "Out of memory", false;
      r = avcodec_receive_frame(ctx_, f.get());
      if (r == AVERROR(EAGAIN)) return true;
      if (r < 0) return err = avText(r), false;
      out(std::move(f));
    }
  }

 private:
  AVCodecContext* ctx_ = nullptr;
  AVPacket* pkt_ = nullptr;
};

// BT.709 to BGRA. With alpha the colours are premultiplied, so none can be brighter than the alpha (spec 7.5).
const char* kShader = R"(
cbuffer P : register(b0) { float yOff; float yMul; float cMul; int hasAlpha; };
Texture2D<float> tY : register(t0);
Texture2D<float2> tC : register(t1);
Texture2D<float> tA : register(t2);
SamplerState smp : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
  V v;
  v.uv = float2((id << 1) & 2, id & 2);
  v.pos = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
  return v;
}
float4 ps(V i) : SV_Target {
  float y = (tY.Load(int3(i.pos.xy, 0)) - yOff) * yMul;
  float2 c = (tC.SampleLevel(smp, i.uv, 0) - 128.0 / 255.0) * cMul;
  float3 rgb = saturate(float3(y + 1.5748 * c.y, y - 0.187324 * c.x - 0.468124 * c.y, y + 1.8556 * c.x));
  if (!hasAlpha) return float4(rgb, 1);
  float a = tA.SampleLevel(smp, i.uv, 0);
  return float4(min(rgb, a), a);
}
)";

// A BGRA texture the painter draws into and the compositor reads.
class SharedPicture : public GpuImage {
 public:
  explicit SharedPicture(std::shared_ptr<enc::Gpu> g) : g_(std::move(g)) {}
  bool make(int w, int h) {
    static std::atomic<uint64_t> uids{0};
    D3D11_TEXTURE2D_DESC d{};
    d.Width = UINT(w);
    d.Height = UINT(h);
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<IDXGIResource> r;
    if (FAILED(g_->dev->CreateTexture2D(&d, nullptr, &t_)) || FAILED(t_.As(&km)) || FAILED(t_.As(&r)) ||
        FAILED(r->GetSharedHandle(&handle)) || FAILED(g_->dev->CreateRenderTargetView(t_.Get(), nullptr, &rtv)))
      return false;
    uid = ++uids;
    w_ = w;
    h_ = h;
    return true;
  }
  const uint8_t* pixels(uint64_t id) override {
    std::lock_guard<std::mutex> one(m_);
    if (have_ == id) return px_.data();
    std::lock_guard<std::recursive_mutex> lock(g_->mu);
    ID3D11DeviceContext* c = g_->ctx.Get();
    D3D11_TEXTURE2D_DESC d{};
    t_->GetDesc(&d);
    d.BindFlags = d.MiscFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> stage;
    if (FAILED(g_->dev->CreateTexture2D(&d, nullptr, &stage)) || km->AcquireSync(0, 100) != S_OK) return nullptr;
    c->CopyResource(stage.Get(), t_.Get());
    km->ReleaseSync(0);
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(c->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &ms))) return nullptr;
    const size_t row = size_t(w_) * 4;
    px_.resize(row * size_t(h_));
    for (int y = 0; y < h_; y++)
      std::memcpy(px_.data() + size_t(y) * row, static_cast<const uint8_t*>(ms.pData) + size_t(y) * ms.RowPitch, row);
    c->Unmap(stage.Get(), 0);
    have_ = id;
    return px_.data();
  }
  ComPtr<IDXGIKeyedMutex> km;
  ComPtr<ID3D11RenderTargetView> rtv;

 private:
  const std::shared_ptr<enc::Gpu> g_;
  ComPtr<ID3D11Texture2D> t_;
  int w_ = 0, h_ = 0;
  std::mutex m_;
  uint64_t have_ = 0;  // the frame in px_
  std::vector<uint8_t> px_;
};

// Turns a decoded picture, with its alpha if it has one, into a BGRA frame. It stays on the graphics card.
class Painter {
 public:
  bool init(std::shared_ptr<enc::Gpu> gpu, std::string& err) {
    g_ = std::move(gpu);
    enc::Gpu& g = *g_;
    auto v = enc::compileShader(kShader, "vs", "vs_5_0", err);
    auto p = enc::compileShader(kShader, "ps", "ps_5_0", err);
    if (!v || !p) return false;
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC b{};
    b.ByteWidth = 16;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(g.dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &vs_)) ||
        FAILED(g.dev->CreatePixelShader(p->GetBufferPointer(), p->GetBufferSize(), nullptr, &ps_)) ||
        FAILED(g.dev->CreateSamplerState(&s, &smp_)) || FAILED(g.dev->CreateBuffer(&b, nullptr, &cb_)))
      return err = "Could not prepare the graphics card for EasyAVoIP pictures.", false;
    return true;
  }

  bool paint(const AVFrame* v, const AVFrame* a, FramePool& pool, std::shared_ptr<Frame>& out, std::string& err) {
    const int w = v->width & ~1, h = v->height & ~1;
    std::lock_guard<std::recursive_mutex> lock(g_->mu);
    const char* bad = "Could not make a picture of that size.";
    if (w < 16 || h < 16) return err = bad, false;
    out = pool.acquire(w, h, false);
    if (!out->gpu) {
      auto made = std::make_shared<SharedPicture>(g_);
      if (!made->make(w, h)) return err = bad, false;
      out->gpu = std::move(made);
    }
    auto& to = static_cast<SharedPicture&>(*out->gpu);
    if (!load(pic_, v, err) || (a && !load(alpha_, a, err))) return false;
    const bool full = v->color_range == AVCOL_RANGE_JPEG;
    const struct {
      float yOff, yMul, cMul;
      int hasAlpha;
    } k{full ? 0.f : 16.f / 255, full ? 1.f : 255.f / 219, full ? 1.f : 255.f / 224, a ? 1 : 0};
    ID3D11DeviceContext* c = g_->ctx.Get();
    c->UpdateSubresource(cb_.Get(), 0, nullptr, &k, 0, 0);
    ID3D11ShaderResourceView* srv[3] = {pic_.y.Get(), pic_.c.Get(), a ? alpha_.y.Get() : nullptr};
    D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    if (to.km->AcquireSync(0, 50) != S_OK) return err = "The picture is still in use.", false;
    c->OMSetRenderTargets(1, to.rtv.GetAddressOf(), nullptr);
    c->RSSetViewports(1, &vp);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs_.Get(), nullptr, 0);
    c->PSSetShader(ps_.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    c->PSSetSamplers(0, 1, smp_.GetAddressOf());
    c->PSSetShaderResources(0, 3, srv);
    c->Draw(3, 0);
    ID3D11ShaderResourceView* none[3] = {};
    c->PSSetShaderResources(0, 3, none);
    ID3D11RenderTargetView* noView = nullptr;
    c->OMSetRenderTargets(1, &noView, nullptr);
    to.km->ReleaseSync(0);
    c->Flush();
    out->alpha = out->premul = a != nullptr;
    return true;
  }

 private:
  struct Planes {
    ComPtr<ID3D11Texture2D> t;
    ComPtr<ID3D11ShaderResourceView> y, c;
    int w = 0, h = 0;
  };

  // Puts the decoder's picture into a texture the shader can read.
  bool load(Planes& p, const AVFrame* f, std::string& err) {
    const int w = f->width & ~1, h = f->height & ~1;
    if (!p.t || p.w != w || p.h != h) {
      p = Planes();
      D3D11_TEXTURE2D_DESC d{};
      d.Width = UINT(w);
      d.Height = UINT(h);
      d.MipLevels = d.ArraySize = 1;
      d.Format = DXGI_FORMAT_NV12;
      d.SampleDesc.Count = 1;
      d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SHADER_RESOURCE_VIEW_DESC s{};
      s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
      s.Texture2D.MipLevels = 1;
      s.Format = DXGI_FORMAT_R8_UNORM;  // the luma plane
      bool ok = SUCCEEDED(g_->dev->CreateTexture2D(&d, nullptr, &p.t)) &&
                SUCCEEDED(g_->dev->CreateShaderResourceView(p.t.Get(), &s, &p.y));
      s.Format = DXGI_FORMAT_R8G8_UNORM;  // the chroma plane
      ok = ok && SUCCEEDED(g_->dev->CreateShaderResourceView(p.t.Get(), &s, &p.c));
      if (!ok) {
        p = Planes();
        return err = "The graphics card could not hold the picture.", false;
      }
      p.w = w;
      p.h = h;
    }
    if (f->format == AV_PIX_FMT_D3D11) {
      auto* src = reinterpret_cast<ID3D11Texture2D*>(f->data[0]);
      D3D11_TEXTURE2D_DESC d{};
      src->GetDesc(&d);
      if (d.Format != DXGI_FORMAT_NV12) return err = "The source is not 8-bit 4:2:0 video.", false;
      const D3D11_BOX box{0, 0, 0, UINT(w), UINT(h), 1};
      g_->ctx->CopySubresourceRegion(p.t.Get(), 0, 0, 0, 0, src, UINT(reinterpret_cast<intptr_t>(f->data[1])), &box);
      return true;
    }
    if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P)
      return err = "The source is not 8-bit 4:2:0 video.", false;
    mem_.resize(size_t(w) * h * 3 / 2);
    for (int y = 0; y < h; y++) std::memcpy(&mem_[size_t(y) * w], f->data[0] + ptrdiff_t(y) * f->linesize[0], size_t(w));
    for (int y = 0; y < h / 2; y++) {
      uint8_t* o = &mem_[size_t(w) * h + size_t(y) * w];
      const uint8_t* u = f->data[1] + ptrdiff_t(y) * f->linesize[1];
      const uint8_t* v = f->data[2] + ptrdiff_t(y) * f->linesize[2];
      for (int x = 0; x < w / 2; x++) {
        o[2 * x] = u[x];
        o[2 * x + 1] = v[x];
      }
    }
    g_->ctx->UpdateSubresource(p.t.Get(), 0, nullptr, mem_.data(), UINT(w), UINT(mem_.size()));
    return true;
  }

  std::shared_ptr<enc::Gpu> g_;
  ComPtr<ID3D11VertexShader> vs_;
  ComPtr<ID3D11PixelShader> ps_;
  ComPtr<ID3D11SamplerState> smp_;
  ComPtr<ID3D11Buffer> cb_;
  Planes pic_, alpha_;
  std::vector<uint8_t> mem_;
};

eav::OutputState outputState(eav::SubscriberState s) {
  switch (s) {
    case eav::SubscriberState::Playing: return eav::OutputState::Playing;
    case eav::SubscriberState::Lost: return eav::OutputState::Lost;
    case eav::SubscriberState::Error: return eav::OutputState::Error;
    default: return eav::OutputState::Connecting;
  }
}

// Whether two routes lead to one source, whatever their transport.
bool sameSource(const eav::Route& a, const eav::Route& b) {
  if (a.sourceId != b.sourceId) return false;
  return !a.deviceId.empty() && !b.deviceId.empty() ? a.deviceId == b.deviceId : a.address == b.address;
}

FramePtr emptyPicture(bool transparent) {
  auto f = std::make_shared<Frame>();
  f->w = 320;
  f->h = 180;
  f->id = nextFrameId();
  f->alpha = f->premul = transparent;
  f->px.assign(size_t(f->w) * f->h * 4, 0);
  if (!transparent)
    for (size_t i = 3; i < f->px.size(); i += 4) f->px[i] = 255;
  return f;
}

}  // namespace

// ---------------------------------------------------------------- an input
eav::Accept AvoipInput::accept() {
  eav::Accept a;
  eav::AcceptVideo uhd, fast;
  uhd.maxWidth = 3840;
  uhd.maxHeight = 2160;
  fast.maxFrameRate = 120;
  a.video = {uhd, fast};
  a.audioMaxChannels = 8;
  a.alpha = true;
  return a;
}

AvoipInput::AvoipInput(Config c) : cfg_(std::move(c)) {
  control_ = std::thread([this] { control(); });
  decode_ = std::thread([this] { decoding(); });
}

AvoipInput::~AvoipInput() {
  {
    std::lock_guard<std::mutex> l(m_);
    quit_ = true;
  }
  cv_.notify_all();
  control_.join();
  decode_.join();
}

void AvoipInput::follow(const Want& w) {
  {
    std::lock_guard<std::mutex> l(m_);
    want_ = w;
    changed_ = true;
    if (!w.route) {
      activeGen_ = pendingGen_ = 0;
      queue_.clear();
    }
    if (!w.audioRoute) soundGen_ = 0;
  }
  { std::lock_guard<std::mutex> l(am_); }  // a block of sound being handed over now is finished before this returns
  cv_.notify_all();
}

AvoipInput::State AvoipInput::state() {
  std::shared_ptr<eav::Subscriber> sub;
  State s;
  {
    std::lock_guard<std::mutex> l(m_);
    s = st_;
    sub = sub_;
  }
  if (sub) s.lost = sub->videoStats().lost;
  return s;
}

std::shared_ptr<eav::Subscriber> AvoipInput::subscribe(const eav::Route& r, uint64_t g, bool soundOnly, bool alpha) {
  eav::SubscriberConfig sc;
  sc.receiverId = cfg_.receiverId;
  sc.receiverName = cfg_.receiverName ? cfg_.receiverName() : "";
  sc.outputId = cfg_.outputId;
  sc.sender = r.address;
  sc.senderId = r.deviceId;
  sc.browser = cfg_.browser;
  sc.sourceId = r.sourceId;
  sc.transport = r.transport;
  sc.accept = accept();
  sc.accept.alpha = alpha && !soundOnly;
  if (soundOnly) sc.accept.video.clear();
  sc.interfaceAddr = cfg_.interfaceAddr;
  auto s = std::make_shared<eav::Subscriber>(sc);
  eav::Subscriber* self = s.get();
  if (!soundOnly) {
    auto take = [this, g](eav::AccessUnit&& au, bool isAlpha) {
      {
        std::lock_guard<std::mutex> l(m_);
        if (g == pendingGen_ && au.keyframe && !isAlpha) {  // the new source is there: switch to it
          activeGen_ = g;
          pendingGen_ = 0;
        }
        if (g != activeGen_) return;
        queue_.push_back({std::move(au), g, isAlpha});
      }
      cv_.notify_all();
    };
    s->onVideo([take](eav::AccessUnit&& au) { take(std::move(au), false); });
    s->onAlpha([take](eav::AccessUnit&& au) { take(std::move(au), true); });
  }
  s->onAudio([this, g](const float* d, size_t n, int ch, uint32_t ts, bool gap) { sound(g, d, n, ch, ts, gap); });
  s->onState([this, g, self, soundOnly](eav::SubscriberState state, const std::string& msg) {
    eav::OutputStatus o;
    o.state = outputState(state);
    o.message = msg;
    if (state == eav::SubscriberState::Playing) o.transport = self->session().transport;
    {
      std::lock_guard<std::mutex> l(m_);
      if (soundOnly) {
        if (g != soundGen_) return;
        st_.audio = o;
      } else {
        if (g != latestGen_ || !want_.route) return;
        st_.video = o;
        // On loss, unless the last picture is to be held, the input goes black or transparent. "Message" does too:
        // the message is on the control page, as the input can be on air.
        if ((state == eav::SubscriberState::Lost || state == eav::SubscriberState::Error) &&
            want_.onLoss != eav::OnLoss::Hold && g == activeGen_)
          cfg_.video(emptyPicture(st_.alpha));
      }
    }
    cfg_.changed();
  });
  return s;
}

void AvoipInput::sound(uint64_t g, const float* s, size_t n, int ch, uint32_t ts, bool gap) {
  std::lock_guard<std::mutex> al(am_);
  {
    std::lock_guard<std::mutex> l(m_);
    if (g != (soundGen_ ? soundGen_ : activeGen_)) return;
  }
  if (ch < 1 || !n) return;
  if (g != aGen_ || aLast_.size() != size_t(ch)) {
    aGen_ = g;
    aLast_.assign(size_t(ch), 0.f);
  } else if (gap) {  // lost packets: fade the last samples out and the next ones in, so it does not click
    const int32_t missing = int32_t(ts - aNext_);
    if (missing > 0 && missing <= 4800) {
      aBuf_.assign(size_t(missing) * ch, 0.f);
      const int fade = std::min<int32_t>(missing, 48);
      for (int i = 0; i < fade; i++)
        for (int c = 0; c < ch; c++) aBuf_[size_t(i) * ch + c] = aLast_[c] * float(fade - 1 - i) / float(fade);
      cfg_.audio(aBuf_.data(), size_t(missing), ch);
    }
    aBuf_.assign(s, s + n * size_t(ch));
    const size_t fade = std::min<size_t>(n, 48);
    for (size_t i = 0; i < fade; i++)
      for (int c = 0; c < ch; c++) aBuf_[i * ch + c] *= float(i + 1) / float(fade);
    s = aBuf_.data();
  }
  aNext_ = ts + uint32_t(n);
  for (int c = 0; c < ch; c++) aLast_[c] = s[(n - 1) * ch + c];
  cfg_.audio(s, n, ch);
}

// One subscription for the picture's route and one for a separate sound route.
void AvoipInput::control() {
  std::optional<eav::Route> route, soundRoute;
  bool alpha = true;
  std::shared_ptr<eav::Subscriber> cur, snd;
  std::unique_lock<std::mutex> lock(m_);
  while (!quit_) {
    cv_.wait(lock, [&] { return changed_ || quit_; });
    if (quit_) break;
    changed_ = false;
    const Want w = want_;

    // A sender keeps one session for each output and source, so sound from the picture's own source comes with it.
    std::optional<eav::Route> wantSound = w.audioRoute;
    if (wantSound && w.route && sameSource(*wantSound, *w.route)) wantSound.reset();
    if (wantSound != soundRoute || (soundRoute && !soundGen_)) {  // the second: cleared and set again in between
      soundRoute = wantSound;
      auto old = std::move(snd);
      snd.reset();
      st_.audio = eav::OutputStatus();
      const uint64_t g = soundGen_ = soundRoute ? ++lastGen_ : 0;
      if (soundRoute) st_.audio.state = eav::OutputState::Connecting;
      lock.unlock();
      if (old) old->stop();
      if (soundRoute) {
        snd = subscribe(*soundRoute, g, true, false);
        snd->start();
      }
      cfg_.changed();
      lock.lock();
      if (changed_) continue;
    }

    const bool cut = route && !activeGen_ && !pendingGen_;  // cleared and set again in between
    if (w.route == route && w.alpha == alpha && !cut) continue;
    route = w.route;
    alpha = w.alpha;
    const uint64_t g = latestGen_ = ++lastGen_;
    auto old = std::move(cur);
    cur.reset();
    const bool showing = old && route && activeGen_;
    st_.video = eav::OutputStatus();
    if (route) st_.video.state = eav::OutputState::Connecting;
    else st_.alpha = false;
    activeGen_ = showing ? activeGen_ : route ? g : 0;
    pendingGen_ = showing ? g : 0;  // the old picture stays until the new one's first keyframe
    lock.unlock();
    if (route) cur = subscribe(*route, g, false, alpha);
    lock.lock();
    sub_ = cur;
    lock.unlock();
    cfg_.changed();
    if (cur) cur->start();
    if (showing) {  // ... for 2 seconds at most
      lock.lock();
      cv_.wait_for(lock, std::chrono::seconds(2), [&] { return pendingGen_ != g || changed_ || quit_; });
      if (pendingGen_ == g) {
        activeGen_ = g;
        pendingGen_ = 0;
      }
      lock.unlock();
    }
    if (old) old->stop();  // ends the session at the sender
    old.reset();
    lock.lock();
  }
  sub_.reset();
  activeGen_ = pendingGen_ = soundGen_ = 0;
  lock.unlock();
  if (cur) cur->stop();
  if (snd) snd->stop();
}

void AvoipInput::decoding() {
  winperf::RtScope rt("Playback");
  struct Info {
    uint32_t ts = 0;
    int64_t first = 0;
  };
  struct Pic {
    AvFrame f;
    Info i;
  };
  auto gpu = std::make_shared<enc::Gpu>();  // its pictures keep it
  Painter painter;
  Decoder video, alpha;
  std::deque<Pic> vids, alphas;  // waiting for each other
  FramePool pool(6);
  std::array<Info, 256> infos{};
  bool hardware = true, ready = false, pairs = false;
  bool needKey = true, needAlphaKey = true;
  int64_t id = 0;
  uint64_t gen = 0;
  int skipped = 0, failures = 0;
  std::string lastErr;

  auto fail = [&](const std::string& e) {
    if (e != lastErr) std::fprintf(stderr, "[easyavoip] %s: %s\n", cfg_.outputId.c_str(), e.c_str());
    lastErr = e;
    std::lock_guard<std::mutex> l(m_);
    st_.errors++;
  };
  auto useProcessor = [&] {  // from the next keyframe
    vids.clear();
    alphas.clear();
    video.close();
    alpha.close();
    hardware = false;
    failures = 0;
    needKey = needAlphaKey = true;
  };

  for (;;) {
    Unit u;
    std::shared_ptr<eav::Subscriber> sub;
    bool behind = false;
    {
      std::unique_lock<std::mutex> l(m_);
      cv_.wait_for(l, std::chrono::milliseconds(200), [&] { return !queue_.empty() || quit_; });
      if (quit_) break;
      const int64_t now = eav::nowNs();
      if (now - framesAt_ >= 1'000'000'000) {
        st_.fps = frames_ * 1e9 / double(now - framesAt_);
        frames_ = 0;
        framesAt_ = now;
      }
      while (!queue_.empty() && queue_.front().gen != activeGen_) queue_.pop_front();
      if (queue_.empty()) continue;
      if (activeGen_ == latestGen_) sub = sub_;  // not while an old source is still up
      if (queue_.size() > 40) {  // far behind: start again at a keyframe
        queue_.clear();
        st_.errors++;
        needKey = needAlphaKey = true;
        l.unlock();
        if (sub) sub->waitForKeyframe();
        continue;
      }
      u = std::move(queue_.front());
      queue_.pop_front();
      for (const Unit& q : queue_) behind = behind || (q.gen == u.gen && !q.alpha);
    }
    std::string e;
    if (!ready) {
      if (!gpu->create(nullptr, e) || !painter.init(gpu, e)) {
        fail(e);
        gpu = std::make_shared<enc::Gpu>();
        Sleep(1000);
        continue;
      }
      ready = true;
    }
    if (u.gen != gen) {  // another source: start clean at its keyframe
      gen = u.gen;
      vids.clear();
      alphas.clear();
      video.flush();
      alpha.flush();
      needKey = needAlphaKey = true;
    }
    if (u.au.keyframe && sub) {
      pairs = sub->session().alpha.has_value();
      std::lock_guard<std::mutex> l(m_);
      if (gen == activeGen_) st_.alpha = pairs;
    }
    bool& need = u.alpha ? needAlphaKey : needKey;
    if (need && !u.au.keyframe) continue;
    Decoder& dec = u.alpha ? alpha : video;
    if (!dec.isOpen() && !dec.open(*gpu, hardware, e)) {
      dec.close();
      fail(e);
      if (hardware) useProcessor();
      need = true;
      if (sub) sub->requestKeyframe();
      continue;
    }
    need = false;
    infos[size_t(id) & 255] = {u.au.timestamp, u.au.firstNs};
    const bool ok = dec.decode(u.au.data, id, [&](AvFrame f) {
      const int64_t pts = f->pts < 0 || f->pts > id ? id : f->pts;
      (u.alpha ? alphas : vids).push_back({std::move(f), infos[size_t(pts) & 255]});
    }, e);
    id++;
    if (!ok) {
      fail("Decoder: " + e);
      need = true;
      dec.flush();
      if (++failures >= 5 && hardware) useProcessor();  // the card does not manage this source
      if (sub) sub->requestKeyframe();
      continue;
    }
    failures = 0;
    if (pairs) {  // only whole pairs are shown: a picture without its alpha would flash
      while (!vids.empty() && !alphas.empty() && vids.front().i.ts != alphas.front().i.ts) {
        if (int32_t(vids.front().i.ts - alphas.front().i.ts) < 0) vids.pop_front();
        else alphas.pop_front();
      }
      while (vids.size() > 3) vids.pop_front();
      while (alphas.size() > 3) alphas.pop_front();
      if (vids.empty() || alphas.empty()) continue;
    } else {
      alphas.clear();
      while (vids.size() > 1) vids.pop_front();
      if (vids.empty()) continue;
    }
    Pic v = std::move(vids.front()), a;
    vids.pop_front();
    if (pairs) {
      a = std::move(alphas.front());
      alphas.pop_front();
    }
    if (behind && skipped < 3) {  // a newer picture is already here
      skipped++;
      continue;
    }
    skipped = 0;
    std::shared_ptr<Frame> out;
    if (!painter.paint(v.f.get(), a.f.get(), pool, out, e)) {
      fail(e);
      continue;
    }
    const bool card = v.f->format == AV_PIX_FMT_D3D11;
    std::lock_guard<std::mutex> l(m_);
    if (gen != activeGen_) continue;  // left while this was being decoded
    cfg_.video(std::move(out));
    const double ms = double(eav::nowNs() - v.i.first) / 1e6;
    st_.ms = st_.ms == 0 ? ms : st_.ms * 0.95 + ms * 0.05;
    st_.decoder = card ? "Graphics card" : "Processor";
    frames_++;
  }
}
