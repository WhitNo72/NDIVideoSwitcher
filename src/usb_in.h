#pragma once
// USB camera input (webcams, HDMI-to-USB capture dongles, Elgato Cam Link, PTZ cameras over USB, ...), read with
// Windows Media Foundation. The camera's picture is converted to a BGRA frame and given to an input slot like any
// other source. Sound is not part of this: the input can take a sound device of its own (see AudioCapture).
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common.h"
#include "stream.h"  // StreamStatus

struct UsbCamFormat {
  int w = 0, h = 0;
  double fps = 0;
  std::string codec;  // MJPG, YUY2, NV12, ... (informational)
};

struct UsbCamInfo {
  std::string id;    // symbolic link (stable for a device on a given USB port)
  std::string name;  // friendly name
  std::vector<UsbCamFormat> formats;  // what the camera offers, best first
};

// Cameras connected now (cached for two seconds; each camera's formats are read once).
std::vector<UsbCamInfo> usbCameras();

struct UsbCamSettings {
  std::string id, name;  // camera; found by id, then by name
  int w = 0, h = 0;      // 0 = automatic (the largest format up to 1920 x 1080, at its highest frame rate)
  double fps = 0;        // 0 = the highest the camera offers at that size
  bool mirror = false;   // flip the picture left to right
};

class UsbCamReceiver {
 public:
  using VideoFn = std::function<void(FramePtr)>;
  explicit UsbCamReceiver(VideoFn onVideo);
  ~UsbCamReceiver();
  bool start(const UsbCamSettings& s, std::string& error);  // returns at once; opens the camera in the background
  void stop();
  void setMirror(bool on);  // takes effect from the next frame
  StreamStatus status();  // state: idle | waiting | live | error
  std::string format();   // what the camera is running at, e.g. "1920 x 1080, 30 fps MJPG"

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
