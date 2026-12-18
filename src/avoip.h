#pragma once
// EasyAVoIP: low-latency H.265 video and sound over the network (the EasyAVOIP project, protocol 1.0). The switcher is
//   - a sender with one source for each mix ("mix-1"...),
//   - a receiver with one output for each input ("input-1"...), so any EasyAVoIP controller can patch to it, and
//   - a controller, behind the Patching page, that patches every sender and receiver on the network.
// Without EASYAVOIP_DIR at build time available() is false and everything else does nothing.
#include <cstdint>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

#include "common.h"

class GpuTap;

struct AvoipHooks {  // what the switcher does for it; slots are 0-based. None is called with a lock held.
  std::function<void(int slot, FramePtr)> video;
  std::function<void(int slot, const float* interleaved, int frames, int channels)> audio;  // 48 kHz
  std::function<void(int slot)> clear;                            // the input has no picture any more
  std::function<void(int slot)> takeOver;                         // stop the input's NDI, USB, stream or Spout source
  std::function<std::string(int slot)> usedBy;                    // "NDI" and so on, or "" if nothing else uses it
  std::function<std::string(int slot)> label;
  std::function<void(int slot, int delayMs, bool muted)> sound;   // set from a controller
  std::function<void()> save;                                     // settings changed: saveJson() has news
};

class Avoip {
 public:
  static bool available();
  // ip: the network adapter to use, by its address; "" = the system's choice.
  Avoip(const std::string& ip, const std::string& version, AvoipHooks hooks);
  ~Avoip();  // stops
  void load(const nlohmann::json& saved);  // before start()
  nlohmann::json saveJson();
  void start();

  // Mixes (0-based)
  std::shared_ptr<GpuTap> mixStart(int m, const Format& f);  // the compositor's pictures of the mix go into the tap
  void mixStop(int m);                                       // it restarts, perhaps in another format
  void mixAudio(int m, const float* l, const float* r, int n, int64_t ns);  // ns: the first sample, steady_clock
  // {"on":true|false|"toggle", "bitrateKbps" (0 = automatic), "multicast"}: any subset
  bool setMix(int m, const nlohmann::json& j, std::string& err);
  nlohmann::json mixJson(int m);

  // Inputs (0-based)
  // {"action":"start"|"stop", "senderId", "sourceId", "transport":"auto"|"unicast"|"multicast", "alpha"}: any subset
  bool setInput(int slot, const nlohmann::json& j, std::string& err);
  void release(int slot);  // another kind of source takes the input; returns when nothing more arrives from here
  bool active(int slot);
  nlohmann::json inputJson(int slot);
  void soundChanged(int slot, int delayMs, bool muted);  // on the switcher's side, to show in controllers

  nlohmann::json stateJson();  // the sources on the network and how this device is doing
  // The Patching page's API: `path` is what follows /api/avoip/. Returns the HTTP status.
  int api(const std::string& method, const std::string& path, const std::string& body, std::string& reply);

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};
