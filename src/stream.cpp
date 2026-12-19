#include "stream.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

// ---------------------------------------------------------------- platform: sockets
#ifdef _WIN32
using sock_t = SOCKET;
const sock_t kBad = INVALID_SOCKET;
void sockInit() {
  static std::once_flag f;
  std::call_once(f, [] {
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
  });
}
sock_t newSock() {  // not inherited by ffmpeg, or ffmpeg would keep our connections open
  sockInit();
  return WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
}
void closeSock(sock_t s) {
  if (s != kBad) closesocket(s);
}
void shutSock(sock_t s) {
  if (s != kBad) shutdown(s, SD_BOTH);
}
void endSend(sock_t s) {  // the other side reads what was sent, then the end
  if (s != kBad) shutdown(s, SD_SEND);
}
void noInherit(sock_t s) { SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0); }
const int kSendFlags = 0;
#else
using sock_t = int;
const sock_t kBad = -1;
void sockInit() { signal(SIGPIPE, SIG_IGN); }
sock_t newSock() {
  sockInit();
  return socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
}
void closeSock(sock_t s) {
  if (s != kBad) close(s);
}
void shutSock(sock_t s) {
  if (s != kBad) shutdown(s, SHUT_RDWR);
}
void endSend(sock_t s) {
  if (s != kBad) shutdown(s, SHUT_WR);
}
void noInherit(sock_t) {}
const int kSendFlags = MSG_NOSIGNAL;
#endif

// Listens on 127.0.0.1 on a free port.
sock_t listenLoopback(int& port) {
  sock_t s = newSock();
  if (s == kBad) return kBad;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = 0;
  inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
  socklen_t len = sizeof(a);
  if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || listen(s, 2) != 0 || getsockname(s, (sockaddr*)&a, &len) != 0) {
    closeSock(s);
    return kBad;
  }
  port = ntohs(a.sin_port);
  return s;
}

// Waits for ffmpeg to connect. Gives up when stop() was called, ffmpeg died (alive() false) or timeoutMs passed
// (<= 0: no time limit).
sock_t acceptWait(sock_t l, const std::atomic<bool>& stop, const std::function<bool()>& alive, int timeoutMs) {
  const auto t0 = Clock::now();
  while (!stop && alive()) {
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(l, &rf);
    timeval tv{0, 200000};
    const int r = select((int)l + 1, &rf, nullptr, nullptr, &tv);
    if (r > 0) {
      sock_t c = accept(l, nullptr, nullptr);
      if (c != kBad) {
        noInherit(c);
        return c;
      }
    }
    if (timeoutMs > 0 && Clock::now() - t0 > std::chrono::milliseconds(timeoutMs)) break;
  }
  return kBad;
}

bool sendAll(sock_t s, const uint8_t* p, size_t n) {
  while (n > 0) {
    const int chunk = (int)std::min<size_t>(n, 1 << 20);
    const int w = (int)send(s, (const char*)p, chunk, kSendFlags);
    if (w <= 0) return false;
    p += w;
    n -= (size_t)w;
  }
  return true;
}

bool recvAll(sock_t s, uint8_t* p, size_t n) {
  while (n > 0) {
    const int r = (int)recv(s, (char*)p, (int)std::min<size_t>(n, 1 << 20), 0);
    if (r <= 0) return false;
    p += r;
    n -= (size_t)r;
  }
  return true;
}

