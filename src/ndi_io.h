#pragma once
#include <Processing.NDI.Lib.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio.h"
#include "common.h"

// Discovers NDI sources on the network (refreshed in the background).
class NdiFinder {
 public:
  // extraIps: comma-separated addresses to ask directly (other subnets, or when automatic discovery is blocked).
  // groups: comma-separated NDI groups to look in; empty = the default group.
  explicit NdiFinder(const std::string& extraIps = "", const std::string& groups = "");
  ~NdiFinder();
  std::vector<std::string> sources();

 private:
  std::string extraIps_, groups_;  // kept alive for the NDI library
  NDIlib_find_instance_t f_ = nullptr;
  std::atomic<bool> run_{true};
  std::mutex m_;
  std::vector<std::string> names_;
  std::thread t_;
};

// Receives one NDI source (video as BGRA + stereo audio) on its own thread.
// connect("") disconnects.
class NdiReceiver {
 public:
  NdiReceiver();
  ~NdiReceiver();
  void connect(const std::string& source);
  FramePtr latest();
  void feedVideo(FramePtr f);  // a picture that did not come from NDI (an RTMP input)
  void feedAudio(const float* interleaved, int frames, int channels, int rate);  // likewise its sound
  void clear();      // no picture any more, after feedVideo
  bool connected();  // got a frame within the last 2 s
  AudioRing& audio() { return audio_; }
  void setChanMode(int m) { chan_ = m; }  // see pushAudio in ndi_io.cpp

 private:
  void loop();
  std::mutex m_;
  std::string want_;
  FramePtr last_;
  std::atomic<long long> lastMs_{0};
  std::atomic<bool> run_{true};
  std::atomic<int> chan_{0};
  AudioRing audio_;
  FramePool pool_{6};
  std::thread t_;
};

// Publishes video + audio as an NDI source.
class NdiSender {
 public:
  NdiSender(const std::string& name, const Format& fmt);
  ~NdiSender();
  // Video is handed to NDI without a copy (async send); the frame is kept alive until the next send.
  bool watched();  // a receiver is connected: without one, no pictures are needed
  void send(FramePtr f);
  void sendAudio(const float* l, const float* r, int n);

 private:
  NDIlib_send_instance_t s_ = nullptr;
  Format fmt_;
  std::string name_;
  std::vector<float> abuf_;
  FramePtr held_;
};
