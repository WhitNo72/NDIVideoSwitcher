#include "mixer.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <shlobj.h>
#include <knownfolders.h>

#include "aes67.h"
#include "netif.h"
#include "winperf.h"

namespace fs = std::filesystem;

using json = nlohmann::json;

static float approach(float v, float target, float step) {
  if (v < target) return std::min(target, v + step);
  return std::max(target, v - step);
}

static int applyTri(bool cur, int v) {  // returns the new state as 0/1
  if (v == -1) return cur ? 0 : 1;
  if (v == 0 || v == 1) return v;
  return cur ? 1 : 0;  // -2: unchanged
}

static const char* kFitNames[] = {"fit", "fill", "stretch", "blur"};
static int fitFromName(const std::string& f) { return f == "fill" ? 1 : f == "stretch" ? 2 : f == "blur" ? 3 : 0; }

static Format withFps(Format f, double v) {
  if (v < 1.0) return f;
  if (std::fabs(v - 23.976) < 0.01) { f.fpsN = 24000; f.fpsD = 1001; }
  else if (std::fabs(v - 29.97) < 0.01) { f.fpsN = 30000; f.fpsD = 1001; }
  else if (std::fabs(v - 59.94) < 0.01) { f.fpsN = 60000; f.fpsD = 1001; }
  else { f.fpsN = (int)std::lround(v); f.fpsD = 1; }
  return f;
}
static bool sameFmt(const Format& a, const Format& b) {
  return a.w == b.w && a.h == b.h && a.fpsN == b.fpsN && a.fpsD == b.fpsD;
}
static json fmtJson(const Format& f) { return {{"w", f.w}, {"h", f.h}, {"fpsN", f.fpsN}, {"fpsD", f.fpsD}}; }
static json outputJson(const SwitcherConfig& c, int count) {  // the first `count` mixes
  json mixes = json::array();
  for (int k = 0; k < count; k++)
    mixes.push_back({{"width", c.fmt[k].w}, {"height", c.fmt[k].h},
                     {"fps", (double)c.fmt[k].fpsN / c.fmt[k].fpsD}, {"decklink", c.decklink[k]}, {"ndi", c.ndi[k]}});
  return {{"ndiPrefix", c.ndiPrefix}, {"mixes", mixes}};
}
static int jint(const json& j, const char* k, int d) {
  if (!j.contains(k) || !j[k].is_number()) return d;
  return (int)std::lround(j[k].get<double>());
}
static std::string jstr(const json& j, const char* k, const std::string& d) {
  return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : d;
}
static json streamSettingsJson(const StreamSettings& s, bool withKey) {
  json j = {{"url", s.url}, {"bitrateKbps", s.bitrateKbps}, {"height", s.height}, {"encoder", s.encoder},
            {"keyintSec", s.keyintSec}, {"audioKbps", s.audioKbps}};
  if (withKey) j["key"] = s.key;  // only ever written to the settings file, never sent to the web page
  return j;
}
static json rtmpSettingsJson(const StreamInSettings& s) {
  return {{"mode", s.mode}, {"port", s.port}, {"path", s.path}, {"url", s.url},
          {"width", s.width}, {"height", s.height}, {"fps", s.fps}, {"audio", s.audio}};
}
static StreamSettings streamSettingsFrom(const json& j, StreamSettings s) {
  s.url = jstr(j, "url", s.url);
  s.key = jstr(j, "key", s.key);
  s.bitrateKbps = jint(j, "bitrateKbps", s.bitrateKbps);
  s.height = jint(j, "height", s.height);
  s.encoder = jstr(j, "encoder", s.encoder);
  s.keyintSec = jint(j, "keyintSec", s.keyintSec);
  s.audioKbps = jint(j, "audioKbps", s.audioKbps);
  return s;
}
static StreamInSettings rtmpSettingsFrom(const json& j, StreamInSettings s) {
  s.mode = jstr(j, "mode", s.mode);
  s.port = jint(j, "port", s.port);
  s.path = jstr(j, "path", s.path);
  s.url = jstr(j, "url", s.url);
  s.width = jint(j, "width", s.width);
  s.height = jint(j, "height", s.height);
  s.fps = jint(j, "fps", s.fps);
  if (j.contains("audio") && j["audio"].is_boolean()) s.audio = j["audio"].get<bool>();
  return s;
}
static bool formatSane(const Format& f) {
  return f.w >= 320 && f.w <= 7680 && f.h >= 180 && f.h <= 4320 && (f.w % 2) == 0 && (f.h % 2) == 0 &&
         f.fpsN > 0 && f.fpsD > 0;
}
static const char* kRouteNames[] = {"afv", "on", "off"};
static int routeFromName(const std::string& n) { return n == "on" ? 1 : n == "off" ? 2 : 0; }
static const char* kChanNames[] = {"auto", "1", "2", "3-4", "5-6", "7-8"};
static int chanFromName(const std::string& n) {
  for (int i = 0; i < 6; i++)
    if (n == kChanNames[i]) return i;
  return 0;
}
// External audio channel choice, 1-based text: "3" = channel 3 on both sides, "3-4" = a stereo pair.
static std::string extChansText(int l, int r) {
  return l == r ? std::to_string(l + 1) : std::to_string(l + 1) + "-" + std::to_string(r + 1);
}
static bool extChansFrom(const std::string& t, int& l, int& r) {
  int a = 0, b = 0;
  const int n = std::sscanf(t.c_str(), "%d-%d", &a, &b);
  if (n < 1 || a < 1 || a > 64) return false;
  if (n == 1) b = a;
  if (b < 1 || b > 64) return false;
  l = a - 1;
  r = b - 1;
  return true;
}

// ----------------------------------------------------------------- Switcher
Switcher::Switcher(const SwitcherConfig& cfg)
    : cfg_(cfg), lt_(cfg.fontPath, cfg.fontBoldPath, cfg.graphicsDir) {
  for (int i = 0; i < kMaxSlots; i++) {  // every slot, so a saved but unused one is written back complete
    slots_[i].label = "Input " + std::to_string(i + 1);
    slots_[i].rtmpCfg.port = 1935 + i;  // each listening RTMP input needs its own port
    slots_[i].rtmpCfg.path = "live/cam" + std::to_string(i + 1);
    for (auto& r : slots_[i].route) r = 0;
    inPeakL[i] = 0.f;
    inPeakR[i] = 0.f;
  }
  for (int e = 0; e < kExtAudio; e++) {
    ext_[e].label = "Ext " + std::to_string(e + 1);
    for (auto& r : ext_[e].route) r = 1;  // a desk feed is usually wanted all the time
    extPeakL[e] = 0.f;
    extPeakR[e] = 0.f;
  }
  for (int m = 0; m < kMaxMixes; m++) {
    Mix& mx = mixes_[m];
    mx.recCfg.bitrateKbps = 12000;  // a file can afford far more than a stream
    mx.recCfg.audioKbps = 192;
    mx.aesCfg.addr = aes67DefaultSendAddr(m + 1);
  }
  makeAvoip();
  load();
  ffmpeg_ = locateFfmpeg(cfg_.ffmpegPath);
  gpu_ = std::make_unique<Gpu>(cfg_.fmt);
  gpuOk_ = gpu_->ok();
}

Switcher::~Switcher() {
  displays_.reset();  // the screen outputs read the mixes, so they stop first
  for (auto& mx : mixes_) {  // AES67 senders too (they announce that their streams have gone)
    std::lock_guard<std::mutex> l(mx.aesMu);
    mx.aesTx.reset();
  }
  stopPipeline();
  avoip_.reset();
}

void Switcher::makeAvoip() {
  AvoipHooks h;
  h.video = [this](int i, FramePtr f) { slots_[i].rx.feedVideo(std::move(f)); };
  h.audio = [this](int i, const float* s, int n, int ch) { slots_[i].rx.feedAudio(s, n, ch, kAudioRate); };
  h.clear = [this](int i) { slots_[i].rx.clear(); };
  h.takeOver = [this](int i) { stopSources(i); };
  h.usedBy = [this](int i) { return sourceKind(i); };
  h.label = [this](int i) { return slots_[i].label; };
  h.sound = [this](int i, int delayMs, bool muted) {
    slots_[i].delayMs = delayMs;
    slots_[i].mute = muted;
  };
  h.save = [this] { save(); };
  avoip_ = std::make_unique<Avoip>(cfg_.netIp, cfg_.version, std::move(h));
}

void Switcher::stopSources(int i) {
  Slot& s = slots_[i];
  std::unique_ptr<StreamIn> oldRtmp;
  std::unique_ptr<SpoutReceiver> oldSp;
  UsbParts oldUsb;
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    oldRtmp = std::move(s.rtmpIn);
    oldSp = std::move(s.spoutIn);
    oldUsb = takeUsb(s);
    s.rtmpWanted = false;
    s.spoutWanted = false;
  }
  s.source.clear();
  s.rx.connect("");
}  // their threads are joined here, after the lock has gone

std::string Switcher::sourceKind(int i) {
  Slot& s = slots_[i];
  if (!s.source.empty()) return "NDI";
  std::lock_guard<std::mutex> l(rtmpMu_);
  return s.rtmpIn ? "an RTMP / SRT stream" : s.spoutIn ? "Spout" : s.usbIn ? "a USB camera" : "";
}

bool Switcher::setAvoipIn(int slot, const json& j, std::string& err) {
  if (slot < 1 || slot > nSlots) {
    err = "No such input.";
    return false;
  }
  return avoip_->setInput(slot - 1, j, err);
}

bool Switcher::setAvoipOut(int mix, const json& j, std::string& err) {
  if (!validMix(mix)) {
    err = "No such mix.";
    return false;
  }
  return avoip_->setMix(mix - 1, j, err);
}

int Switcher::avoipApi(const std::string& method, const std::string& path, const std::string& body, std::string& reply) {
  return avoip_->api(method, path, body, reply);
}

void Switcher::stopMix(int m) {
  Mix& mx = mixes_[m];
  mx.run = false;
  card_[m].reset();  // stop the card callbacks first
  mx.tcv.notify_all();
  if (mx.th.joinable()) mx.th.join();
  avoip_->mixStop(m);
  if (gpu_) gpu_->setTap(m, nullptr);
  std::shared_ptr<NdiSender> snd;
  {
    std::lock_guard<std::mutex> l(mx.sm);
    snd = std::move(mx.sender);
  }
  snd.reset();
  {  // a stream or recording carries the mix's picture size, so it stops with the mix (and resumes if it restarts)
    std::shared_ptr<StreamOut> st, rec;
    {
      std::lock_guard<std::mutex> l(mx.sm);
      st = std::move(mx.stream);
      mx.stream.reset();
      rec = std::move(mx.rec);
      mx.rec.reset();
    }
    mx.streamResume = false;
    mx.recResume = false;
    if (st) {
      const std::string s = st->status().state;
      mx.streamResume = (s == "starting" || s == "live");
      st->stop();
    }
    if (rec) {
      const std::string s = rec->status().state;
      mx.recResume = (s == "starting" || s == "live");
      rec->stop();  // finishes the file; the restarted mix records into a new one
    }
  }
  mx.cardDriven = false;
  {
    std::lock_guard<std::mutex> l(mx.tm);
    mx.ticks = 0;
  }
  {
    std::lock_guard<std::mutex> l(mx.om);
    mx.out.reset();
  }
  mx.audio->clear();
}