// ---------------------------------------------------------------- platform: ffmpeg process
#ifdef _WIN32
std::wstring widen(const std::string& s) {
  if (s.empty()) return L"";
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
  return w;
}
// Every ffmpeg we start belongs to this job, so none outlives the program, even after a crash.
HANDLE killOnExitJob() {
  static HANDLE job = [] {
    HANDLE j = CreateJobObjectW(nullptr, nullptr);
    if (j) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
      li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      SetInformationJobObject(j, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    return j;
  }();
  return job;
}
#endif

struct Proc {
#ifdef _WIN32
  HANDLE proc = nullptr, err = nullptr;
#else
  pid_t pid = -1;
  int err = -1;
  bool reaped = false;
#endif
  bool started = false;

  bool start(const std::string& exe, const std::vector<std::string>& args, std::string& why) {
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
      why = "Could not create a pipe for ffmpeg.";
      return false;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = nul;
    si.hStdError = wr;
    std::wstring cmd = widen(joinCommand(exe, args));
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
      CloseHandle(rd);
      why = "Could not start ffmpeg (error " + std::to_string(GetLastError()) + ").";
      return false;
    }
    if (HANDLE job = killOnExitJob()) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    proc = pi.hProcess;
    err = rd;
#else
    reaped = false;
    int pf[2];
    if (pipe(pf) != 0) {
      why = "Could not create a pipe for ffmpeg.";
      return false;
    }
    std::vector<std::string> store = args;
    store.insert(store.begin(), exe);
    std::vector<char*> argv;
    for (auto& s : store) argv.push_back(&s[0]);
    argv.push_back(nullptr);
    pid = fork();
    if (pid < 0) {
      close(pf[0]);
      close(pf[1]);
      why = "Could not start ffmpeg.";
      return false;
    }
    if (pid == 0) {
      dup2(pf[1], 2);
      const int dn = open("/dev/null", O_RDWR);
      dup2(dn, 0);
      dup2(dn, 1);
      close(pf[0]);
      execvp(argv[0], argv.data());
      _exit(127);
    }
    close(pf[1]);
    err = pf[0];
#endif
    started = true;
    return true;
  }

  int readErr(char* buf, int n) {  // blocks; <= 0 once ffmpeg has ended
#ifdef _WIN32
    DWORD got = 0;
    if (!err || !ReadFile(err, buf, (DWORD)n, &got, nullptr)) return 0;
    return (int)got;
#else
    return (int)read(err, buf, (size_t)n);
#endif
  }

  bool alive() {
    if (!started) return false;
#ifdef _WIN32
    return WaitForSingleObject(proc, 0) == WAIT_TIMEOUT;
#else
    if (reaped) return false;
    int st;
    if (waitpid(pid, &st, WNOHANG) == pid) {
      reaped = true;
      return false;
    }
    return true;
#endif
  }

  bool waitExit(int ms) {
    const auto t0 = Clock::now();
    while (alive()) {
      if (Clock::now() - t0 > std::chrono::milliseconds(ms)) return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
  }

  int exitCode() {
#ifdef _WIN32
    DWORD c = 0;
    if (proc && GetExitCodeProcess(proc, &c)) return (int)c;
    return -1;
#else
    return -1;
#endif
  }

  void kill() {
    if (!started) return;
#ifdef _WIN32
    TerminateProcess(proc, 1);
#else
    if (!reaped) {
      ::kill(pid, SIGKILL);
      int st;
      waitpid(pid, &st, 0);
      reaped = true;
    }
#endif
  }

  void closeAll() {
#ifdef _WIN32
    if (err) CloseHandle(err);
    if (proc) CloseHandle(proc);
    err = proc = nullptr;
#else
    if (err >= 0) close(err);
    err = -1;
#endif
    started = false;
  }
};

// Splits ffmpeg's messages into lines (its progress line ends with a carriage return) and keeps the state.
struct LogReader {
  std::string partial;
  template <class F>
  void feed(const char* d, int n, F&& line) {
    for (int i = 0; i < n; i++) {
      if (d[i] == '\r' || d[i] == '\n') {
        if (!partial.empty()) line(partial);
        partial.clear();
      } else if (partial.size() < 2000) {
        partial.push_back(d[i]);
      }
    }
  }
};

}  // namespace

