#include "avoip.h"

#include <cmath>

using json = nlohmann::json;

#ifndef HAVE_EASYAVOIP

struct Avoip::Impl {
  json saved = json::object();  // kept, so that a build without EasyAVoIP does not lose the settings
};
bool Avoip::available() { return false; }
Avoip::Avoip(const std::string&, const std::string&, AvoipHooks) : d_(new Impl) {}
Avoip::~Avoip() = default;
void Avoip::load(const json& j) { d_->saved = j; }
json Avoip::saveJson() { return d_->saved; }
void Avoip::start() {}
std::shared_ptr<GpuTap> Avoip::mixStart(int, const Format&) { return nullptr; }
void Avoip::mixStop(int) {}
void Avoip::mixAudio(int, const float*, const float*, int, int64_t) {}
static bool notBuilt(std::string& err) {
  err = "This copy of EasySwitcher was built without EasyAVoIP.";
  return false;
}
bool Avoip::setMix(int, const json&, std::string& err) { return notBuilt(err); }
json Avoip::mixJson(int) { return {{"on", false}, {"state", "off"}, {"error", ""}}; }
bool Avoip::setInput(int, const json&, std::string& err) { return notBuilt(err); }
void Avoip::release(int) {}
bool Avoip::active(int) { return false; }
json Avoip::inputJson(int) { return {{"active", false}, {"state", "idle"}, {"error", ""}}; }
void Avoip::soundChanged(int, int, bool) {}
json Avoip::stateJson() { return {{"available", false}, {"error", ""}, {"sources", json::array()}}; }
int Avoip::api(const std::string&, const std::string&, const std::string&, std::string& reply) {
  std::string e;
  notBuilt(e);
  reply = json{{"error", {{"code", "not_available"}, {"message", e}}}}.dump();
  return 404;
}

#else

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "avoip_media.h"
#include "easyavoip/clock.h"
#include "easyavoip/controller.h"
#include "easyavoip/receiver.h"
#include "easyavoip/resampler.h"
#include "easyavoip/udp.h"
#include "encoder.h"
#include "http.h"
#include "model_json.h"

using namespace eav;

namespace {

// Fixed ports, so the devices can also be added by address. 8790 is left to the EasyAVOIP programs on this PC.
constexpr uint16_t kSenderPort = 8792, kReceiverPort = 8793;

std::string mixId(int m) { return "mix-" + std::to_string(m + 1); }
std::string inputId(int s) { return "input-" + std::to_string(s + 1); }
int indexOf(const std::string& id, const char* prefix, int count) {  // 0-based, or -1
  const std::string p = prefix;
  if (id.compare(0, p.size(), p) != 0) return -1;
  const int n = std::atoi(id.c_str() + p.size());
  return n >= 1 && n <= count ? n - 1 : -1;
}

std::string computerName() {
  wchar_t w[256];
  DWORD n = 256;
  if (!GetComputerNameExW(ComputerNameDnsHostname, w, &n) || !n) return "PC";
  char s[256] = {};
  WideCharToMultiByte(CP_UTF8, 0, w, int(n), s, sizeof s - 1, nullptr, nullptr);
  return std::string(s).substr(0, 40);
}

std::string str(const json& j, const char* k, const std::string& d = "") {
  return j.is_object() && j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : d;
}

json routeJson(const std::optional<Route>& r) { return r ? json(toJson(*r)) : json(); }
std::optional<Route> routeFrom(const json& j, const char* k) {
  Route r;
  std::string e;
  if (!j.contains(k) || !j[k].is_object() || !fromJson(j[k], r, e)) return std::nullopt;
  return r;
}

int errorReply(const ApiError& e, std::string& reply) {
  reply = json{{"error", {{"code", e.code.empty() ? "failed" : e.code}, {"message", e.message}}}}.dump();
  return e.status >= 400 ? e.status : 502;
}
int badRequest(const std::string& m, std::string& reply) { return errorReply({400, "bad_request", m}, reply); }

std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> v(1);
  for (char c : s)
    if (c == '/') v.emplace_back();
    else v.back() += c;
  return v;
}

}  // namespace

// Locks: `mu` guards the settings and the list of things running. No hook is called with it held, and the library's
// callbacks only leave a job for the worker thread.
struct Avoip::Impl {
  struct MixOut {
    bool on = true, multicast = false;
    int kbps = 0;  // 0 = automatic
    uint32_t mcastBase = 0;
    // running
    bool running = false;
    Format fmt;
    std::shared_ptr<GpuTap> tap;
    std::shared_ptr<MixEncoder> enc;
    std::string error;
    std::mutex am;  // sound
    bool audioOn = false;
    ClockFollower clock{2, kAudioRate};
    std::vector<float> in, out;
  };
  struct SlotIn {
    std::optional<Route> route, audioRoute;
    bool alpha = true;
    OnLoss onLoss = OnLoss::Hold;
    int delayMs = 0;
    bool muted = false;
    std::string senderName, sourceName;  // as last seen, for when the sender is away
    std::shared_ptr<AvoipInput> in;      // made for the first route
    std::atomic<bool> statusDue{false};
  };