void Switcher::startMix(int m) {
  Format f;
  std::string prefix;
  int card, cardPreroll;
  bool ndi;
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    f = cfg_.fmt[m];
    prefix = cfg_.ndiPrefix;
    card = cfg_.decklink[m];
    cardPreroll = cfg_.cardPreroll;
    ndi = cfg_.ndi[m];
  }
  Mix& mx = mixes_[m];
  mx.peakL = 0.f;
  mx.peakR = 0.f;
  mx.grDb = 0.f;
  if (ndi) {
    auto snd = std::make_shared<NdiSender>(prefix + " MIX " + std::to_string(m + 1), f);
    std::lock_guard<std::mutex> l(mx.sm);
    mx.sender = std::move(snd);
  }
  if (gpu_) gpu_->setTap(m, avoip_->mixStart(m, f));
  mx.run = true;
  mx.th = std::thread([this, m] { mixLoop(m); });
  if (card >= 0) {
    auto d = std::make_unique<DeckLinkOutput>(
        card, f, [this, m] { return mixOutputLive(m); }, mx.audio, [this, m] { signalTick(m); }, cardPreroll);
    if (d->ok()) mx.cardDriven = true;  // this mix now runs on the card's clock
    card_[m] = std::move(d);
  }
  if (mx.streamResume) {  // the mix was restarted (new size or card): carry on streaming
    mx.streamResume = false;
    std::string e;
    json go = json::object();
    go["action"] = "start";
    if (!setStreamOut(m + 1, go, e)) std::fprintf(stderr, "[stream] mix %d did not restart: %s\n", m + 1, e.c_str());
  }
  if (mx.recResume) {  // likewise a recording, into a new file
    mx.recResume = false;
    std::string e;
    json go = json::object();
    go["action"] = "start";
    if (!setRecord(m + 1, go, e)) std::fprintf(stderr, "[record] mix %d did not restart: %s\n", m + 1, e.c_str());
  }
}

void Switcher::setNdiLive(int m, bool on) {
  Mix& mx = mixes_[m];
  if (!mx.run) return;  // a stopped mix makes its sender when it starts
  std::shared_ptr<NdiSender> snd;
  if (on) {
    Format f;
    std::string prefix;
    {
      std::lock_guard<std::mutex> l(fmtMu_);
      f = cfg_.fmt[m];
      prefix = cfg_.ndiPrefix;
    }
    snd = std::make_shared<NdiSender>(prefix + " MIX " + std::to_string(m + 1), f);
  }
  {
    std::lock_guard<std::mutex> l(mx.sm);
    std::swap(snd, mx.sender);
  }
  snd.reset();  // the old sender goes once the mix thread has let go of its frame
}

void Switcher::stopPipeline() {
  for (int m = 0; m < nMixes; m++) stopMix(m);
}

void Switcher::startPipeline() {
  for (int m = 0; m < nMixes; m++) startMix(m);
}

void Switcher::start() {
  {
    std::lock_guard<std::mutex> l(finderMu_);
    finder_ = std::make_unique<NdiFinder>(extraIps_, ndiGroups_);
  }
  for (int i = 0; i < nSlots; i++) slots_[i].rx.connect(slots_[i].source);
  for (int i = 0; i < nSlots; i++) avoip_->soundChanged(i, slots_[i].delayMs.load(), slots_[i].mute.load());
  avoip_->start();
  startPipeline();
  for (int i = 0; i < nSlots; i++)  // RTMP inputs that were listening when the program last ran
    if (slots_[i].rtmpWanted) {
      std::string e;
      json go = json::object();
      go["action"] = "start";
      if (!setRtmpIn(i + 1, go, e)) std::fprintf(stderr, "[rtmp] input %d did not start: %s\n", i + 1, e.c_str());
    }
  for (int i = 0; i < nSlots; i++)  // Spout inputs likewise
    if (slots_[i].spoutWanted) {
      std::string e;
      json go = json::object();
      go["action"] = "start";
      if (!setSpoutIn(i + 1, go, e)) std::fprintf(stderr, "[spout] input %d did not start: %s\n", i + 1, e.c_str());
    }
  for (int i = 0; i < nSlots; i++)  // USB cameras likewise
    if (slots_[i].usbWanted) {
      std::string e;
      json go = json::object();
      go["action"] = "start";
      if (!setUsbIn(i + 1, go, e)) std::fprintf(stderr, "[usb] input %d did not start: %s\n", i + 1, e.c_str());
    }
  {  // external audio inputs that have a device
    std::lock_guard<std::mutex> l(extMu_);
    for (auto& x : ext_) openExt(x);
  }
  for (int m = 0; m < nMixes; m++) {  // mixes sent as AES67
    std::lock_guard<std::mutex> l(mixes_[m].aesMu);
    applyAes67Out(m);
  }
  // Mixes and the multiview on the screens of this PC
  displays_ = std::make_unique<DisplayManager>(
      [this](int m0) { return mixOutputLive(m0); }, [this](int m0) { return mixAudioTap(m0); },
      "http://127.0.0.1:" + std::to_string(cfg_.webPort) + "/multiview.html",
      (fs::current_path() / "multiview-browser").string(), displaysSaved_, [this] { save(); });
}

std::string Switcher::aesName(int m, const std::string& name) {
  if (!name.empty()) return name;
  std::lock_guard<std::mutex> l(fmtMu_);
  return cfg_.ndiPrefix + " MIX " + std::to_string(m + 1);
}

void Switcher::applyAes67Out(int m) {
  Mix& mx = mixes_[m];
  if (!mx.aesOn) {
    mx.aesTx.reset();
    return;
  }
  if (!mx.aesTx) mx.aesTx = std::make_unique<Aes67Sender>([this, m] { return mixAudioTap(m); });
  Aes67SendSettings s = mx.aesCfg;
  s.name = aesName(m, s.name);
  mx.aesTx->start(s);
}

bool Switcher::setAes67Out(int mix, const json& j, std::string& err) {
  if (!validMix(mix)) {
    err = "There is no mix " + std::to_string(mix) + ".";
    return false;
  }
  const int m = mix - 1;
  Mix& mx = mixes_[m];
  Aes67SendSettings s;
  bool on;
  {
    std::lock_guard<std::mutex> l(mx.aesMu);
    s = mx.aesCfg;
    on = mx.aesOn;
  }
  if (j.contains("name") && j["name"].is_string()) {
    std::string n = j["name"].get<std::string>();
    n.erase(0, n.find_first_not_of(" \t"));
    n.erase(n.find_last_not_of(" \t") + 1);
    s.name = n.substr(0, 60);
  }
  if (j.contains("address") && j["address"].is_string()) s.addr = j["address"].get<std::string>();
  if (j.contains("port") && j["port"].is_number()) s.port = (int)std::lround(j["port"].get<double>());
  if (j.contains("on")) {
    if (j["on"].is_boolean()) on = j["on"].get<bool>();
    else if (j["on"].is_string() && j["on"].get<std::string>() == "toggle") on = !on;
  }
  Aes67SendSettings check = s;
  check.name = aesName(m, s.name);
  if (!aes67CheckSend(check, err)) return false;
  for (int k = 0; k < nMixes; k++) {
    if (k == m) continue;
    std::lock_guard<std::mutex> l(mixes_[k].aesMu);
    if (on && mixes_[k].aesOn && mixes_[k].aesCfg.addr == s.addr && mixes_[k].aesCfg.port == s.port) {
      err = "Mix " + std::to_string(k + 1) + " already sends to " + s.addr + " port " + std::to_string(s.port) + ".";
      return false;
    }
  }
  {
    std::lock_guard<std::mutex> l(mx.aesMu);
    mx.aesCfg = s;
    mx.aesOn = on;
    applyAes67Out(m);
  }
  save();
  return true;
}

json Switcher::aes67OutJson(int m) {
  Mix& mx = mixes_[m];
  Aes67SendSettings s;
  bool on;
  Aes67SendStatus st;
  {
    std::lock_guard<std::mutex> l(mx.aesMu);
    s = mx.aesCfg;
    on = mx.aesOn;
    if (mx.aesTx) st = mx.aesTx->status();
  }
  return {{"on", on}, {"name", s.name}, {"sendName", aesName(m, s.name)}, {"address", s.addr}, {"port", s.port},
          {"state", st.state}, {"error", st.error}, {"ip", st.ip}, {"ptp", st.ptp}, {"gm", st.gm}};
}

bool Switcher::setDisplay(const json& j, std::string& err) {
  if (!displays_) {
    err = "not running";
    return false;
  }
  if (!j.is_object() || !j.contains("id") || !j["id"].is_string()) {
    err = "id missing";
    return false;
  }
  const std::string show = j.contains("show") && j["show"].is_string() ? j["show"].get<std::string>() : "";
  std::string sound;
  const bool hasSound = j.contains("sound") && j["sound"].is_string();
  if (hasSound) sound = j["sound"].get<std::string>();
  if (!displays_->set(j["id"].get<std::string>(), show, hasSound ? &sound : nullptr, err)) return false;
  save();
  return true;
}

void Switcher::identifyDisplays() {
  if (displays_) displays_->identify();
}

void Switcher::openExt(ExtAudio& x) {
  if (x.device.empty() && x.deviceName.empty()) {
    x.cap.reset();
    return;
  }
  if (!x.cap) x.cap = std::make_unique<AudioCapture>(x.ring);
  x.cap->start(x.device, x.deviceName, x.chL.load(), x.chR.load());
}

bool Switcher::setExtAudio(int e, const json& j) {
  if (e < 1 || e > kExtAudio) return false;
  ExtAudio& x = ext_[e - 1];
  if (j.contains("gain")) x.gain = std::clamp(j["gain"].get<float>(), 0.f, 4.f);
  if (j.contains("pan")) x.pan = std::clamp(j["pan"].get<float>(), -1.f, 1.f);
  if (j.contains("mute")) {
    const auto& v = j["mute"];
    x.mute = v.is_string() ? !x.mute.load() : v.get<bool>();
  }
  if (j.contains("delayMs")) x.delayMs = std::clamp(j["delayMs"].get<int>(), 0, 500);
  if (j.contains("follow")) x.follow = std::clamp(j["follow"].get<int>(), 0, nSlots);
  if (j.contains("route") && j["route"].is_object())
    for (int m = 0; m < nMixes; m++) {
      const std::string k = std::to_string(m + 1);
      if (j["route"].contains(k)) x.route[m] = routeFromName(j["route"][k].get<std::string>());
    }
  {
    std::lock_guard<std::mutex> l(extMu_);
    if (j.contains("label") && j["label"].is_string()) x.label = j["label"].get<std::string>().substr(0, 40);
    if (j.contains("chans") && j["chans"].is_string()) {
      int a, b;
      if (extChansFrom(j["chans"].get<std::string>(), a, b)) {
        x.chL = a;
        x.chR = b;
        if (x.cap) x.cap->setChannels(a, b);
      }
    }
    if (j.contains("device") && j["device"].is_string()) {
      x.device = j["device"].get<std::string>();
      x.deviceName.clear();
      if (j.contains("deviceName") && j["deviceName"].is_string()) x.deviceName = j["deviceName"].get<std::string>();
      for (const auto& d : audioCaptureDevices())  // remember its name too, to find it again if its id changes
        if (d.id == x.device) x.deviceName = d.name;
      if (x.device.empty()) x.deviceName.clear();
      openExt(x);
    }
  }
  save();
  return true;
}