std::string locateFfmpeg(const std::string& hint) {
  std::error_code ec;
  if (!hint.empty() && fs::exists(hint, ec)) return hint;
#ifdef _WIN32
  const char* name = "ffmpeg.exe";
  wchar_t buf[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
  if (n > 0) {
    fs::path p = fs::path(std::wstring(buf, n)).parent_path() / name;
    if (fs::exists(p, ec)) return p.string();
  }
  wchar_t found[MAX_PATH * 2];
  if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH * 2, found, nullptr) > 0) return fs::path(found).string();
  return "";
#else
  const char* path = getenv("PATH");
  std::string s = path ? path : "";
  size_t a = 0;
  while (a <= s.size()) {
    size_t b = s.find(':', a);
    if (b == std::string::npos) b = s.size();
    fs::path p = fs::path(s.substr(a, b - a)) / "ffmpeg";
    if (fs::exists(p, ec)) return p.string();
    a = b + 1;
  }
  return "";
#endif
}

// ===================================================================== StreamOut
struct StreamOut::Impl {
  std::string ffmpeg;
  StreamSettings cfg;
  Format fmt;
  Proc proc;
  sock_t vl = kBad, al = kBad, vc = kBad, ac = kBad;
  std::atomic<bool> stopFlag{false}, running{false};
  std::atomic<int> sending{0};  // how many of the two connections still have something to send
  std::thread tConn, tVideo, tErr;
  std::mutex m;
  std::condition_variable cv;
  // Picture and sound share one timeline, counted in sound samples from the moment ffmpeg reads both. The sound goes
  // complete, so ffmpeg can count it; a picture carries its time, so one that is missed only means that ffmpeg
  // repeats the one before it.
  bool counting = false;
  int64_t samples = 0;  // sound accepted so far
  struct Picture {
    FramePtr f;
    int64_t number;  // on the timeline, in frames from 0
  };
  std::deque<Picture> vq;
  int64_t lastNumber = -1;
  std::deque<std::vector<float>> aq;
  size_t aqSamples = 0;
  StreamStatus st;
  std::string lastErr;

  void setState(const char* s) {
    std::lock_guard<std::mutex> l(m);
    st.state = s;
  }

  void errLoop() {
    char buf[1024];
    LogReader lr;
    for (;;) {
      const int n = proc.readErr(buf, sizeof(buf));
      if (n <= 0) break;
      lr.feed(buf, n, [&](const std::string& raw) {
        const std::string line = maskSecret(raw, cfg.key);
        std::lock_guard<std::mutex> l(m);
        if (isStatsLine(line)) {
          const double k = parseKbps(line);
          if (k >= 0) st.kbps = k;
          if (st.state == "starting") st.state = "live";
        } else if (looksLikeError(line)) {
          lastErr = line;
        }
      });
    }
    // ffmpeg is gone
    if (!stopFlag) {
      {
        std::lock_guard<std::mutex> l(m);
        st.state = "error";
        st.kbps = 0;
        st.error = lastErr.empty() ? "ffmpeg stopped unexpectedly." : lastErr;
      }
      running = false;
      shutSock(vc);  // lets the writers go
      shutSock(ac);
      cv.notify_all();
    }
  }