  std::mutex op;  // one route change at a time, from here or from a controller; taken before mu

  const AvoipHooks hook;
  const std::string version;
  uint32_t iface = 0;
  DiscoveryConfig disco;

  std::mutex mu;
  std::string senderId, receiverId, senderName, receiverName;
  std::vector<std::string> addresses;
  MixOut mix[kMaxMixes];
  SlotIn slot[kMaxSlots];
  std::string error;

  std::shared_ptr<Sender> tx;
  std::shared_ptr<Receiver> rx;  // made anew when an input is renamed
  std::shared_ptr<Controller> ctl;
  std::shared_ptr<Browser> browser;
  std::atomic<uint64_t> version_{1};
  std::atomic<bool> keyframe[kMaxMixes] = {};
  std::vector<std::string> labels;  // as the receiver announces them; worker only

  std::mutex jm;
  std::condition_variable jcv;
  std::deque<std::function<void()>> jobs;
  bool quit = false;
  std::thread worker;

  Impl(const std::string& ip, const std::string& v, AvoipHooks h) : hook(std::move(h)), version(v) {
    if (!ip.empty() && parseIpv4(ip, iface)) disco.interfaces = {iface};
    const std::string pc = computerName();
    senderName = "EasySwitcher mixes (" + pc + ")";
    receiverName = "EasySwitcher inputs (" + pc + ")";
  }

  void post(std::function<void()> f) {
    {
      std::lock_guard<std::mutex> l(jm);
      if (quit) return;
      jobs.push_back(std::move(f));
    }
    jcv.notify_one();
  }

  std::shared_ptr<Receiver> receiver() {
    std::lock_guard<std::mutex> l(mu);
    return rx;
  }

  void bump() { version_++; }

  // ------------------------------------------------------------ outputs
  SourceConfig sourceConfig(int m, const VideoFormat& v) {  // mu held
    SourceConfig c;
    c.info.id = mixId(m);
    c.info.name = "Mix " + std::to_string(m + 1);
    c.info.video = v;
    c.info.audio = AudioFormat();
    c.info.editable = {kEditBitrate};
    c.multicastBase = mix[m].mcastBase;
    c.preferMulticast = mix[m].multicast;
    return c;
  }

  // Makes what runs match the settings of a mix. `again`: the source itself has to change too.
  void applyMix(int m, bool again) {
    std::shared_ptr<MixEncoder> old;
    bool save = false;
    {
      std::lock_guard<std::mutex> l(mu);
      old = std::move(mix[m].enc);
      mix[m].enc.reset();
    }
    old.reset();  // joins its thread: outside the lock
    {
      std::lock_guard<std::mutex> l(mu);
      MixOut& x = mix[m];
      if (!tx || !x.running) return;
      const std::string id = mixId(m);
      x.error.clear();
      VideoFormat v;
      bool ok = x.on;
      if (ok && !avoipVideoFormat(x.fmt, x.kbps ? x.kbps : avoipAutoKbps(x.fmt), v)) {
        x.error = "This picture size, frame rate and bitrate are more than EasyAVoIP allows (H.265 level 5.1: up to 3840 x 2160 at 60).";
        ok = false;
      }
      if (tx->hasSource(id) && (!ok || again)) tx->removeSource(id);
      if (ok) {
        if (tx->hasSource(id)) {
          tx->setVideoFormat(id, v);  // the receivers stay
        } else {
          std::string e;
          if (!tx->addSource(sourceConfig(m, v), &e)) {
            x.error = e.empty() ? "The source could not be added." : e;
            ok = false;
          } else if (const uint32_t base = tx->source(id).multicastBase; base != x.mcastBase) {
            x.mcastBase = base;  // keeps its multicast address from now on
            save = true;
          }
        }
      }
      if (ok) x.enc = std::make_shared<MixEncoder>(*tx, id, x.fmt, v, x.tap);
      std::lock_guard<std::mutex> al(x.am);
      x.audioOn = ok;
      x.clock.reset();
    }
    bump();
    if (save) hook.save();
  }

  // ------------------------------------------------------------- inputs
  AvoipInput::Want want(const SlotIn& s) const { return {s.route, s.audioRoute, s.alpha, s.onLoss}; }

