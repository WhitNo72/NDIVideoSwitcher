#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

#include "common.h"

// Catmull-Rom interpolation between p1 and p2 (f = 0..1).
inline float cubic4(float p0, float p1, float p2, float p3, float f) {
  return p1 + 0.5f * f *
                  (p2 - p0 + f * (2.f * p0 - 5.f * p1 + 4.f * p2 - p3 + f * (3.f * (p1 - p2) + p3 - p0)));
}

// Stereo samples from one NDI input, stored at the source's own sample rate.
// Each mix has its own read cursor. The reader does ALL rate conversion with a
// single continuous cubic resampler: it converts the source rate to 48 kHz and
// also trims its speed by up to +/-0.4 % to hold the buffer at a target fill,
// which absorbs clock drift between the sender and this machine without
// skips, repeats or clicks. The target fill is also the lip-sync delay.
class AudioRing {
 public:
  struct Stats {
    uint32_t under = 0;  // times the input ran dry mid-stream
    uint32_t over = 0;   // times the reader fell so far behind that audio was dropped
  };

  AudioRing() : l_(kCap, 0.f), r_(kCap, 0.f) {}

  void write(const float* l, const float* r, int n, int rate) {
    if (n <= 0 || rate <= 0) return;
    std::lock_guard<std::mutex> g(m_);
    if (rate != rate_) {
      rate_ = rate;
      epoch_++;  // readers re-prime when the source rate changes
    }
    for (int i = 0; i < n; i++) {
      l_[w_ % kCap] = l[i];
      r_[w_ % kCap] = r[i];
      w_++;
    }
  }

  // Writes n samples at 48 kHz into oL/oR (overwrites). `target48` is the
  // wanted buffer fill in 48 kHz samples. Returns false and writes silence
  // while priming or on an underrun.
  bool read(int rd, int n, int target48, float* oL, float* oR) {
    std::lock_guard<std::mutex> g(m_);
    Cur& c = cur_[rd];
    auto silence = [&] {
      std::fill(oL, oL + n, 0.f);
      std::fill(oR, oR + n, 0.f);
    };
    if (n <= 0) return true;
    const double nominal = (double)rate_ / kAudioRate;
    const double target = std::max((double)target48, (double)n * 2.0 + 16.0) * nominal;  // source samples
    const double need0 = n * nominal;

    if (c.valid && c.epoch != epoch_) c.valid = false;
    if (!c.valid) {
      // Still priming, or nothing new since it ran dry (the source has stopped)
      if (w_ < (uint64_t)(target + 16.0) || (c.dry && w_ == c.dryAt)) {
        silence();
        return false;
      }
      c.pos = (double)w_ - target;
      c.ratio = 1.0;
      c.epoch = epoch_;
      c.valid = true;
      c.dry = false;
    }
    double fill = (double)w_ - c.pos;
    const double limit = std::min(target * 3.0 + need0 * 4.0, (double)kCap - 8192.0);
    if (fill > limit) {  // far behind: drop the oldest audio
      c.pos = (double)w_ - target;
      fill = target;
      over_[rd]++;
    }
    const double err = (fill - target) / target;  // > 0: buffer too full, read slightly faster
    const double rt = 1.0 + std::clamp(err * 0.02, -0.004, 0.004);
    c.ratio += (rt - c.ratio) * 0.1;
    const double step = nominal * c.ratio;
    if (fill < n * step + 4.0) {  // ran dry
      c.valid = false;
      c.dry = true;
      c.dryAt = w_;
      c.from = (int64_t)c.pos;
      under_[rd]++;
      silence();
      return false;
    }
    // What was played before it ran dry is not played again: silence fills the buffer up instead.
    auto L = [&](int64_t k) { return k < c.from ? 0.f : l_[(size_t)(k % (int64_t)kCap)]; };
    auto R = [&](int64_t k) { return k < c.from ? 0.f : r_[(size_t)(k % (int64_t)kCap)]; };
    for (int i = 0; i < n; i++) {
      const double p = c.pos + i * step;
      const int64_t i0 = (int64_t)p;
      const float f = (float)(p - (double)i0);
      oL[i] = cubic4(L(i0 - 1), L(i0), L(i0 + 1), L(i0 + 2), f);
      oR[i] = cubic4(R(i0 - 1), R(i0), R(i0 + 1), R(i0 + 2), f);
    }
    c.pos += n * step;
    return true;
  }

  Stats stats() {
    std::lock_guard<std::mutex> g(m_);
    Stats s;
    for (int i = 0; i < nMixes; i++) {
      s.under += under_[i];
      s.over += over_[i];
    }
    return s;
  }

 private:
  struct Cur {
    double pos = 0, ratio = 1;
    bool valid = false;
    bool dry = false;    // ran dry, and not started again yet
    uint64_t dryAt = 0;  // what had been written then
    int64_t from = 0;    // the first sample not played by then
    uint32_t epoch = 0;
  };
  static constexpr size_t kCap = (size_t)kAudioRate * 4;
  std::mutex m_;
  std::vector<float> l_, r_;
  uint64_t w_ = 0;
  int rate_ = kAudioRate;
  uint32_t epoch_ = 0;
  Cur cur_[kMaxMixes];
  uint32_t under_[kMaxMixes] = {};
  uint32_t over_[kMaxMixes] = {};
};

// Fixed delay (up to ~1 s), used for lip-sync on the mix outputs.
class DelayLine {
 public:
  DelayLine() : bl_(kAudioRate, 0.f), br_(kAudioRate, 0.f) {}
  void process(float* l, float* r, int n, int delay) {
    const size_t N = bl_.size();
    const size_t d = (size_t)std::clamp(delay, 0, (int)N - 1);
    for (int i = 0; i < n; i++) {
      bl_[w_] = l[i];
      br_[w_] = r[i];
      const size_t rp = (w_ + N - d) % N;
      l[i] = bl_[rp];
      r[i] = br_[rp];
      w_ = (w_ + 1) % N;
    }
  }