  void videoLoop() {
    const size_t bytes = (size_t)fmt.w * fmt.h * 4;
    const std::string head = mkvHeader(fmt);
    if (!sendAll(vc, (const uint8_t*)head.data(), head.size())) return;
    for (;;) {
      Picture p;
      {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [&] { return !vq.empty() || stopFlag; });
        if (vq.empty()) return;  // stopping, and all is sent
        p = std::move(vq.front());
        vq.pop_front();
      }
      if (p.f->px.size() != bytes) continue;
      const std::string ph = mkvPictureHeader(fmt, p.number, bytes);
      if (!sendAll(vc, (const uint8_t*)ph.data(), ph.size()) || !sendAll(vc, p.f->px.data(), bytes)) return;
    }
  }

  void connLoop() {
    auto alive = [&] { return proc.alive(); };
    vc = acceptWait(vl, stopFlag, alive, 20000);
    if (vc == kBad) return;
    sending = 1;
    tVideo = std::thread([this] {  // a picture must arrive before ffmpeg opens its second input
      videoLoop();
      endSend(vc);
      sending--;
    });
    ac = acceptWait(al, stopFlag, alive, 20000);
    if (ac == kBad) return;
    {
      std::lock_guard<std::mutex> l(m);
      counting = true;
    }
    sending++;
    soundLoop();
    endSend(ac);
    sending--;
  }

  void soundLoop() {
    for (;;) {
      std::vector<float> chunk;
      {
        std::unique_lock<std::mutex> l(m);
        cv.wait(l, [&] { return !aq.empty() || stopFlag; });
        if (aq.empty()) return;  // stopping, and all is sent
        chunk = std::move(aq.front());
        aq.pop_front();
        aqSamples -= chunk.size();
      }
      if (!sendAll(ac, (const uint8_t*)chunk.data(), chunk.size() * sizeof(float))) return;
    }
  }
};

StreamOut::StreamOut(std::string ffmpegPath) : p_(new Impl) { p_->ffmpeg = std::move(ffmpegPath); }
StreamOut::~StreamOut() { stop(); }

bool StreamOut::start(const StreamSettings& s, const Format& f, std::string& error) {
  stop();
  Impl& d = *p_;
  if (d.ffmpeg.empty()) {
    error = "ffmpeg was not found. Put ffmpeg.exe next to the program, or install it and add it to the PATH.";
    return false;
  }
  int vp = 0, ap = 0;
  d.vl = listenLoopback(vp);
  d.al = listenLoopback(ap);
  if (d.vl == kBad || d.al == kBad) {
    closeSock(d.vl);
    closeSock(d.al);
    d.vl = d.al = kBad;
    error = "Could not open a local port for ffmpeg.";
    return false;
  }
  std::string why;
  const auto args = buildFfmpegArgs(s, f, "tcp://127.0.0.1:" + std::to_string(vp), "tcp://127.0.0.1:" + std::to_string(ap), &why);
  if (args.empty()) {
    closeSock(d.vl);
    closeSock(d.al);
    d.vl = d.al = kBad;
    error = why;
    return false;
  }
  d.cfg = s;
  d.fmt = f;
  d.stopFlag = false;
  d.lastErr.clear();
  d.vq.clear();
  d.lastNumber = -1;
  d.aq.clear();
  d.aqSamples = 0;
  d.counting = false;
  d.samples = 0;
  d.sending = 0;
  d.st = StreamStatus();
  if (!d.proc.start(d.ffmpeg, args, why)) {
    closeSock(d.vl);
    closeSock(d.al);
    d.vl = d.al = kBad;
    error = why;
    return false;
  }
  d.st.state = "starting";
  d.running = true;
  d.tErr = std::thread([&d] { d.errLoop(); });
  d.tConn = std::thread([&d] { d.connLoop(); });
  error.clear();
  return true;
}

void StreamOut::stop() {
  Impl& d = *p_;
  if (!d.proc.started && !d.tErr.joinable() && !d.tConn.joinable()) return;
  {
    std::lock_guard<std::mutex> l(d.m);
    d.stopFlag = true;
  }
  d.cv.notify_all();
  // What is queued still goes out, so the end is complete; normally that takes a moment.
  const auto t0 = Clock::now();
  const auto patience = std::chrono::milliseconds(isRecording(d.cfg) ? 10000 : 1500);
  while (d.sending > 0 && d.proc.alive() && Clock::now() - t0 < patience)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  shutSock(d.vc);
  shutSock(d.ac);
  if (d.tConn.joinable()) d.tConn.join();
  if (d.tVideo.joinable()) d.tVideo.join();
  closeSock(d.vc);  // ffmpeg sees the end of its input and finishes the stream cleanly
  closeSock(d.ac);
  closeSock(d.vl);
  closeSock(d.al);
  d.vc = d.ac = d.vl = d.al = kBad;
  if (!d.proc.waitExit(isRecording(d.cfg) ? 15000 : 2500)) d.proc.kill();  // a recording gets time to finish its file
  if (d.tErr.joinable()) d.tErr.join();
  d.proc.closeAll();
  d.running = false;
  std::lock_guard<std::mutex> l(d.m);
  if (d.st.state != "error") d.st.state = "idle";
  d.st.kbps = 0;
}

