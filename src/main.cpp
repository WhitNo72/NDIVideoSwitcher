#include <httplib.h>

#include <windows.h>
#include <shellapi.h>
#include <timeapi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "aes67.h"
#include "host_ui.h"
#include "mixer.h"
#include "netif.h"
#include "winperf.h"

using json = nlohmann::json;
namespace fs = std::filesystem;

static std::atomic<httplib::Server*> g_server{nullptr};
static std::atomic<bool> g_restart{false};  // start a fresh copy once this one has shut down
static std::atomic<bool> g_stopRequested{false};
static HANDLE g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

// Stops the switcher: from the window, POST /api/restart, Ctrl+C or Windows signing out.
static void requestStop(bool restart) {
  if (restart) g_restart = true;
  g_stopRequested = true;
  SetEvent(g_stopEvent);
  if (httplib::Server* s = g_server.load()) s->stop();
}

// The number of inputs and mixes in the saved settings, if any: {"layout":{"inputs":16,"mixes":4}}.
static void savedLayout(const std::string& configPath, int& inputs, int& mixes) {
  std::ifstream in(fs::u8path(configPath));
  if (!in) return;
  json j = json::parse(in, nullptr, false);
  if (!j.is_object() || !j.contains("layout") || !j["layout"].is_object()) return;
  const json& l = j["layout"];
  if (l.contains("inputs") && l["inputs"].is_number_integer()) inputs = l["inputs"].get<int>();
  if (l.contains("mixes") && l["mixes"].is_number_integer()) mixes = l["mixes"].get<int>();
}

// The network adapter chosen in the saved settings, if any: {"network":{"adapter","adapterName"}}.
static void savedAdapter(const std::string& configPath, std::string& id, std::string& name) {
  std::ifstream in(fs::u8path(configPath));
  if (!in) return;
  json j = json::parse(in, nullptr, false);
  if (!j.is_object() || !j.contains("network") || !j["network"].is_object()) return;
  id = j["network"].value("adapter", std::string());
  name = j["network"].value("adapterName", std::string());
}

// Quotes one argument the way CommandLineToArgvW reads it back.
static std::wstring quoteArg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
  std::wstring r = L"\"";
  size_t slashes = 0;
  for (wchar_t c : a) {
    if (c == L'\\') { slashes++; continue; }
    r.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    r += c;
  }
  r.append(slashes * 2, L'\\');
  return r + L"\"";
}

static std::wstring exePath() {
  wchar_t buf[2048];
  const DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
  return n > 0 && n < 2048 ? std::wstring(buf, n) : std::wstring();
}

// This program's command line, without --tray and --open, plus --tray if `tray`.
static std::wstring commandLine(bool tray) {
  std::wstring cmd = quoteArg(exePath());
  int n = 0;
  if (LPWSTR* a = CommandLineToArgvW(GetCommandLineW(), &n)) {
    for (int i = 1; i < n; i++)
      if (wcscmp(a[i], L"--tray") != 0 && wcscmp(a[i], L"--open") != 0) cmd += L" " + quoteArg(a[i]);
    LocalFree(a);
  }
  if (tray) cmd += L" --tray";
  return cmd;
}

// Starts this program again with the same command line, from the folder it was first started in.
static void relaunch(const fs::path& startDir, bool tray) {
  const std::wstring exe = exePath();
  std::wstring cmd = commandLine(tray);  // CreateProcess may write to it
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, startDir.c_str(), &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  } else {
    MessageBoxW(nullptr, L"EasySwitcher could not start again. Start it from the Start menu.", L"EasySwitcher",
                MB_OK | MB_ICONERROR);
  }
}

static void onSignal(int) { requestStop(false); }