bool Switcher::setOutput(const json& j) {
  std::lock_guard<std::mutex> rl(reconfMu_);
  SwitcherConfig old, n;
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    old = n = cfg_;
  }
  auto fail = [&](const std::string& msg) {
    std::lock_guard<std::mutex> l(fmtMu_);
    outputError_ = msg;
    return false;
  };
  // applies width / height / fps from one JSON object to one format; returns an error text, or "" if fine
  auto applyFmt = [](Format& f, const json& o) -> std::string {
    if (o.contains("width")) f.w = o["width"].get<int>();
    if (o.contains("height")) f.h = o["height"].get<int>();
    if (o.contains("fps")) {
      const double v = o["fps"].get<double>();
      if (v < 1.0 || v > 120.0) return "Frame rate must be between 1 and 120.";
      f = withFps(f, v);
    }
    return "";
  };
  try {
    for (int k = 0; k < nMixes; k++) {  // flat fields apply to every mix
      const std::string e = applyFmt(n.fmt[k], j);
      if (!e.empty()) return fail(e);
    }
    if (j.contains("decklink") && j["decklink"].is_array())
      for (size_t k = 0; k < j["decklink"].size() && k < (size_t)nMixes; k++)
        n.decklink[k] = std::clamp(j["decklink"][k].get<int>(), -1, 15);
    if (j.contains("mixes") && j["mixes"].is_array())  // per-mix settings; null entries leave that mix alone
      for (size_t k = 0; k < j["mixes"].size() && k < (size_t)nMixes; k++) {
        const json& o = j["mixes"][k];
        if (!o.is_object()) continue;
        const std::string e = applyFmt(n.fmt[k], o);
        if (!e.empty()) return fail(e);
        if (o.contains("decklink")) n.decklink[k] = std::clamp(o["decklink"].get<int>(), -1, 15);
        if (o.contains("ndi") && o["ndi"].is_boolean()) n.ndi[k] = o["ndi"].get<bool>();
      }
    if (j.contains("ndiPrefix")) {
      std::string p = j["ndiPrefix"].get<std::string>();
      while (!p.empty() && p.front() == ' ') p.erase(p.begin());
      while (!p.empty() && p.back() == ' ') p.pop_back();
      if (p.empty() || p.size() > 40) return fail("The NDI name must be 1 to 40 characters.");
      n.ndiPrefix = p;
    }
  } catch (const std::exception&) {
    return fail("Invalid output settings.");
  }
  for (int k = 0; k < nMixes; k++)
    if (!formatSane(n.fmt[k]))
      return fail("Mix " + std::to_string(k + 1) + ": width must be 320-7680 and height 180-4320, both even numbers.");

  bool changed[kMaxMixes] = {};
  bool any = false;
  for (int k = 0; k < nMixes; k++) {
    // a new NDI name renames a sender, which needs a restart; switching NDI on or off does not (see below)
    changed[k] = (n.ndiPrefix != old.ndiPrefix && n.ndi[k]) || !sameFmt(n.fmt[k], old.fmt[k]) ||
                 n.decklink[k] != old.decklink[k];
    any = any || changed[k];
  }
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    cfg_.ndiPrefix = n.ndiPrefix;
    cfg_.ndi = n.ndi;
  }
  if (n.ndiPrefix != old.ndiPrefix)  // AES67 streams named after the NDI name follow it
    for (int k = 0; k < nMixes; k++) {
      std::lock_guard<std::mutex> l(mixes_[k].aesMu);
      if (mixes_[k].aesCfg.name.empty()) applyAes67Out(k);
    }
  bool ndiToggled = false;
  for (int k = 0; k < nMixes; k++)
    if (!changed[k] && n.ndi[k] != old.ndi[k]) {  // NDI on / off while the mix keeps running
      setNdiLive(k, n.ndi[k]);
      ndiToggled = true;
    }
  if (!any) {
    {
      std::lock_guard<std::mutex> l(fmtMu_);
      outputError_.clear();
    }
    if (ndiToggled || n.ndiPrefix != old.ndiPrefix) save();
    return true;
  }
  std::string err;
  for (int k = 0; k < nMixes; k++) {
    if (!changed[k]) continue;  // a mix whose settings did not change keeps running untouched
    stopMix(k);
    bool fmtOk = true;
    if (!sameFmt(n.fmt[k], old.fmt[k])) fmtOk = gpu_ && gpu_->setFormat(k, n.fmt[k]);
    {
      std::lock_guard<std::mutex> l(fmtMu_);
      if (fmtOk) cfg_.fmt[k] = n.fmt[k];
      cfg_.decklink[k] = n.decklink[k];
    }
    if (!fmtOk)
      err += "Mix " + std::to_string(k + 1) + ": the GPU could not allocate that size, so its previous format was restored. ";
    startMix(k);
  }
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    outputError_ = err;
  }
  save();
  return err.empty();
}

void Switcher::signalTick(int m) {
  {
    std::lock_guard<std::mutex> l(mixes_[m].tm);
    mixes_[m].ticks++;
  }
  mixes_[m].tcv.notify_one();
}

FramePtr Switcher::inputFrame(int input) {
  if (input < 1 || input > nSlots) return nullptr;
  return slots_[input - 1].rx.latest();
}

std::shared_ptr<AudioTap> Switcher::mixAudioTap(int m0) {
  auto t = std::make_shared<AudioTap>();
  if (m0 >= 0 && m0 < kMaxMixes) {
    std::lock_guard<std::mutex> l(mixes_[m0].tapMu);
    mixes_[m0].taps.push_back(t);
  }
  return t;
}

FramePtr Switcher::mixOutput(int m0) {
  if (m0 < 0 || m0 >= nMixes) return nullptr;
  Mix& mx = mixes_[m0];
  const auto recent = [&] { return mx.out && Clock::now() - mx.outAt < std::chrono::milliseconds(60); };
  std::unique_lock<std::mutex> l(mx.om);
  if (!recent() && mx.run) {
    mx.ask = true;
    mx.ocv.wait_for(l, std::chrono::milliseconds(200), recent);
  }
  return mx.out;
}

FramePtr Switcher::mixOutputLive(int m0) {
  if (m0 < 0 || m0 >= nMixes) return nullptr;
  Mix& mx = mixes_[m0];
  std::lock_guard<std::mutex> l(mx.om);
  const auto now = Clock::now();
  mx.liveUntil = now + std::chrono::seconds(1);
  return now - mx.outAt < std::chrono::seconds(1) ? mx.out : nullptr;  // not one from before it was wanted
}

