#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

#include "aes67.h"
#include "audio.h"
#include "avoip.h"
#include "common.h"
#include "decklink_out.h"
#include "display_out.h"
#include "gpu.h"
#include "lowerthird.h"
#include "ndi_io.h"
#include "stream.h"
#include "spout_in.h"
#include "audio_in.h"
#include "usb_in.h"

struct SwitcherConfig {
  std::array<Format, kMaxMixes> fmt;  // output format of each mix
  std::string configPath = "switcher.json";
  std::string ndiPrefix = "EASYSWITCHER";  // outputs: "<prefix> MIX 1", "<prefix> MIX 2"
  std::string fontPath = "C:/Windows/Fonts/segoeui.ttf";
  std::string fontBoldPath = "C:/Windows/Fonts/segoeuib.ttf";
  std::string graphicsDir = "graphics";
  std::array<int, kMaxMixes> decklink{0, 1, -1, -1, -1, -1, -1, -1};  // DeckLink device index per mix, -1 = off
  std::array<bool, kMaxMixes> ndi{true, true, true, true, true, true, true, true};  // publish the mix as an NDI source
  std::string ffmpegPath;  // empty = ffmpeg.exe next to the program, else on the PATH
  int cardPreroll = 3;
  std::string netIp;     // IPv4 address of the network adapter NDI was limited to at start-up; "" = all adapters
  std::string netError;  // why the chosen adapter could not be used at start-up  // frames queued on the card; each one adds a frame of output delay (2 = lowest, 4 = safest)
  bool fmtFromCli = false, ndiFromCli = false, cardFromCli = false;  // command-line values override saved settings
  // The saved number of inputs and mixes (what the next start uses). nSlots / nMixes are what this run uses: the
  // same, unless --inputs / --mixes were given (layoutFromCli).
  int layoutInputs = kDefaultSlots, layoutMixes = kDefaultMixes;
  bool layoutFromCli = false;
  std::string version;  // of the program, for other devices to see
  int webPort = 8080;  // for the multiview shown on a screen of this PC
};

// Inputs are addressed 1..nSlots, 0 = black. Mixes are addressed 1..nMixes.
// Tri-state arguments: 1 = on, 0 = off, -1 = toggle, -2 = leave unchanged.
class Switcher {
 public:
  explicit Switcher(const SwitcherConfig& cfg);
  ~Switcher();
  void start();
  // Change output format / NDI name / DeckLink devices at run time. Only the mixes whose settings change are
  // restarted (about a second); the other keeps running. Accepts any subset of
  //   {"ndiPrefix", "width","height","fps" (apply to BOTH mixes), "decklink":[a,b],
  //    "mixes":[{"width","height","fps","decklink"}, {...}]}  (per mix; a null entry leaves that mix alone).
  // On failure the old settings of that mix are restored and outputError is set.
  bool setOutput(const nlohmann::json& j);
  bool gpuOk() const { return gpuOk_; }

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
  // {"extraIps": "192.168.1.50, 192.168.1.51", "groups": "public"}: where to look for NDI sources
  void setDiscovery(const nlohmann::json& j);
  // {"adapter":"<id>"|"", "adapterName", "restrict":bool, "aes67Adapter":"<id>"|""}: the network adapter NDI uses
  // (takes effect at the next start), whether web control and listening stream inputs are accepted only on it (web
  // control: at once), and the adapter AES67 audio is received on (at once). "sapAddress", "sapPort": where AES67
  // stream announcements are listened for (at once; an invalid pair is ignored).
  void setNetwork(const nlohmann::json& j);
  // {"inputs":1..kMaxSlots, "mixes":1..kMaxMixes}: saved for the next start; this run keeps its counts.
  void setLayout(const nlohmann::json& j);
  // False when web control is limited to the chosen adapter and the request came in on another one.
  bool webAllowed(const std::string& localAddr);
  bool setInput(int slot, const nlohmann::json& j);  // {label, source, fit, blur, gain, ...}
  std::vector<std::string> graphics() { return lt_.graphics(); }
  bool saveGraphic(const std::string& name, const std::string& data) { return lt_.saveGraphic(name, data); }
  bool readGraphic(const std::string& name, std::string& data) { return lt_.readGraphic(name, data); }

