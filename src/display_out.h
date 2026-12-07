#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

#include "audio.h"
#include "audio_in.h"
#include "common.h"

// A screen connected to this PC (graphics card HDMI / DisplayPort / DVI output, or a laptop's own screen).
struct MonitorInfo {
  std::string id;      // the monitor's device path: stays the same across restarts and other screens changing
  std::string device;  // Windows' name for the output, e.g. \\.\DISPLAY2
  std::string name;    // the monitor's own name, e.g. "DELL U2419H"
  int number = 0;      // the n of \\.\DISPLAYn
  int x = 0, y = 0, w = 0, h = 0;  // position and size on the desktop, in physical pixels
  int hz = 0;                      // refresh rate
  bool primary = false;            // the main screen (taskbar, desktop icons)
  float scale = 1.f;               // Windows display scaling (1.25 = 125 %)
};
std::vector<MonitorInfo> listMonitors();

class MixWindow;
class BrowserWindow;

// Shows mixes and the multiview on the screens of this PC. Each screen shows one thing:
//   "mix:N"     mix N, full screen, drawn by the graphics card (letterboxed if the shapes differ)
//   "multiview" the multiview page in Edge or Chrome, full screen (kiosk mode)
//   ""          nothing
// The choices are kept per screen (by its device path), so they come back when the program starts again and when a
// screen is plugged back in. Closing a screen's output on the screen itself (Alt+F4) sets it to nothing.
// A screen showing a mix can also play the mix's sound on a playback device, normally the screen's own HDMI /
// DisplayPort sound, which is chosen by itself (by name) the first time a mix is put on the screen.
class DisplayManager {
 public:
  // mixFrame(m0): the latest frame of mix m0 (0-based), or null. multiviewUrl is opened for "multiview", with a
  // browser profile per screen under profileDir. saved is what saveJson() returned last time. onChange is called
  // (without locks held) when a choice changes by itself, so the caller can save its settings.
  DisplayManager(std::function<FramePtr(int)> mixFrame, std::function<std::shared_ptr<AudioTap>(int)> mixSound,
                 std::string multiviewUrl, std::string profileDir,
                 const nlohmann::json& saved, std::function<void()> onChange);
  ~DisplayManager();
  // id: a screen id from state(). show: "", "multiview" or "mix:N" (1..kMaxMixes). sound: a playback device id
  // ("" = no sound), or null to leave it (or choose the screen's own sound the first time a mix is shown).
  bool set(const std::string& id, const std::string& show, const std::string* sound, std::string& err);
  void identify();  // shows each screen's number on it for a few seconds
  nlohmann::json state();
  nlohmann::json saveJson();

 private:
  struct Assign {
    std::string id, device, name, show;
    std::string soundId, soundName;  // playback device for a mix's sound, "" = none
    bool soundSet = false;           // the sound was chosen (by the user, or automatically once)
  };
  struct Live {
    std::string show;
    MonitorInfo mon;
    std::unique_ptr<MixWindow> win;
    std::unique_ptr<BrowserWindow> browser;
    std::string soundId;
    std::unique_ptr<AudioRender> sound;
    std::string error;
    std::chrono::steady_clock::time_point started;
    int placeTries = 0;
    bool placed = false;
  };
  void loop();
  const MonitorInfo* match(const std::vector<MonitorInfo>& mons, const Assign& a) const;
  // The playback device that is probably this screen's own sound (its name contains the screen's name), or "".
  static std::string suggestSound(const MonitorInfo& m, const std::vector<AudioDeviceInfo>& devs);

  std::function<FramePtr(int)> mixFrame_;
  std::function<std::shared_ptr<AudioTap>(int)> mixSound_;
  std::string url_, profileDir_, browserExe_;
  std::function<void()> onChange_;
  std::mutex mu_;  // guards assigns_, monitors_, status_
  std::vector<Assign> assigns_;
  std::vector<MonitorInfo> monitors_;
  std::vector<AudioDeviceInfo> sounds_;  // playback devices
  std::map<std::string, std::string> status_;  // by screen id
  std::map<std::string, std::string> soundStatus_;
  std::map<std::string, Live> live_;           // only used by the worker thread
  std::condition_variable cv_;
  bool wake_ = false;
  std::atomic<bool> run_{true};
  std::atomic<bool> identifying_{false};
  std::thread identTh_;
  std::thread th_;
};