  std::shared_ptr<AvoipInput> player(int i) {  // mu held
    SlotIn& s = slot[i];
    if (s.in) return s.in;
    AvoipInput::Config c;
    c.receiverId = receiverId;
    c.outputId = inputId(i);
    c.browser = browser;
    c.interfaceAddr = iface;
    c.receiverName = [this] {
      std::lock_guard<std::mutex> l(mu);
      return receiverName;
    };
    c.video = [this, i](FramePtr f) { hook.video(i, std::move(f)); };
    c.audio = [this, i](const float* d, size_t n, int ch) { hook.audio(i, d, int(n), ch); };
    c.changed = [this, i] {
      if (!slot[i].statusDue.exchange(true)) post([this, i] { status(i); });
    };
    s.in = std::make_shared<AvoipInput>(c);
    return s.in;
  }

  void status(int i) {
    slot[i].statusDue = false;
    const std::string other = hook.usedBy(i);
    std::shared_ptr<AvoipInput> in;
    std::shared_ptr<Receiver> r;
    OutputStatus v, a;
    {
      std::lock_guard<std::mutex> l(mu);
      in = slot[i].in;
      r = rx;
      if (!slot[i].route && !slot[i].audioRoute) in.reset();
    }
    if (in) {
      const AvoipInput::State s = in->state();
      v = s.video;
      a = s.audio;
    } else if (!other.empty()) {
      v.message = "Used by " + other;
    }
    if (!r) return;
    r->setStatus(inputId(i), v);
    r->setAudioStatus(inputId(i), a);
  }

  // A controller changed a route of input i (the receiver already has the new one).
  void routed(int i) {
    std::lock_guard<std::mutex> one(op);
    const auto r = receiver();
    const auto o = r ? r->output(inputId(i)) : std::nullopt;
    if (!o) return;
    bool any;
    {
      std::lock_guard<std::mutex> l(mu);
      any = o->route || o->audioRoute;
    }
    if (any) hook.takeOver(i);
    std::shared_ptr<AvoipInput> in;
    AvoipInput::Want w;
    {
      std::lock_guard<std::mutex> l(mu);
      slot[i].route = o->route;
      slot[i].audioRoute = o->audioRoute;
      remember(i);
      in = any ? player(i) : slot[i].in;
      w = want(slot[i]);
    }
    if (in) in->follow(w);
    if (!o->route && hook.usedBy(i).empty()) hook.clear(i);
    status(i);
    bump();
    hook.save();
  }

  // The names of the routed source, while it can be seen. mu held.
  void remember(int i) {
    SlotIn& s = slot[i];
    const auto& r = s.route ? s.route : s.audioRoute;
    if (!r) {
      s.senderName.clear();
      s.sourceName.clear();
      return;
    }
    if (!ctl) return;
    for (const auto& d : ctl->devices()) {
      if (d.info.id.empty() || (r->deviceId.empty() ? d.address != r->address : d.info.id != r->deviceId)) continue;
      s.senderName = d.info.name;
      for (const auto& x : d.sources)
        if (x.id == r->sourceId) s.sourceName = x.name;
    }
  }

  void startReceiver(std::vector<std::string> names) {
    std::shared_ptr<Receiver> old;
    ReceiverConfig c;
    {
      std::lock_guard<std::mutex> l(mu);
      old = std::move(rx);
      rx.reset();
      c.deviceId = receiverId;
      c.name = receiverName;
      for (int i = 0; i < nSlots; i++) {
        OutputInfo o;
        o.id = inputId(i);
        o.name = names[i];
        o.accept = AvoipInput::accept();
        o.route = slot[i].route;
        o.audioRoute = slot[i].audioRoute;
        o.settings.onLoss = slot[i].onLoss;
        o.settings.audioOffsetMs = slot[i].delayMs;
        o.settings.audioMuted = slot[i].muted;
        c.outputs.push_back(o);
      }
    }
    old.reset();
    labels = std::move(names);
    c.softwareName = "EasySwitcher";
    c.softwareVersion = version;
    c.interfaceAddr = iface;
    c.discovery = disco;
    std::shared_ptr<Receiver> r;
    std::string e;
    for (uint16_t port : {kReceiverPort, uint16_t(0)}) {
      c.controlPort = port;
      r = std::make_shared<Receiver>(c);
      r->onRoute([this](const std::string& id, const std::optional<Route>&) { later(id); });
      r->onAudioRoute([this](const std::string& id, const std::optional<Route>&) { later(id); });
      r->onSettings([this](const std::string& id, const OutputSettings& s) {
        const int i = indexOf(id, "input-", nSlots);
        if (i >= 0) post([this, i, s] { settings(i, s); });
      });
      r->onRename([this](const std::string& n) {
        post([this, n] {
          {
            std::lock_guard<std::mutex> l(mu);
            receiverName = n;
          }
          hook.save();
        });
      });
      e.clear();
      if (r->start(&e)) break;
      r.reset();
    }
    {
      std::lock_guard<std::mutex> l(mu);
      rx = r;
      if (!r) error = "EasyAVoIP inputs could not start: " + e;
    }
    if (!e.empty()) std::fprintf(stderr, "[easyavoip] inputs: %s\n", e.c_str());
    for (int i = 0; i < nSlots; i++) status(i);
  }

