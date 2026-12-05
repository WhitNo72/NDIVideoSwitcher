#include "spout_in.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include "winperf.h"
#endif

#ifdef HAVE_SPOUT
#include <d3d11.h>
#include "SpoutDX.h"

namespace {
using Clock = std::chrono::steady_clock;
// DXGI formats we can read: 87 B8G8R8A8 (Spout's default), 88 B8G8R8X8, 28 R8G8B8A8. 21 / 22 are the DX9
// names for the BGRA ones, which Spout maps to 87.
bool bgraLike(int f) { return f == 87 || f == 88 || f == 21 || f == 22; }
bool rgbaLike(int f) { return f == 28; }
}  // namespace

bool spoutAvailable() { return true; }

std::vector<std::string> spoutSenders() {
  static std::mutex m;
  static spoutDX* lister = new spoutDX;  // only reads the list of senders; never opens DirectX
  static std::vector<std::string> cache;
  static Clock::time_point at;
  std::lock_guard<std::mutex> l(m);
  if (Clock::now() - at < std::chrono::milliseconds(1000) && at.time_since_epoch().count() != 0) return cache;
  cache.clear();
  const int n = lister->GetSenderCount();
  for (int i = 0; i < n && i < 64; i++) {
    char name[256] = {};
    if (lister->GetSender(i, name, 256) && name[0]) cache.push_back(name);
  }
  at = Clock::now();
  return cache;
}

struct SpoutReceiver::Impl {
  VideoFn onVideo;
  SpoutSettings cfg;
  std::thread t;
  std::atomic<bool> stop{false};
  std::atomic<int> w{0}, h{0};
  std::mutex m;
  StreamStatus st;

  void set(const char* s, const std::string& e = "") {
    std::lock_guard<std::mutex> l(m);
    st.state = s;
    st.error = e;
  }

  void loop() {
#ifdef _WIN32
    winperf::RtScope rt("Playback");
#endif
    spoutDX rx;
    if (!rx.OpenDirectX11()) {  // its own Direct3D 11 device
      set("error", "Could not start Direct3D 11 for Spout.");
      return;
    }
    rx.SetReceiverName(cfg.name.c_str());
    ID3D11Device* dev = rx.GetDX11Device();
    ID3D11DeviceContext* ctx = rx.GetDX11Context();
    FramePool pool(4);
    ID3D11Texture2D* tex = nullptr;      // our copy of the sender's picture (GPU)
    ID3D11Texture2D* staging = nullptr;  // CPU-readable copy
    unsigned cw = 0, ch = 0;
    int fmt = 0;
    bool live = false, supported = false;
    auto release = [&] {
      if (staging) staging->Release();
      if (tex) tex->Release();
      staging = tex = nullptr;
    };
    while (!stop) {
      if (!rx.ReceiveTexture(&tex)) {  // no sender of that name (yet)
        if (live) live = false;
        set("waiting");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        continue;
      }
      if (rx.IsUpdated()) {  // connected, or the sender changed size / format: make new textures
        release();
        cw = rx.GetSenderWidth();
        ch = rx.GetSenderHeight();
        fmt = (int)rx.GetSenderFormat();
        supported = false;
        if (cw < 16 || ch < 16 || cw > 8192 || ch > 8192) {
          set("error", "The sender's picture size is not supported.");
        } else if (!bgraLike(fmt) && !rgbaLike(fmt)) {
          set("error", "The sender uses a pixel format that is not supported (format " + std::to_string(fmt) +
                           "). Set it to 8-bit RGBA / BGRA.");
        } else {
          D3D11_TEXTURE2D_DESC d = {};
          d.Width = cw;
          d.Height = ch;
          d.MipLevels = d.ArraySize = 1;
          d.Format = (DXGI_FORMAT)fmt;
          d.SampleDesc.Count = 1;
          d.Usage = D3D11_USAGE_DEFAULT;
          if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &tex))) {
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &staging))) supported = true;
          }
          if (!supported) {
            release();
            set("error", "Could not create the textures for the sender's picture.");
          }
        }
        continue;  // the next ReceiveTexture fills the new texture
      }
      if (supported && rx.IsFrameNew() && tex && staging) {
        ctx->CopyResource(staging, tex);
        D3D11_MAPPED_SUBRESOURCE mp;
        if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mp))) {
          auto f = pool.acquire((int)cw, (int)ch);
          const bool swap = rgbaLike(fmt);
          for (unsigned y = 0; y < ch; y++) {
            const uint32_t* src = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(mp.pData) +
                                                                   (size_t)(cfg.flip ? ch - 1 - y : y) * mp.RowPitch);
            uint32_t* dst = reinterpret_cast<uint32_t*>(f->px.data()) + (size_t)y * cw;
            for (unsigned x = 0; x < cw; x++) {
              uint32_t p = src[x];
              if (swap) p = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
              dst[x] = cfg.alpha ? p : (p | 0xFF000000u);
            }
          }
          ctx->Unmap(staging, 0);
          f->alpha = cfg.alpha;
          if (!live) {
            live = true;
            set("live");
          }
          if (onVideo) onVideo(f);
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    release();
    rx.ReleaseReceiver();
    rx.CloseDirectX11();
  }
};

#else  // ------------------------------------------------------------- built without the Spout SDK

bool spoutAvailable() { return false; }
std::vector<std::string> spoutSenders() { return {}; }

struct SpoutReceiver::Impl {
  VideoFn onVideo;
  SpoutSettings cfg;
  std::thread t;
  std::atomic<bool> stop{false};
  std::atomic<int> w{0}, h{0};
  std::mutex m;
  StreamStatus st;
  void loop() {}
};

#endif

SpoutReceiver::SpoutReceiver(VideoFn onVideo) : p_(new Impl) { p_->onVideo = std::move(onVideo); }
SpoutReceiver::~SpoutReceiver() { stop(); }

bool SpoutReceiver::start(const SpoutSettings& s, std::string& error) {
  stop();
  error.clear();
  if (!spoutAvailable()) {
    error = "This build has no Spout support. Rebuild with -DSPOUT_SDK_DIR=<the Spout2 folder> (see the README).";
    return false;
  }
  if (s.name.empty() || s.name.size() > 200 || s.name.find_first_of("\r\n") != std::string::npos) {
    error = "Choose a Spout sender.";
    return false;
  }
  Impl& d = *p_;
  d.cfg = s;
  d.stop = false;
  d.w = d.h = 0;
  {
    std::lock_guard<std::mutex> l(d.m);
    d.st = StreamStatus();
    d.st.state = "waiting";
  }
  d.t = std::thread([&d] { d.loop(); });
  return true;
}

void SpoutReceiver::stop() {
  Impl& d = *p_;
  d.stop = true;
  if (d.t.joinable()) d.t.join();
  std::lock_guard<std::mutex> l(d.m);
  d.st = StreamStatus();
}

StreamStatus SpoutReceiver::status() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->st;
}
int SpoutReceiver::width() { return p_->w; }
int SpoutReceiver::height() { return p_->h; }