static const char* kUsage =
    "switcher.exe [options]\n"
    "  --port N          web/API port (default: the saved setting, else 8080)\n"
    "  --tray            start with only the icon in the notification area, no window\n"
    "  --open            open the control page once started (or in the copy already running)\n"
    "  --inputs N        number of inputs, 1..32 (default: the saved setting, else 8)\n"
    "  --mixes N         number of mixes, 1..8 (default: the saved setting, else 2)\n"
    "  --web DIR         web UI folder (default: the web folder next to switcher.exe)\n"
    "  --width N --height N   output size of EVERY mix (default 1920x1080; set each mix separately in the web UI)\n"
    "  --fps F           25, 29.97, 30, 50, 59.94, 60 (default 29.97)\n"
    "  --name PREFIX     NDI output prefix (default EASYSWITCHER) -> 'EASYSWITCHER MIX 1', 'EASYSWITCHER MIX 2'\n"
    "  --decklink A,B,.. DeckLink device index for mix 1,2,...; -1 = off (default 0,1, the others off)\n"
    "  --ffmpeg PATH     ffmpeg.exe for RTMP/SRT in and out (default: the saved setting, else next to the\n"
    "                    program, else the PATH)\n"
    "  --decklink-preroll N  frames queued on the card, 2..6 (default: the saved setting, else 3)\n"
    "  --font FILE       lower-third font (default C:/Windows/Fonts/segoeui.ttf)\n"
    "  --font-bold FILE  lower-third bold font (default C:/Windows/Fonts/segoeuib.ttf)\n"
    "  --graphics DIR    PNG lower-third graphics folder (default graphics)\n"
    "  --config FILE     settings file (default switcher.json, in the data folder)\n"
    "  --data DIR        folder for switcher.json, app.json and graphics (default: next to the exe if that is\n"
    "                    writable, otherwise %APPDATA%\\EasySwitcher)\n"
    "\n"
    "The port, network access, pre-roll and ffmpeg are normally set in the program's window (saved in app.json).\n"
    "These options override them for one run.";

static void setFps(Format& f, double v) {
  if (std::fabs(v - 29.97) < 0.01) { f.fpsN = 30000; f.fpsD = 1001; }
  else if (std::fabs(v - 59.94) < 0.01) { f.fpsN = 60000; f.fpsD = 1001; }
  else if (std::fabs(v - 23.976) < 0.01) { f.fpsN = 24000; f.fpsD = 1001; }
  else { f.fpsN = (int)std::lround(v); f.fpsD = 1; }
}


// Folder that switcher.exe is in.
static fs::path exeDir() {
  const std::wstring e = exePath();
  return e.empty() ? fs::current_path() : fs::path(e).parent_path();
}

static bool folderWritable(const fs::path& dir) {
  std::error_code ec;
  fs::create_directories(dir, ec);
  const fs::path probe = dir / ".easyswitcher-write-test";
  {
    std::ofstream f(probe);
    if (!f) return false;
  }
  fs::remove(probe, ec);
  return true;
}

// Where settings (switcher.json) and uploaded PNG graphics live: next to the exe when that folder is writable
// (a portable copy), otherwise %APPDATA%\EasySwitcher (an installed copy under Program Files).
static fs::path dataDir(const fs::path& exe) {
  if (folderWritable(exe)) return exe;
  const char* roaming = std::getenv("APPDATA");
  if (!roaming) return exe;
  const fs::path dir = fs::path(roaming) / "EasySwitcher";
  // Before 2.0.0 the program was called Mini Switcher: bring its settings along the first time.
  const fs::path old = fs::path(roaming) / "MiniSwitcher";
  std::error_code ec;
  if (!fs::exists(dir, ec) && fs::exists(old, ec)) {
    fs::rename(old, dir, ec);
    if (ec) return old;  // in use, for example: keep using it rather than starting with empty settings
  }
  return dir;
}