  void later(const std::string& id) {
    const int i = indexOf(id, "input-", nSlots);
    if (i >= 0) post([this, i] { routed(i); });
  }

  void settings(int i, const OutputSettings& s) {
    const int delay = std::clamp(s.audioOffsetMs, 0, 500);  // the sound of an input cannot be moved earlier
    std::shared_ptr<AvoipInput> in;
    AvoipInput::Want w;
    std::shared_ptr<Receiver> r;
    {
      std::lock_guard<std::mutex> l(mu);
      slot[i].onLoss = s.onLoss;
      slot[i].delayMs = delay;
      slot[i].muted = s.audioMuted;
      in = slot[i].in;
      w = want(slot[i]);
      r = rx;
    }
    if (delay != s.audioOffsetMs && r) {
      OutputSettings c = s;
      c.audioOffsetMs = delay;
      r->setSettings(inputId(i), c);
    }
    if (in) in->follow(w);
    hook.sound(i, delay, s.audioMuted);
    hook.save();
  }

  void work() {
    auto nextLook = std::chrono::steady_clock::now();
    for (;;) {
      std::function<void()> job;
      {
        std::unique_lock<std::mutex> l(jm);
        jcv.wait_until(l, nextLook, [&] { return quit || !jobs.empty(); });
        if (quit) return;
        if (!jobs.empty()) {
          job = std::move(jobs.front());
          jobs.pop_front();
        }
      }
      if (job) {
        job();
        continue;
      }
      nextLook = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      std::vector<std::string> now = names();
      if (now != labels) startReceiver(std::move(now));  // an input was renamed
      else
        for (int i = 0; i < nSlots; i++) status(i);  // NDI and so on may have come or gone
      std::lock_guard<std::mutex> l(mu);
      for (int i = 0; i < nSlots; i++)
        if (slot[i].route || slot[i].audioRoute) remember(i);
    }
  }

  std::vector<std::string> names() {
    std::vector<std::string> v;
    for (int i = 0; i < nSlots; i++) {
      const std::string n = hook.label(i), def = "Input " + std::to_string(i + 1);
      v.push_back(n.empty() || n == def ? def : std::to_string(i + 1) + ": " + n);
    }
    return v;
  }
};

bool Avoip::available() { return true; }

Avoip::Avoip(const std::string& ip, const std::string& version, AvoipHooks hooks)
    : d_(new Impl(ip, version, std::move(hooks))) {}

Avoip::~Avoip() {
  {
    std::lock_guard<std::mutex> l(d_->jm);
    d_->quit = true;
  }
  d_->jcv.notify_all();
  if (d_->worker.joinable()) d_->worker.join();
  if (d_->ctl) d_->ctl->stop();
  for (int m = 0; m < kMaxMixes; m++) mixStop(m);
  for (auto& s : d_->slot) {
    std::shared_ptr<AvoipInput> in;
    {
      std::lock_guard<std::mutex> l(d_->mu);
      in = std::move(s.in);
      s.in.reset();
    }
    in.reset();  // ends its sessions
  }
  if (d_->rx) d_->rx->stop();
  if (d_->tx) d_->tx->stop();
  if (d_->browser) d_->browser->stop();
}

void Avoip::load(const json& j) {
  std::lock_guard<std::mutex> l(d_->mu);
  if (!j.is_object()) return;
  d_->senderId = str(j, "senderId");
  d_->receiverId = str(j, "receiverId");
  d_->senderName = str(j, "senderName", d_->senderName);
  d_->receiverName = str(j, "receiverName", d_->receiverName);
  if (j.contains("addresses") && j["addresses"].is_array())
    for (const auto& a : j["addresses"])
      if (a.is_string()) d_->addresses.push_back(a.get<std::string>());
  if (j.contains("mixes") && j["mixes"].is_array())
    for (size_t m = 0; m < j["mixes"].size() && m < size_t(kMaxMixes); m++) {
      const json& o = j["mixes"][m];
      if (!o.is_object()) continue;
      d_->mix[m].on = o.value("on", true);
      d_->mix[m].multicast = o.value("multicast", false);
      const int k = o.value("bitrateKbps", 0);
      d_->mix[m].kbps = k ? std::clamp(k, 500, 160000) : 0;
      d_->mix[m].mcastBase = o.value("multicastBase", 0u);
    }
  if (j.contains("inputs") && j["inputs"].is_array())
    for (size_t i = 0; i < j["inputs"].size() && i < size_t(kMaxSlots); i++) {
      const json& o = j["inputs"][i];
      if (!o.is_object()) continue;
      Impl::SlotIn& s = d_->slot[i];
      s.route = routeFrom(o, "route");
      s.audioRoute = routeFrom(o, "audioRoute");
      s.alpha = o.value("alpha", true);
      parseOnLoss(str(o, "onLoss", "hold"), s.onLoss);
      s.senderName = str(o, "senderName");
      s.sourceName = str(o, "sourceName");
    }
}

