#pragma once
// Everything needed to decide HOW to stream a mix with ffmpeg, kept free of Windows and thread code so it can be
// unit-tested on its own: the settings, their validation, the ffmpeg command line, and reading ffmpeg's messages.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

#include "common.h"

struct StreamSettings {
  std::string url;               // rtmp://..., rtmps://... or srt://...
  std::string key;               // stream key, put on the end of an rtmp(s) address (secret: never shown again)
  int bitrateKbps = 4500;
  int height = 0;                // 0 = same size as the mix, otherwise scale the stream to this height
  std::string encoder = "x264";  // x264 (CPU) | nvenc (NVIDIA) | qsv (Intel) | amf (AMD)
  int keyintSec = 2;             // keyframe interval; YouTube/Twitch want 2 seconds
  int audioKbps = 128;
  std::string file;              // record to this file (.mp4, .mov or .mkv) instead of streaming to `url`
};

inline bool isRecording(const StreamSettings& s) { return !s.file.empty(); }

inline std::string trimStr(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace((unsigned char)s[a])) a++;
  while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
  return s.substr(a, b - a);
}
inline std::string lowerStr(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return s;
}
inline bool startsWithNoCase(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() && lowerStr(s.substr(0, prefix.size())) == prefix;
}
inline bool endsWithNoCase(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && lowerStr(s.substr(s.size() - suffix.size())) == suffix;
}
inline bool isRtmpUrl(const std::string& u) { return startsWithNoCase(u, "rtmp://") || startsWithNoCase(u, "rtmps://"); }
inline bool isSrtUrl(const std::string& u) { return startsWithNoCase(u, "srt://"); }

// The address ffmpeg publishes to. For rtmp(s) the stream key goes on the end of the address.
inline std::string streamTarget(const StreamSettings& s) {
  std::string u = trimStr(s.url);
  std::string k = trimStr(s.key);
  if (isRtmpUrl(u) && !k.empty()) {
    while (!u.empty() && u.back() == '/') u.pop_back();
    while (!k.empty() && k.front() == '/') k.erase(k.begin());
    u += "/" + k;
  }
  return u;
}

// "" if the settings can be used, otherwise a sentence for the user.
inline std::string validateStream(const StreamSettings& s, const Format& f) {
  if (isRecording(s)) {
    if (!endsWithNoCase(s.file, ".mp4") && !endsWithNoCase(s.file, ".mov") && !endsWithNoCase(s.file, ".mkv"))
      return "The recording must be an .mp4, .mov or .mkv file.";
    if (s.file.find_first_of("\"\r\n") != std::string::npos) return "The recording folder must not contain quotes.";
    if (s.bitrateKbps < 1000 || s.bitrateKbps > 150000) return "The recording bitrate must be between 1000 and 150000 kbit/s.";
  } else {
    const std::string u = trimStr(s.url);
    if (u.empty()) return "Enter the stream address (rtmp://, rtmps:// or srt://).";
    if (!isRtmpUrl(u) && !isSrtUrl(u)) return "The address must start with rtmp://, rtmps:// or srt://.";
    if (u.find_first_of(" \t\r\n\"") != std::string::npos) return "The address must not contain spaces or quotes.";
    if (trimStr(s.key).find_first_of(" \t\r\n\"") != std::string::npos) return "The stream key must not contain spaces or quotes.";
    if (s.bitrateKbps < 300 || s.bitrateKbps > 50000) return "The bitrate must be between 300 and 50000 kbit/s.";
  }
  if (s.keyintSec < 1 || s.keyintSec > 10) return "The keyframe interval must be between 1 and 10 seconds.";
  if (s.audioKbps < 64 || s.audioKbps > 320) return "The audio bitrate must be between 64 and 320 kbit/s.";
  if (s.encoder != "x264" && s.encoder != "nvenc" && s.encoder != "qsv" && s.encoder != "amf")
    return "The encoder must be x264, nvenc, qsv or amf.";
  if (s.height != 0 && (s.height < 144 || s.height > f.h || (s.height % 2) != 0))
    return "The stream height must be 0 (same as the mix) or an even number from 144 up to the mix height.";
  return "";
}

