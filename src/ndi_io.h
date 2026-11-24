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
  NdiFinder();
  ~NdiFinder();
  std::vector<std::string> sources();

 private:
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
  std::thread t_;
};

// Publishes video + audio as an NDI source.
class NdiSender {
 public:
  NdiSender(const std::string& name, const Format& fmt);
  ~NdiSender();
  void send(const Frame& f);
  void sendAudio(const float* l, const float* r, int n);

 private:
  NDIlib_send_instance_t s_ = nullptr;
  Format fmt_;
  std::string name_;
  std::vector<float> abuf_;
};
