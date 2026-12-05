#pragma once
// Spout input (Windows GPU texture sharing from other programs: Resolume, TouchDesigner, OBS Spout plugin,
// Unity, Unreal, ...). The sender's picture is read back to a BGRA frame and given to an input slot, like any
// other source. Needs the Spout2 SDK at build time (-DSPOUT_SDK_DIR=...); without it these functions report that
// Spout is not available.
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common.h"
#include "stream.h"  // StreamStatus

struct SpoutSettings {
  std::string name;    // sender to receive
  bool alpha = false;  // the sender's alpha channel is real (for keying); otherwise the picture is opaque
  bool flip = false;   // turn the picture upside down (some senders write it that way up)
};

bool spoutAvailable();                    // built with the Spout SDK
std::vector<std::string> spoutSenders();  // senders running now (cached for a second)

class SpoutReceiver {
 public:
  using VideoFn = std::function<void(FramePtr)>;
  explicit SpoutReceiver(VideoFn onVideo);
  ~SpoutReceiver();
  bool start(const SpoutSettings& s, std::string& error);  // returns at once; connects in the background
  void stop();
  StreamStatus status();  // state: idle | waiting (no such sender) | live | error
  int width();
  int height();

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