// Size of the stream (even numbers, as 4:2:0 video needs).
inline void streamOutputSize(const StreamSettings& s, const Format& f, int& w, int& h) {
  h = s.height > 0 ? s.height : f.h;
  w = (int)std::lround((double)f.w * h / f.h);
  w += w & 1;
  h += h & 1;
}

inline std::string frameRateText(const Format& f) { return std::to_string(f.fpsN) + "/" + std::to_string(f.fpsD); }

// ffmpeg arguments (without the program name). The mix's picture arrives as raw BGRA frames on `videoPipe` and its
// sound as raw 48 kHz stereo float samples on `audioPipe`; both are timestamped when they arrive, and ffmpeg
// keeps a constant frame rate and a gap-free audio track from that.
inline std::vector<std::string> buildFfmpegArgs(const StreamSettings& s, const Format& f, const std::string& videoPipe,
                                                const std::string& audioPipe, std::string* error) {
  const std::string bad = validateStream(s, f);
  if (!bad.empty()) {
    if (error) *error = bad;
    return {};
  }
  if (error) error->clear();
  int ow, oh;
  streamOutputSize(s, f, ow, oh);
  const double fps = (double)f.fpsN / f.fpsD;
  const int gop = std::max(1, (int)std::lround(s.keyintSec * fps));
  const std::string b = std::to_string(s.bitrateKbps) + "k", buf = std::to_string(s.bitrateKbps * 2) + "k",
                    g = std::to_string(gop);

  std::vector<std::string> a;
  auto add = [&](std::initializer_list<const char*> l) {
    for (const char* p : l) a.push_back(p);
  };
  add({"-hide_banner", "-nostdin", "-loglevel", "warning", "-stats", "-stats_period", "2"});
  // inputs
  add({"-fflags", "nobuffer", "-probesize", "32", "-analyzeduration", "0", "-f", "rawvideo", "-pix_fmt", "bgra"});
  a.push_back("-video_size");
  a.push_back(std::to_string(f.w) + "x" + std::to_string(f.h));
  a.push_back("-framerate");
  a.push_back(frameRateText(f));
  add({"-use_wallclock_as_timestamps", "1", "-i"});
  a.push_back(videoPipe);
  add({"-fflags", "nobuffer", "-probesize", "32", "-analyzeduration", "0", "-f", "f32le", "-ar", "48000", "-ac", "2",
       "-use_wallclock_as_timestamps", "1", "-i"});
  a.push_back(audioPipe);
  add({"-map", "0:v:0", "-map", "1:a:0"});
  // picture: scale to the stream size, Rec.709 colours, 4:2:0, constant frame rate
  a.push_back("-vf");
  a.push_back("scale=" + std::to_string(ow) + ":" + std::to_string(oh) + ":flags=bicubic:out_color_matrix=bt709,format=" +
              std::string(s.encoder == "qsv" ? "nv12" : "yuv420p"));
  add({"-fps_mode", "cfr", "-r"});
  a.push_back(frameRateText(f));
  if (s.encoder == "x264") {
    add({"-c:v", "libx264", "-preset", "veryfast", "-profile:v", "high"});
    if (!isRecording(s)) add({"-tune", "zerolatency"});  // a recording can use x264's look-ahead for better quality
    a.insert(a.end(), {"-b:v", b, "-maxrate", b, "-bufsize", buf, "-g", g, "-keyint_min", g});
    add({"-sc_threshold", "0"});
  } else if (s.encoder == "nvenc") {
    add({"-c:v", "h264_nvenc", "-preset", "p4", "-tune", "ll", "-rc", "cbr", "-profile:v", "high", "-bf", "0"});
    a.insert(a.end(), {"-b:v", b, "-maxrate", b, "-bufsize", buf, "-g", g});
  } else if (s.encoder == "qsv") {
    add({"-c:v", "h264_qsv", "-preset", "veryfast", "-profile:v", "high", "-bf", "0", "-look_ahead", "0"});
    a.insert(a.end(), {"-b:v", b, "-maxrate", b, "-bufsize", buf, "-g", g});
  } else {  // amf
    add({"-c:v", "h264_amf", "-usage", "lowlatency", "-rc", "cbr"});
    a.insert(a.end(), {"-b:v", b, "-maxrate", b, "-bufsize", buf, "-g", g});
  }
  add({"-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709"});
  // sound: AAC, with gaps filled so it never drifts from the picture
  add({"-af", "aresample=async=1:first_pts=0", "-c:a", "aac"});
  a.insert(a.end(), {"-b:a", std::to_string(s.audioKbps) + "k"});
  add({"-ar", "48000", "-ac", "2"});
  // output
  if (isRecording(s)) {
    if (endsWithNoCase(s.file, ".mkv")) {
      add({"-f", "matroska"});
    } else {  // fragmented MP4 / MOV: a recording that is cut off (crash, power loss) still plays up to that point
      add({"-f", endsWithNoCase(s.file, ".mov") ? "mov" : "mp4", "-movflags", "+frag_keyframe+empty_moov+default_base_moof"});
    }
    add({"-n"});  // never overwrite an existing file
    a.push_back(s.file);
    return a;
  }
  if (isSrtUrl(trimStr(s.url))) {
    add({"-f", "mpegts"});
  } else {
    add({"-f", "flv", "-flvflags", "no_duration_filesize"});
  }
  a.push_back(streamTarget(s));
  return a;
}