json Avoip::saveJson() {
  std::lock_guard<std::mutex> l(d_->mu);
  json mixes = json::array(), inputs = json::array();
  for (const auto& x : d_->mix)
    mixes.push_back({{"on", x.on}, {"bitrateKbps", x.kbps}, {"multicast", x.multicast}, {"multicastBase", x.mcastBase}});
  for (const auto& s : d_->slot)
    inputs.push_back({{"route", routeJson(s.route)}, {"audioRoute", routeJson(s.audioRoute)}, {"alpha", s.alpha},
                      {"onLoss", toString(s.onLoss)}, {"senderName", s.senderName}, {"sourceName", s.sourceName}});
  return {{"senderId", d_->senderId},     {"receiverId", d_->receiverId}, {"senderName", d_->senderName},
          {"receiverName", d_->receiverName}, {"addresses", d_->addresses},   {"mixes", mixes},
          {"inputs", inputs}};
}

void Avoip::start() {
  Impl& d = *d_;
  enc::routeFfmpegLog();
  bool made = false;
  SenderConfig sc;
  ControllerConfig cc;
  {
    std::lock_guard<std::mutex> l(d.mu);
    if (d.senderId.empty()) d.senderId = newUuid(), made = true;
    if (d.receiverId.empty()) d.receiverId = newUuid(), made = true;
    sc.deviceId = d.senderId;
    sc.name = d.senderName;
    cc.addresses = d.addresses;
  }
  sc.softwareName = "EasySwitcher";
  sc.softwareVersion = d.version;
  sc.interfaceAddr = d.iface;
  sc.discovery = d.disco;
  std::string e;
  std::shared_ptr<Sender> tx;
  for (uint16_t port : {kSenderPort, uint16_t(0)}) {
    sc.controlPort = port;
    tx = std::make_shared<Sender>(sc);
    tx->onKeyframeRequest([&d](const std::string& id) {
      const int m = indexOf(id, "mix-", nMixes);
      if (m >= 0) d.post([&d, m] {
        std::lock_guard<std::mutex> l(d.mu);
        if (d.mix[m].enc) d.mix[m].enc->requestKeyframe();
      });
    });
    tx->onSourceChange([&d](const std::string& id, const SourceChange& c, std::string& err) {
      const int m = indexOf(id, "mix-", nMixes);
      if (m < 0 || !c.bitrateKbps) {
        err = "Only the bitrate can be changed here.";
        return false;
      }
      const int kbps = *c.bitrateKbps;
      d.post([&d, m, kbps] {
        {
          std::lock_guard<std::mutex> l(d.mu);
          d.mix[m].kbps = kbps;
        }
        d.applyMix(m, false);
        d.hook.save();
      });
      return true;
    });
    tx->onRename([&d](const std::string& n) {
      d.post([&d, n] {
        {
          std::lock_guard<std::mutex> l(d.mu);
          d.senderName = n;
        }
        d.hook.save();
      });
    });
    e.clear();
    if (tx->start(&e)) break;
    tx.reset();
  }
  if (!e.empty()) std::fprintf(stderr, "[easyavoip] outputs: %s\n", e.c_str());

  auto browser = std::make_shared<Browser>(d.disco);
  std::string be;
  if (!browser->start(&be)) std::fprintf(stderr, "[easyavoip] %s\n", be.c_str());
  cc.discovery = d.disco;
  auto ctl = std::make_shared<Controller>(cc);
  ctl->onChange([&d] { d.bump(); });
  {
    std::lock_guard<std::mutex> l(d.mu);
    d.tx = tx;
    if (!tx) d.error = "EasyAVoIP outputs could not start: " + e;
    d.browser = browser;
    d.ctl = ctl;
  }
  ctl->start();
  d.startReceiver(d.names());
  std::vector<std::shared_ptr<AvoipInput>> ins(nSlots);
  for (int i = 0; i < nSlots; i++) {  // routes from the last run
    AvoipInput::Want w;
    {
      std::lock_guard<std::mutex> l(d.mu);
      if (!d.slot[i].route && !d.slot[i].audioRoute) continue;
      ins[i] = d.player(i);
      w = d.want(d.slot[i]);
    }
    ins[i]->follow(w);
  }
  d.worker = std::thread([&d] { d.work(); });
  if (made) d.hook.save();
}

std::shared_ptr<GpuTap> Avoip::mixStart(int m, const Format& f) {
  auto tap = std::make_shared<GpuTap>();
  {
    std::lock_guard<std::mutex> l(d_->mu);
    d_->mix[m].fmt = f;
    d_->mix[m].tap = tap;
    d_->mix[m].running = true;
  }
  d_->applyMix(m, false);
  return tap;
}

