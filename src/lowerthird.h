#pragma once
#include <map>
#include <nlohmann/json.hpp>
#include <mutex>
#include <string>
#include <vector>

#include "common.h"

struct LTContent {
  std::string line1 = "Name Surname";
  std::string line2 = "Title / Location";
  uint32_t accent = 0xE5484D;  // RGB
  uint32_t bg = 0x101820;
  uint32_t text = 0xFFFFFF;
  float bgAlpha = 0.85f;
  int marginX = 80;        // pixels at 1920 wide
  int marginBottom = 90;   // pixels at 1080 high
  bool right = false;      // slide in from the right instead of the left
  std::string graphic;     // "" = built-in text strap, otherwise a PNG in the graphics folder
  std::string mode = "strap";  // PNG only: "strap" (slides in, anchored) or "fullscreen" (fades)
};

// What the mixer needs to draw the lower third on the GPU.
struct LTOverlay {
  FramePtr bmp;  // straight-alpha BGRA
  uint64_t version = 0;
  float scale = 1.f;  // bitmap pixels -> output pixels
  bool fullscreen = false;
  bool right = false;
  int marginX = 80, marginBottom = 90;
};

// Renders the built-in two-line strap (stb_truetype) or loads a PNG graphic.
// The mixer composites the result on the GPU with a slide + fade animation.
class LowerThird {
 public:
  LowerThird(const std::string& fontPath, const std::string& boldPath, const std::string& graphicsDir);
  void set(const nlohmann::json& j);  // partial update
  nlohmann::json get();
  // The picture for one output. The text strap is rendered at that output's width (cached per width), so mixes
  // with different resolutions each get a sharp strap.
  LTOverlay snapshot(const Format& fmt);
  int inputSlot() const { return input_; }  // 0 = built-in strap/PNG, 1..nSlots = a video input is the lower third
  std::vector<std::string> graphics();                              // PNG files available
  bool saveGraphic(const std::string& name, const std::string& data);  // upload a PNG
  bool readGraphic(const std::string& name, std::string& data);        // the PNG file, for the web preview

 private:
  bool loadPng(const std::string& name, Frame& out);
  void buildStrap(Frame& out, const Format& fmt);
  std::string graphicsDir_;
  std::mutex m_;
  LTContent c_;
  bool dirty_ = true;
  std::vector<unsigned char> fontR_, fontB_;
  struct Variant {
    FramePtr bmp;
    float scale = 1.f;  // bitmap pixels -> output pixels
  };
  std::map<int, Variant> variants_;  // by output width
  FramePtr png_;
  bool pngTried_ = false;
  std::atomic<int> input_{0};
};
