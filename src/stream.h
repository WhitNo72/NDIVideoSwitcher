#pragma once
// RTMP / SRT streaming through ffmpeg.
//   StreamOut  sends one mix's picture and sound to a server (YouTube, Twitch, Facebook, nginx, ...).
//   StreamIn   receives a stream (listening for a publisher on this PC, or pulling from a server) and hands the
//              decoded frames and audio to the callbacks (the switcher gives them to an input slot).
// ffmpeg does the encoding and decoding; the app and ffmpeg exchange raw frames over loopback TCP.
#include <functional>
#include <memory>
#include <string>

#include "common.h"
#include "stream_args.h"
#include "stream_in_args.h"

struct StreamStatus {
  std::string state = "idle";  // idle | starting | live | waiting | error
  std::string error;           // last problem, with any stream key hidden
  double kbps = 0;             // StreamOut: current output bitrate
};

// Full path of ffmpeg: `hint` if it exists, else next to the program, else on the PATH. "" when not found.
std::string locateFfmpeg(const std::string& hint);

class StreamOut {
 public:
  explicit StreamOut(std::string ffmpegPath);
  ~StreamOut();
  // `f` is the mix's format; every frame passed to pushVideo must have that size.
  bool start(const StreamSettings& s, const Format& f, std::string& error);
  void stop();
  bool running();  // started and ffmpeg is still alive
  void pushVideo(FramePtr f);  // never blocks: if ffmpeg is behind, older pending frames are dropped
  void pushAudio(const float* l, const float* r, int n);
  StreamStatus status();

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

class StreamIn {
 public:
  using VideoFn = std::function<void(FramePtr)>;
  using AudioFn = std::function<void(const float* l, const float* r, int n)>;
  StreamIn(std::string ffmpegPath, VideoFn onVideo, AudioFn onAudio);
  ~StreamIn();
  bool start(const StreamInSettings& s, std::string& error);  // returns at once; connects in the background
  void stop();
  StreamStatus status();

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