void Avoip::mixStop(int m) {
  std::shared_ptr<MixEncoder> enc;
  Impl::MixOut& x = d_->mix[m];
  {
    std::lock_guard<std::mutex> l(d_->mu);
    x.running = false;
    enc = std::move(x.enc);
    x.enc.reset();
    std::lock_guard<std::mutex> al(x.am);
    x.audioOn = false;
  }
  enc.reset();
}

void Avoip::mixAudio(int m, const float* l, const float* r, int n, int64_t ns) {
  Impl::MixOut& x = d_->mix[m];
  std::lock_guard<std::mutex> al(x.am);
  if (!x.audioOn) return;
  const std::string id = mixId(m);
  if (!d_->tx->wanted(id)) {
    x.clock.reset();
    return;
  }
  x.in.resize(size_t(n) * 2);
  for (int i = 0; i < n; i++) {
    x.in[size_t(i) * 2] = l[i];
    x.in[size_t(i) * 2 + 1] = r[i];
  }
  // The mix makes its samples at the pace of its own timer or card; the stream runs on this PC's clock.
  int64_t at = ns;
  x.clock.push(x.in.data(), size_t(n), ns, x.out, at);
  if (!x.out.empty()) d_->tx->sendAudio(id, x.out.data(), x.out.size() / 2, at);
}

bool Avoip::setMix(int m, const json& j, std::string& err) {
  bool again = false, changed = false;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    Impl::MixOut& x = d_->mix[m];
    bool on = x.on, multicast = x.multicast;
    int kbps = x.kbps;
    if (j.contains("on")) {
      if (j["on"].is_boolean()) on = j["on"].get<bool>();
      else if (str(j, "on") == "toggle") on = !on;
    }
    if (j.contains("multicast") && j["multicast"].is_boolean()) multicast = j["multicast"].get<bool>();
    if (j.contains("bitrateKbps") && j["bitrateKbps"].is_number()) {
      kbps = int(std::lround(j["bitrateKbps"].get<double>()));
      if (kbps != 0 && (kbps < 500 || kbps > 160000)) {
        err = "The bitrate must be between 0.5 and 160 Mbit/s, or 0 for automatic.";
        return false;
      }
      VideoFormat v;
      if (kbps && x.running && !avoipVideoFormat(x.fmt, kbps, v)) {
        err = "That bitrate is more than H.265 level 5.1 allows for this picture.";
        return false;
      }
    }
    again = multicast != x.multicast;
    changed = again || on != x.on || kbps != x.kbps;
    x.on = on;
    x.multicast = multicast;
    x.kbps = kbps;
  }
  if (!changed) return true;
  d_->applyMix(m, again);
  d_->hook.save();
  return true;
}

json Avoip::mixJson(int m) {
  std::shared_ptr<MixEncoder> enc;
  std::shared_ptr<Sender> tx;
  json j;
  const std::string id = mixId(m);
  std::string error;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    const Impl::MixOut& x = d_->mix[m];
    enc = x.enc;
    tx = d_->tx;
    error = x.error;
    j = {{"on", x.on}, {"bitrateKbps", x.kbps}, {"autoKbps", avoipAutoKbps(x.fmt)}, {"multicast", x.multicast},
         {"sourceId", id}, {"sender", d_->senderName}};
  }
  json who = json::array();
  if (tx)
    for (const auto& s : tx->sessions())
      if (s.sourceId == id)
        who.push_back({{"name", s.receiverName}, {"output", s.outputId}, {"address", s.address},
                       {"transport", toString(s.transport)}});
  j["receivers"] = who;
  const MixEncoder::Status st = enc ? enc->status() : MixEncoder::Status();
  j["state"] = !enc ? (error.empty() ? "off" : "error") : st.state;
  j["error"] = error.empty() ? st.error : error;
  j["encoder"] = st.encoder;
  j["ms"] = std::round(st.ms * 10) / 10;
  j["fps"] = std::round(st.fps * 10) / 10;
  return j;
}