  // JPEG preview, 16:9 with the source letterboxed. kind: pgm|pvw|in. width 64..1280, quality 20..95.
  std::vector<uint8_t> thumb(const std::string& kind, int idx, int width = 320, int quality = 60);
  // A mix's picture now (0-based), for a preview. A mix nobody is using is not drawn, so this can wait for its next
  // picture.
  FramePtr mixOutput(int mix0);
  // The same for something that shows every picture, such as a screen: the mix is drawn for as long as this is called
  // again and again. Never waits; null until there is a picture.
  FramePtr mixOutputLive(int mix0);
  // A copy of a mix's sound (0-based), fed for as long as the caller keeps the returned tap.
  std::shared_ptr<AudioTap> mixAudioTap(int mix0);

  // RTMP / SRT out of a mix. {"action":"start"|"stop"|"toggle", "url", "key", "bitrateKbps", "height",
  // "encoder":"x264|nvenc|qsv|amf", "keyintSec", "audioKbps"}: any subset; settings are remembered.
  // On failure returns false and puts a sentence for the user in `err`.
  bool setStreamOut(int mix, const nlohmann::json& j, std::string& err);
  // Record a mix to a file. {"action":"start"|"stop"|"toggle", "folder", "format":"mp4|mov|mkv", "encoder",
  // "bitrateKbps", "audioKbps"}: any subset; settings are remembered. Each recording is a new file named after the
  // mix and the time it started.
  bool setRecord(int mix, const nlohmann::json& j, std::string& err);
  // Send a mix's sound as an AES67 stream (to Dante). {"on":true|false|"toggle", "name" ("" = the NDI name),
  // "address":"239.x.x.x", "port"}: any subset; saved, and started again when the program starts.
  bool setAes67Out(int mix, const nlohmann::json& j, std::string& err);
  // RTMP / SRT into an input slot. {"action":"start"|"stop", "mode":"listen"|"pull", "port", "path", "url",
  // "width", "height", "fps", "audio"}.
  bool setRtmpIn(int slot, const nlohmann::json& j, std::string& err);
  // Spout (Windows GPU texture sharing) into an input slot. {"action":"start"|"stop", "name", "alpha", "flip"}.
  bool setSpoutIn(int slot, const nlohmann::json& j, std::string& err);
  // EasyAVoIP into an input slot, and a mix out to EasyAVoIP: see Avoip::setInput and Avoip::setMix.
  bool setAvoipIn(int slot, const nlohmann::json& j, std::string& err);
  bool setAvoipOut(int mix, const nlohmann::json& j, std::string& err);
  // The Patching page's API, see Avoip::api.
  int avoipApi(const std::string& method, const std::string& path, const std::string& body, std::string& reply);
  // USB camera into an input slot. {"action":"start"|"stop", "id", "name", "width", "height", "fps" (0 = automatic),
  // "mirror" (flip left to right; applies at once),
  // "audioId", "audioName" (a sound device to use with it, "" = none)}.
  bool setUsbIn(int slot, const nlohmann::json& j, std::string& err);
  // External audio input (sound card / Dante Virtual Soundcard) 1..kExtAudio. Any subset of
  // {"label", "device" (endpoint id, "" = off), "deviceName", "chans":"1-2"|"3", "gain", "pan", "mute",
  //  "delayMs", "route":{"1":"afv|on|off","2":...}, "follow": 0..nSlots (the input whose video afv follows)}.
  bool setExtAudio(int ext, const nlohmann::json& j);
  // Screens of this PC: {"id": screen id from state().displays, "show": "" | "multiview" | "mix:N"}.
  bool setDisplay(const nlohmann::json& j, std::string& err);
  void identifyDisplays();