bool StreamOut::running() { return p_->running.load() && p_->proc.started; }

void StreamOut::pushVideo(FramePtr f) {
  if (!p_->running || !f) return;
  {
    Impl& d = *p_;
    std::lock_guard<std::mutex> l(d.m);
    if (d.stopFlag) return;
    // ffmpeg needs one picture before it opens the sound. After that, this is the one of the sound just pushed.
    const int64_t den = (int64_t)kAudioRate * d.fmt.fpsD;
    const int64_t number = d.counting ? (d.samples * d.fmt.fpsN + den / 2) / den - 1 : 0;
    if (number <= d.lastNumber) return;
    if (d.vq.size() >= 4) d.vq.pop_back();  // ffmpeg is behind
    d.vq.push_back({std::move(f), number});
    d.lastNumber = number;
  }
  p_->cv.notify_all();
}

void StreamOut::pushAudio(const float* l, const float* r, int n) {
  if (!p_->running || n <= 0) return;
  std::vector<float> c((size_t)n * 2);
  for (int i = 0; i < n; i++) {
    c[(size_t)i * 2] = l[i];
    c[(size_t)i * 2 + 1] = r[i];
  }
  {
    Impl& d = *p_;
    std::lock_guard<std::mutex> g(d.m);
    if (d.stopFlag || !d.counting) return;
    // 20 s behind (no connection, or an encoder that is far too slow): leave out sound and picture until it moves on.
    // x264 looking ahead also keeps the sound waiting, for up to about 3 s.
    if (d.aqSamples > (size_t)kAudioRate * 2 * 20) return;
    d.samples += n;
    d.aqSamples += c.size();
    d.aq.push_back(std::move(c));
  }
  p_->cv.notify_all();
}

StreamStatus StreamOut::status() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->st;
}

// ===================================================================== StreamIn
struct StreamIn::Impl {
  std::string ffmpeg;
  VideoFn onVideo;
  AudioFn onAudio;
  StreamInSettings cfg;
  std::atomic<bool> stopFlag{false};
  std::thread sup;
  std::mutex m;
  StreamStatus st;

  void setState(const char* s, const std::string& err = "") {
    std::lock_guard<std::mutex> l(m);
    st.state = s;
    st.error = err;
  }