bool Avoip::setInput(int i, const json& j, std::string& err) {
  const std::string action = str(j, "action");
  Impl::SlotIn& s = d_->slot[i];
  std::optional<Route> route;
  std::string senderName, sourceName;
  std::shared_ptr<Controller> ctl;
  std::shared_ptr<Receiver> rx;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    ctl = d_->ctl;
    rx = d_->rx;
  }
  if (action == "start") {
    Route r;
    r.deviceId = str(j, "senderId");
    r.sourceId = str(j, "sourceId");
    if (!validId(r.sourceId) || !validId(r.deviceId)) {
      err = "Choose an EasyAVoIP source first.";
      return false;
    }
    if (!parseTransport(str(j, "transport", "auto"), r.transport)) {
      err = "The transport must be auto, unicast or multicast.";
      return false;
    }
    if (ctl)
      if (const auto d = ctl->device(r.deviceId)) {
        r.address = d->address;
        senderName = d->info.name;
        for (const auto& x : d->sources)
          if (x.id == r.sourceId) sourceName = x.name;
      }
    route = r;
  }
  std::lock_guard<std::mutex> one(d_->op);
  if (route) d_->hook.takeOver(i);
  std::shared_ptr<AvoipInput> in;
  AvoipInput::Want w;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    if (j.contains("alpha") && j["alpha"].is_boolean()) s.alpha = j["alpha"].get<bool>();
    if (action == "start") {
      s.route = route;
      if (!senderName.empty()) s.senderName = senderName;
      if (!sourceName.empty()) s.sourceName = sourceName;
    } else if (action == "stop") {
      s.route.reset();
      s.audioRoute.reset();
      s.senderName.clear();
      s.sourceName.clear();
    }
    in = s.route ? d_->player(i) : s.in;
    w = d_->want(s);
  }
  if (rx && !action.empty()) {
    rx->setRoute(inputId(i), w.route);
    if (action == "stop") rx->setAudioRoute(inputId(i), std::nullopt);
  }
  if (in) in->follow(w);
  if (action == "stop") d_->hook.clear(i);
  d_->bump();
  d_->hook.save();
  return true;
}

void Avoip::release(int i) {
  std::lock_guard<std::mutex> one(d_->op);
  std::shared_ptr<AvoipInput> in;
  std::shared_ptr<Receiver> rx;
  AvoipInput::Want w;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    Impl::SlotIn& s = d_->slot[i];
    if (!s.route && !s.audioRoute) return;
    s.route.reset();
    s.audioRoute.reset();
    s.senderName.clear();
    s.sourceName.clear();
    in = s.in;
    rx = d_->rx;
    w = d_->want(s);
  }
  if (rx) {
    rx->setRoute(inputId(i), std::nullopt);
    rx->setAudioRoute(inputId(i), std::nullopt);
  }
  if (in) in->follow(w);
  d_->bump();
}

bool Avoip::active(int i) {
  std::lock_guard<std::mutex> l(d_->mu);
  return d_->slot[i].route || d_->slot[i].audioRoute;
}

json Avoip::inputJson(int i) {
  std::shared_ptr<AvoipInput> in;
  json j;
  bool active;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    const Impl::SlotIn& s = d_->slot[i];
    const Route r = s.route ? *s.route : Route();
    active = s.route || s.audioRoute;
    in = active ? s.in : nullptr;
    j = {{"active", active},           {"senderId", r.deviceId},    {"sourceId", r.sourceId},
         {"sender", s.senderName},     {"name", s.sourceName},      {"transport", toString(r.transport)},
         {"alpha", s.alpha},           {"onLoss", toString(s.onLoss)}, {"separateSound", s.audioRoute.has_value()}};
  }
  const AvoipInput::State st = in ? in->state() : AvoipInput::State();
  const OutputStatus& o = active && !j["sourceId"].get<std::string>().empty() ? st.video : st.audio;
  j["state"] = toString(o.state);  // idle | connecting | playing | lost | error
  j["error"] = o.message;
  j["using"] = o.transport == Transport::Auto ? "" : toString(o.transport);
  j["hasAlpha"] = st.alpha;
  j["decoder"] = st.decoder;
  j["ms"] = std::round(st.ms * 10) / 10;
  j["fps"] = std::round(st.fps * 10) / 10;
  j["lost"] = st.lost;
  j["errors"] = st.errors;
  return j;
}

void Avoip::soundChanged(int i, int delayMs, bool muted) {
  std::shared_ptr<Receiver> rx;
  OutputSettings o;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    Impl::SlotIn& s = d_->slot[i];
    if (s.delayMs == delayMs && s.muted == muted) return;
    s.delayMs = delayMs;
    s.muted = muted;
    o.audioOffsetMs = delayMs;
    o.audioMuted = muted;
    o.onLoss = s.onLoss;
    rx = d_->rx;
  }
  if (rx) rx->setSettings(inputId(i), o);
}

json Avoip::stateJson() {
  std::shared_ptr<Controller> ctl;
  json j;
  std::string self;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    ctl = d_->ctl;
    self = d_->senderId;
    j = {{"available", true}, {"error", d_->error}, {"senderName", d_->senderName}, {"receiverName", d_->receiverName},
         {"senderPort", d_->tx ? d_->tx->controlPort() : 0}, {"receiverPort", d_->rx ? d_->rx->port() : 0}};
  }
  json list = json::array();
  if (ctl)
    for (const auto& d : ctl->devices()) {
      if (!d.online || d.info.id.empty()) continue;
      for (const auto& s : d.sources)
        list.push_back({{"senderId", d.info.id}, {"sender", d.info.name}, {"sourceId", s.id}, {"name", s.name},
                        {"alpha", s.alpha.has_value()}, {"audio", s.audio.has_value()}, {"signal", s.signal},
                        {"w", s.video.width}, {"h", s.video.height}, {"fps", s.video.frameRate.value()},
                        {"own", d.info.id == self}});
    }
  j["sources"] = list;
  return j;
}