 private:
  using Clock = std::chrono::steady_clock;
  struct Slot {
    std::string label, source;
    std::atomic<int> fit{0};   // 0 fit, 1 fill, 2 stretch, 3 fit + blurred background
    std::atomic<int> blur{50};  // 0..100, strength of that blurred background
    std::atomic<float> gain{1.f};   // channel fader (linear, 0..4)
    std::atomic<float> pan{0.f};    // balance -1..1
    std::atomic<bool> mute{false};
    std::atomic<int> chan{0};       // 0 auto/downmix, 1 ch1, 2 ch2, 3..5 = pairs 3-4, 5-6, 7-8
    std::atomic<int> delayMs{0};    // lip-sync delay for this input
    std::array<std::atomic<int>, kMaxMixes> route;  // per mix: 0 follow video, 1 always on, 2 off
    NdiReceiver rx;
    StreamInSettings rtmpCfg;
    bool rtmpWanted = false;           // was running when the settings were saved: start again at launch
    std::unique_ptr<StreamIn> rtmpIn;  // declared after rx: stops first when the slot is destroyed
    SpoutSettings spoutCfg;
    bool spoutWanted = false;
    std::unique_ptr<SpoutReceiver> spoutIn;  // also after rx
    UsbCamSettings usbCfg;
    std::string usbAudioId, usbAudioName;    // sound device used with the camera ("" = none)
    bool usbWanted = false;
    std::unique_ptr<UsbCamReceiver> usbIn;   // also after rx
    std::unique_ptr<AudioCapture> usbAudio;  // writes into rx.audio()
  };
  // The parts of a slot's USB camera, taken out under rtmpMu_ and stopped after it is released.
  struct UsbParts {
    std::unique_ptr<UsbCamReceiver> cam;
    std::unique_ptr<AudioCapture> audio;
  };
  UsbParts takeUsb(Slot& s);  // caller holds rtmpMu_
  void makeAvoip();
  void stopSources(int slot0);       // everything but EasyAVoIP
  std::string sourceKind(int slot0);  // "NDI"... or "", likewise
  struct ExtAudio {  // an audio-only strip fed by a sound device
    std::string label;
    std::string device, deviceName;    // endpoint id and its name ("" = off); guarded by extMu_
    std::atomic<int> chL{0}, chR{1};   // 0-based device channels used for left / right
    std::atomic<float> gain{1.f};
    std::atomic<float> pan{0.f};
    std::atomic<bool> mute{false};
    std::atomic<int> delayMs{0};
    std::array<std::atomic<int>, kMaxMixes> route;  // 0 follow video (of `follow`), 1 always on, 2 off
    std::atomic<int> follow{0};                  // input slot whose video "afv" follows, 0 = none
    AudioRing ring;
    std::unique_ptr<AudioCapture> cap;  // declared after ring: stops writing into it before the ring goes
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
    std::condition_variable ocv;  // a new `out`
    FramePtr out;                 // the newest picture that was read back to main memory
    Clock::time_point outAt;      // and when
    bool ask = false;             // somebody waits for one picture
    Clock::time_point liveUntil;  // somebody wants every picture until then
    std::shared_ptr<NdiSender> sender;  // guarded by sm: NDI output can be switched on and off while the mix runs
    std::shared_ptr<AudioFifo> audio = std::make_shared<AudioFifo>();
    std::mutex tapMu;                           // guards taps
    std::vector<std::weak_ptr<AudioTap>> taps;  // screens playing this mix's sound
    std::atomic<float> peakL{0.f}, peakR{0.f}, grDb{0.f};  // master meters
    std::atomic<bool> cardDriven{false};
    std::atomic<bool> run{false};  // this mix's thread should keep running
    std::mutex tm;
    std::condition_variable tcv;
    int ticks = 0;
    std::thread th;
    std::mutex sm;  // guards the stream fields below
    StreamSettings streamCfg;
    std::shared_ptr<StreamOut> stream;
    std::string streamErr;
    bool streamResume = false;  // was live when the mix was restarted for a format change
    // recording (guarded by sm)
    StreamSettings recCfg;          // encoder, bitrates; .file is set for each recording
    std::string recFolder;          // "" = Videos\EasySwitcher
    std::string recFormat = "mp4";  // mp4 | mov | mkv
    std::shared_ptr<StreamOut> rec;
    std::string recErr, recFile;
    Clock::time_point recStart;
    bool recResume = false;  // was recording when the mix was restarted: a new file is started
    // AES67 out (guarded by aesMu)
    std::mutex aesMu;
    bool aesOn = false;
    Aes67SendSettings aesCfg;  // name "" = the mix's NDI name
    std::unique_ptr<Aes67Sender> aesTx;
  };
  void applyAes67Out(int m);  // starts, restarts or stops mix m's (0-based) AES67 sender; caller holds its aesMu
  std::string aesName(int m, const std::string& name);  // the name it is sent under
  nlohmann::json aes67OutJson(int m);