void Switcher::mixLoop(int m) {
  Mix& mx = mixes_[m];
  const Format F = [&] {
    std::lock_guard<std::mutex> l(fmtMu_);
    return cfg_.fmt[m];
  }();
  const int W = F.w, H = F.h;
  const size_t bytes = (size_t)W * H * 4;
  winperf::RtScope rt("Pro Audio");  // MMCSS: the mix thread is scheduled ahead of ordinary work
  winperf::PrecisionTimer timer;     // high-resolution waitable timer: frame pacing without spinning
  FramePool pool(8);
  const auto interval = std::chrono::microseconds(1000000LL * F.fpsD / F.fpsN);
  auto next = Clock::now(), last = next;
  uint64_t tickNo = 0;
  std::vector<float> L, R, tl, tr;
  DelayLine delay;
  Limiter lim;
  constexpr int kStrips = kMaxSlots + kExtAudio;  // the video inputs, then the external audio inputs
  float lastSl[kStrips] = {}, lastSr[kStrips] = {}, lastRg[kStrips] = {}, lastMaster = 1.f;

  while (mx.run) {
    // ---- pacing: the DeckLink card's frame clock if there is one, else a timer
    if (mx.cardDriven) {
      std::unique_lock<std::mutex> lk(mx.tm);
      mx.tcv.wait_for(lk, std::chrono::milliseconds(250), [&] { return mx.ticks > 0 || !mx.run; });
      mx.ticks = 0;
      next = Clock::now() + interval;
    } else {
      timer.sleepUntil(next);
      next += interval;
      if (Clock::now() > next + interval * 4) next = Clock::now();
    }
    if (!mx.run) break;
    std::shared_ptr<StreamOut> strm, rec;
    std::shared_ptr<NdiSender> snd;
    {
      std::lock_guard<std::mutex> l(mx.sm);
      strm = mx.stream;
      rec = mx.rec;
      snd = mx.sender;
    }
    auto now = Clock::now();
    float dt = std::min(0.1f, std::chrono::duration<float>(now - last).count());
    last = now;
    const int64_t tickNs = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();

    // ---- snapshot control state, advance transitions and fades
    int pgm, pvw, type, dskIn, delayMs;
    float prog, ftbL, ltL, dskL, vol;
    bool act;
    {
      std::lock_guard<std::mutex> l(mx.m);
      if (mx.autoActive) {
        float p = std::chrono::duration<float, std::milli>(now - mx.t0).count() / (float)std::max(mx.durMs, 1);
        if (p >= 1.f) {
          std::swap(mx.program, mx.preview);
          mx.autoActive = false;
          mx.progress = 0;
        } else {
          mx.progress = p;
        }
      }
      mx.ftb = approach(mx.ftb, mx.ftbOn ? 1.f : 0.f, dt / (std::max(mx.durMs, 100) / 1000.f));
      mx.lt = approach(mx.lt, mx.ltOn ? 1.f : 0.f, dt / 0.4f);
      mx.dsk = approach(mx.dsk, (mx.dskOn && mx.dskInput > 0) ? 1.f : 0.f, dt / 0.3f);
      pgm = mx.program; pvw = mx.preview; type = mx.type;
      prog = mx.progress; act = mx.autoActive;
      ftbL = mx.ftb; ltL = mx.lt; dskL = mx.dsk; dskIn = mx.dskInput;
      vol = mx.mute ? 0.f : mx.volume;
      delayMs = mx.delayMs;
    }

    // ---- video: composite on the GPU
    GpuParams gp;
    auto src = [&](int in) {
      GpuSource s;
      s.f = inputFrame(in);
      s.slot = in;
      s.fit = in ? slots_[in - 1].fit.load() : 0;
      s.blur = in ? slots_[in - 1].blur.load() : 50;
      return s;
    };
    gp.a = src(pgm);
    if (act) gp.b = src(pvw);
    gp.trans = act;
    gp.type = type;
    gp.progress = prog;
    if (dskL > 0.001f && dskIn > 0) {
      gp.key.f = inputFrame(dskIn);
      gp.key.slot = dskIn;
      gp.keyLevel = dskL;
    }
    const int ltIn = lt_.inputSlot();
    if (ltL > 0.001f && ltIn > 0) {  // a video input is the lower third
      gp.ltSrc.f = inputFrame(ltIn);
      gp.ltSrc.slot = ltIn;
      gp.ltSrc.fit = 2;
      gp.ltAlpha = std::min(ltL, 1.f);
    } else if (ltL > 0.001f) {
      LTOverlay ov = lt_.snapshot(F);
      if (ov.bmp) {
        float x0 = 0, y0 = 0, x1 = (float)W, y1 = (float)H;
        if (!ov.fullscreen) {
          const int ow = (int)(ov.bmp->w * ov.scale), oh = (int)(ov.bmp->h * ov.scale);
          const float e = 1.f - std::pow(1.f - std::min(ltL, 1.f), 3.f);  // ease-out slide
          const float margin = ov.marginX * W / 1920.0f;
          x0 = ov.right ? (W - (ow + margin) * e) : (-ow + (ow + margin) * e);
          y0 = H - oh - ov.marginBottom * H / 1080.0f;
          x1 = x0 + ow;
          y1 = y0 + oh;
        }
        gp.lt = ov.bmp;
        gp.ltVer = ov.version;
        gp.ltRect[0] = x0 / W; gp.ltRect[1] = y0 / H; gp.ltRect[2] = x1 / W; gp.ltRect[3] = y1 / H;
        gp.ltAlpha = std::min(ltL, 1.f);
      }
    }
    gp.ftb = ftbL;

    // Draw only what somebody is using, and copy it to main memory only if it is needed there: EasyAVoIP takes the
    // mix on the graphics card.
    const bool ndiOn = snd && snd->watched();
    bool toMemory = ndiOn || strm || rec || mx.cardDriven;
    {
      std::lock_guard<std::mutex> l(mx.om);
      toMemory = toMemory || mx.ask || now < mx.liveUntil;
      mx.ask = false;
    }
    std::shared_ptr<Frame> out;
    if (toMemory) out = pool.acquire(W, H);  // recycled buffer; the GPU readback overwrites every pixel
    const bool draw = toMemory || (gpu_ && gpu_->tapWanted(m));
    if (draw && (!gpu_ || !gpu_->render(m, gp, out.get(), tickNs)) && out) {
      std::fill(out->px.begin(), out->px.end(), (uint8_t)0);
      for (size_t i = 3; i < bytes; i += 4) out->px[i] = 255;  // black on GPU failure
    }

    // ---- audio mixer: input strip (fader, balance, mute, delay) -> per-mix route
    //      (follow video / always on / off) -> master gain + FTB -> output delay -> limiter.
    //      All gain changes are ramped across the block, so mutes, cuts and faders do not click.
    {
      const int64_t s0 = (int64_t)tickNo * kAudioRate * F.fpsD / F.fpsN;
      const int64_t s1 = (int64_t)(tickNo + 1) * kAudioRate * F.fpsD / F.fpsN;
      const int n = (int)(s1 - s0);
      tickNo++;
      L.assign((size_t)n, 0.f);
      R.assign((size_t)n, 0.f);
      tl.resize((size_t)n);
      tr.resize((size_t)n);
      const int latMs = audioLatencyMs_.load();
      float eP = 1.f, eV = 0.f;  // equal-power crossfade levels for program / preview
      if (act) {
        const float a = std::clamp(prog, 0.f, 1.f) * 1.5707963f;
        eP = std::cos(a);
        eV = std::sin(a);
      }

      // follow video: program, preview while transitioning, key source while the key is up, LT input while shown
      auto afvLevel = [&](int input) {
        float rg = 0.f;
        if (input <= 0) return rg;
        if (input == pgm) rg = std::max(rg, eP);
        if (act && input == pvw) rg = std::max(rg, eV);
        if (input == dskIn) rg = std::max(rg, dskL);
        if (ltIn > 0 && input == ltIn) rg = std::max(rg, std::min(ltL, 1.f));
        return rg;
      };
      auto peak = [&](std::atomic<float>& pkL, std::atomic<float>& pkR) {  // pre-fader meter, mix 1's pass
        float pl = 0.f, pr = 0.f;
        for (int k = 0; k < n; k++) {
          pl = std::max(pl, std::fabs(tl[k]));
          pr = std::max(pr, std::fabs(tr[k]));
        }
        pkL = std::max(pl, pkL.load() * 0.9f);
        pkR = std::max(pr, pkR.load() * 0.9f);
      };
      // fader + balance + route level of strip `i`, ramped from the last block's values, added into L/R
      auto add = [&](int i, bool mute, float gain, float pan, int route, int afvInput) {
        const float f = mute ? 0.f : gain;
        const float sl = f * (pan > 0.f ? 1.f - pan : 1.f);
        const float sr = f * (pan < 0.f ? 1.f + pan : 1.f);
        const float rg = route == 1 ? 1.f : route == 2 ? 0.f : afvLevel(afvInput);
        const float a0l = lastSl[i], a0r = lastSr[i], r0 = lastRg[i];
        const bool silentNow = (sl == 0.f && sr == 0.f) || rg == 0.f;
        const bool silentBefore = (a0l == 0.f && a0r == 0.f) || r0 == 0.f;
        if (!(silentNow && silentBefore)) {
          for (int k = 0; k < n; k++) {
            const float t = (float)(k + 1) / (float)n;
            const float g = r0 + (rg - r0) * t;
            L[k] += tl[k] * (a0l + (sl - a0l) * t) * g;
            R[k] += tr[k] * (a0r + (sr - a0r) * t) * g;
          }
        }
        lastSl[i] = sl;
        lastSr[i] = sr;
        lastRg[i] = rg;
      };

      for (int i = 0; i < nSlots; i++) {
        Slot& s = slots_[i];
        // always read, even when unrouted, so the cursor stays current and the meter works
        s.rx.audio().read(m, n, (latMs + s.delayMs.load()) * (kAudioRate / 1000), tl.data(), tr.data());
        if (m == 0) peak(inPeakL[i], inPeakR[i]);
        add(i, s.mute.load(), s.gain.load(), s.pan.load(), s.route[m].load(), i + 1);
      }
      for (int e = 0; e < kExtAudio; e++) {  // external (sound card) inputs; afv follows the chosen video input
        ExtAudio& x = ext_[e];
        x.ring.read(m, n, (latMs + x.delayMs.load()) * (kAudioRate / 1000), tl.data(), tr.data());
        if (m == 0) peak(extPeakL[e], extPeakR[e]);
        add(kMaxSlots + e, x.mute.load(), x.gain.load(), x.pan.load(), x.route[m].load(), x.follow.load());
      }

      const float master = vol * (1.f - std::min(ftbL, 1.f));
      for (int k = 0; k < n; k++) {
        const float g = lastMaster + (master - lastMaster) * ((float)(k + 1) / (float)n);
        L[k] *= g;
        R[k] *= g;
      }
      lastMaster = master;
      delay.process(L.data(), R.data(), n, delayMs * (kAudioRate / 1000));
      const float minG = lim.process(L.data(), R.data(), n);
      float pl = 0.f, pr = 0.f;
      for (int k = 0; k < n; k++) {
        pl = std::max(pl, std::fabs(L[k]));
        pr = std::max(pr, std::fabs(R[k]));
      }
      mx.peakL = std::max(pl, mx.peakL.load() * 0.9f);
      mx.peakR = std::max(pr, mx.peakR.load() * 0.9f);
      mx.grDb = 20.f * std::log10(std::max(minG, 1e-4f));
      if (snd) snd->sendAudio(L.data(), R.data(), n);
      avoip_->mixAudio(m, L.data(), R.data(), n, tickNs);
      mx.audio->push(L.data(), R.data(), n);
      if (strm) strm->pushAudio(L.data(), R.data(), n);
      if (rec) rec->pushAudio(L.data(), R.data(), n);
      {
        std::lock_guard<std::mutex> tl2(mx.tapMu);
        for (auto it = mx.taps.begin(); it != mx.taps.end();) {
          if (auto t = it->lock()) {
            t->push(L.data(), R.data(), n);
            ++it;
          } else {
            it = mx.taps.erase(it);  // that screen stopped
          }
        }
      }
    }

    FramePtr done = std::move(out);
    if (!done) continue;
    if (ndiOn) snd->send(done);
    if (strm) strm->pushVideo(done);
    if (rec) rec->pushVideo(done);
    {
      std::lock_guard<std::mutex> l(mx.om);
      mx.out = std::move(done);
      mx.outAt = Clock::now();
    }
    mx.ocv.notify_all();
  }
}

// --------------------------------------------------------------- controls
bool Switcher::setPreview(int m, int in) {
  if (!validMix(m) || in < 0 || in > nSlots) return false;
  std::lock_guard<std::mutex> l(mixes_[m - 1].m);
  if (!mixes_[m - 1].autoActive) mixes_[m - 1].preview = in;
  return true;
}

bool Switcher::setProgram(int m, int in) {
  if (!validMix(m) || in < 0 || in > nSlots) return false;
  std::lock_guard<std::mutex> l(mixes_[m - 1].m);
  mixes_[m - 1].autoActive = false;
  mixes_[m - 1].progress = 0;
  mixes_[m - 1].program = in;
  return true;
}

bool Switcher::cut(int m) {
  if (!validMix(m)) return false;
  std::lock_guard<std::mutex> l(mixes_[m - 1].m);
  mixes_[m - 1].autoActive = false;
  mixes_[m - 1].progress = 0;
  std::swap(mixes_[m - 1].program, mixes_[m - 1].preview);
  return true;
}

bool Switcher::autoTrans(int m) {
  if (!validMix(m)) return false;
  Mix& mx = mixes_[m - 1];
  std::lock_guard<std::mutex> l(mx.m);
  if (!mx.autoActive && mx.program != mx.preview) {
    mx.autoActive = true;
    mx.t0 = Clock::now();
    mx.progress = 0;
  }
  return true;
}

bool Switcher::setTransition(int m, const std::string& type, int durMs) {
  if (!validMix(m)) return false;
  {
    std::lock_guard<std::mutex> l(mixes_[m - 1].m);
    if (type == "mix") mixes_[m - 1].type = 0;
    else if (type == "wipe") mixes_[m - 1].type = 1;
    if (durMs >= 0) mixes_[m - 1].durMs = std::clamp(durMs, 100, 10000);
  }
  save();
  return true;
}

bool Switcher::setFtb(int m, int on) {
  if (!validMix(m)) return false;
  std::lock_guard<std::mutex> l(mixes_[m - 1].m);
  mixes_[m - 1].ftbOn = applyTri(mixes_[m - 1].ftbOn, on) != 0;
  return true;
}

bool Switcher::setLt(int m, int on) {
  if (!validMix(m)) return false;
  std::lock_guard<std::mutex> l(mixes_[m - 1].m);
  mixes_[m - 1].ltOn = applyTri(mixes_[m - 1].ltOn, on) != 0;
  return true;
}

bool Switcher::setDsk(int m, int input, int on) {
  if (!validMix(m) || input > nSlots) return false;
  std::lock_guard<std::mutex> l(mixes_[m - 1].m);
  if (input >= 0) mixes_[m - 1].dskInput = input;
  mixes_[m - 1].dskOn = applyTri(mixes_[m - 1].dskOn, on) != 0;
  return true;
}

bool Switcher::setAudio(int m, float volume, int mute, int delayMs) {
  if (!validMix(m)) return false;
  {
    std::lock_guard<std::mutex> l(mixes_[m - 1].m);
    if (volume >= 0.f) mixes_[m - 1].volume = std::clamp(volume, 0.f, 4.f);
    mixes_[m - 1].mute = applyTri(mixes_[m - 1].mute, mute) != 0;
    if (delayMs >= 0) mixes_[m - 1].delayMs = std::clamp(delayMs, 0, 500);
  }
  save();
  return true;
}

void Switcher::setAudioLatency(int ms) {
  audioLatencyMs_ = std::clamp(ms, 20, 500);
  save();
}

json Switcher::meters() {
  json j;
  j["inputs"] = json::array();
  for (int i = 0; i < nSlots; i++) j["inputs"].push_back(json::array({inPeakL[i].load(), inPeakR[i].load()}));
  j["ext"] = json::array();
  for (int e = 0; e < kExtAudio; e++) j["ext"].push_back(json::array({extPeakL[e].load(), extPeakR[e].load()}));
  j["mixes"] = json::array();
  for (int m = 0; m < nMixes; m++)
    j["mixes"].push_back(json::array({mixes_[m].peakL.load(), mixes_[m].peakR.load(), mixes_[m].grDb.load()}));
  return j;
}

void Switcher::setNetwork(const json& j) {
  {
    std::lock_guard<std::mutex> l(netMu_);
    if (j.contains("adapter") && j["adapter"].is_string()) {
      netId_ = j["adapter"].get<std::string>();
      netName_.clear();
      for (auto& a : netAdapters())
        if (a.id == netId_) netName_ = a.name;
      if (netName_.empty()) netId_.clear();  // unknown adapter: back to all of them
    }
    if (j.contains("restrict") && j["restrict"].is_boolean()) netRestrict_ = j["restrict"].get<bool>();
    if (j.contains("aes67Adapter") && j["aes67Adapter"].is_string()) {
      aesId_ = j["aes67Adapter"].get<std::string>();
      aesName_.clear();
      for (auto& a : netAdapters())
        if (a.id == aesId_) aesName_ = a.name;
      if (aesName_.empty()) aesId_.clear();  // unknown adapter: back to all of them
      aes67SetAdapter(aesId_, aesName_);
    }
    if (j.contains("sapAddress") || j.contains("sapPort")) {
      const std::string addr = j.contains("sapAddress") && j["sapAddress"].is_string()
                                   ? j["sapAddress"].get<std::string>()
                                   : sapAddr_;
      const int port = j.contains("sapPort") && j["sapPort"].is_number() ? j["sapPort"].get<int>() : sapPort_;
      if (aes67SetSap(addr, port)) {
        sapAddr_ = addr;
        sapPort_ = port;
      }
    }
  }
  save();
}