// Quote one argument the way Windows' CreateProcess / CommandLineToArgvW expects.
inline std::string quoteArg(const std::string& arg) {
  if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) return arg;
  std::string q = "\"";
  size_t backslashes = 0;
  for (char c : arg) {
    if (c == '\\') {
      backslashes++;
    } else if (c == '"') {
      q.append(backslashes * 2 + 1, '\\');
      q.push_back('"');
      backslashes = 0;
    } else {
      q.append(backslashes, '\\');
      backslashes = 0;
      q.push_back(c);
    }
  }
  q.append(backslashes * 2, '\\');
  q.push_back('"');
  return q;
}
inline std::string joinCommand(const std::string& exe, const std::vector<std::string>& args) {
  std::string cmd = quoteArg(exe);
  for (const auto& a : args) cmd += " " + quoteArg(a);
  return cmd;
}

// ---- reading ffmpeg's messages
// Hide the stream key if ffmpeg repeats the address in a message.
inline std::string maskSecret(std::string line, const std::string& secret) {
  const std::string s = trimStr(secret);
  if (s.size() < 4) return line;
  for (size_t pos = line.find(s); pos != std::string::npos; pos = line.find(s, pos + 4)) line.replace(pos, s.size(), "****");
  return line;
}
// "frame=  120 fps= 30 q=26.0 size=  1536kB time=00:00:04.00 bitrate=3145.7kbits/s speed=1x" -> 3145.7, or -1
inline double parseKbps(const std::string& line) {
  const size_t p = line.find("bitrate=");
  if (p == std::string::npos) return -1;
  size_t i = p + 8;
  while (i < line.size() && line[i] == ' ') i++;
  size_t j = i;
  while (j < line.size() && (std::isdigit((unsigned char)line[j]) || line[j] == '.')) j++;
  if (j == i) return -1;  // "N/A"
  return std::atof(line.substr(i, j - i).c_str());
}
inline bool isStatsLine(const std::string& line) { return line.find("frame=") != std::string::npos && line.find("fps=") != std::string::npos; }
inline bool looksLikeError(const std::string& line) {
  static const char* words[] = {"error", "failed", "refused", "unable", "invalid", "no such", "cannot", "denied", "could not",
                                "unknown encoder", "server returned", "timed out", "connection reset", "broken pipe"};
  const std::string l = lowerStr(line);
  for (const char* w : words)
    if (l.find(w) != std::string::npos) return true;
  return false;
}
