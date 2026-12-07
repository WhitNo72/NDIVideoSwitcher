#pragma once
// External audio inputs: capture from a Windows sound device (WASAPI shared mode). Works with anything that
// shows up as a recording device in Windows: Dante Virtual Soundcard (in WDM mode), Dante AVIO / USB
// interfaces, a desk's USB audio, line-in. Any one channel or pair of the device is taken and written,
// at the device's own sample rate, into an AudioRing; the mix threads resample and drift-correct it like
// any other source.
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "audio.h"
#include "stream.h"  // StreamStatus

struct AudioDeviceInfo {
  std::string id;    // Windows endpoint id (stable for a device)
  std::string name;  // friendly name, as in Windows' Sound settings
  int channels = 0;  // channels of the shared-mode format
  int rate = 0;      // sample rate of the shared-mode format
};

// Active recording devices (cached for two seconds).
std::vector<AudioDeviceInfo> audioCaptureDevices();
// Active playback devices, such as speakers and the HDMI / DisplayPort sound of screens (cached for two seconds).
std::vector<AudioDeviceInfo> audioRenderDevices();

// Plays an AudioTap (stereo, 48 kHz) on a Windows playback device, in shared mode: Windows converts the rate and
// channel count to the device's. Opens the device in the background, finds it by id and then by name, and reopens
// it if it goes away (a screen switched off or unplugged).
class AudioRender {
 public:
  AudioRender(const std::string& id, const std::string& name, std::shared_ptr<AudioTap> tap);
  ~AudioRender();
  StreamStatus status();  // state: waiting | live | error

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

class AudioCapture {
 public:
  explicit AudioCapture(AudioRing& ring);
  ~AudioCapture();
  // Opens the device in the background and keeps reopening it if it goes away. The device is looked up by
  // id, then by name (so a device that was unplugged and given a new id is still found).
  // chL / chR: 0-based channels for the left and right side (equal for a mono source).
  void start(const std::string& id, const std::string& name, int chL, int chR);
  void stop();
  void setChannels(int chL, int chR);  // takes effect at once
  StreamStatus status();               // state: idle | waiting | live | error
  int deviceChannels() const { return devCh_; }
  int deviceRate() const { return devRate_; }

 private:
  void loop();
  AudioRing& ring_;
  std::string id_, name_;
  std::atomic<int> chL_{0}, chR_{1};
  std::atomic<int> devCh_{0}, devRate_{0};
  std::atomic<bool> stop_{false};
  struct Impl;
  std::unique_ptr<Impl> p_;
};