bool Switcher::webAllowed(const std::string& localAddr) {
  std::lock_guard<std::mutex> l(netMu_);
  if (!netRestrict_ || cfg_.netIp.empty()) return true;
  return localAddr == cfg_.netIp || localAddr == "::ffff:" + cfg_.netIp || isLoopback(localAddr);
}

json Switcher::networkJson() {
  std::string id, name, aesId, aesName, sapAddr;
  bool restrict;
  int sapPort;
  {
    std::lock_guard<std::mutex> l(netMu_);
    id = netId_;
    name = netName_;
    restrict = netRestrict_;
    aesId = aesId_;
    aesName = aesName_;
    sapAddr = sapAddr_;
    sapPort = sapPort_;
  }
  json list = json::array();
  for (auto& a : netAdapters())
    list.push_back({{"id", a.id}, {"name", a.name}, {"description", a.description}, {"ips", a.ips}, {"up", a.up}});
  const std::string want = adapterIp(id, name);
  // A restart is due when NDI is not on the adapter that is now chosen (or is limited while "all" is chosen).
  const bool restart = id.empty() ? !cfg_.netIp.empty() : (want.empty() ? false : want != cfg_.netIp);
  return {{"adapters", list}, {"adapter", id}, {"adapterName", name}, {"restrict", restrict},
          {"activeIp", cfg_.netIp}, {"chosenIp", want}, {"restartNeeded", restart},
          {"error", cfg_.netError}, {"aes67Adapter", aesId}, {"aes67AdapterName", aesName},
          {"aes67Ip", aes67AdapterIp()}, {"sapAddress", sapAddr}, {"sapPort", sapPort},
          {"sapDefaultAddress", kAes67SapAddr}, {"sapDefaultPort", kAes67SapPort}};
}

void Switcher::setLayout(const json& j) {
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    if (j.contains("inputs") && j["inputs"].is_number())
      cfg_.layoutInputs = std::clamp((int)std::lround(j["inputs"].get<double>()), 1, kMaxSlots);
    if (j.contains("mixes") && j["mixes"].is_number())
      cfg_.layoutMixes = std::clamp((int)std::lround(j["mixes"].get<double>()), 1, kMaxMixes);
  }
  save();
}

json Switcher::layoutJson() {
  std::lock_guard<std::mutex> l(fmtMu_);
  const bool differs = cfg_.layoutInputs != nSlots || cfg_.layoutMixes != nMixes;
  return {{"inputs", nSlots}, {"mixes", nMixes}, {"savedInputs", cfg_.layoutInputs}, {"savedMixes", cfg_.layoutMixes},
          {"maxInputs", kMaxSlots}, {"maxMixes", kMaxMixes}, {"fromCommandLine", cfg_.layoutFromCli},
          {"restartNeeded", differs && !cfg_.layoutFromCli}};
}

void Switcher::setDiscovery(const json& j) {
  auto clean = [](const std::string& in) {  // a list of addresses or group names: no quotes or line breaks
    std::string o;
    for (char c : in)
      if (c != '"' && c != '\r' && c != '\n') o.push_back(c);
    const size_t a = o.find_first_not_of(" \t"), b = o.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : o.substr(a, b - a + 1);
  };
  {
    std::lock_guard<std::mutex> l(finderMu_);
    std::string extra = extraIps_, groups = ndiGroups_;
    if (j.contains("extraIps")) extra = clean(j["extraIps"].get<std::string>());
    if (j.contains("groups")) groups = clean(j["groups"].get<std::string>());
    if (extra == extraIps_ && groups == ndiGroups_) return;
    extraIps_ = extra;
    ndiGroups_ = groups;
    if (finder_) finder_ = std::make_unique<NdiFinder>(extraIps_, ndiGroups_);  // the old finder stops when replaced
  }
  save();
}

void Switcher::setLtContent(const json& j) {
  lt_.set(j);
  save();
}

bool Switcher::setInput(int slot, const json& j) {
  if (slot < 1 || slot > nSlots) return false;
  Slot& s = slots_[slot - 1];
  if (j.contains("label")) s.label = j["label"].get<std::string>();
  if (j.contains("fit")) s.fit = fitFromName(j["fit"].get<std::string>());
  if (j.contains("blur")) s.blur = std::clamp((int)std::lround(j["blur"].get<double>()), 0, 100);
  if (j.contains("gain")) s.gain = std::clamp(j["gain"].get<float>(), 0.f, 4.f);
  if (j.contains("pan")) s.pan = std::clamp(j["pan"].get<float>(), -1.f, 1.f);
  if (j.contains("mute")) {
    const auto& v = j["mute"];
    s.mute = v.is_string() ? !s.mute.load() : v.get<bool>();
  }
  if (j.contains("delayMs")) s.delayMs = std::clamp(j["delayMs"].get<int>(), 0, 500);
  if (j.contains("mute") || j.contains("delayMs")) avoip_->soundChanged(slot - 1, s.delayMs.load(), s.mute.load());
  if (j.contains("chan")) {
    s.chan = chanFromName(j["chan"].get<std::string>());
    s.rx.setChanMode(s.chan.load());
  }
  if (j.contains("route") && j["route"].is_object())
    for (int m = 0; m < nMixes; m++) {
      const std::string k = std::to_string(m + 1);
      if (j["route"].contains(k)) s.route[m] = routeFromName(j["route"][k].get<std::string>());
    }
  if (j.contains("source")) {
    const std::string source = j["source"].get<std::string>();
    if (!source.empty()) avoip_->release(slot - 1);
    s.source = source;
    if (!s.source.empty()) {  // an NDI source replaces an RTMP input
      std::unique_ptr<StreamIn> old;
      std::unique_ptr<SpoutReceiver> oldSp;
      UsbParts oldUsb;
      {
        std::lock_guard<std::mutex> l(rtmpMu_);
        old = std::move(s.rtmpIn);
        oldSp = std::move(s.spoutIn);
        oldUsb = takeUsb(s);
        s.rtmpWanted = false;
        s.spoutWanted = false;
      }
      old.reset();
      oldSp.reset();  // joins its threads: done outside the lock so the web page's state polling is not held up
      oldUsb = UsbParts();
    }
    s.rx.connect(s.source);
  }
  save();
  return true;
}

bool Switcher::setStreamOut(int m, const json& j, std::string& err) {
  err.clear();
  if (!validMix(m)) {
    err = "No such mix.";
    return false;
  }
  Mix& mx = mixes_[m - 1];
  StreamSettings s;
  {
    std::lock_guard<std::mutex> l(mx.sm);
    s = streamSettingsFrom(j, mx.streamCfg);
    mx.streamCfg = s;
  }
  save();
  std::string action = jstr(j, "action", "");
  std::shared_ptr<StreamOut> cur;
  {
    std::lock_guard<std::mutex> l(mx.sm);
    cur = mx.stream;
  }
  if (action == "toggle") {
    const std::string st = cur ? cur->status().state : "idle";
    action = (st == "starting" || st == "live") ? "stop" : "start";
  }
  if (action == "stop") {
    {
      std::lock_guard<std::mutex> l(mx.sm);
      mx.stream.reset();
      mx.streamErr.clear();
    }
    if (cur) cur->stop();
    return true;
  }
  if (action != "start") return true;  // settings only

  Format f;
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    f = cfg_.fmt[m - 1];
  }
  if (cur) {  // restart: the old stream must be gone before the new one connects to the same address
    {
      std::lock_guard<std::mutex> l(mx.sm);
      mx.stream.reset();
    }
    cur->stop();
  }
  auto ns = std::make_shared<StreamOut>(ffmpeg_);
  std::string why;
  if (!ns->start(s, f, why)) {
    std::lock_guard<std::mutex> l(mx.sm);
    mx.streamErr = why;
    err = why;
    return false;
  }
  std::lock_guard<std::mutex> l(mx.sm);
  mx.streamErr.clear();
  mx.stream = std::move(ns);
  return true;
}

// Videos\EasySwitcher of the signed-in user (UTF-8), or a "recordings" folder next to the settings.
static std::string defaultRecordFolder() {
  PWSTR p = nullptr;
  std::string out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &p)) && p) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, nullptr, 0, nullptr, nullptr);
    if (n > 1) {
      out.resize((size_t)n - 1);
      WideCharToMultiByte(CP_UTF8, 0, p, -1, out.data(), n, nullptr, nullptr);
      out += "\\EasySwitcher";
    }
  }
  if (p) CoTaskMemFree(p);
  if (out.empty()) out = fs::absolute("recordings").u8string();
  return out;
}

bool Switcher::setRecord(int m, const json& j, std::string& err) {
  err.clear();
  if (!validMix(m)) {
    err = "No such mix.";
    return false;
  }
  Mix& mx = mixes_[m - 1];
  StreamSettings s;
  std::string folder, format;
  std::shared_ptr<StreamOut> cur;
  {
    std::lock_guard<std::mutex> l(mx.sm);
    mx.recCfg.encoder = jstr(j, "encoder", mx.recCfg.encoder);
    mx.recCfg.bitrateKbps = jint(j, "bitrateKbps", mx.recCfg.bitrateKbps);
    mx.recCfg.audioKbps = jint(j, "audioKbps", mx.recCfg.audioKbps);
    if (j.contains("folder") && j["folder"].is_string()) mx.recFolder = trimStr(j["folder"].get<std::string>());
    const std::string fmt = lowerStr(jstr(j, "format", mx.recFormat));
    if (fmt == "mp4" || fmt == "mov" || fmt == "mkv") mx.recFormat = fmt;
    s = mx.recCfg;
    folder = mx.recFolder;
    format = mx.recFormat;
    cur = mx.rec;
  }
  save();
  std::string action = jstr(j, "action", "");
  const bool recording = cur && (cur->status().state == "starting" || cur->status().state == "live");
  if (action == "toggle") action = recording ? "stop" : "start";
  if (action == "stop") {
    {
      std::lock_guard<std::mutex> l(mx.sm);
      mx.rec.reset();
      mx.recErr.clear();
    }
    if (cur) cur->stop();  // closes the file (ffmpeg finishes writing it)
    return true;
  }
  if (action != "start") return true;  // settings only
  if (recording) return true;          // already recording: starting again must not cut the file

  Format f;
  std::string prefix;
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    f = cfg_.fmt[m - 1];
    prefix = cfg_.ndiPrefix;
  }
  auto fail = [&](const std::string& why) {
    std::lock_guard<std::mutex> l(mx.sm);
    mx.recErr = why;
    err = why;
    return false;
  };
  if (folder.empty()) folder = defaultRecordFolder();
  std::error_code ec;
  const fs::path dir = fs::u8path(folder);
  fs::create_directories(dir, ec);
  if (!fs::is_directory(dir, ec)) return fail("The recording folder could not be created: " + folder);
  char stamp[32];
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  localtime_s(&tm, &now);
  std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H-%M-%S", &tm);
  const std::string name = prefix + " Mix " + std::to_string(m) + " " + stamp + "." + format;
  s.file = (dir / fs::u8path(name)).make_preferred().u8string();
  s.height = 0;  // recordings keep the mix's own size
  if (cur) cur->stop();  // a recording that had failed
  auto rec = std::make_shared<StreamOut>(ffmpeg_);
  std::string why;
  if (!rec->start(s, f, why)) return fail(why);
  std::lock_guard<std::mutex> l(mx.sm);
  mx.rec = std::move(rec);
  mx.recErr.clear();
  mx.recFile = s.file;
  mx.recStart = Clock::now();
  return true;
}

