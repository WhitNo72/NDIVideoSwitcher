#pragma once
#include <atomic>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

constexpr int kSlots = 8;        // NDI input slots
constexpr int kMixes = 2;        // mix outputs
constexpr int kExtAudio = 4;     // external (sound card) audio inputs
constexpr int kAudioRate = 48000;

inline uint64_t nextFrameId() {
  static std::atomic<uint64_t> n{1};
  return n++;
}

// One video frame, 8-bit BGRA, tightly packed (w*h*4 bytes).
struct Frame {
  int w = 0, h = 0;
  bool alpha = false;  // the source carried real alpha (NDI BGRA)
  uint64_t id = 0;     // unique per frame; the GPU texture cache key
  std::vector<uint8_t> px;
};
using FramePtr = std::shared_ptr<const Frame>;

// Reuses frame buffers so the 30-60 fps hot paths never allocate, zero or page-fault 8-33 MB per frame.
// A buffer is free again when the pool holds the only reference (every reader has let go of it).
// Only the thread that owns the pool calls acquire(); other threads only copy/release pointers they
// were handed, so a use_count of 1 can never change behind our back.
class FramePool {
 public:
  explicit FramePool(size_t maxFrames = 8) : max_(maxFrames) {}
  std::shared_ptr<Frame> acquire(int w, int h) {
    for (auto it = pool_.begin(); it != pool_.end();) {  // drop idle buffers of an old size
      if (it->use_count() == 1 && ((*it)->w != w || (*it)->h != h)) it = pool_.erase(it);
      else ++it;
    }
    for (auto& f : pool_)
      if (f.use_count() == 1) {
        f->alpha = false;
        f->id = nextFrameId();
        return f;
      }
    auto f = std::make_shared<Frame>();
    f->w = w;
    f->h = h;
    f->id = nextFrameId();
    f->px.resize((size_t)w * h * 4);
    if (pool_.size() < max_) pool_.push_back(f);
    return f;
  }

 private:
  size_t max_;
  std::vector<std::shared_ptr<Frame>> pool_;
};

// Output (program) format shared by both mixes.
struct Format {
  int w = 1920, h = 1080;
  int fpsN = 30000, fpsD = 1001;
};
