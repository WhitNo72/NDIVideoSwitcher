#include "lowerthird.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

using json = nlohmann::json;
namespace fs = std::filesystem;

static std::string toHex(uint32_t c) {
  char b[8];
  std::snprintf(b, sizeof b, "#%06X", c & 0xFFFFFF);
  return b;
}
static uint32_t parseHex(const std::string& s, uint32_t d) {
  if (s.size() == 7 && s[0] == '#') {
    try {
      return (uint32_t)std::stoul(s.substr(1), nullptr, 16);
    } catch (...) {
    }
  }
  return d;
}

static std::vector<int> utf8(const std::string& s) {
  std::vector<int> o;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    int cp, n;
    if (c < 0x80) { cp = c; n = 1; }
    else if ((c >> 5) == 6) { cp = c & 31; n = 2; }
    else if ((c >> 4) == 14) { cp = c & 15; n = 3; }
    else { cp = c & 7; n = 4; }
    for (int k = 1; k < n && i + k < s.size(); k++) cp = (cp << 6) | (s[i + k] & 63);
    o.push_back(cp);
    i += n;
  }
  return o;
}

static float textWidth(const stbtt_fontinfo& f, const std::string& s, float px) {
  float sc = stbtt_ScaleForPixelHeight(&f, px), w = 0;
  for (int cp : utf8(s)) {
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f, cp, &adv, &lsb);
    w += adv * sc;
  }
  return w;
}

// straight-alpha "over" into a BGRA pixel
static inline void over(uint8_t* p, uint32_t rgb, int a) {
  if (a <= 0) return;
  int sr = (rgb >> 16) & 255, sg = (rgb >> 8) & 255, sb = rgb & 255;
  int da = p[3];
  int oa = a + da * (255 - a) / 255;
  if (oa <= 0) return;
  p[0] = (uint8_t)((sb * a + p[0] * da * (255 - a) / 255) / oa);
  p[1] = (uint8_t)((sg * a + p[1] * da * (255 - a) / 255) / oa);
  p[2] = (uint8_t)((sr * a + p[2] * da * (255 - a) / 255) / oa);
  p[3] = (uint8_t)oa;
}

static void drawText(std::vector<uint8_t>& ov, int ow, int oh, const stbtt_fontinfo& f, const std::string& s,
                     float px, int x, int baseline, uint32_t rgb) {
  float sc = stbtt_ScaleForPixelHeight(&f, px), pen = (float)x;
  for (int cp : utf8(s)) {
    int gw, gh, xo, yo;
    unsigned char* bm = stbtt_GetCodepointBitmap(&f, 0, sc, cp, &gw, &gh, &xo, &yo);
    if (bm) {
      for (int yy = 0; yy < gh; yy++)
        for (int xx = 0; xx < gw; xx++) {
          int dx = (int)pen + xo + xx, dy = baseline + yo + yy;
          if (dx < 0 || dy < 0 || dx >= ow || dy >= oh) continue;
          over(&ov[((size_t)dy * ow + dx) * 4], rgb, bm[yy * gw + xx]);
        }
      stbtt_FreeBitmap(bm, nullptr);
    }
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f, cp, &adv, &lsb);
    pen += adv * sc;
  }
}

static std::vector<unsigned char> readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static bool safeName(const std::string& n) {
  if (n.empty() || n.size() > 100 || n.find("..") != std::string::npos) return false;
  for (unsigned char c : n)
    if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == ' ')) return false;
  return true;
}
static bool isPng(const std::string& n) {
  if (n.size() < 5) return false;
  std::string e = n.substr(n.size() - 4);
  std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return e == ".png";
}

LowerThird::LowerThird(const std::string& fontPath, const std::string& boldPath, const std::string& graphicsDir)
    : graphicsDir_(graphicsDir) {
  fontR_ = readFile(fontPath);
  fontB_ = readFile(boldPath);
  if (fontR_.empty() && !fontB_.empty()) fontR_ = fontB_;
  if (fontR_.empty())
    std::fprintf(stderr, "[lt] font '%s' not found - the built-in strap will have no text (use --font)\n",
                 fontPath.c_str());
}

