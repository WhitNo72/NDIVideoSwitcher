#pragma once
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
  LowerThird(const Format& fmt, const std::string& fontPath, const std::string& boldPath,
             const std::string& graphicsDir);
  void set(const nlohmann::json& j);  // partial update
  void setFormat(const Format& fmt);  // output size changed: re-render for the new size
  nlohmann::json get();
  LTOverlay snapshot();
  int inputSlot() const { return input_; }  // 0 = built-in strap/PNG, 1..kSlots = a video input is the lower third
  std::vector<std::string> graphics();                              // PNG files available
  bool saveGraphic(const std::string& name, const std::string& data);  // upload a PNG

 private:
  void rebuild();  // m_ held
  bool loadPng(const std::string& name, Frame& out);
  void buildStrap(Frame& out);
  Format fmt_;
  std::string graphicsDir_;
  std::mutex m_;
  LTContent c_;
  bool dirty_ = true;
  std::vector<unsigned char> fontR_, fontB_;
  FramePtr bmp_;
  uint64_t version_ = 0;
  float scale_ = 1.f;
  bool fullscreen_ = false;
  std::atomic<int> input_{0};
};
