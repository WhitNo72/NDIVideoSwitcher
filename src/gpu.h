#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

#include <string>

#include "common.h"

// One video source for the compositor. `slot` (1..nSlots) is the texture cache
// key; `fit`: 0 = letterbox (fit), 1 = fill (crop), 2 = stretch, 3 = fit with a blurred background.
struct GpuSource {
  FramePtr f;
  int slot = 0;
  int fit = 0;
  int blur = 50;  // 0..100, strength of the blurred background (fit mode 3)
};

struct GpuParams {
  GpuSource a, b, key;  // program, preview (only used while transitioning), downstream key
  bool trans = false;
  int type = 0;  // 0 = dissolve, 1 = wipe
  float progress = 0;
  float keyLevel = 0;  // 0..1
  FramePtr lt;         // lower-third bitmap (straight-alpha BGRA)
  GpuSource ltSrc;     // OR: a video input used as the lower third (full frame, keyed if it has alpha)
  uint64_t ltVer = 0;
  float ltRect[4] = {0, 0, 0, 0};  // destination in output UV space: x0,y0,x1,y1
  float ltAlpha = 0;
  float ftb = 0;  // fade to black 0..1
};

// Hands a mix's finished pictures to another Direct3D device on the same graphics card (the EasyAVoIP encoder) as
// shared textures, so they never pass through main memory. The compositor fills a free texture; the reader takes the
// newest and gives it back. A reader that is too slow misses pictures: they never queue up.
class GpuTap {
 public:
  static constexpr int kPictures = 3;
  std::atomic<bool> wanted{false};  // the reader wants pictures now; without it the tap costs nothing

  struct Picture {
    int index = -1;
    int64_t ns = 0;         // when the mix's tick began (steady_clock)
    void* handle = nullptr;  // shared texture, BGRA, keyed mutex with key 0 on both sides
    uint64_t set = 0;       // changes when the textures are made anew
    long adapterHigh = 0;   // the compositor's graphics card (LUID)
    unsigned long adapterLow = 0;
  };
  // Waits for a picture newer than the last one taken. Give it back with done().
  bool take(Picture& p, int timeoutMs);
  void done(const Picture& p);
  std::string error();  // why the compositor cannot hand over pictures, or ""

 private:
  friend class Gpu;
  enum State { Free, Ready, Busy };
  std::mutex m_;
  std::condition_variable cv_;
  State st_[kPictures] = {Free, Free, Free};
  Picture pic_[kPictures];
  std::string error_;
};

// Direct3D 11 compositor. Falls back to the WARP software rasteriser if no
// hardware device is available. Thread-safe (calls are serialised).
class Gpu {
 public:
  explicit Gpu(const std::array<Format, kMaxMixes>& fmt);  // one output format per mix
  ~Gpu();
  bool ok() const;
  // Resize one mix's render target (the other mix keeps rendering). Restores the old size and returns false on failure.
  bool setFormat(int mix, const Format& fmt);
  // Where a mix's pictures also go, before they are read back to main memory; null for nowhere.
  void setTap(int mix, std::shared_ptr<GpuTap> tap);
  bool tapWanted(int mix);  // somebody is taking pictures from the mix's tap now
  // Draws the mix for its tap and, unless `out` is null, reads it back into `out`, which must already be sized w*h*4.
  // `tickNs` is passed on to the tap. Returns false on failure.
  bool render(int mix, const GpuParams& p, Frame* out, int64_t tickNs = 0);

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