// A name for this data folder, the same each time: one copy of the program runs per data folder.
static std::wstring dataKey(const fs::path& data) {
  std::wstring p = data.lexically_normal().wstring();
  while (!p.empty() && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
  for (auto& c : p) c = (wchar_t)std::towlower(c);
  wchar_t hex[20];
  swprintf_s(hex, L"%016llx", (unsigned long long)std::hash<std::wstring>{}(p));
  return hex;
}

// The address other devices use for the control page: the chosen network adapter's, else that of a connected
// adapter, preferring one with a default gateway (the real network rather than a virtual one), and an automatic
// 169.254 address only if there is nothing else.
static std::string lanUrl(const SwitcherConfig& cfg, int port) {
  std::string ip = cfg.netIp;
  int best = 0;
  if (ip.empty())
    for (const auto& a : netAdapters()) {
      if (!a.up) continue;
      for (const auto& x : a.ips) {
        const int score = x.rfind("169.254.", 0) == 0 ? 1 : a.gateway ? 3 : 2;
        if (score > best) { best = score; ip = x; }
      }
    }
  return "http://" + (ip.empty() ? std::string("localhost") : ip) + ":" + std::to_string(port);
}

// Runs the switcher and its web server until it is asked to stop. Returns the exit code.
static int runSwitcher(SwitcherConfig& cfg, const AppSettings& app, int port, bool openPage, const std::string& web) {
  if (!NDIlib_initialize()) {
    hostui::fatal("NDI could not be started (unsupported processor, or the NDI runtime is missing).");
    return 1;
  }
  timeBeginPeriod(1);  // 1 ms timer resolution so the software frame timer is accurate
  winperf::processTuning();  // Windows 11: no EcoQoS / timer throttling, slightly higher priority

  int rc = 0;
  {
    cfg.webPort = port;
    cfg.version = EASYSWITCHER_VERSION;
    Switcher sw(cfg);
    if (!sw.gpuOk()) {
      hostui::fatal("The Direct3D 11 compositor failed to start. The log has the details.");
      rc = 1;
    } else {
      sw.start();
      aes67Start();  // listen for AES67 stream announcements, so the list is ready when the Audio tab opens

      httplib::Server svr;
      g_server = &svr;
      std::signal(SIGINT, onSignal);
      std::signal(SIGTERM, onSignal);

      // httplib sets SO_REUSEADDR, which on Windows lets two programs listen on the same port (and the second one
      // quietly takes the requests). Keep Windows' default instead, so a port in use is reported.
      svr.set_socket_options([](socket_t) {});
      svr.set_payload_max_length(32 * 1024 * 1024);
      svr.set_default_headers({{"Access-Control-Allow-Origin", "*"}});
      svr.set_exception_handler([](const httplib::Request&, httplib::Response& res, std::exception_ptr) {
        res.status = 400;
        res.set_content("{\"error\":\"bad request\"}", "application/json");
      });

      auto reply = [&](httplib::Response& res, bool ok) {
        res.status = ok ? 200 : 400;
        res.set_content(sw.state().dump(), "application/json");
      };
      auto body = [](const httplib::Request& req) {
        json b = json::parse(req.body.empty() ? "{}" : req.body, nullptr, false);
        return b.is_discarded() ? json::object() : b;
      };
      // tri-state from JSON: true/false/"toggle"; `absent` is returned if the key is missing
      auto tri = [](const json& b, const char* k, int absent) -> int {
        if (!b.contains(k)) return absent;
        const json& v = b[k];
        if (v.is_string()) return v.get<std::string>() == "toggle" ? -1 : -2;
        return v.get<bool>() ? 1 : 0;
      };

      // Web control can be limited to the chosen network adapter (requests from this PC are always accepted).
      svr.set_pre_routing_handler([&](const httplib::Request& req, httplib::Response& res) {
        if (sw.webAllowed(req.local_addr)) return httplib::Server::HandlerResponse::Unhandled;
        res.status = 403;
        res.set_content("Web control is limited to another network adapter.", "text/plain");
        return httplib::Server::HandlerResponse::Handled;
      });

      svr.Get("/api/state", [&](const httplib::Request&, httplib::Response& res) { reply(res, true); });

      svr.Get(R"(/api/thumb/(pgm|pvw|in)/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        const int w = req.has_param("w") ? std::atoi(req.get_param_value("w").c_str()) : 320;
        const int q = req.has_param("q") ? std::atoi(req.get_param_value("q").c_str()) : 60;
        auto jpg = sw.thumb(req.matches[1], std::stoi(req.matches[2]), w, q);
        res.set_header("Cache-Control", "no-store");
        res.set_content(std::string(jpg.begin(), jpg.end()), "image/jpeg");
      });

      // POST /api/mix/{1|2}/stream  {"action":"start|stop|toggle","url","key","bitrateKbps","height","encoder",...}
      svr.Post(R"(/api/mix/(\d+)/stream)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setStreamOut(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });
      // POST /api/mix/{1|2}/record  {"action":"start|stop|toggle","folder","format":"mp4|mov|mkv","encoder","bitrateKbps","audioKbps"}
      svr.Post(R"(/api/mix/(\d+)/record)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setRecord(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });
      // POST /api/mix/{n}/aes67  {"on":true|false|"toggle","name","address","port"}: the mix's sound as an AES67 stream
      svr.Post(R"(/api/mix/(\d+)/aes67)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setAes67Out(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });
      // POST /api/input/{1..8}/rtmp  {"action":"start|stop","mode":"listen|pull","port","path","url","width","height","fps","audio"}
      svr.Post(R"(/api/input/(\d+)/rtmp)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setRtmpIn(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });

      // POST /api/input/{1..8}/spout  {"action":"start|stop","name","alpha","flip"}
      svr.Post(R"(/api/input/(\d+)/spout)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setSpoutIn(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });

      // POST /api/input/{n}/avoip  {"action":"start|stop","senderId","sourceId","transport","alpha"}: EasyAVoIP
      svr.Post(R"(/api/input/(\d+)/avoip)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setAvoipIn(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });
      // POST /api/mix/{n}/avoip  {"on":true|false|"toggle","bitrateKbps","multicast"}: the mix as an EasyAVoIP source
      svr.Post(R"(/api/mix/(\d+)/avoip)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setAvoipOut(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });
      // /api/avoip/...: the Patching page, which patches every EasyAVoIP device on the network. A web page of another
      // site cannot use it: changes need a method or a content type that browsers ask permission for first.
      auto avoip = [&](const httplib::Request& req, httplib::Response& res) {
        std::string out;
        const std::string type = req.get_header_value("Content-Type");
        if (req.method == "POST" && type.rfind("application/json", 0) != 0) {
          res.status = 415;
          out = R"({"error":{"code":"bad_request","message":"Send the body as application/json."}})";
        } else {
          res.status = sw.avoipApi(req.method, req.matches[1], req.body, out);
        }
        res.set_header("Cache-Control", "no-store");
        res.set_content(out, "application/json");
      };
      svr.Get("/api/avoip/(.+)", avoip);
      svr.Post("/api/avoip/(.+)", avoip);
      svr.Put("/api/avoip/(.+)", avoip);
      svr.Patch("/api/avoip/(.+)", avoip);
      svr.Delete("/api/avoip/(.+)", avoip);

      // POST /api/mix/{1|2}/{preview|program|cut|auto|transition|ftb|lt|dsk|audio}
      svr.Post(R"(/api/mix/(\d+)/(\w+))", [&](const httplib::Request& req, httplib::Response& res) {
        json b = body(req);
        int m = std::stoi(req.matches[1]);
        std::string a = req.matches[2];
        bool ok = true;
        if (a == "preview") ok = sw.setPreview(m, b.value("input", 0));
        else if (a == "program") ok = sw.setProgram(m, b.value("input", 0));
        else if (a == "cut") ok = sw.cut(m);
        else if (a == "auto") ok = sw.autoTrans(m);
        else if (a == "transition") ok = sw.setTransition(m, b.value("type", std::string()), b.value("durationMs", -1));
        else if (a == "ftb") ok = sw.setFtb(m, tri(b, "on", -1));
        else if (a == "lt") ok = sw.setLt(m, tri(b, "on", -1));
        else if (a == "dsk")  // {"input":n} sets the key source; {"on":true|false|"toggle"}; {} toggles
          ok = sw.setDsk(m, b.contains("input") ? b["input"].get<int>() : -1, tri(b, "on", b.contains("input") ? -2 : -1));
        else if (a == "audio") {  // {"volume":0..4,"delayMs":0..500}; {"mute":true|false|"toggle"}; {} toggles mute
          const bool other = b.contains("volume") || b.contains("delayMs");
          ok = sw.setAudio(m, b.contains("volume") ? b["volume"].get<float>() : -1.f, tri(b, "mute", other ? -2 : -1),
                           b.contains("delayMs") ? b["delayMs"].get<int>() : -1);
        }
        else ok = false;
        reply(res, ok);
      });

      // POST /api/lt  {line1,line2,accent,bg,text,bgAlpha,position,marginX,marginBottom,graphic,mode}
      svr.Post("/api/lt", [&](const httplib::Request& req, httplib::Response& res) {
        sw.setLtContent(body(req));
        reply(res, true);
      });

      // POST /api/input/{1..8}  {label, source, fit: fit|fill|stretch, gain: 0..2}
      svr.Post(R"(/api/input/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        reply(res, sw.setInput(std::stoi(req.matches[1]), body(req)));
      });

      // POST /api/input/{1..8}/usb  {"action":"start|stop","id","width","height","fps","mirror","audioId"}: USB camera.
      // The cameras and their formats are in /api/state (usbCameras).
      svr.Post(R"(/api/input/(\d+)/usb)", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setUsbIn(std::stoi(req.matches[1]), body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });

      // POST /api/ext/{1..4}  external (sound card) audio input: {label, device, chans:"1-2"|"3", gain, pan,
      // mute: true|false|"toggle", delayMs, route:{"1":"afv|on|off"}, follow: 0..8}. The device list is in /api/state.
      svr.Post(R"(/api/ext/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
        reply(res, sw.setExtAudio(std::stoi(req.matches[1]), body(req)));
      });

      // Screens of this PC: POST /api/display {"id","show":""|"multiview"|"mix:N"}; POST /api/display/identify
      svr.Post("/api/display/identify", [&](const httplib::Request&, httplib::Response& res) {
        sw.identifyDisplays();
        reply(res, true);
      });
      svr.Post("/api/display", [&](const httplib::Request& req, httplib::Response& res) {
        std::string err;
        const bool ok = sw.setDisplay(body(req), err);
        json s = sw.state();
        if (!err.empty()) s["error"] = err;
        res.status = ok ? 200 : 400;
        res.set_content(s.dump(), "application/json");
      });

      // PNG lower-third graphics: GET list, POST raw PNG bytes to /api/graphic?name=file.png, GET the same URL to read one
      svr.Get("/api/graphics", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(json(sw.graphics()).dump(), "application/json");
      });
      svr.Get("/api/graphic", [&](const httplib::Request& req, httplib::Response& res) {
        std::string data;
        if (!sw.readGraphic(req.get_param_value("name"), data)) { res.status = 404; return; }
        res.set_header("Cache-Control", "no-cache");
        res.set_content(data, "image/png");
      });
      svr.Post("/api/graphic", [&](const httplib::Request& req, httplib::Response& res) {
        bool ok = sw.saveGraphic(req.get_param_value("name"), req.body);
        res.status = ok ? 200 : 400;
        res.set_content(json(sw.graphics()).dump(), "application/json");
      });

      // audio mixer: GET /api/meters (poll ~10 Hz), POST /api/audio {"latencyMs":40..500} (input jitter buffer)
      svr.Get("/api/meters", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(sw.meters().dump(), "application/json");
      });
      svr.Post("/api/audio", [&](const httplib::Request& req, httplib::Response& res) {
        json b = body(req);
        if (b.contains("latencyMs")) sw.setAudioLatency(b["latencyMs"].get<int>());
        reply(res, true);
      });

      // POST /api/output  {"width","height","fps","ndiPrefix","decklink":[a,b]} (any subset). Restarts the outputs.
      svr.Post("/api/output", [&](const httplib::Request& req, httplib::Response& res) {
        bool ok = sw.setOutput(body(req));
        reply(res, ok);
      });

      // POST /api/discovery  {"extraIps":"192.168.1.50, 192.168.1.51","groups":""}: where to look for NDI sources
      svr.Post("/api/discovery", [&](const httplib::Request& req, httplib::Response& res) {
        sw.setDiscovery(body(req));
        reply(res, true);
      });

      // POST /api/network  {"adapter":"<id from state.network.adapters>"|"" (all),"restrict":true|false}
      svr.Post("/api/network", [&](const httplib::Request& req, httplib::Response& res) {
        sw.setNetwork(body(req));
        reply(res, true);
      });

      // POST /api/layout  {"inputs":1..32,"mixes":1..8}: saved, and used from the next start (POST /api/restart)
      svr.Post("/api/layout", [&](const httplib::Request& req, httplib::Response& res) {
        sw.setLayout(body(req));
        reply(res, true);
      });
      // POST /api/restart: closes everything and starts the program again (to apply a network adapter change)
      svr.Post("/api/restart", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content("{\"restarting\":true}", "application/json");
        std::thread([] {
          std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let the reply go out first
          requestStop(true);
        }).detach();
      });

      svr.set_mount_point("/", web);

      // Listen on every network adapter, or only on this PC when control from other devices is turned off.
      const std::string host = app.remote ? "0.0.0.0" : "127.0.0.1";
      const std::string summary = std::to_string(nSlots) + " inputs, " + std::to_string(nMixes) +
                                  " mixes. NDI outputs: " + cfg.ndiPrefix + " MIX 1" +
                                  (nMixes > 1 ? " to MIX " + std::to_string(nMixes) : std::string()) + ".";
      if (g_stopRequested) {
      } else if (!svr.bind_to_port(host, port)) {
        std::fprintf(stderr, "could not listen on port %d\n", port);
        hostui::setStatus(hostui::Status::Problem, "The control page could not start",
                          "Port " + std::to_string(port) + " is in use by another program. The outputs are running. "
                          "Choose another port below, press Save, then restart the switcher.");
        WaitForSingleObject(g_stopEvent, INFINITE);
      } else if (!g_stopRequested) {
        const std::string url = app.remote ? lanUrl(cfg, port) : "http://localhost:" + std::to_string(port);
        hostui::setAddress(url);
        hostui::setStatus(hostui::Status::Running, "Running",
                          "Control page: " + url + (app.remote ? "" : "  (this PC only)") + "\n" + summary);
        std::printf("EasySwitcher running: http://localhost:%d  (%s)\n", port, url.c_str());
        if (openPage) hostui::openControlPage();
        svr.listen_after_bind();
      }
      g_server = nullptr;
      hostui::setStatus(hostui::Status::Stopping, g_restart ? "Restarting…" : "Stopping…",
                        "Closing the outputs, streams and recordings.");
    }
  }  // Switcher stops its threads here, before NDI is torn down

  timeEndPeriod(1);
  NDIlib_destroy();
  return rc;
}

int main(int argc, char** argv) {
  hostui::captureOutput();  // no console: everything printed goes to the window's log and switcher.log

  SwitcherConfig cfg;
  for (auto& f : cfg.fmt) setFps(f, 29.97);
  const fs::path startDir = fs::current_path();
  int cliPort = 0;  // 0 = not given
  bool tray = false, openPage = false;
  std::string web;  // empty: the "web" folder next to switcher.exe
  std::string dataOverride;
  bool cfgSet = false, gfxSet = false;  // paths given on the command line are relative to where it was started
  bool prerollSet = false, ffmpegSet = false;
  int cliInputs = 0, cliMixes = 0;      // 0 = not given
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--port") cliPort = std::clamp(std::atoi(val().c_str()), 0, 65535);
    else if (a == "--tray") tray = true;
    else if (a == "--open") openPage = true;
    else if (a == "--inputs") cliInputs = std::atoi(val().c_str());
    else if (a == "--mixes") cliMixes = std::atoi(val().c_str());
    else if (a == "--web") web = val();
    else if (a == "--data") dataOverride = val();
    else if (a == "--width") { const int v = std::atoi(val().c_str()); for (auto& f : cfg.fmt) f.w = v; cfg.fmtFromCli = true; }
    else if (a == "--height") { const int v = std::atoi(val().c_str()); for (auto& f : cfg.fmt) f.h = v; cfg.fmtFromCli = true; }
    else if (a == "--fps") { const double v = std::atof(val().c_str()); for (auto& f : cfg.fmt) setFps(f, v); cfg.fmtFromCli = true; }
    else if (a == "--name") { cfg.ndiPrefix = val(); cfg.ndiFromCli = true; }
    else if (a == "--font") cfg.fontPath = val();
    else if (a == "--font-bold") cfg.fontBoldPath = val();
    else if (a == "--graphics") { cfg.graphicsDir = val(); gfxSet = true; }
    else if (a == "--config") { cfg.configPath = val(); cfgSet = true; }
    else if (a == "--ffmpeg") { cfg.ffmpegPath = val(); ffmpegSet = true; }
    else if (a == "--decklink-preroll") { cfg.cardPreroll = std::clamp(std::atoi(val().c_str()), 2, 6); prerollSet = true; }
    else if (a == "--decklink") {
      cfg.cardFromCli = true;
      std::stringstream ss(val());
      std::string t;
      int k = 0;
      while (std::getline(ss, t, ',') && k < kMaxMixes) cfg.decklink[k++] = std::atoi(t.c_str());
    } else {
      const bool help = a == "--help" || a == "-h" || a == "/?";
      const std::string text = (help ? std::string() : "Unknown option: " + a + "\n\n") + kUsage;
      std::wstring w(text.begin(), text.end());
      MessageBoxW(nullptr, w.c_str(), L"EasySwitcher", MB_OK | (help ? MB_ICONINFORMATION : MB_ICONERROR));
      return help ? 0 : 1;
    }
  }

  // Where things live. The web UI is read from next to the exe; settings and uploaded graphics go to a writable
  // folder (next to the exe for a portable copy, %APPDATA%\EasySwitcher for an installed one), so the program
  // works the same however it is started. Paths given on the command line are resolved against the folder it
  // was started from, before we move into the data folder.
  fs::path data;
  {
    const fs::path exe = exeDir();
    if (web.empty()) web = fs::exists(exe / "web") ? (exe / "web").string() : "web";
    web = fs::absolute(web).string();
    if (cfgSet) cfg.configPath = fs::absolute(cfg.configPath).string();
    if (gfxSet) cfg.graphicsDir = fs::absolute(cfg.graphicsDir).string();
    if (ffmpegSet && !cfg.ffmpegPath.empty()) cfg.ffmpegPath = fs::absolute(cfg.ffmpegPath).string();
    cfg.fontPath = fs::absolute(cfg.fontPath).string();
    cfg.fontBoldPath = fs::absolute(cfg.fontBoldPath).string();
    data = fs::absolute(dataOverride.empty() ? dataDir(exe) : fs::path(dataOverride));
    std::error_code ec;
    fs::create_directories(data, ec);
    SetCurrentDirectoryW(data.c_str());  // switcher.json and graphics\ now resolve here
  }

  // One copy per data folder. Starting it again shows the copy that is already running.
  const std::wstring key = dataKey(data);
  const std::wstring windowClass = L"EasySwitcherHost." + key;
  HANDLE instance = CreateMutexW(nullptr, TRUE, (L"Local\\EasySwitcher." + key).c_str());
  if (instance && GetLastError() == ERROR_ALREADY_EXISTS) {
    if (!hostui::signalRunningCopy(windowClass, openPage))
      MessageBoxW(nullptr, L"EasySwitcher is already running, or still closing. Try again in a moment.",
                  L"EasySwitcher", MB_OK | MB_ICONINFORMATION);
    CloseHandle(instance);
    return 0;
  }
  HANDLE running = CreateMutexW(nullptr, FALSE, L"EasySwitcherRunning");  // lets the installer see that it runs

  hostui::setLogFile(data / "switcher.log");

  // The program's own settings (app.json); command-line options win for this run.
  const fs::path appFile = data / "app.json";
  const AppSettings saved = AppSettings::load(appFile);
  AppSettings app = saved;
  if (cliPort > 0) app.port = cliPort;
  if (prerollSet) app.preroll = cfg.cardPreroll;
  else cfg.cardPreroll = app.preroll;
  if (ffmpegSet) app.ffmpeg = cfg.ffmpegPath;
  else cfg.ffmpegPath = app.ffmpeg;

  {
    hostui::Info ui;
    ui.windowClass = windowClass;
    ui.dataDir = data;
    ui.appFile = appFile;
    ui.saved = saved;
    ui.running = app;
    ui.portFromCli = cliPort > 0;
    ui.prerollFromCli = prerollSet;
    ui.ffmpegFromCli = ffmpegSet;
    ui.autostartCommand = quoteArg(exePath()) + (dataOverride.empty() ? L"" : L" --data " + quoteArg(data.wstring())) +
                          L" --tray";
    ui.startHidden = tray;
    ui.requestStop = requestStop;
    hostui::start(std::move(ui));
  }

  std::printf("Web UI: %s\nSettings and graphics: %s\n", web.c_str(), data.string().c_str());
  if (!fs::exists(fs::path(web) / "index.html"))
    std::fprintf(stderr, "Warning: %s has no index.html, so the web UI will not load (see --web).\n", web.c_str());

  // How many inputs and mixes: the saved setting, unless the command line says otherwise. Fixed from here on.
  {
    int in = kDefaultSlots, mx = kDefaultMixes;
    savedLayout(cfg.configPath, in, mx);
    cfg.layoutInputs = std::clamp(in, 1, kMaxSlots);
    cfg.layoutMixes = std::clamp(mx, 1, kMaxMixes);
    cfg.layoutFromCli = cliInputs > 0 || cliMixes > 0;
    nSlots = std::clamp(cliInputs > 0 ? cliInputs : in, 1, kMaxSlots);
    nMixes = std::clamp(cliMixes > 0 ? cliMixes : mx, 1, kMaxMixes);
    std::printf("Inputs: %d, mixes: %d\n", nSlots, nMixes);
  }

  // The network adapter for NDI has to be set before NDI starts, through its settings file.
  {
    std::string id, name;
    savedAdapter(cfg.configPath, id, name);
    if (!id.empty() || !name.empty()) {
      const std::string ip = adapterIp(id, name);
      std::string err;
      if (ip.empty()) {
        cfg.netError = "The network adapter \"" + name + "\" was not found or is not connected, so NDI is using every adapter.";
      } else if (!pointNdiAt(ip, (fs::current_path() / "ndi").u8string(), err)) {
        cfg.netError = "NDI could not be limited to " + name + ": " + err + ".";
      } else {
        cfg.netIp = ip;
        std::printf("Network adapter: %s (%s)\n", name.c_str(), ip.c_str());
      }
      if (!cfg.netError.empty()) std::fprintf(stderr, "%s\n", cfg.netError.c_str());
    }
  }

  const int rc = runSwitcher(cfg, app, app.port, openPage || app.openBrowser, web);
  std::printf(g_restart ? "Restarting\n" : "Stopped\n");

  const bool hidden = !hostui::windowVisible();
  hostui::shutdown();
  if (running) CloseHandle(running);
  CloseHandle(instance);  // before the new copy starts, or it would think this one is still running
  if (g_restart) relaunch(startDir, hidden);
  return rc;
}