void LowerThird::set(const json& j) {
  std::lock_guard<std::mutex> l(m_);
  if (j.contains("line1")) c_.line1 = j["line1"].get<std::string>();
  if (j.contains("line2")) c_.line2 = j["line2"].get<std::string>();
  if (j.contains("accent")) c_.accent = parseHex(j["accent"].get<std::string>(), c_.accent);
  if (j.contains("bg")) c_.bg = parseHex(j["bg"].get<std::string>(), c_.bg);
  if (j.contains("text")) c_.text = parseHex(j["text"].get<std::string>(), c_.text);
  if (j.contains("bgAlpha")) c_.bgAlpha = std::clamp(j["bgAlpha"].get<float>(), 0.f, 1.f);
  if (j.contains("marginX")) c_.marginX = j["marginX"].get<int>();
  if (j.contains("marginBottom")) c_.marginBottom = j["marginBottom"].get<int>();
  if (j.contains("position")) c_.right = j["position"].get<std::string>() == "right";
  if (j.contains("graphic")) c_.graphic = j["graphic"].get<std::string>();
  if (j.contains("mode")) c_.mode = j["mode"].get<std::string>() == "fullscreen" ? "fullscreen" : "strap";
  if (j.contains("input")) input_ = std::clamp(j["input"].get<int>(), 0, nSlots);
  dirty_ = true;
}

json LowerThird::get() {
  std::lock_guard<std::mutex> l(m_);
  return {{"line1", c_.line1}, {"line2", c_.line2}, {"accent", toHex(c_.accent)}, {"bg", toHex(c_.bg)},
          {"text", toHex(c_.text)}, {"bgAlpha", c_.bgAlpha}, {"marginX", c_.marginX},
          {"marginBottom", c_.marginBottom}, {"position", c_.right ? "right" : "left"},
          {"graphic", c_.graphic}, {"mode", c_.mode}, {"input", input_.load()}};
}

bool LowerThird::loadPng(const std::string& name, Frame& out) {
  if (!safeName(name) || !isPng(name)) return false;
  int w, h, n;
  unsigned char* d = stbi_load((graphicsDir_ + "/" + name).c_str(), &w, &h, &n, 4);
  if (!d) return false;
  out.w = w;
  out.h = h;
  out.px.resize((size_t)w * h * 4);
  for (size_t i = 0; i < (size_t)w * h; i++) {  // RGBA -> BGRA (straight alpha)
    out.px[4 * i] = d[4 * i + 2];
    out.px[4 * i + 1] = d[4 * i + 1];
    out.px[4 * i + 2] = d[4 * i];
    out.px[4 * i + 3] = d[4 * i + 3];
  }
  stbi_image_free(d);
  return true;
}

void LowerThird::buildStrap(Frame& f, const Format& fmt) {
  const float s = fmt.w / 1920.0f;
  stbtt_fontinfo fr, fb;
  bool hasR = !fontR_.empty() && stbtt_InitFont(&fr, fontR_.data(), stbtt_GetFontOffsetForIndex(fontR_.data(), 0));
  bool hasB = !fontB_.empty() && stbtt_InitFont(&fb, fontB_.data(), stbtt_GetFontOffsetForIndex(fontB_.data(), 0));
  if (!hasB && hasR) { fb = fr; hasB = true; }
  if (!hasR && hasB) { fr = fb; hasR = true; }
  const float px1 = 58 * s, px2 = 36 * s;
  float w1 = hasB ? textWidth(fb, c_.line1, px1) : 300 * s;
  float w2 = hasR ? textWidth(fr, c_.line2, px2) : 200 * s;
  const float pad = 36 * s, accentW = 14 * s;
  int ow = std::max((int)(std::max(w1, w2) + pad * 2 + accentW), (int)(520 * s));
  int oh = (int)(170 * s);
  f.w = ow;
  f.h = oh;
  f.px.assign((size_t)ow * oh * 4, 0);
  const uint8_t bgA = (uint8_t)(c_.bgAlpha * 255);
  for (int y = 0; y < oh; y++)
    for (int x = 0; x < ow; x++) {
      uint8_t* p = &f.px[((size_t)y * ow + x) * 4];
      if (x < (int)accentW) {
        p[0] = c_.accent & 255; p[1] = (c_.accent >> 8) & 255; p[2] = (c_.accent >> 16) & 255; p[3] = 255;
      } else {
        p[0] = c_.bg & 255; p[1] = (c_.bg >> 8) & 255; p[2] = (c_.bg >> 16) & 255; p[3] = bgA;
      }
    }
  if (!hasR) return;
  int tx = (int)(accentW + pad);
  if (c_.line2.empty()) {
    drawText(f.px, ow, oh, fb, c_.line1, px1, tx, (int)(oh * 0.63), c_.text);
  } else {
    drawText(f.px, ow, oh, fb, c_.line1, px1, tx, (int)(oh * 0.50), c_.text);
    drawText(f.px, ow, oh, fr, c_.line2, px2, tx, (int)(oh * 0.82), c_.text);
  }
}