 private:
  std::vector<float> bl_, br_;
  size_t w_ = 0;
};

// Peak limiter on the stereo pair: instant attack, 200 ms release, ceiling
// -0.45 dBFS, so summed inputs never hard-clip the output.
class Limiter {
 public:
  // Returns the lowest gain used in this block (1 = not limiting).
  float process(float* l, float* r, int n, float ceiling = 0.95f) {
    float minG = 1.f;
    for (int i = 0; i < n; i++) {
      const float pk = std::max(std::fabs(l[i]), std::fabs(r[i]));
      const float tg = pk > ceiling ? ceiling / pk : 1.f;
      g_ = std::min(tg, g_ + (1.f - g_) * kRel);
      minG = std::min(minG, g_);
      l[i] = std::clamp(l[i] * g_, -1.f, 1.f);
      r[i] = std::clamp(r[i] * g_, -1.f, 1.f);
    }
    return minG;
  }

 private:
  static constexpr float kRel = 1.f / (0.2f * (float)kAudioRate);
  float g_ = 1.f;
};

// Interleaved stereo float FIFO between a mix thread (producer) and the
// DeckLink callback (consumer). Counts the times the card ran short.
class AudioFifo {
 public:
  std::atomic<uint32_t> underruns{0};

  void push(const float* l, const float* r, int n) {
    std::lock_guard<std::mutex> g(m_);
    for (int i = 0; i < n; i++) {
      q_.push_back(l[i]);
      q_.push_back(r[i]);
    }
    while (q_.size() > kMax * 2) {
      q_.pop_front();
      q_.pop_front();
    }
  }

  void clear() {
    std::lock_guard<std::mutex> g(m_);
    q_.clear();
    underruns = 0;
  }

  // Pops n stereo frames (interleaved). Pads with silence if short.
  void pop(float* out, int n) {
    std::lock_guard<std::mutex> g(m_);
    bool shortfall = false;
    for (int i = 0; i < n * 2; i++) {
      if (q_.empty()) {
        out[i] = 0.f;
        shortfall = true;
      } else {
        out[i] = q_.front();
        q_.pop_front();
      }
    }
    if (shortfall) underruns++;
  }

 private:
  static constexpr size_t kMax = kAudioRate / 4;
  std::mutex m_;
  std::deque<float> q_;
};

// A copy of a mix's sound for a sound device that runs on its own clock, such as a screen's HDMI sound. The mix
// writes and the device reads. The reader plays very slightly faster or slower (at most 0.5 %, which cannot be heard)
// to keep about `targetMs` queued, so the two clocks never drift apart.
class AudioTap {
 public:
  explicit AudioTap(int targetMs = 40) : target_(kAudioRate * targetMs / 1000) {}

  void push(const float* l, const float* r, int n) {
    std::lock_guard<std::mutex> g(m_);
    for (int i = 0; i < n; i++) {
      q_.push_back(l[i]);
      q_.push_back(r[i]);
    }
    while (q_.size() > (size_t)kAudioRate) {  // more than half a second: nobody is reading, drop the oldest
      q_.pop_front();
      q_.pop_front();
    }
  }

  // n stereo frames, interleaved, at kAudioRate.
  void read(float* out, int n) {
    std::lock_guard<std::mutex> g(m_);
    size_t fill = q_.size() / 2;
    if (!primed_) {  // after a start or running dry: wait until the target amount is queued
      if (fill < (size_t)target_) {
        std::fill(out, out + 2 * n, 0.f);
        return;
      }
      primed_ = true;
      pos_ = 0;
      avg_ = (double)fill;
    }
    if (fill > (size_t)target_ * 3) {  // far too much queued (the device started late): skip to the target
      q_.erase(q_.begin(), q_.begin() + (fill - target_) * 2);
      fill = target_;
      pos_ = 0;
      avg_ = (double)fill;
    }
    // Steer on the level averaged over about a second: the mix delivers a video frame's worth of sound at a time,
    // so the momentary level jumps up and down, and following that would make the pitch wobble.
    avg_ += ((double)fill - avg_) * 0.01;
    const double err = (avg_ - target_) / target_;
    const double ratio = 1.0 + std::clamp(err * 0.02, -0.005, 0.005);
    for (int k = 0; k < n; k++) {
      const size_t i = (size_t)pos_;
      if (i + 1 >= q_.size() / 2) {  // ran dry: silence until it fills up again
        std::fill(out + 2 * k, out + 2 * n, 0.f);
        primed_ = false;
        break;
      }
      const float t = (float)(pos_ - (double)i);
      out[2 * k] = q_[2 * i] + (q_[2 * i + 2] - q_[2 * i]) * t;
      out[2 * k + 1] = q_[2 * i + 1] + (q_[2 * i + 3] - q_[2 * i + 1]) * t;
      pos_ += ratio;
    }
    const size_t used = std::min((size_t)pos_, q_.size() / 2);
    q_.erase(q_.begin(), q_.begin() + used * 2);
    pos_ = primed_ ? pos_ - (double)used : 0;
  }

 private:
  std::mutex m_;
  std::deque<float> q_;
  int target_;
  bool primed_ = false;
  double pos_ = 0;
  double avg_ = 0;

 public:
  size_t queued() {  // stereo frames waiting (for tests)
    std::lock_guard<std::mutex> g(m_);
    return q_.size() / 2;
  }
};