  nlohmann::json streamJson(Mix& mx);
  nlohmann::json recordJson(Mix& mx);
  void setNdiLive(int m, bool on);  // creates or removes a running mix's NDI sender
  nlohmann::json rtmpJson(Slot& s);
  nlohmann::json spoutJson(Slot& s);
  nlohmann::json usbJson(Slot& s);
  void openExt(ExtAudio& x);  // starts, restarts or stops its capture to match x.device (caller holds extMu_)
  FramePtr inputFrame(int input);
  void mixLoop(int m);
  void signalTick(int m);
  void startPipeline();
  void stopPipeline();
  void startMix(int m);  // NDI sender, mix thread and DeckLink output of one mix
  void stopMix(int m);
  void save();
  void load();
  bool validMix(int m) const { return m >= 1 && m <= nMixes; }

  SwitcherConfig cfg_;
  std::array<Slot, kMaxSlots> slots_;
  std::array<Mix, kMaxMixes> mixes_;
  LowerThird lt_;
  std::unique_ptr<Gpu> gpu_;
  std::atomic<bool> gpuOk_{false};
  std::mutex reconfMu_;
  mutable std::mutex fmtMu_;  // guards cfg_.fmt / ndiPrefix / decklink / outputError_ while they can change
  std::string outputError_;
  std::unique_ptr<NdiFinder> finder_;
  std::mutex finderMu_;  // guards finder_, extraIps_, ndiGroups_
  std::string extraIps_, ndiGroups_;
  std::mutex netMu_;  // guards netId_, netName_, netRestrict_, aesId_, aesName_, sapAddr_, sapPort_
  std::string netId_, netName_;
  std::string aesId_, aesName_;  // network adapter for AES67 audio ("" = every adapter)
  std::string sapAddr_ = kAes67SapAddr;  // where AES67 stream announcements are listened for
  int sapPort_ = kAes67SapPort;
  bool netRestrict_ = false;
  nlohmann::json networkJson();  // how NDI sources are looked for
  nlohmann::json layoutJson();
  // Inputs and mixes written to the settings file: at least the ones in use, and every one the file had, so the
  // settings of inputs and mixes beyond a smaller layout survive until the layout grows again.
  int keepSlots_ = 0, keepMixes_ = 0;
  std::array<std::unique_ptr<DeckLinkOutput>, kMaxMixes> card_;
  nlohmann::json displaysSaved_ = nlohmann::json::array();  // screen choices read from the settings file
  std::unique_ptr<DisplayManager> displays_;                 // created by start(), removed first when stopping
  std::atomic<bool> running_{false};
  std::mutex cfgMu_;
  struct ThumbEntry {
    uint64_t id = 0;  // frame id the JPEG was made from
    std::vector<uint8_t> jpg;
  };
  std::mutex thumbMu_;
  std::map<std::string, ThumbEntry> thumbCache_;
  std::atomic<int> audioLatencyMs_{60};
  std::string ffmpeg_;    // located ffmpeg, "" if none
  std::mutex rtmpMu_;     // guards the slots' rtmp fields
  std::array<std::atomic<float>, kMaxSlots> inPeakL, inPeakR;
  std::array<ExtAudio, kExtAudio> ext_;  // declared last: their capture threads stop first
  std::mutex extMu_;                     // guards ext_[].label / device / deviceName / cap
  std::array<std::atomic<float>, kExtAudio> extPeakL, extPeakR;
  std::unique_ptr<Avoip> avoip_;  // made by the constructor, removed by the destructor once the mixes have stopped
};