  void run() {
    FramePool pool(4);
    std::string keepErr;
    while (!stopFlag) {
      setState("waiting", keepErr);
      keepErr.clear();
      int vp = 0, ap = 0;
      sock_t vl = listenLoopback(vp), al = cfg.audio ? listenLoopback(ap) : kBad;
      if (vl == kBad || (cfg.audio && al == kBad)) {
        closeSock(vl);
        closeSock(al);
        setState("error", "Could not open a local port for ffmpeg.");
        return;
      }
      std::string why;
      const auto args = buildFfmpegInArgs(cfg, "tcp://127.0.0.1:" + std::to_string(vp), "tcp://127.0.0.1:" + std::to_string(ap), &why);
      Proc proc;
      if (args.empty() || !proc.start(ffmpeg, args, why)) {
        closeSock(vl);
        closeSock(al);
        setState("error", why);
        return;
      }
      std::string lastErr;
      std::mutex em;
      std::thread tErr([&] {
        char buf[1024];
        LogReader lr;
        for (;;) {
          const int n = proc.readErr(buf, sizeof(buf));
          if (n <= 0) break;
          lr.feed(buf, n, [&](const std::string& line) {
            if (looksLikeError(line)) {
              std::lock_guard<std::mutex> l(em);
              lastErr = line;
            }
          });
        }
      });
      auto alive = [&] { return proc.alive(); };
      sock_t vc = acceptWait(vl, stopFlag, alive, 0);  // a publisher may take any time to appear
      sock_t ac = kBad;
      if (vc != kBad && cfg.audio) ac = acceptWait(al, stopFlag, alive, 15000);
      std::thread tV, tA;
      if (vc != kBad) {
        const size_t bytes = streamInFrameBytes(cfg);
        tV = std::thread([&, vc, bytes] {
          for (;;) {
            auto f = pool.acquire(cfg.width, cfg.height);
            if (!recvAll(vc, f->px.data(), bytes)) break;
            setState("live");
            if (onVideo) onVideo(f);
          }
        });
      }
      if (ac != kBad) {
        tA = std::thread([&, ac] {
          std::vector<uint8_t> raw(8192 * 8);
          size_t have = 0;
          std::vector<float> L, R;
          for (;;) {
            const int r = (int)recv(ac, (char*)raw.data() + have, (int)(raw.size() - have), 0);
            if (r <= 0) break;
            have += (size_t)r;
            const size_t frames = have / 8;  // one stereo sample = 8 bytes
            if (frames > 0) {
              L.resize(frames);
              R.resize(frames);
              const float* f = (const float*)raw.data();
              for (size_t i = 0; i < frames; i++) {
                L[i] = f[i * 2];
                R[i] = f[i * 2 + 1];
              }
              if (onAudio) onAudio(L.data(), R.data(), (int)frames);
              have -= frames * 8;
              std::memmove(raw.data(), raw.data() + frames * 8, have);
            }
          }
        });
      }
      if (vc != kBad) setState("waiting");  // connected, first frame still to come
      while (!stopFlag && proc.alive()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      // tear down this connection
      shutSock(vc);
      shutSock(ac);
      if (!proc.waitExit(300)) proc.kill();
      if (tV.joinable()) tV.join();
      if (tA.joinable()) tA.join();
      if (tErr.joinable()) tErr.join();
      closeSock(vc);
      closeSock(ac);
      closeSock(vl);
      closeSock(al);
      proc.closeAll();
      if (stopFlag) break;
      std::string e;
      {
        std::lock_guard<std::mutex> l(em);
        e = lastErr;
      }
      if (cfg.mode == "pull") {
        keepErr = e.empty() ? "The stream ended. Trying again." : e;
        setState("waiting", keepErr);
        for (int i = 0; i < 30 && !stopFlag; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      } else {
        setState("waiting", "");  // the publisher left; wait for the next one
        for (int i = 0; i < 5 && !stopFlag; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }
  }
};

StreamIn::StreamIn(std::string ffmpegPath, VideoFn onVideo, AudioFn onAudio) : p_(new Impl) {
  p_->ffmpeg = std::move(ffmpegPath);
  p_->onVideo = std::move(onVideo);
  p_->onAudio = std::move(onAudio);
}
StreamIn::~StreamIn() { stop(); }

bool StreamIn::start(const StreamInSettings& s, std::string& error) {
  stop();
  Impl& d = *p_;
  if (d.ffmpeg.empty()) {
    error = "ffmpeg was not found. Put ffmpeg.exe next to the program, or install it and add it to the PATH.";
    return false;
  }
  error = validateStreamIn(s);
  if (!error.empty()) return false;
  d.cfg = s;
  d.stopFlag = false;
  d.st = StreamStatus();
  d.st.state = "waiting";
  d.sup = std::thread([&d] { d.run(); });
  return true;
}

void StreamIn::stop() {
  Impl& d = *p_;
  d.stopFlag = true;
  if (d.sup.joinable()) d.sup.join();
  std::lock_guard<std::mutex> l(d.m);
  d.st = StreamStatus();
}

StreamStatus StreamIn::status() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->st;
}
