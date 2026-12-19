#pragma once
#include <atomic>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Input slots and mixes: the arrays are sized for the maximum, and nSlots / nMixes of them are used. The counts come
// from the settings file ("layout") or the command line, are set once at start-up before anything else runs, and
// never change while the program runs (a change is applied by restarting).
constexpr int kMaxSlots = 32;
constexpr int kMaxMixes = 8;
constexpr int kDefaultSlots = 8;
constexpr int kDefaultMixes = 2;
inline int nSlots = kDefaultSlots;  // input slots in use, 1..kMaxSlots
inline int nMixes = kDefaultMixes;  // mix outputs in use, 1..kMaxMixes
constexpr int kExtAudio = 4;     // external (sound card) audio inputs
constexpr int kAudioRate = 48000;

inline uint64_t nextFrameId() {
  static std::atomic<uint64_t> n{1};
  return n++;
}

// A picture that lives on the graphics card, as a texture the compositor can open (see Gpu::render). It reaches main
// memory only if something asks for its pixels.
struct GpuImage {
  virtual ~GpuImage() = default;
  void* handle = nullptr;  // shared texture, BGRA, keyed mutex with key 0 on both sides
  uint64_t uid = 0;        // of the texture, which is used for one frame after another
  // The pixels of frame `id`, which must be the one in it now; null if they cannot be read. Thread-safe.
  virtual const uint8_t* pixels(uint64_t id) = 0;
};

// One video frame, 8-bit BGRA, tightly packed (w*h*4 bytes).
struct Frame {
  int w = 0, h = 0;
  bool alpha = false;  // the source carried real alpha (NDI BGRA)
  bool premul = false;  // with alpha: the colours are already multiplied by it (EasyAVoIP)
  uint64_t id = 0;     // unique per frame; the GPU texture cache key
  std::vector<uint8_t> px;        // empty if the picture is on the graphics card: see pixels()
  std::shared_ptr<GpuImage> gpu;  // the picture, if it is there
  // The pixels, read back from the graphics card if need be; null if that fails. Valid as long as the frame is held.
  const uint8_t* pixels() const { return gpu ? gpu->pixels(id) : px.empty() ? nullptr : px.data(); }
};
using FramePtr = std::shared_ptr<const Frame>;

// Reuses frame buffers so the 30-60 fps hot paths never allocate, zero or page-fault 8-33 MB per frame.
// A buffer is free again when the pool holds the only reference (every reader has let go of it).
// Only the thread that owns the pool calls acquire(); other threads only copy/release pointers they
// were handed, so a use_count of 1 can never change behind our back.
class FramePool {
 public:
  explicit FramePool(size_t maxFrames = 8) : max_(maxFrames) {}
  // pixels false: for pictures on the graphics card, so px stays empty. The caller fills in `gpu`.
  std::shared_ptr<Frame> acquire(int w, int h, bool pixels = true) {
    for (auto it = pool_.begin(); it != pool_.end();) {  // drop idle buffers of an old size
      if (it->use_count() == 1 && ((*it)->w != w || (*it)->h != h)) it = pool_.erase(it);
      else ++it;
    }
    for (auto& f : pool_)
      if (f.use_count() == 1) {
        f->alpha = false;
        f->premul = false;
        f->id = nextFrameId();
        return f;
      }
    auto f = std::make_shared<Frame>();
    f->w = w;
    f->h = h;
    f->id = nextFrameId();
    if (pixels) f->px.resize((size_t)w * h * 4);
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
