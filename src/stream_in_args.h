#pragma once
// Receiving an RTMP stream: the settings, their validation and the ffmpeg command line. ffmpeg either listens
// for a publisher (OBS, a phone, an encoder pointed at this PC) or pulls from another server. It decodes to raw
// BGRA frames of one fixed size and raw 48 kHz stereo float audio, and sends both back to the app over two
// loopback TCP connections. Kept free of Windows and thread code so it can be tested on its own.
#include <string>
#include <vector>

#include "stream_args.h"

struct StreamInSettings {
  std::string mode = "listen";    // listen: wait for a publisher | pull: connect to a server
  int port = 1935;                // listen: port on this PC
  std::string path = "live/input";  // listen: application/stream name the publisher uses
  std::string url;                // pull: rtmp://..., rtmps://... or srt://...
  int width = 1920, height = 1080;  // decoded picture size (the picture is scaled to fit, with black bars)
  int fps = 30;
  bool audio = true;              // false for a source that has no sound track
  std::string bindIp;             // listen: address to listen on ("" = every adapter); not saved
};

// "" if usable, otherwise a sentence for the user.
inline std::string validateStreamIn(const StreamInSettings& s) {
  if (s.mode != "listen" && s.mode != "pull") return "The mode must be listen or pull.";
  if (s.width < 160 || s.width > 3840 || s.height < 90 || s.height > 2160 || (s.width % 2) || (s.height % 2))
    return "The picture size must be even numbers, from 160x90 up to 3840x2160.";
  if (s.fps < 5 || s.fps > 60) return "The frame rate must be between 5 and 60.";
  if (s.mode == "listen") {
    if (s.port < 1024 || s.port > 65535) return "The port must be between 1024 and 65535.";
    const std::string p = trimStr(s.path);
    if (p.empty() || p.find_first_of(" \t\r\n\"?&#\\") != std::string::npos || p.front() == '/' || p.find("//") != std::string::npos)
      return "The stream path must look like live/name (no spaces, quotes or leading slash).";
    if (p.find('/') == std::string::npos) return "The stream path needs an application and a name, like live/name.";
    return "";
  }
  const std::string u = trimStr(s.url);
  if (u.empty()) return "Enter the address to pull from (rtmp://, rtmps:// or srt://).";
  if (!isRtmpUrl(u) && !isSrtUrl(u)) return "The address must start with rtmp://, rtmps:// or srt://.";
  if (u.find_first_of(" \t\r\n\"") != std::string::npos) return "The address must not contain spaces or quotes.";
  return "";
}

// The address ffmpeg opens as its input.
inline std::string streamInAddress(const StreamInSettings& s) {
  if (s.mode == "listen") return "rtmp://" + (s.bindIp.empty() ? std::string("0.0.0.0") : s.bindIp) + ":" + std::to_string(s.port) + "/" + trimStr(s.path);
  return trimStr(s.url);
}

// Raw bytes in one decoded frame / sample bytes per second, for the reader.
inline size_t streamInFrameBytes(const StreamInSettings& s) { return (size_t)s.width * s.height * 4; }

// ffmpeg arguments (without the program name). `videoAddr` / `audioAddr` are tcp://127.0.0.1:port addresses the
// app is listening on. With audio off, only the video output is created.
inline std::vector<std::string> buildFfmpegInArgs(const StreamInSettings& s, const std::string& videoAddr,
                                                  const std::string& audioAddr, std::string* error) {
  const std::string bad = validateStreamIn(s);
  if (!bad.empty()) {
    if (error) *error = bad;
    return {};
  }
  if (error) error->clear();
  const std::string W = std::to_string(s.width), H = std::to_string(s.height);
  std::vector<std::string> a = {"-hide_banner", "-nostdin", "-loglevel", "warning"};
  if (s.mode == "listen") {
    a.insert(a.end(), {"-listen", "1", "-timeout", "0"});
  }
  // (-fflags nobuffer was tried and starves the video of an RTMP publisher, so it is not used)
  a.insert(a.end(), {"-flags", "low_delay", "-probesize", "1000000", "-analyzeduration", "1000000"});
  a.push_back("-i");
  a.push_back(streamInAddress(s));
  // picture: fit inside the chosen size with black bars, constant frame rate, raw BGRA
  a.insert(a.end(), {"-map", "0:v:0", "-an", "-vf",
                     "scale=" + W + ":" + H + ":force_original_aspect_ratio=decrease:flags=bilinear,pad=" + W + ":" + H +
                         ":(ow-iw)/2:(oh-ih)/2:black,fps=" + std::to_string(s.fps) + ",format=bgra",
                     "-f", "rawvideo", videoAddr});
  if (s.audio)
    a.insert(a.end(), {"-map", "0:a:0", "-vn", "-af", "aresample=48000:async=1", "-ar", "48000", "-ac", "2", "-f", "f32le", audioAddr});
  return a;
}