json Switcher::recordJson(Mix& mx) {
  StreamSettings s;
  std::shared_ptr<StreamOut> rec;
  std::string folder, format, e, file;
  Clock::time_point t0;
  {
    std::lock_guard<std::mutex> l(mx.sm);
    s = mx.recCfg;
    rec = mx.rec;
    folder = mx.recFolder;
    format = mx.recFormat;
    e = mx.recErr;
    file = mx.recFile;
    t0 = mx.recStart;
  }
  const StreamStatus ss = rec ? rec->status() : StreamStatus();
  const bool on = rec && (ss.state == "starting" || ss.state == "live");
  static const std::string defFolder = defaultRecordFolder();
  return json{{"folder", folder}, {"defaultFolder", defFolder}, {"format", format}, {"encoder", s.encoder},
              {"bitrateKbps", s.bitrateKbps}, {"audioKbps", s.audioKbps}, {"active", on}, {"state", ss.state},
              {"error", ss.error.empty() ? e : ss.error}, {"kbps", ss.kbps}, {"file", file},
              {"seconds", on ? (int)std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - t0).count() : 0}};
}

bool Switcher::setRtmpIn(int slot, const json& j, std::string& err) {
  err.clear();
  if (slot < 1 || slot > nSlots) {
    err = "No such input.";
    return false;
  }
  Slot& s = slots_[slot - 1];
  const std::string action = jstr(j, "action", "");
  if (action == "start") avoip_->release(slot - 1);  // EasyAVoIP lets go of the input first
  StreamInSettings cfg;
  std::unique_ptr<StreamIn> old;
  std::unique_ptr<SpoutReceiver> oldSp;
  UsbParts oldUsb;
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    s.rtmpCfg = rtmpSettingsFrom(j, s.rtmpCfg);
    cfg = s.rtmpCfg;
    if (action == "start" || action == "stop") old = std::move(s.rtmpIn);
    if (action == "start") {
      oldSp = std::move(s.spoutIn);
      s.spoutWanted = false;
      oldUsb = takeUsb(s);
    }
    if (action == "stop") s.rtmpWanted = false;
  }
  old.reset();
  oldSp.reset();  // stopping joins its threads, so it is done outside the lock; it must be gone before a new one listens
  oldUsb = UsbParts();
  bool ok = true;
  if (action == "start") {
    s.source.clear();  // the slot now takes its picture from RTMP, not NDI
    s.rx.connect("");
    Slot* sp = &s;
    auto in = std::make_unique<StreamIn>(
        ffmpeg_, [sp](FramePtr f) { sp->rx.feedVideo(std::move(f)); },
        [sp](const float* l, const float* r, int n) { sp->rx.audio().write(l, r, n, kAudioRate); });
    {
      std::lock_guard<std::mutex> nl(netMu_);
      cfg.bindIp = netRestrict_ ? cfg_.netIp : std::string();  // cfg_.netIp is fixed at start-up
    }
    ok = in->start(cfg, err);
    std::lock_guard<std::mutex> l(rtmpMu_);
    if (ok) s.rtmpIn = std::move(in);
    s.rtmpWanted = ok;
  }
  save();
  return ok;
}

bool Switcher::setSpoutIn(int slot, const json& j, std::string& err) {
  err.clear();
  if (slot < 1 || slot > nSlots) {
    err = "No such input.";
    return false;
  }
  Slot& s = slots_[slot - 1];
  const std::string action = jstr(j, "action", "");
  if (action == "start") avoip_->release(slot - 1);  // EasyAVoIP lets go of the input first
  SpoutSettings cfg;
  std::unique_ptr<SpoutReceiver> old;
  std::unique_ptr<StreamIn> oldRtmp;
  UsbParts oldUsb;
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    if (j.contains("name") && j["name"].is_string()) s.spoutCfg.name = j["name"].get<std::string>();
    if (j.contains("alpha") && j["alpha"].is_boolean()) s.spoutCfg.alpha = j["alpha"].get<bool>();
    if (j.contains("flip") && j["flip"].is_boolean()) s.spoutCfg.flip = j["flip"].get<bool>();
    cfg = s.spoutCfg;
    if (action == "start" || action == "stop") old = std::move(s.spoutIn);
    if (action == "start") {
      oldRtmp = std::move(s.rtmpIn);
      s.rtmpWanted = false;
      oldUsb = takeUsb(s);
    }
    if (action == "stop") s.spoutWanted = false;
  }
  old.reset();  // joins the receiver thread: outside the lock
  oldRtmp.reset();
  oldUsb = UsbParts();
  bool ok = true;
  if (action == "start") {
    s.source.clear();  // the slot now takes its picture from Spout, not NDI
    s.rx.connect("");
    Slot* sp = &s;
    auto in = std::make_unique<SpoutReceiver>([sp](FramePtr f) { sp->rx.feedVideo(std::move(f)); });
    ok = in->start(cfg, err);
    std::lock_guard<std::mutex> l(rtmpMu_);
    if (ok) s.spoutIn = std::move(in);
    s.spoutWanted = ok;
  }
  save();
  return ok;
}

Switcher::UsbParts Switcher::takeUsb(Slot& s) {
  UsbParts p;
  p.cam = std::move(s.usbIn);
  p.audio = std::move(s.usbAudio);
  s.usbWanted = false;
  return p;
}

bool Switcher::setUsbIn(int slot, const json& j, std::string& err) {
  err.clear();
  if (slot < 1 || slot > nSlots) {
    err = "No such input.";
    return false;
  }
  Slot& s = slots_[slot - 1];
  const std::string action = jstr(j, "action", "");
  if (action == "start") avoip_->release(slot - 1);  // EasyAVoIP lets go of the input first
  UsbCamSettings cfg;
  std::string audId, audName;
  bool audioChanged = false, running = false;
  UsbParts old;
  std::unique_ptr<StreamIn> oldRtmp;
  std::unique_ptr<SpoutReceiver> oldSp;
  // device lists first, outside the lock: the first look at a new camera opens it to read its formats
  const auto cams = j.contains("id") ? usbCameras() : std::vector<UsbCamInfo>();
  const auto auds = j.contains("audioId") ? audioCaptureDevices() : std::vector<AudioDeviceInfo>();
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    if (j.contains("id") && j["id"].is_string()) {
      s.usbCfg.id = j["id"].get<std::string>();
      s.usbCfg.name.clear();
      for (const auto& c : cams)  // remember its name too, to find it if it moves to another USB port
        if (c.id == s.usbCfg.id) s.usbCfg.name = c.name;
    }
    if (j.contains("name") && j["name"].is_string() && s.usbCfg.name.empty()) s.usbCfg.name = j["name"].get<std::string>();
    if (j.contains("width")) s.usbCfg.w = std::clamp(j["width"].get<int>(), 0, 7680);
    if (j.contains("height")) s.usbCfg.h = std::clamp(j["height"].get<int>(), 0, 4320);
    if (j.contains("fps")) s.usbCfg.fps = std::clamp(j["fps"].get<double>(), 0.0, 240.0);
    if (j.contains("mirror") && j["mirror"].is_boolean()) {  // also applies at once to a running camera
      s.usbCfg.mirror = j["mirror"].get<bool>();
      if (s.usbIn) s.usbIn->setMirror(s.usbCfg.mirror);
    }
    if (j.contains("audioId") && j["audioId"].is_string()) {
      const std::string id = j["audioId"].get<std::string>();
      audioChanged = id != s.usbAudioId;
      s.usbAudioId = id;
      s.usbAudioName.clear();
      if (j.contains("audioName") && j["audioName"].is_string()) s.usbAudioName = j["audioName"].get<std::string>();
      for (const auto& d : auds)
        if (d.id == id) s.usbAudioName = d.name;
      if (id.empty()) s.usbAudioName.clear();
    }
    cfg = s.usbCfg;
    audId = s.usbAudioId;
    audName = s.usbAudioName;
    running = s.usbIn != nullptr;
    if (action == "start" || action == "stop") old = takeUsb(s);
    else if (audioChanged && running) old.audio = std::move(s.usbAudio);  // the sound device changed while running
    if (action == "start") {
      oldRtmp = std::move(s.rtmpIn);
      oldSp = std::move(s.spoutIn);
      s.rtmpWanted = false;
      s.spoutWanted = false;
    }
  }
  old = UsbParts();  // joins their threads: outside the lock
  oldRtmp.reset();
  oldSp.reset();
  auto openAudio = [&]() -> std::unique_ptr<AudioCapture> {
    if (audId.empty() && audName.empty()) return nullptr;
    auto a = std::make_unique<AudioCapture>(s.rx.audio());
    a->start(audId, audName, 0, 1);  // channels 1-2; a mono microphone is used on both sides
    return a;
  };
  bool ok = true;
  if (action == "start") {
    s.source.clear();  // the slot now takes its picture from the camera, not NDI
    s.rx.connect("");
    Slot* sp = &s;
    auto cam = std::make_unique<UsbCamReceiver>([sp](FramePtr f) { sp->rx.feedVideo(std::move(f)); });
    ok = cam->start(cfg, err);
    auto aud = ok ? openAudio() : nullptr;
    std::lock_guard<std::mutex> l(rtmpMu_);
    if (ok) {
      s.usbIn = std::move(cam);
      s.usbAudio = std::move(aud);
    }
    s.usbWanted = ok;
  } else if (action.empty() && audioChanged && running) {
    auto aud = openAudio();
    std::lock_guard<std::mutex> l(rtmpMu_);
    if (s.usbIn) s.usbAudio = std::move(aud);
  }
  save();
  return ok;
}

json Switcher::usbJson(Slot& s) {
  UsbCamSettings c;
  std::string audId, audName, fmt;
  StreamStatus ss, as;
  bool active = false, audio = false;
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    c = s.usbCfg;
    audId = s.usbAudioId;
    audName = s.usbAudioName;
    if (s.usbIn) {
      active = true;
      ss = s.usbIn->status();
      fmt = s.usbIn->format();
    }
    if (s.usbAudio) {
      audio = true;
      as = s.usbAudio->status();
    }
  }
  return json{{"id", c.id}, {"name", c.name}, {"width", c.w}, {"height", c.h}, {"fps", c.fps}, {"mirror", c.mirror},
              {"audioId", audId}, {"audioName", audName}, {"active", active},
              {"state", active ? ss.state : std::string("idle")}, {"error", ss.error}, {"format", fmt},
              {"audioState", audio ? as.state : std::string("idle")}, {"audioError", as.error}};
}

json Switcher::spoutJson(Slot& s) {
  SpoutSettings c;
  StreamStatus ss;
  bool active = false;
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    c = s.spoutCfg;
    if (s.spoutIn) {
      active = true;
      ss = s.spoutIn->status();
    }
  }
  return json{{"name", c.name}, {"alpha", c.alpha}, {"flip", c.flip}, {"active", active},
              {"state", active ? ss.state : std::string("idle")}, {"error", ss.error}};
}

// ------------------------------------------------------------------ state
json Switcher::streamJson(Mix& mx) {
  StreamSettings s;
  std::shared_ptr<StreamOut> st;
  std::string e;
  {
    std::lock_guard<std::mutex> l(mx.sm);
    s = mx.streamCfg;
    st = mx.stream;
    e = mx.streamErr;
  }
  const StreamStatus ss = st ? st->status() : StreamStatus();
  json j = streamSettingsJson(s, false);
  j["hasKey"] = !trimStr(s.key).empty();
  j["state"] = ss.state;
  j["error"] = ss.error.empty() ? e : ss.error;
  j["kbps"] = ss.kbps;
  return j;
}

json Switcher::rtmpJson(Slot& s) {
  StreamInSettings c;
  StreamStatus ss;
  bool active = false;
  {
    std::lock_guard<std::mutex> l(rtmpMu_);
    c = s.rtmpCfg;
    if (s.rtmpIn) {
      active = true;
      ss = s.rtmpIn->status();
    }
  }
  json j = rtmpSettingsJson(c);
  j["active"] = active;
  j["state"] = active ? ss.state : "idle";
  j["error"] = ss.error;
  return j;
}

