#pragma once
#include <array>
#include <memory>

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

// Direct3D 11 compositor. Falls back to the WARP software rasteriser if no
// hardware device is available. Thread-safe (calls are serialised).
class Gpu {
 public:
  explicit Gpu(const std::array<Format, kMaxMixes>& fmt);  // one output format per mix
  ~Gpu();
  bool ok() const;
  // Resize one mix's render target (the other mix keeps rendering). Restores the old size and returns false on failure.
  bool setFormat(int mix, const Format& fmt);
  // `out` must already be sized w*h*4. Returns false on failure.
  bool render(int mix, const GpuParams& p, Frame& out);

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