// The same calls as the EasyAVOIP controller's own page makes, under /api/avoip instead of /api.
int Avoip::api(const std::string& method, const std::string& path, const std::string& text, std::string& reply) {
  std::shared_ptr<Controller> ctl;
  {
    std::lock_guard<std::mutex> l(d_->mu);
    ctl = d_->ctl;
  }
  reply = "{}";
  if (!ctl) return errorReply({503, "not_running", "EasyAVoIP is not running."}, reply);
  const std::vector<std::string> p = split(path);

  // GET state, or state/N: only the version again when nothing has changed since version N
  if (method == "GET" && p[0] == "state" && p.size() <= 2) {
    const uint64_t v = d_->version_;
    if (p.size() == 2 && p[1] == std::to_string(v)) {
      reply = json{{"version", v}, {"unchanged", true}}.dump();
      return 200;
    }
    json j = parseJson(toJsonText(ctl->devices()));
    j["version"] = v;
    j["addresses"] = ctl->addresses();
    std::lock_guard<std::mutex> l(d_->mu);
    j["self"] = {d_->senderId, d_->receiverId};  // this switcher's own devices
    reply = j.dump();
    return 200;
  }

  const json j = parseJson(text.empty() ? "{}" : text);
  if (j.is_discarded() || !j.is_object()) return badRequest("The body is not a JSON object.", reply);
  ApiError ae;
  std::string e;

  if (method == "POST" && p[0] == "addresses" && p.size() <= 2) {
    std::string a = str(j, "address"), host;
    uint16_t port = 0;
    while (!a.empty() && a.back() == ' ') a.pop_back();
    while (!a.empty() && a.front() == ' ') a.erase(a.begin());
    if (p.size() == 2 && p[1] == "remove") {
      ctl->removeAddress(a);
    } else if (p.size() == 1) {
      if (a.empty() || a.size() > 261 || !splitHostPort(a, host, port) || host.empty())
        return badRequest("Give an address such as 192.168.1.20 or host:port.", reply);
      ctl->addAddress(a);
    } else {
      return errorReply({404, "not_found", "There is no such call."}, reply);
    }
    {
      std::lock_guard<std::mutex> l(d_->mu);
      d_->addresses = ctl->addresses();
    }
    d_->bump();
    d_->hook.save();
    return 200;
  }

  if (p[0] == "devices" && p.size() >= 2 && validId(p[1])) {
    if (method == "PATCH" && p.size() == 2) {
      std::string name;
      if (!readDeviceName(j, name, e)) return badRequest(e, reply);
      return ctl->rename(p[1], name, &ae) ? 200 : errorReply(ae, reply);
    }
    if (method == "PATCH" && p.size() == 4 && p[2] == "sources" && validId(p[3])) {
      SourceChange c;
      if (!fromJson(j, c, e)) return badRequest(e, reply);
      return ctl->changeSource(p[1], p[3], c, &ae) ? 200 : errorReply(ae, reply);
    }
    if (p.size() == 5 && p[2] == "outputs" && validId(p[3])) {
      const bool sound = p[4] == "audio-route";
      if (method == "PATCH" && p[4] == "settings") {
        OutputSettingsChange c;
        if (!fromJson(j, c, e)) return badRequest(e, reply);
        return ctl->changeSettings(p[1], p[3], c, &ae) ? 200 : errorReply(ae, reply);
      }
      if (method == "DELETE" && (sound || p[4] == "route"))
        return (sound ? ctl->clearAudioRoute(p[1], p[3], &ae) : ctl->clearRoute(p[1], p[3], &ae))
                   ? 200
                   : errorReply(ae, reply);
      if (method == "PUT" && (sound || p[4] == "route")) {
        const std::string sender = str(j, "senderId"), source = str(j, "sourceId");
        Transport t = Transport::Auto;
        if (!validId(source) || sender.empty() || !parseTransport(str(j, "transport", "auto"), t))
          return badRequest("Give senderId, sourceId and optionally transport.", reply);
        return (sound ? ctl->setAudioRoute(p[1], p[3], sender, source, t, &ae)
                      : ctl->setRoute(p[1], p[3], sender, source, t, &ae))
                   ? 200
                   : errorReply(ae, reply);
      }
    }
  }
  return errorReply({404, "not_found", "There is no such call."}, reply);
}

#endif
