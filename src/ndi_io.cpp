#include "ndi_io.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "winperf.h"

static long long nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------- finder
NdiFinder::NdiFinder(const std::string& extraIps, const std::string& groups) : extraIps_(extraIps), groups_(groups) {
  NDIlib_find_create_t cfg;
  cfg.show_local_sources = true;
  if (!groups_.empty()) cfg.p_groups = groups_.c_str();
  if (!extraIps_.empty()) cfg.p_extra_ips = extraIps_.c_str();
  f_ = NDIlib_find_create_v2(&cfg);
  t_ = std::thread([this] {
    while (run_) {
      NDIlib_find_wait_for_sources(f_, 1000);
      uint32_t n = 0;
      const NDIlib_source_t* s = NDIlib_find_get_current_sources(f_, &n);
      std::vector<std::string> v;
      for (uint32_t i = 0; i < n; i++) v.emplace_back(s[i].p_ndi_name);
      std::lock_guard<std::mutex> l(m_);
      names_ = std::move(v);
    }
  });
}

NdiFinder::~NdiFinder() {
  run_ = false;
  if (t_.joinable()) t_.join();
  if (f_) NDIlib_find_destroy(f_);
}

std::vector<std::string> NdiFinder::sources() {
  std::lock_guard<std::mutex> l(m_);
  return names_;
}

// -------------------------------------------------------------- receiver
// Picks channels / downmixes to a stereo pair and stores it at the source's own
// sample rate. The ring's reader does the rate conversion and drift correction.
// mode: 0 = auto (mono is duplicated, 5.1/7.1 is downmixed), 1 = channel 1,
// 2 = channel 2, 3 = channels 3-4, 4 = channels 5-6, 5 = channels 7-8.
static void pushAudio(AudioRing& ring, const NDIlib_audio_frame_v2_t& a, int mode) {
  const int n = a.no_samples, c = a.no_channels;
  if (n <= 0 || c <= 0 || a.sample_rate <= 0 || !a.p_data) return;
  const size_t stride = (size_t)a.channel_stride_in_bytes / sizeof(float);
  auto ch = [&](int i) -> const float* { return i < c ? a.p_data + (size_t)i * stride : nullptr; };
  static thread_local std::vector<float> L, R;
  L.assign((size_t)n, 0.f);
  R.assign((size_t)n, 0.f);
  auto add = [&](std::vector<float>& d, const float* s, float g) {
    if (!s) return;
    for (int i = 0; i < n; i++) d[i] += s[i] * g;
  };
  if (mode == 0) {
    if (c == 1) {
      add(L, ch(0), 1.f);
      add(R, ch(0), 1.f);
    } else if (c == 2) {
      add(L, ch(0), 1.f);
      add(R, ch(1), 1.f);
    } else {  // L R C LFE Ls Rs (Lb Rb) -> stereo; LFE dropped; scaled for headroom
      const float k = 0.707f, norm = 1.f / (1.f + 2.f * k);
      add(L, ch(0), norm);
      add(R, ch(1), norm);
      add(L, ch(2), k * norm);
      add(R, ch(2), k * norm);
      add(L, ch(4), k * norm);
      add(R, ch(5), k * norm);
      add(L, ch(6), k * norm);
      add(R, ch(7), k * norm);
    }
  } else if (mode == 1) {
    add(L, ch(0), 1.f);
    add(R, ch(0), 1.f);
  } else if (mode == 2) {
    const float* s = ch(1) ? ch(1) : ch(0);
    add(L, s, 1.f);
    add(R, s, 1.f);
  } else {
    const int p = (mode - 2) * 2;
    add(L, ch(p), 1.f);
    add(R, ch(p + 1) ? ch(p + 1) : ch(p), 1.f);
  }
  ring.write(L.data(), R.data(), n, a.sample_rate);
}

NdiReceiver::NdiReceiver() { t_ = std::thread([this] { loop(); }); }

NdiReceiver::~NdiReceiver() {
  run_ = false;
  if (t_.joinable()) t_.join();
}

void NdiReceiver::connect(const std::string& source) {
  std::lock_guard<std::mutex> l(m_);
  want_ = source;
}

FramePtr NdiReceiver::latest() {
  std::lock_guard<std::mutex> l(m_);
  return last_;
}

void NdiReceiver::feedVideo(FramePtr f) {
  {
    std::lock_guard<std::mutex> l(m_);
    last_ = std::move(f);
  }
  lastMs_ = nowMs();
}

void NdiReceiver::feedAudio(const float* s, int n, int ch, int rate) {
  if (n <= 0 || ch <= 0) return;
  static thread_local std::vector<float> planar;  // as NDI gives it, so the channel choice works the same way
  planar.resize((size_t)n * ch);
  for (int c = 0; c < ch; c++)
    for (int i = 0; i < n; i++) planar[(size_t)c * n + i] = s[(size_t)i * ch + c];
  NDIlib_audio_frame_v2_t a;
  a.sample_rate = rate;
  a.no_channels = ch;
  a.no_samples = n;
  a.p_data = planar.data();
  a.channel_stride_in_bytes = n * (int)sizeof(float);
  pushAudio(audio_, a, chan_.load());
}