json Switcher::state() {
  SwitcherConfig c;
  std::string outErr;
  {
    std::lock_guard<std::mutex> l(fmtMu_);
    c = cfg_;
    outErr = outputError_;
  }
  json j;
  j["format"] = fmtJson(c.fmt[0]);  // mix 1's format, for older clients; each mix also carries its own
  j["gpu"] = gpuOk_.load();
  j["output"] = outputJson(c, nMixes);
  j["outputError"] = outErr;
  j["layout"] = layoutJson();
  j["audioLatencyMs"] = audioLatencyMs_.load();
  json src = json::array();
  std::string extraIps, groups;
  {
    std::lock_guard<std::mutex> fl(finderMu_);
    if (finder_)
      for (auto& s : finder_->sources())
        if (s.find(c.ndiPrefix + " MIX") == std::string::npos) src.push_back(s);  // hide our own outputs
    extraIps = extraIps_;
    groups = ndiGroups_;
  }
  j["sources"] = src;
  j["discovery"] = {{"extraIps", extraIps}, {"groups", groups}, {"count", (int)src.size()}};
  j["network"] = networkJson();
  j["displays"] = displays_ ? displays_->state() : json{{"screens", json::array()}, {"browser", false}};
  j["inputs"] = json::array();
  for (int i = 0; i < nSlots; i++) {
    FramePtr f = slots_[i].rx.latest();
    {
      auto st = slots_[i].rx.audio().stats();
      json route = json::object();
      for (int m = 0; m < nMixes; m++) route[std::to_string(m + 1)] = kRouteNames[slots_[i].route[m].load()];
      j["inputs"].push_back(
          {{"slot", i + 1}, {"label", slots_[i].label}, {"source", slots_[i].source},
           {"fit", kFitNames[slots_[i].fit.load()]}, {"blur", slots_[i].blur.load()}, {"gain", slots_[i].gain.load()},
           {"pan", slots_[i].pan.load()}, {"mute", slots_[i].mute.load()},
           {"chan", kChanNames[slots_[i].chan.load()]}, {"delayMs", slots_[i].delayMs.load()},
           {"route", route}, {"underruns", st.under}, {"overruns", st.over},
           {"connected", slots_[i].rx.connected()}, {"alpha", f ? f->alpha : false},
           {"w", f ? f->w : 0}, {"h", f ? f->h : 0}, {"rtmp", rtmpJson(slots_[i])}, {"spout", spoutJson(slots_[i])},
           {"usb", usbJson(slots_[i])}, {"avoip", avoip_->inputJson(i)}});
    }
  }
  j["ffmpeg"] = {{"found", !ffmpeg_.empty()}, {"path", ffmpeg_}};
  j["avoip"] = avoip_->stateJson();
  j["spout"] = {{"available", spoutAvailable()}, {"senders", spoutSenders()}};
  j["usbCameras"] = json::array();
  for (const auto& c : usbCameras()) {
    json fl = json::array();
    for (const auto& f : c.formats) fl.push_back({{"w", f.w}, {"h", f.h}, {"fps", f.fps}, {"codec", f.codec}});
    j["usbCameras"].push_back({{"id", c.id}, {"name", c.name}, {"formats", fl}});
  }
  j["audioDevices"] = json::array();
  for (const auto& d : audioCaptureDevices())
    j["audioDevices"].push_back({{"id", d.id}, {"name", d.name}, {"channels", d.channels}, {"rate", d.rate}});
  j["ext"] = json::array();
  {
    std::lock_guard<std::mutex> l(extMu_);
    for (int e = 0; e < kExtAudio; e++) {
      ExtAudio& x = ext_[e];
      StreamStatus st;
      if (x.cap) st = x.cap->status();
      const auto rs = x.ring.stats();
      json route = json::object();
      for (int m = 0; m < nMixes; m++) route[std::to_string(m + 1)] = kRouteNames[x.route[m].load()];
      j["ext"].push_back({{"id", e + 1}, {"label", x.label}, {"device", x.device}, {"deviceName", x.deviceName},
                          {"chans", extChansText(x.chL.load(), x.chR.load())}, {"gain", x.gain.load()},
                          {"pan", x.pan.load()}, {"mute", x.mute.load()}, {"delayMs", x.delayMs.load()},
                          {"route", route}, {"follow", x.follow.load()}, {"state", st.state}, {"error", st.error},
                          {"channels", x.cap ? x.cap->deviceChannels() : 0},
                          {"rate", x.cap ? x.cap->deviceRate() : 0}, {"underruns", rs.under}});
    }
  }
  j["mixes"] = json::array();
  for (int m = 0; m < nMixes; m++) {
    Mix& mx = mixes_[m];
    json aes = aes67OutJson(m), avoip = avoip_->mixJson(m);
    std::lock_guard<std::mutex> l(mx.m);
    j["mixes"].push_back(
        {{"id", m + 1}, {"ndiName", c.ndiPrefix + " MIX " + std::to_string(m + 1)},
         {"decklink", c.decklink[m]}, {"cardClock", mx.cardDriven.load()}, {"format", fmtJson(c.fmt[m])},
         {"program", mx.program}, {"preview", mx.preview},
         {"transition", {{"type", mx.type == 0 ? "mix" : "wipe"}, {"durationMs", mx.durMs},
                         {"active", mx.autoActive}, {"progress", mx.progress}}},
         {"ftb", mx.ftbOn}, {"lt", mx.ltOn},
         {"dsk", {{"input", mx.dskInput}, {"on", mx.dskOn}}},
         {"volume", mx.volume}, {"mute", mx.mute}, {"delayMs", mx.delayMs},
         {"cardUnderruns", mx.audio->underruns.load()}, {"stream", streamJson(mx)},
         {"record", recordJson(mx)}, {"ndi", c.ndi[m]}, {"aes67", aes}, {"avoip", avoip}});
  }
  j["lt"] = lt_.get();
  return j;
}

// -------------------------------------------------------------- thumbnails
std::vector<uint8_t> Switcher::thumb(const std::string& kind, int idx, int width, int quality) {
  FramePtr f;
  if (kind == "pgm") f = mixOutput(idx - 1);
  else if (kind == "pvw" && validMix(idx)) {
    int p;
    {
      std::lock_guard<std::mutex> l(mixes_[idx - 1].m);
      p = mixes_[idx - 1].preview;
    }
    f = inputFrame(p);
  } else if (kind == "in") f = inputFrame(idx);

  const int tw = std::clamp(width, 64, 1280) & ~1;
  const int th = (tw * 9 / 16) & ~1;
  const int q = std::clamp(quality, 20, 95);
  const uint64_t fid = f ? f->id : 0;
  const std::string key = kind + ":" + std::to_string(idx) + ":" + std::to_string(tw) + ":" + std::to_string(q);
  {  // same frame, same size: reuse the JPEG (several tiles / viewers share the work)
    std::lock_guard<std::mutex> l(thumbMu_);
    auto it = thumbCache_.find(key);
    if (it != thumbCache_.end() && it->second.id == fid) return it->second.jpg;
  }

  std::vector<uint8_t> rgb((size_t)tw * th * 3, 0);
  const uint8_t* base = f ? f->pixels() : nullptr;
  if (base && f->w > 0 && f->h > 0) {
    // letterbox the source into 16:9; each output pixel averages n x n samples (n grows with the shrink
    // factor, up to 4) so fine detail is smoothed instead of aliasing
    const float sa = (float)f->w / f->h, da = (float)tw / th;
    const int dw = sa > da ? tw : std::max(2, (int)(th * sa)), dh = sa > da ? std::max(2, (int)(tw / sa)) : th;
    const int ox = (tw - dw) / 2, oy = (th - dh) / 2;
    const float sx = (float)f->w / dw, sy = (float)f->h / dh;
    const int n = std::clamp((int)std::ceil(std::max(sx, sy)), 1, 4);
    const int div = n * n;
    for (int y = 0; y < dh; y++) {
      for (int x = 0; x < dw; x++) {
        int sb = 0, sg = 0, sr = 0;
        for (int j = 0; j < n; j++) {
          const int py = std::min(f->h - 1, (int)((y + (j + 0.5f) / n) * sy));
          for (int i = 0; i < n; i++) {
            const int pxl = std::min(f->w - 1, (int)((x + (i + 0.5f) / n) * sx));
            const uint8_t* sp = base + ((size_t)py * f->w + pxl) * 4;
            sb += sp[0];
            sg += sp[1];
            sr += sp[2];
          }
        }
        uint8_t* o = &rgb[((size_t)(y + oy) * tw + (x + ox)) * 3];
        o[0] = (uint8_t)(sr / div);
        o[1] = (uint8_t)(sg / div);
        o[2] = (uint8_t)(sb / div);
      }
    }
  }
  std::vector<uint8_t> jpg;
  stbi_write_jpg_to_func(
      [](void* ctx, void* data, int n) {
        auto* v = (std::vector<uint8_t>*)ctx;
        v->insert(v->end(), (uint8_t*)data, (uint8_t*)data + n);
      },
      &jpg, tw, th, 3, rgb.data(), q);
  {
    std::lock_guard<std::mutex> l(thumbMu_);
    if (thumbCache_.size() > 256) thumbCache_.clear();
    thumbCache_[key] = ThumbEntry{fid, jpg};
  }
  return jpg;
}

// ------------------------------------------------------------ persistence
void Switcher::save() {
  std::lock_guard<std::mutex> l(cfgMu_);
  SwitcherConfig c;
  {
    std::lock_guard<std::mutex> fl(fmtMu_);
    c = cfg_;
  }
  const int nS = std::max(nSlots, keepSlots_), nM = std::max(nMixes, keepMixes_);
  auto routes = [&](const std::array<std::atomic<int>, kMaxMixes>& r) {
    json a = json::array();
    for (int m = 0; m < nM; m++) a.push_back(kRouteNames[r[m].load()]);
    return a;
  };
  json j;
  j["layout"] = {{"inputs", c.layoutInputs}, {"mixes", c.layoutMixes}};
  j["output"] = outputJson(c, nM);
  j["slots"] = json::array();
  for (int i = 0; i < nS; i++) {
    Slot& s = slots_[i];
    j["slots"].push_back({{"label", s.label}, {"source", s.source}, {"fit", kFitNames[s.fit.load()]}, {"blur", s.blur.load()},
                          {"gain", s.gain.load()}, {"pan", s.pan.load()}, {"mute", s.mute.load()},
                          {"chan", kChanNames[s.chan.load()]}, {"delayMs", s.delayMs.load()},
                          {"route", routes(s.route)},
                          {"rtmp", rtmpSettingsJson(s.rtmpCfg)}, {"rtmpActive", s.rtmpWanted},
                          {"spout", json{{"name", s.spoutCfg.name}, {"alpha", s.spoutCfg.alpha}, {"flip", s.spoutCfg.flip}}},
                          {"spoutActive", s.spoutWanted},
                          {"usb", json{{"id", s.usbCfg.id}, {"name", s.usbCfg.name}, {"width", s.usbCfg.w},
                                       {"height", s.usbCfg.h}, {"fps", s.usbCfg.fps},
                                       {"mirror", s.usbCfg.mirror}, {"audioId", s.usbAudioId},
                                       {"audioName", s.usbAudioName}}},
                          {"usbActive", s.usbWanted}});
  }
  j["ext"] = json::array();
  {
    std::lock_guard<std::mutex> el(extMu_);
    for (auto& x : ext_)
      j["ext"].push_back({{"label", x.label}, {"device", x.device}, {"deviceName", x.deviceName},
                          {"chans", extChansText(x.chL.load(), x.chR.load())}, {"gain", x.gain.load()},
                          {"pan", x.pan.load()}, {"mute", x.mute.load()}, {"delayMs", x.delayMs.load()},
                          {"route", routes(x.route)}, {"follow", x.follow.load()}});
  }
  j["mixes"] = json::array();
  for (int k = 0; k < nM; k++) {
    Mix& m = mixes_[k];
    json aes;
    {
      std::lock_guard<std::mutex> al(m.aesMu);
      aes = {{"on", m.aesOn}, {"name", m.aesCfg.name}, {"address", m.aesCfg.addr}, {"port", m.aesCfg.port}};
    }
    std::lock_guard<std::mutex> ml(m.m);
    std::lock_guard<std::mutex> sl(m.sm);
    j["mixes"].push_back({{"type", m.type == 0 ? "mix" : "wipe"}, {"durationMs", m.durMs}, {"volume", m.volume},
                          {"delayMs", m.delayMs}, {"stream", streamSettingsJson(m.streamCfg, true)},
                          {"record", {{"folder", m.recFolder}, {"format", m.recFormat},
                                      {"encoder", m.recCfg.encoder}, {"bitrateKbps", m.recCfg.bitrateKbps},
                                      {"audioKbps", m.recCfg.audioKbps}}},
                          {"aes67", aes}});
  }
  j["lt"] = lt_.get();
  j["audioLatencyMs"] = audioLatencyMs_.load();
  {
    std::lock_guard<std::mutex> fl(finderMu_);
    j["discovery"] = {{"extraIps", extraIps_}, {"groups", ndiGroups_}};
  }
  {
    std::lock_guard<std::mutex> nl(netMu_);
    j["network"] = {{"adapter", netId_}, {"adapterName", netName_}, {"restrict", netRestrict_},
                    {"aes67Adapter", aesId_}, {"aes67AdapterName", aesName_},
                    {"sapAddress", sapAddr_}, {"sapPort", sapPort_}};
  }
  j["displays"] = displays_ ? displays_->saveJson() : displaysSaved_;
  j["avoip"] = avoip_->saveJson();
  std::ofstream(cfg_.configPath) << j.dump(2);
}

