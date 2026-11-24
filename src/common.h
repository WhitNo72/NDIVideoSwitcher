#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

constexpr int kSlots = 8;        // NDI input slots
constexpr int kMixes = 2;        // mix outputs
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

// Output (program) format shared by both mixes.
struct Format {
  int w = 1920, h = 1080;
  int fpsN = 30000, fpsD = 1001;
};
