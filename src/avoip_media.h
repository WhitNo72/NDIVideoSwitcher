#pragma once
// EasyAVoIP pictures and sound: a mix encoded to H.265 straight from the graphics card, and a source decoded into an
// input. Both keep nothing waiting: the newest picture always wins. Only built with EasyAVOIP (see avoip.h).
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "easyavoip/sender.h"
#include "easyavoip/subscriber.h"
#include "gpu.h"

// The bitrate used when none is chosen, in kbit/s.
int avoipAutoKbps(const Format& f);
// The H.265 format of a mix; false if no level the protocol allows is enough for it.
bool avoipVideoFormat(const Format& f, int kbps, eav::VideoFormat& out);

// Encodes one mix and gives it to its source in the sender. The encoder is opened when the first receiver arrives.
class MixEncoder {
 public:
  struct Status {
    std::string state;    // "ready" (nobody is watching), "live" or "error"
    std::string error;
    std::string encoder;  // "Intel QuickSync"
    double ms = 0;        // from the mix's tick to the picture handed to the network
    double fps = 0;
  };
  MixEncoder(eav::Sender& sender, std::string sourceId, const Format& f, const eav::VideoFormat& v,
             std::shared_ptr<GpuTap> tap);
  ~MixEncoder();
  void requestKeyframe() { key_ = true; }
  Status status();

 private:
  void run();
  bool session(std::string& err);  // true when stopped
  eav::Sender& sender_;
  const std::string id_;
  const Format fmt_;
  const eav::VideoFormat video_;
  const std::shared_ptr<GpuTap> tap_;
  std::atomic<bool> stop_{false}, key_{false};
  std::mutex m_;
  Status st_;
  std::thread t_;
};

// Plays a route into one input: subscribes, decodes on the graphics card and hands over BGRA frames.
class AvoipInput {
 public:
  struct Config {
    std::string receiverId, outputId;
    std::shared_ptr<eav::Browser> browser;
    uint32_t interfaceAddr = 0;
    std::function<std::string()> receiverName;
    std::function<void(FramePtr)> video;                                   // must return at once
    std::function<void(const float*, size_t frames, int channels)> audio;  // interleaved, 48 kHz
    std::function<void()> changed;  // state() has something new; called from several threads
  };
  struct Want {
    std::optional<eav::Route> route, audioRoute;
    bool alpha = true;  // take the source's alpha, if it has one
    eav::OnLoss onLoss = eav::OnLoss::Hold;
  };
  struct State {
    eav::OutputStatus video, audio;
    bool alpha = false;   // the picture comes with alpha
    std::string decoder;  // "Graphics card" or "Processor"
    double ms = 0;        // from the first packet of a frame to the finished picture
    double fps = 0;
    uint64_t lost = 0, errors = 0;
  };
  explicit AvoipInput(Config c);
  ~AvoipInput();
  // Returns at once. When a route is taken away, nothing of it reaches the input after this returns. When it is
  // replaced, the old picture stays up until the new one is there.
  void follow(const Want& w);
  State state();
  static eav::Accept accept();  // what any input can play

 private:
  struct Unit {
    eav::AccessUnit au;
    uint64_t gen = 0;
    bool alpha = false;
  };
  void control();
  void decoding();
  void sound(uint64_t gen, const float* s, size_t frames, int channels, uint32_t ts, bool gap);
  std::shared_ptr<eav::Subscriber> subscribe(const eav::Route& r, uint64_t gen, bool soundOnly, bool alpha);

  const Config cfg_;
  std::mutex m_;
  std::condition_variable cv_;
  bool quit_ = false, changed_ = false;
  Want want_;
  uint64_t lastGen_ = 0, latestGen_ = 0;     // subscriptions are numbered; the newest one for the picture
  uint64_t activeGen_ = 0, pendingGen_ = 0;  // whose pictures are shown; whose are waited for
  uint64_t soundGen_ = 0;                    // of the separate sound route, or 0
  std::deque<Unit> queue_;
  std::shared_ptr<eav::Subscriber> sub_;
  State st_;
  int frames_ = 0;        // shown since
  int64_t framesAt_ = 0;  // this time

  std::mutex am_;  // sound, one block at a time
  uint64_t aGen_ = 0;
  uint32_t aNext_ = 0;
  std::vector<float> aLast_, aBuf_;
  std::thread control_, decode_;
};
