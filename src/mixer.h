#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

#include "audio.h"
#include "common.h"
#include "decklink_out.h"
#include "gpu.h"
#include "lowerthird.h"
#include "ndi_io.h"

struct SwitcherConfig {
  Format fmt;
  std::string configPath = "switcher.json";
  std::string ndiPrefix = "MINIS";  // outputs: "<prefix> MIX 1", "<prefix> MIX 2"
  std::string fontPath = "C:/Windows/Fonts/segoeui.ttf";
  std::string fontBoldPath = "C:/Windows/Fonts/segoeuib.ttf";
  std::string graphicsDir = "graphics";
  std::array<int, kMixes> decklink{0, 1};  // DeckLink device index per mix, -1 = off
};

// Inputs are addressed 1..kSlots, 0 = black. Mixes are addressed 1..kMixes.
// Tri-state arguments: 1 = on, 0 = off, -1 = toggle, -2 = leave unchanged.
class Switcher {
 public:
  explicit Switcher(const SwitcherConfig& cfg);
  ~Switcher();
  void start();
  bool gpuOk() const { return gpu_.ok(); }

  nlohmann::json state();
  bool setPreview(int mix, int input);
  bool setProgram(int mix, int input);  // hard cut straight to program
  bool cut(int mix);
  bool autoTrans(int mix);
  bool setTransition(int mix, const std::string& type, int durMs);  // type: "mix" | "wipe" | ""
  bool setFtb(int mix, int on);
  bool setLt(int mix, int on);
  bool setDsk(int mix, int input, int on);  // input < 0 = leave; NDI key source (needs alpha)
  bool setAudio(int mix, float volume, int mute, int delayMs = -1);  // volume < 0 / delayMs < 0 = leave
  void setAudioLatency(int ms);  // input jitter buffer, 40..500 ms
  nlohmann::json meters();       // {"inputs":[[l,r]...],"mixes":[[l,r,grDb]...]}
  void setLtContent(const nlohmann::json& j);
  bool setInput(int slot, const nlohmann::json& j);  // {label, source, fit, gain}
  std::vector<std::string> graphics() { return lt_.graphics(); }
  bool saveGraphic(const std::string& name, const std::string& data) { return lt_.saveGraphic(name, data); }

  std::vector<uint8_t> thumb(const std::string& kind, int idx);  // JPEG; kind: pgm|pvw|in
  FramePtr mixOutput(int mix0);                                  // 0-based

 private:
  using Clock = std::chrono::steady_clock;
  struct Slot {
    std::string label, source;
    std::atomic<int> fit{0};  // 0 fit, 1 fill, 2 stretch
    std::atomic<float> gain{1.f};   // channel fader (linear, 0..4)
    std::atomic<float> pan{0.f};    // balance -1..1
    std::atomic<bool> mute{false};
    std::atomic<int> chan{0};       // 0 auto/downmix, 1 ch1, 2 ch2, 3..5 = pairs 3-4, 5-6, 7-8
    std::atomic<int> delayMs{0};    // lip-sync delay for this input
    std::array<std::atomic<int>, kMixes> route;  // per mix: 0 follow video, 1 always on, 2 off
    NdiReceiver rx;
  };
  struct Mix {
    std::mutex m;
    int program = 0, preview = 1;
    bool autoActive = false;
    Clock::time_point t0;
    float progress = 0;
    int type = 0;  // 0 mix, 1 wipe
    int durMs = 1000;
    bool ftbOn = false;
    float ftb = 0;
    bool ltOn = false;
    float lt = 0;
    int dskInput = 0;
    bool dskOn = false;
    float dsk = 0;
    float volume = 1.f;
    bool mute = false;
    int delayMs = 0;  // output audio delay
    std::mutex om;
    FramePtr out;
    std::unique_ptr<NdiSender> sender;
    std::shared_ptr<AudioFifo> audio = std::make_shared<AudioFifo>();
    std::atomic<float> peakL{0.f}, peakR{0.f}, grDb{0.f};  // master meters
    std::atomic<bool> cardDriven{false};
    std::mutex tm;
    std::condition_variable tcv;
    int ticks = 0;
    std::thread th;
  };

  FramePtr inputFrame(int input);
  void mixLoop(int m);
  void signalTick(int m);
  void save();
  void load();
  bool validMix(int m) const { return m >= 1 && m <= kMixes; }

  SwitcherConfig cfg_;
  std::array<Slot, kSlots> slots_;
  std::array<Mix, kMixes> mixes_;
  LowerThird lt_;
  Gpu gpu_;
  std::unique_ptr<NdiFinder> finder_;
  std::vector<std::unique_ptr<DeckLinkOutput>> decklink_;
  std::atomic<bool> running_{false};
  std::mutex cfgMu_;
  std::atomic<int> audioLatencyMs_{100};
  std::array<std::atomic<float>, kSlots> inPeakL, inPeakR;
};