LTOverlay LowerThird::snapshot(const Format& fmt) {
  std::lock_guard<std::mutex> l(m_);
  if (dirty_) {  // content changed: every cached rendering is stale
    dirty_ = false;
    variants_.clear();
    png_.reset();
    pngTried_ = false;
  }
  auto it = variants_.find(fmt.w);
  if (it == variants_.end()) {
    Variant v;
    if (!c_.graphic.empty()) {
      if (!pngTried_) {
        pngTried_ = true;
        auto f = std::make_shared<Frame>();
        f->alpha = true;
        f->id = nextFrameId();
        if (loadPng(c_.graphic, *f)) png_ = f;
        else std::fprintf(stderr, "[lt] could not load graphic '%s' - using the text strap\n", c_.graphic.c_str());
      }
      if (png_) {
        v.bmp = png_;
        v.scale = fmt.w / 1920.0f;  // PNG graphics are authored for a 1920-wide canvas
      }
    }
    if (!v.bmp) {  // built-in strap, drawn at this output's width
      auto f = std::make_shared<Frame>();
      f->alpha = true;
      f->id = nextFrameId();
      buildStrap(*f, fmt);
      v.bmp = f;
      v.scale = 1.f;
    }
    it = variants_.emplace(fmt.w, v).first;
  }
  LTOverlay o;
  o.bmp = it->second.bmp;
  o.version = it->second.bmp->id;
  o.scale = it->second.scale;
  o.fullscreen = png_ && it->second.bmp == png_ && c_.mode == "fullscreen";
  o.right = c_.right;
  o.marginX = c_.marginX;
  o.marginBottom = c_.marginBottom;
  return o;
}

std::vector<std::string> LowerThird::graphics() {
  std::vector<std::string> v;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(graphicsDir_, ec))
    if (e.is_regular_file() && isPng(e.path().filename().string())) v.push_back(e.path().filename().string());
  std::sort(v.begin(), v.end());
  return v;
}

bool LowerThird::readGraphic(const std::string& name, std::string& data) {
  if (!safeName(name) || !isPng(name)) return false;
  std::ifstream in(graphicsDir_ + "/" + name, std::ios::binary);
  if (!in) return false;
  data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

bool LowerThird::saveGraphic(const std::string& name, const std::string& data) {
  if (!safeName(name) || !isPng(name) || data.size() < 8 || data.size() > 30 * 1024 * 1024) return false;
  if (data.compare(1, 3, "PNG") != 0) return false;  // PNG signature check
  std::error_code ec;
  fs::create_directories(graphicsDir_, ec);
  std::ofstream out(graphicsDir_ + "/" + name, std::ios::binary);
  if (!out) return false;
  out.write(data.data(), (std::streamsize)data.size());
  out.close();
  std::lock_guard<std::mutex> l(m_);
  if (c_.graphic == name) dirty_ = true;  // reload if it is the active graphic
  return true;
}