void NdiReceiver::clear() {
  std::lock_guard<std::mutex> l(m_);
  last_.reset();
  lastMs_ = 0;
}

bool NdiReceiver::connected() {
  long long t = lastMs_;
  return t > 0 && nowMs() - t < 2000;
}

void NdiReceiver::loop() {
  winperf::RtScope rt("Playback");
  NDIlib_recv_instance_t rx = nullptr;
  std::string cur;
  while (run_) {
    std::string want;
    {
      std::lock_guard<std::mutex> l(m_);
      want = want_;
    }
    if (want != cur) {
      if (rx) {
        NDIlib_recv_destroy(rx);
        rx = nullptr;
      }
      {
        std::lock_guard<std::mutex> l(m_);
        last_.reset();
      }
      lastMs_ = 0;
      cur = want;
      if (!cur.empty()) {
        NDIlib_recv_create_v3_t c;
        c.source_to_connect_to.p_ndi_name = cur.c_str();
        c.color_format = NDIlib_recv_color_format_BGRX_BGRA;  // BGRA when the sender has alpha
        c.bandwidth = NDIlib_recv_bandwidth_highest;
        c.allow_video_fields = false;
        c.p_ndi_recv_name = "EasySwitcher";
        rx = NDIlib_recv_create_v3(&c);
      }
    }
    if (!rx) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }

    NDIlib_video_frame_v2_t v;
    NDIlib_audio_frame_v2_t a;
    switch (NDIlib_recv_capture_v2(rx, &v, &a, nullptr, 100)) {
      case NDIlib_frame_type_video: {
        auto f = pool_.acquire(v.xres, v.yres);  // recycled buffer: no allocation, no zero fill
        f->alpha = (v.FourCC == NDIlib_FourCC_video_type_BGRA);
        const size_t row = (size_t)v.xres * 4;
        if ((size_t)v.line_stride_in_bytes == row) {
          std::memcpy(f->px.data(), v.p_data, row * (size_t)v.yres);  // tightly packed: one copy
        } else {
          for (int y = 0; y < v.yres; y++)
            std::memcpy(f->px.data() + (size_t)y * row, v.p_data + (size_t)y * v.line_stride_in_bytes, row);
        }
        NDIlib_recv_free_video_v2(rx, &v);
        {
          std::lock_guard<std::mutex> l(m_);
          last_ = std::move(f);
        }
        lastMs_ = nowMs();
        break;
      }
      case NDIlib_frame_type_audio:
        pushAudio(audio_, a, chan_.load());
        NDIlib_recv_free_audio_v2(rx, &a);
        break;
      default:
        break;
    }
  }
  if (rx) NDIlib_recv_destroy(rx);
}

// ---------------------------------------------------------------- sender
NdiSender::NdiSender(const std::string& name, const Format& fmt) : fmt_(fmt), name_(name) {
  NDIlib_send_create_t d;
  d.p_ndi_name = name_.c_str();
  d.clock_video = false;  // the mix thread (card or timer) paces output
  d.clock_audio = false;
  s_ = NDIlib_send_create(&d);
}

NdiSender::~NdiSender() {
  if (s_) {
    NDIlib_send_send_video_async_v2(s_, nullptr);  // flush: NDI lets go of the held frame
    NDIlib_send_destroy(s_);
  }
}

bool NdiSender::watched() { return s_ && NDIlib_send_get_no_connections(s_, 0) > 0; }

void NdiSender::send(FramePtr fp) {
  if (!s_ || !fp) return;
  const Frame& f = *fp;
  NDIlib_video_frame_v2_t v;
  v.xres = f.w;
  v.yres = f.h;
  v.FourCC = NDIlib_FourCC_video_type_BGRA;
  v.frame_rate_N = fmt_.fpsN;
  v.frame_rate_D = fmt_.fpsD;
  v.picture_aspect_ratio = (float)f.w / (float)f.h;
  v.frame_format_type = NDIlib_frame_format_type_progressive;
  v.line_stride_in_bytes = f.w * 4;
  v.p_data = const_cast<uint8_t*>(f.px.data());
  NDIlib_send_send_video_async_v2(s_, &v);  // returns at once; the buffer must stay valid until the next call
  held_ = std::move(fp);                    // releases the previous frame, which NDI has now finished with
}

void NdiSender::sendAudio(const float* l, const float* r, int n) {
  if (!s_ || n <= 0) return;
  abuf_.resize((size_t)n * 2);
  std::memcpy(abuf_.data(), l, (size_t)n * sizeof(float));
  std::memcpy(abuf_.data() + n, r, (size_t)n * sizeof(float));
  NDIlib_audio_frame_v2_t a;
  a.sample_rate = kAudioRate;
  a.no_channels = 2;
  a.no_samples = n;
  a.p_data = abuf_.data();
  a.channel_stride_in_bytes = n * (int)sizeof(float);
  NDIlib_send_send_audio_v2(s_, &a);
}