void Switcher::load() {
  std::ifstream in(cfg_.configPath);
  if (!in) return;
  json j = json::parse(in, nullptr, false);
  if (j.is_discarded()) return;
  try {
    if (j.contains("slots") && j["slots"].is_array()) keepSlots_ = std::min((int)j["slots"].size(), kMaxSlots);
    if (j.contains("mixes") && j["mixes"].is_array()) keepMixes_ = std::min((int)j["mixes"].size(), kMaxMixes);
    if (j.contains("slots"))
      for (size_t i = 0; i < j["slots"].size() && i < (size_t)kMaxSlots; i++) {
        slots_[i].label = j["slots"][i].value("label", slots_[i].label);
        slots_[i].source = j["slots"][i].value("source", "");
        slots_[i].fit = fitFromName(j["slots"][i].value("fit", "fit"));
        slots_[i].blur = std::clamp(j["slots"][i].value("blur", 50), 0, 100);
        slots_[i].gain = j["slots"][i].value("gain", 1.0f);
        slots_[i].pan = j["slots"][i].value("pan", 0.0f);
        slots_[i].mute = j["slots"][i].value("mute", false);
        slots_[i].chan = chanFromName(j["slots"][i].value("chan", "auto"));
        slots_[i].rx.setChanMode(slots_[i].chan.load());
        slots_[i].delayMs = j["slots"][i].value("delayMs", 0);
        if (j["slots"][i].contains("rtmp") && j["slots"][i]["rtmp"].is_object())
          slots_[i].rtmpCfg = rtmpSettingsFrom(j["slots"][i]["rtmp"], slots_[i].rtmpCfg);
        slots_[i].rtmpWanted = j["slots"][i].value("rtmpActive", false);
        if (j["slots"][i].contains("spout") && j["slots"][i]["spout"].is_object()) {
          const json& sp = j["slots"][i]["spout"];
          slots_[i].spoutCfg.name = sp.value("name", std::string());
          slots_[i].spoutCfg.alpha = sp.value("alpha", false);
          slots_[i].spoutCfg.flip = sp.value("flip", false);
        }
        slots_[i].spoutWanted = j["slots"][i].value("spoutActive", false);
        if (j["slots"][i].contains("usb") && j["slots"][i]["usb"].is_object()) {
          const json& u = j["slots"][i]["usb"];
          slots_[i].usbCfg.id = u.value("id", std::string());
          slots_[i].usbCfg.name = u.value("name", std::string());
          slots_[i].usbCfg.w = u.value("width", 0);
          slots_[i].usbCfg.h = u.value("height", 0);
          slots_[i].usbCfg.fps = u.value("fps", 0.0);
          slots_[i].usbCfg.mirror = u.value("mirror", false);
          slots_[i].usbAudioId = u.value("audioId", std::string());
          slots_[i].usbAudioName = u.value("audioName", std::string());
        }
        slots_[i].usbWanted = j["slots"][i].value("usbActive", false);
        if (j["slots"][i].contains("route"))
          for (int m = 0; m < kMaxMixes && m < (int)j["slots"][i]["route"].size(); m++)
            slots_[i].route[m] = routeFromName(j["slots"][i]["route"][m].get<std::string>());
      }
    if (j.contains("ext") && j["ext"].is_array())
      for (size_t e = 0; e < j["ext"].size() && e < (size_t)kExtAudio; e++) {
        const json& o = j["ext"][e];
        ExtAudio& x = ext_[e];
        x.label = o.value("label", x.label);
        x.device = o.value("device", std::string());
        x.deviceName = o.value("deviceName", std::string());
        int a, b;
        if (extChansFrom(o.value("chans", std::string("1-2")), a, b)) {
          x.chL = a;
          x.chR = b;
        }
        x.gain = std::clamp(o.value("gain", 1.0f), 0.f, 4.f);
        x.pan = std::clamp(o.value("pan", 0.0f), -1.f, 1.f);
        x.mute = o.value("mute", false);
        x.delayMs = std::clamp(o.value("delayMs", 0), 0, 500);
        x.follow = std::clamp(o.value("follow", 0), 0, kMaxSlots);
        if (o.contains("route"))
          for (int m = 0; m < kMaxMixes && m < (int)o["route"].size(); m++)
            x.route[m] = routeFromName(o["route"][m].get<std::string>());
      }
    if (j.contains("mixes"))
      for (size_t i = 0; i < j["mixes"].size() && i < (size_t)kMaxMixes; i++) {
        mixes_[i].type = j["mixes"][i].value("type", "mix") == "wipe" ? 1 : 0;
        mixes_[i].durMs = j["mixes"][i].value("durationMs", 1000);
        mixes_[i].volume = j["mixes"][i].value("volume", 1.0f);
        mixes_[i].delayMs = j["mixes"][i].value("delayMs", 0);
        if (j["mixes"][i].contains("stream") && j["mixes"][i]["stream"].is_object())  // never started by itself
          mixes_[i].streamCfg = streamSettingsFrom(j["mixes"][i]["stream"], mixes_[i].streamCfg);
        if (j["mixes"][i].contains("record") && j["mixes"][i]["record"].is_object()) {
          const json& r = j["mixes"][i]["record"];
          Mix& mx = mixes_[i];
          mx.recFolder = r.value("folder", std::string());
          const std::string fm = r.value("format", std::string("mp4"));
          if (fm == "mp4" || fm == "mov" || fm == "mkv") mx.recFormat = fm;
          mx.recCfg.encoder = r.value("encoder", mx.recCfg.encoder);
          mx.recCfg.bitrateKbps = std::clamp(r.value("bitrateKbps", mx.recCfg.bitrateKbps), 1000, 150000);
          mx.recCfg.audioKbps = std::clamp(r.value("audioKbps", mx.recCfg.audioKbps), 64, 320);
        }
        if (j["mixes"][i].contains("aes67") && j["mixes"][i]["aes67"].is_object()) {  // started by start()
          const json& a = j["mixes"][i]["aes67"];
          Mix& mx = mixes_[i];
          Aes67SendSettings s = mx.aesCfg;
          s.name = a.value("name", s.name);
          s.addr = a.value("address", s.addr);
          s.port = a.value("port", s.port);
          Aes67SendSettings check = s;
          if (check.name.empty()) check.name = "x";
          std::string e;
          if (aes67CheckSend(check, e)) {
            mx.aesCfg = s;
            mx.aesOn = a.value("on", false);
          }
        }
      }
    if (j.contains("output") && j["output"].is_object()) {  // command-line values win over saved ones
      const json& o = j["output"];
      auto fromJson = [](Format f, const json& s) {
        f.w = s.value("width", f.w);
        f.h = s.value("height", f.h);
        return withFps(f, s.value("fps", (double)f.fpsN / f.fpsD));
      };
      const bool perMix = o.contains("mixes") && o["mixes"].is_array();
      if (!cfg_.fmtFromCli)
        for (int k = 0; k < kMaxMixes; k++) {
          Format f = fromJson(cfg_.fmt[k], o);  // older files: one format for both mixes
          if (perMix && k < (int)o["mixes"].size() && o["mixes"][k].is_object()) f = fromJson(f, o["mixes"][k]);
          if (formatSane(f)) cfg_.fmt[k] = f;
        }
      if (!cfg_.ndiFromCli && o.contains("ndiPrefix")) {
        const std::string p = o["ndiPrefix"].get<std::string>();
        if (!p.empty() && p.size() <= 40) cfg_.ndiPrefix = p;
      }
      if (!cfg_.cardFromCli) {
        if (o.contains("decklink") && o["decklink"].is_array())  // older files
          for (size_t k = 0; k < o["decklink"].size() && k < (size_t)kMaxMixes; k++)
            cfg_.decklink[k] = std::clamp(o["decklink"][k].get<int>(), -1, 15);
        if (perMix)
          for (int k = 0; k < kMaxMixes && k < (int)o["mixes"].size(); k++)
            if (o["mixes"][k].is_object() && o["mixes"][k].contains("decklink"))
              cfg_.decklink[k] = std::clamp(o["mixes"][k]["decklink"].get<int>(), -1, 15);
      }
      if (perMix)
        for (int k = 0; k < kMaxMixes && k < (int)o["mixes"].size(); k++)
          if (o["mixes"][k].is_object() && o["mixes"][k].contains("ndi") && o["mixes"][k]["ndi"].is_boolean())
            cfg_.ndi[k] = o["mixes"][k]["ndi"].get<bool>();
    }
    if (j.contains("discovery") && j["discovery"].is_object()) {
      extraIps_ = j["discovery"].value("extraIps", "");
      ndiGroups_ = j["discovery"].value("groups", "");
    }
    if (j.contains("network") && j["network"].is_object()) {
      netId_ = j["network"].value("adapter", std::string());
      netName_ = j["network"].value("adapterName", std::string());
      aesId_ = j["network"].value("aes67Adapter", std::string());
      aesName_ = j["network"].value("aes67AdapterName", std::string());
      aes67SetAdapter(aesId_, aesName_);
      const std::string sapAddr = j["network"].value("sapAddress", std::string(kAes67SapAddr));
      const int sapPort = j["network"].value("sapPort", kAes67SapPort);
      if (aes67SetSap(sapAddr, sapPort)) {
        sapAddr_ = sapAddr;
        sapPort_ = sapPort;
      }
      netRestrict_ = j["network"].value("restrict", false);
    }
    if (j.contains("lt")) lt_.set(j["lt"]);
    if (j.contains("avoip")) avoip_->load(j["avoip"]);
    if (j.contains("displays") && j["displays"].is_array()) displaysSaved_ = j["displays"];
    audioLatencyMs_ = std::clamp(j.value("audioLatencyMs", 60), 20, 500);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[config] ignoring bad config: %s\n", e.what());
  }
}
