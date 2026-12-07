#include "aes67.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <thread>

#include "audio.h"
#include "netif.h"
#include "winperf.h"

namespace {
using Clock = std::chrono::steady_clock;

constexpr auto kSapExpiry = std::chrono::minutes(10);  // forget a stream that has not been announced for this long

struct WsaInit {
  WsaInit() {
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
  }
} g_wsa;

bool isMulticast(const in_addr& a) { return (ntohl(a.s_addr) >> 28) == 0xE; }

// The network adapter AES67 uses (aes67SetAdapter). Both empty = every adapter. g_ifGen changes with the choice,
// so sockets opened for the old one are reopened.
std::mutex g_ifMu;
std::string g_ifId, g_ifName;
std::atomic<unsigned> g_ifGen{0};

// Where SAP announcements are listened for (aes67SetSap). g_sapGen changes with it, so the listener reopens.
std::mutex g_sapMu;
std::string g_sapAddr = kAes67SapAddr;
int g_sapPort = kAes67SapPort;
std::atomic<unsigned> g_sapGen{0};

// IPv4 address of the chosen adapter: "" = every adapter, "-" = the chosen adapter is missing or has no address.
std::string chosenIp(std::string* name = nullptr) {
  std::string id, nm;
  {
    std::lock_guard<std::mutex> l(g_ifMu);
    id = g_ifId;
    nm = g_ifName;
  }
  if (name) *name = nm;
  if (id.empty() && nm.empty()) return "";
  const std::string ip = adapterIp(id, nm);
  return ip.empty() ? "-" : ip;
}

std::string missingText(const std::string& name) {
  return "The network adapter chosen for AES67 (" + (name.empty() ? std::string("unknown") : name) +
         ") is not connected or has no IPv4 address.";
}

// A UDP socket on `port`, receiving `group` on one adapter (ifIp) or on every connected adapter (ifIp ""). join()
// can be called again to add adapters that came up later.
struct McastSocket {
  SOCKET s = INVALID_SOCKET;
  in_addr group{};
  bool mcast = false;
  std::string ifIp;  // the adapter address it is bound to, "" = every adapter
  std::set<std::string> joined;
  LPFN_WSARECVMSG recvMsg = nullptr;

  bool open(const std::string& addr, int port, const std::string& iface, std::string& err) {
    close();
    ifIp = iface;
    if (inet_pton(AF_INET, addr.c_str(), &group) != 1) {
      err = "\"" + addr + "\" is not an IPv4 address.";
      return false;
    }
    mcast = isMulticast(group);
    s = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) {
      err = "Could not create a network socket.";
      return false;
    }
    BOOL one = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);  // other strips / programs share the port
    int buf = 4 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&buf, sizeof buf);
    DWORD to = 100;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
    setsockopt(s, IPPROTO_IP, IP_PKTINFO, (const char*)&one, sizeof one);  // to see which group a packet was sent to
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    // bound to the adapter's own address, Windows only hands this socket what arrives on that adapter
    if (!ifIp.empty() && inet_pton(AF_INET, ifIp.c_str(), &sa.sin_addr) != 1) {
      err = "\"" + ifIp + "\" is not an IPv4 address.";
      close();
      return false;
    }
    if (bind(s, (sockaddr*)&sa, sizeof sa) != 0) {
      err = "Could not listen on UDP port " + std::to_string(port) + " (error " + std::to_string(WSAGetLastError()) + ").";
      close();
      return false;
    }
    GUID g = WSAID_WSARECVMSG;
    DWORD n = 0;
    WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &g, sizeof g, &recvMsg, sizeof recvMsg, &n, nullptr, nullptr);
    join();
    return true;
  }

  // Joins the group on the chosen adapter, or on every connected adapter not joined yet (or on the default one if
  // none is listed).
  void join() {
    if (s == INVALID_SOCKET || !mcast) return;
    std::vector<std::string> ips;
    if (!ifIp.empty()) {
      ips.push_back(ifIp);
    } else {
      for (const auto& a : netAdapters())
        if (a.up)
          for (const auto& ip : a.ips) ips.push_back(ip);
      if (ips.empty()) ips.push_back("0.0.0.0");
    }
    for (const auto& ip : ips) {
      if (joined.count(ip)) continue;
      ip_mreq m{};
      m.imr_multiaddr = group;
      if (inet_pton(AF_INET, ip.c_str(), &m.imr_interface) != 1) continue;
      if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&m, sizeof m) == 0 ||
          WSAGetLastError() == WSAEADDRINUSE)
        joined.insert(ip);
    }
  }

  // Waits up to 100 ms for a datagram sent to our group (or, for unicast, to any of our addresses).
  // Returns its size, 0 on timeout or a datagram for another group, < 0 on error.
  int recv(char* buf, int cap, in_addr* from) {
    fd_set rs;  // WSARecvMsg ignores SO_RCVTIMEO, so wait here (and stop() is never held up)
    FD_ZERO(&rs);
    FD_SET(s, &rs);
    timeval tv{0, 100000};
    const int r = select(0, &rs, nullptr, nullptr, &tv);
    if (r == 0) return 0;
    if (r < 0) return -1;
    sockaddr_in src{};
    if (!recvMsg) {
      int sl = sizeof src;
      const int n = recvfrom(s, buf, cap, 0, (sockaddr*)&src, &sl);
      if (n < 0) return WSAGetLastError() == WSAETIMEDOUT ? 0 : -1;
      if (from) *from = src.sin_addr;
      return n;
    }
    char ctl[256];
    WSABUF wb{(ULONG)cap, buf};
    WSAMSG msg{};
    msg.name = (sockaddr*)&src;
    msg.namelen = sizeof src;
    msg.lpBuffers = &wb;
    msg.dwBufferCount = 1;
    msg.Control.buf = ctl;
    msg.Control.len = sizeof ctl;
    DWORD got = 0;
    if (recvMsg(s, &msg, &got, nullptr, nullptr) != 0) {
      const int e = WSAGetLastError();
      return e == WSAETIMEDOUT || e == WSAEMSGSIZE ? 0 : -1;
    }
    if (mcast)
      for (WSACMSGHDR* c = WSA_CMSG_FIRSTHDR(&msg); c; c = WSA_CMSG_NXTHDR(&msg, c))
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
          const auto* pi = reinterpret_cast<const IN_PKTINFO*>(WSA_CMSG_DATA(c));
          if (pi->ipi_addr.s_addr != group.s_addr) return 0;  // another stream on the same port
        }
    if (from) *from = src.sin_addr;
    return (int)got;
  }

  void close() {
    if (s != INVALID_SOCKET) closesocket(s);
    s = INVALID_SOCKET;
    joined.clear();
  }
  ~McastSocket() { close(); }
};

std::string ipText(const in_addr& a) {
  char b[INET_ADDRSTRLEN] = {};
  inet_ntop(AF_INET, &a, b, sizeof b);
  return b;
}

std::string makeId(const Aes67Stream& s) {
  return "aes67:" + s.addr + ":" + std::to_string(s.port) + ":" + s.enc + ":" + std::to_string(s.rate) + ":" +
         std::to_string(s.channels) + ":" + std::to_string(s.pt);
}

bool parseId(const std::string& id, Aes67Stream& s) {
  if (!isAes67Id(id)) return false;
  std::vector<std::string> f;
  std::stringstream ss(id.substr(6));
  for (std::string t; std::getline(ss, t, ':');) f.push_back(t);
  if (f.size() < 6) return false;
  try {
    s.addr = f[0];
    s.port = std::stoi(f[1]);
    s.enc = f[2];
    s.rate = std::stoi(f[3]);
    s.channels = std::stoi(f[4]);
    s.pt = f.size() > 5 ? std::stoi(f[5]) : -1;
  } catch (...) {
    return false;
  }
  if (s.port <= 0 || s.port > 65535 || s.rate < 8000 || s.rate > 384000 || s.channels < 1 || s.channels > 64 ||
      (s.enc != "L24" && s.enc != "L16"))
    return false;
  s.id = id;
  return true;
}

// Reads the first audio stream of an SDP description. False if it has none we can play.
bool parseSdp(const std::string& sdp, Aes67Stream& s) {
  std::string name, sessC, mediaC, rtpmap;
  bool inAudio = false, seenAudio = false;
  std::map<int, std::string> maps;
  std::istringstream in(sdp);
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.size() < 2 || line[1] != '=') continue;
    const char k = line[0];
    const std::string v = line.substr(2);
    if (k == 'm') {
      if (seenAudio) break;  // only the first audio stream
      inAudio = v.rfind("audio ", 0) == 0;
      if (inAudio) {
        seenAudio = true;
        std::istringstream ms(v.substr(6));
        std::string proto;
        int pt = -1;
        ms >> s.port >> proto >> pt;
        s.pt = pt;
      }
    } else if (k == 's' && !seenAudio) {
      name = v;
    } else if (k == 'c') {
      std::istringstream cs(v);  // IN IP4 239.1.2.3/32
      std::string net, type, a;
      cs >> net >> type >> a;
      if (type != "IP4") continue;
      a = a.substr(0, a.find('/'));
      (inAudio ? mediaC : sessC) = a;
    } else if (k == 'a' && v.rfind("rtpmap:", 0) == 0 && (inAudio || !seenAudio)) {
      const std::string r = v.substr(7);
      const size_t sp = r.find(' ');
      if (sp == std::string::npos) continue;
      try {
        maps[std::stoi(r.substr(0, sp))] = r.substr(sp + 1);
      } catch (...) {
      }
    }
  }
  if (!seenAudio || s.port <= 0) return false;
  s.addr = !mediaC.empty() ? mediaC : sessC;
  if (s.addr.empty()) return false;
  auto it = maps.find(s.pt);
  if (it == maps.end()) return false;
  std::vector<std::string> f;  // L24/48000/8
  std::stringstream rs(it->second);
  for (std::string t; std::getline(rs, t, '/');) f.push_back(t);
  if (f.size() < 2) return false;
  s.enc = f[0];
  for (auto& c : s.enc) c = (char)toupper((unsigned char)c);
  try {
    s.rate = std::stoi(f[1]);
    s.channels = f.size() > 2 ? std::stoi(f[2]) : 1;
  } catch (...) {
    return false;
  }
  if ((s.enc != "L24" && s.enc != "L16") || s.channels < 1 || s.channels > 64 || s.rate < 8000) return false;
  s.name = "AES67: " + (name.empty() || name == "-" ? s.addr : name);
  s.id = makeId(s);
  return true;
}

// Streams this program sends ("addr:port"): their announcements come back to the listener, and are left out of the
// list so a mix cannot be picked as an input of itself.
std::mutex g_ownMu;
std::multiset<std::string> g_own;
bool ownStream(const std::string& addr, int port) {
  std::lock_guard<std::mutex> l(g_ownMu);
  return g_own.count(addr + ":" + std::to_string(port)) > 0;
}

// ------------------------------------------------------------------ SAP listener (one for the whole program)
struct Sap {
  std::mutex m;
  struct Entry {
    Aes67Stream s;
    Clock::time_point seen;
  };
  std::map<std::string, Entry> streams;  // by origin + message hash
  std::once_flag once;

  void start() {
    std::call_once(once, [this] { std::thread([this] { loop(); }).detach(); });
  }

  void loop() {
    McastSocket sock;
    std::string err;
    std::vector<char> buf(65536);
    auto lastJoin = Clock::now();
    unsigned gen = ~0u, sapGen = ~0u;
    for (;;) {
      // (re)open on the chosen adapter: at the start, when the choice changes, when its address changes and when
      // the SAP address or port changes
      const std::string ip = chosenIp();
      if (gen != g_ifGen.load() || sapGen != g_sapGen.load() || ip != sock.ifIp || sock.s == INVALID_SOCKET) {
        if (gen != g_ifGen.load() || sapGen != g_sapGen.load()) {  // what was announced before no longer applies
          std::lock_guard<std::mutex> l(m);
          streams.clear();
        }
        gen = g_ifGen.load();
        sapGen = g_sapGen.load();
        std::string addr;
        int port;
        {
          std::lock_guard<std::mutex> l(g_sapMu);
          addr = g_sapAddr;
          port = g_sapPort;
        }
        sock.close();
        if (ip == "-" || !sock.open(addr, port, ip, err)) {
          std::this_thread::sleep_for(std::chrono::seconds(1));
          continue;
        }
      }
      if (Clock::now() - lastJoin > std::chrono::seconds(5)) {  // adapters that came up since
        lastJoin = Clock::now();
        sock.join();
        expire();
      }
      in_addr from{};
      const int n = sock.recv(buf.data(), (int)buf.size(), &from);
      if (n < 0) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      if (n > 8) handle((const uint8_t*)buf.data(), n);
    }
  }

  void expire() {
    std::lock_guard<std::mutex> l(m);
    for (auto it = streams.begin(); it != streams.end();)
      it = Clock::now() - it->second.seen > kSapExpiry ? streams.erase(it) : std::next(it);
  }

  void handle(const uint8_t* p, int n) {  // RFC 2974
    const int ver = p[0] >> 5;
    const bool v6 = p[0] & 0x10, del = p[0] & 0x04, enc = p[0] & 0x02, zip = p[0] & 0x01;
    if (ver != 1 || enc || zip) return;
    const int authLen = p[1] * 4;
    const uint16_t hash = (uint16_t)(p[2] << 8 | p[3]);
    int o = 4;
    const int alen = v6 ? 16 : 4;
    if (n < o + alen + authLen) return;
    std::string origin;
    if (!v6) {
      in_addr a;
      std::memcpy(&a, p + o, 4);
      origin = ipText(a);
    } else {
      origin = "v6";
    }
    o += alen + authLen;
    std::string body((const char*)p + o, (size_t)(n - o));
    if (body.rfind("v=0", 0) != 0) {  // a payload type ("application/sdp") comes first
      const size_t z = body.find('\0');
      if (z == std::string::npos) return;
      if (body.substr(0, z) != "application/sdp") return;
      body = body.substr(z + 1);
    }
    const std::string key = origin + "#" + std::to_string(hash);
    std::lock_guard<std::mutex> l(m);
    if (del) {
      streams.erase(key);
      return;
    }
    Aes67Stream s;
    if (!parseSdp(body, s)) return;
    s.origin = origin;
    streams[key] = {s, Clock::now()};
  }

  std::vector<Aes67Stream> list() {
    std::lock_guard<std::mutex> l(m);
    std::vector<Aes67Stream> out;
    std::set<std::string> ids;
    for (auto& [k, e] : streams)
      if (!ownStream(e.s.addr, e.s.port) && ids.insert(e.s.id).second) out.push_back(e.s);
    std::sort(out.begin(), out.end(), [](const Aes67Stream& a, const Aes67Stream& b) { return a.name < b.name; });
    return out;
  }
};

Sap& sap() {
  static Sap s;
  return s;
}

// The stream to receive for a strip: the one announced with this id; else one announced with this name (the
// sender restarted and moved to a new address); else what the id itself says.
bool resolve(const std::string& id, const std::string& name, Aes67Stream& out) {
  const auto list = sap().list();
  for (const auto& s : list)
    if (s.id == id) {
      out = s;
      return true;
    }
  if (!name.empty())
    for (const auto& s : list)
      if (s.name == name) {
        out = s;
        return true;
      }
  if (!parseId(id, out)) return false;
  out.name = name;
  return true;
}

// ------------------------------------------------------------------ PTP follower (for sending)
// Follows the network's PTPv2 clock (IEEE 1588-2008, domain 0, the one a Dante device in AES67 mode serves) closely
// enough to time AES67 packets: Sync / Follow_Up from one master, timestamped in software when they arrive. Delays on
// the way in only ever make a Sync look older than it is, so of each second's Syncs the one that looks newest is the
// least delayed; a straight line through the last 16 of those gives the offset and the rate between this PC's clock
// and PTP time, to well under the 1 ms of a packet. The path delay (microseconds on a LAN) is not measured.
constexpr const char* kPtpGroup = "224.0.1.129";
constexpr int kPtpDomain = 0;

int64_t localNs() {  // this PC's steady clock, ns
  static const int64_t f = [] {
    LARGE_INTEGER x;
    QueryPerformanceFrequency(&x);
    return (int64_t)x.QuadPart;
  }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return (c.QuadPart / f) * 1000000000LL + (c.QuadPart % f) * 1000000000LL / f;
}

// A steady clock that reads about TAI, like PTP, for sending without a PTP clock.
int64_t freeNs() {
  static const int64_t base = [] {
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    const int64_t t = (int64_t)(((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
    return (t - 116444736000000000LL) * 100 + 37000000000LL - localNs();  // 1601 -> 1970, UTC -> TAI
  }();
  return localNs() + base;
}

uint64_t be(const uint8_t* p, int n) {
  uint64_t v = 0;
  for (int i = 0; i < n; i++) v = v << 8 | p[i];
  return v;
}

std::string gmText(const uint8_t* g) {
  char b[32];
  std::snprintf(b, sizeof b, "%02X-%02X-%02X-%02X-%02X-%02X-%02X-%02X", g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7]);
  return b;
}

struct Ptp {
  std::mutex m;
  std::once_flag once;
  std::string error;  // why it cannot listen
  // the master followed: its port identity, and the grandmaster each port announces
  std::string master;
  Clock::time_point masterSeen{};
  std::map<std::string, std::string> gmOf;
  bool syncPending = false;
  uint16_t syncSeq = 0;
  int64_t syncLocal = 0, syncCorr = 0;
  // samples: the least delayed of each second, and the line through them
  bool winHave = false;
  int64_t winStart = 0, winL = 0, winO = 0;
  std::deque<std::pair<int64_t, int64_t>> hist;  // (local ns, PTP - local ns)
  int bad = 0;
  bool locked = false;
  bool unsteady = false;  // a master is sending, but its time arrives too unevenly to follow
  int64_t lRef = 0, oBase = 0;
  double a = 0, b = 0;  // offset = oBase + a + b * seconds since lRef
  Clock::time_point lastSample{};

  void start() {
    std::call_once(once, [this] { std::thread([this] { loop(); }).detach(); });
  }

  // PTP time now, and the grandmaster's id, while a master is followed.
  bool now(int64_t& ns, std::string& gm) {
    std::lock_guard<std::mutex> l(m);
    if (!locked || Clock::now() - lastSample > std::chrono::seconds(30)) return false;  // holds over through gaps (Wi-Fi)
    const int64_t t = localNs();
    ns = t + offsetAt(t);
    auto it = gmOf.find(master);
    gm = it != gmOf.end() ? it->second : gmText((const uint8_t*)master.data());
    return true;
  }

  // Why no PTP time is given: "" = no master heard.
  std::string lastError() {
    std::lock_guard<std::mutex> l(m);
    if (!error.empty()) return error;
    if (unsteady && Clock::now() - lastSample < std::chrono::seconds(5))
      return "A PTP clock was found, but its time arrives too unevenly to follow (over Wi-Fi it always does), so the "
             "stream is timed by this PC and Dante will not play it. Use a wired connection to the Dante network.";
    return "";
  }

  int64_t offsetAt(int64_t t) const { return oBase + (int64_t)std::llround(a + b * (double)(t - lRef) * 1e-9); }

  void reset() {  // caller holds m
    master.clear();
    syncPending = winHave = locked = unsteady = false;
    hist.clear();
    bad = 0;
  }

  void loop() {
    winperf::RtScope rt("Pro Audio");  // software timestamps: the sooner this thread wakes, the less jitter
    McastSocket ev, gen;  // event (319: Sync) and general (320: Follow_Up, Announce) messages
    std::vector<char> buf(2048);
    unsigned ifGen = ~0u;
    auto lastJoin = Clock::now();
    for (;;) {
      const std::string ip = chosenIp();
      if (ifGen != g_ifGen.load() || ip != ev.ifIp || ev.s == INVALID_SOCKET || gen.s == INVALID_SOCKET) {
        {
          std::lock_guard<std::mutex> l(m);
          if (ifGen != g_ifGen.load()) reset();
        }
        ifGen = g_ifGen.load();
        ev.close();
        gen.close();
        std::string err;
        if (ip == "-") {
          std::this_thread::sleep_for(std::chrono::seconds(1));
          continue;
        }
        if (!ev.open(kPtpGroup, 319, ip, err) || !gen.open(kPtpGroup, 320, ip, err)) {
          ev.close();
          gen.close();
          std::lock_guard<std::mutex> l(m);
          error = "Cannot listen for the PTP clock (UDP ports 319 and 320): " + err;
        } else {
          std::lock_guard<std::mutex> l(m);
          error.clear();
        }
        if (ev.s == INVALID_SOCKET) {
          std::this_thread::sleep_for(std::chrono::seconds(2));
          continue;
        }
      }
      if (Clock::now() - lastJoin > std::chrono::seconds(5)) {
        lastJoin = Clock::now();
        ev.join();
        gen.join();
      }
      fd_set rs;
      FD_ZERO(&rs);
      FD_SET(ev.s, &rs);
      FD_SET(gen.s, &rs);
      timeval tv{0, 100000};
      const int r = select(0, &rs, nullptr, nullptr, &tv);
      const int64_t t = localNs();  // as close to the arrival as software gets
      if (r < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        continue;
      }
      if (r == 0) continue;
      for (McastSocket* s : {&ev, &gen})
        if (FD_ISSET(s->s, &rs)) {
          const int n = s->recv(buf.data(), (int)buf.size(), nullptr);
          if (n >= 44) handle((const uint8_t*)buf.data(), n, t);
        }
    }
  }

  void handle(const uint8_t* p, int n, int64_t t) {
    if ((p[1] & 0x0F) != 2 || p[4] != kPtpDomain) return;
    const int type = p[0] & 0x0F;
    const std::string port((const char*)p + 20, 10);
    const uint16_t seq = (uint16_t)be(p + 30, 2);
    const int64_t corr = (int64_t)be(p + 8, 8) >> 16;  // ns
    auto stamp = [&] { return (int64_t)be(p + 34, 6) * 1000000000LL + (int64_t)be(p + 40, 4); };
    std::lock_guard<std::mutex> l(m);
    if (type == 0xB) {  // Announce: remember the grandmaster behind this port
      if (n >= 61) gmOf[port] = gmText(p + 53);
      return;
    }
    if (type == 0x0) {  // Sync
      const auto now = Clock::now();
      if (port != master && (master.empty() || now - masterSeen > std::chrono::seconds(3))) {
        reset();  // first master, or the old one went quiet: follow this one
        master = port;
      }
      if (port != master) return;
      masterSeen = now;
      if (p[6] & 0x02) {  // two-step: the precise time follows in a Follow_Up
        syncPending = true;
        syncSeq = seq;
        syncLocal = t;
        syncCorr = corr;
      } else {
        sample(t, stamp() + corr);
      }
    } else if (type == 0x8) {  // Follow_Up
      if (port != master || !syncPending || seq != syncSeq) return;
      syncPending = false;
      sample(syncLocal, stamp() + corr + syncCorr);
    }
  }

  void sample(int64_t t, int64_t ptpNs) {  // caller holds m
    const int64_t o = ptpNs - t;
    lastSample = Clock::now();
    if (!winHave) {
      winHave = true;
      winStart = winL = t;
      winO = o;
    } else if (o > winO) {
      winL = t;
      winO = o;
    }
    if (t - winStart < 1000000000LL) return;
    winHave = false;
    if (locked) {
      if (std::llabs(winO - offsetAt(winL)) > 1000000) {  // more than 1 ms off the line
        if (++bad < 5) return;                           // a stray: leave it out
        hist.clear();                                    // five in a row: the clock jumped, start again
        locked = false;
      }
      bad = 0;
    }
    hist.emplace_back(winL, winO);
    while (hist.size() > 16) hist.pop_front();
    lRef = hist.back().first;
    oBase = hist.back().second;
    const double N = (double)hist.size();
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (auto& [hl, ho] : hist) {
      const double x = (double)(hl - lRef) * 1e-9, y = (double)(ho - oBase);
      sx += x;
      sy += y;
      sxx += x * x;
      sxy += x * y;
    }
    const double den = N * sxx - sx * sx;
    b = den > 0 ? std::clamp((N * sxy - sx * sy) / den, -500000.0, 500000.0) : 0;  // ns per s, at most 500 ppm
    a = (sy - b * sx) / N;
    // Followed only once the points lie on the line: within 1 ms, at a plausible rate. Over Wi-Fi, which holds
    // multicast back for tens of milliseconds at random, they never do.
    double worst = 0;
    for (auto& [hl, ho] : hist) worst = std::max(worst, std::fabs((double)(ho - offsetAt(hl))));
    locked = hist.size() >= 4 && worst < 1e6 && std::fabs(b) < 200000.0;
    unsteady = hist.size() >= 4 && !locked;
  }
};

Ptp& ptp() {
  static Ptp p;
  return p;
}

// The address to send from when every adapter is used: the connected adapter with a default gateway (the real
// network rather than a virtual one), else the one Windows routes `dst` through.
std::string routeIp(const in_addr& dst);
std::string autoSendIp(const in_addr& dst) {
  for (const auto& a : netAdapters())
    if (a.up && a.gateway && !a.ips.empty()) return a.ips.front();
  return routeIp(dst);
}

std::string routeIp(const in_addr& dst) {
  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return "";
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(9);
  to.sin_addr = dst;
  std::string ip;
  sockaddr_in me{};
  int ml = sizeof me;
  if (connect(s, (sockaddr*)&to, sizeof to) == 0 && getsockname(s, (sockaddr*)&me, &ml) == 0 &&
      me.sin_addr.s_addr != 0)
    ip = ipText(me.sin_addr);
  closesocket(s);
  return ip;
}

uint32_t randomU32() {
  static std::mt19937 rng((uint32_t)std::chrono::high_resolution_clock::now().time_since_epoch().count() ^
                          (uint32_t)GetCurrentProcessId());
  static std::mutex mu;
  std::lock_guard<std::mutex> l(mu);
  return rng();
}
}  // namespace

// ------------------------------------------------------------------ sender
struct Aes67Sender::Impl {
  static constexpr int kFrames = 48;      // 1 ms at 48 kHz: the AES67 default packet time
  static constexpr int kChunk = 480;      // read the mix's sound 10 ms at a time
  static constexpr int kPt = 96;
  static constexpr auto kWake = std::chrono::microseconds(500);  // the send loop's wait: half a packet
  std::function<std::shared_ptr<AudioTap>()> makeTap;
  std::mutex m;  // guards st
  Aes67SendStatus st;
  Aes67SendSettings cfg;
  std::thread th;
  std::atomic<bool> stopFlag{false};
  bool running = false;

  void set(const char* state, const std::string& err, const std::string& ip, bool p, const std::string& gm) {
    std::lock_guard<std::mutex> l(m);
    st.state = state;
    st.error = err;
    st.ip = ip;
    st.ptp = p;
    st.gm = gm;
  }

  void run(Aes67SendSettings s) {
    winperf::RtScope rt("Pro Audio");
    winperf::PrecisionTimer timer;
    ptp().start();
    std::shared_ptr<AudioTap> tap = makeTap();
    in_addr dst{};
    inet_pton(AF_INET, s.addr.c_str(), &dst);
    const uint32_t ssrc = randomU32(), sessId = randomU32() & 0x7FFFFFFF;
    const uint16_t sapHash = (uint16_t)(randomU32() | 1);
    uint16_t seq = (uint16_t)randomU32();
    unsigned sdpVer = 1;
    std::vector<float> chunk(2 * kChunk, 0.f);
    int chunkPos = kChunk;
    std::vector<uint8_t> pkt(12 + kFrames * 2 * 3);
    SOCKET so = INVALID_SOCKET;
    std::string ip, gm, lastGm;
    unsigned ifGen = ~0u;
    bool haveNext = false, lastPtp = false, sapDue = true;
    int64_t next = 0;
    auto lastSap = Clock::now();

    auto sendSap = [&](bool del) {
      std::string sapAddr;
      int sapPort;
      {
        std::lock_guard<std::mutex> l(g_sapMu);
        sapAddr = g_sapAddr;
        sapPort = g_sapPort;
      }
      std::ostringstream sdp;
      sdp << "v=0\r\no=- " << sessId << " " << sdpVer << " IN IP4 " << ip << "\r\ns=" << s.name
          << "\r\nc=IN IP4 " << s.addr << "/32\r\nt=0 0\r\n";
      if (lastPtp) sdp << "a=clock-domain:PTPv2 " << kPtpDomain << "\r\n";
      sdp << "m=audio " << s.port << " RTP/AVP " << kPt << "\r\nc=IN IP4 " << s.addr << "/32\r\na=rtpmap:" << kPt
          << " L24/" << kAudioRate << "/2\r\na=recvonly\r\na=ptime:1\r\na=framecount:" << kFrames << "\r\n";
      if (lastPtp)
        sdp << "a=ts-refclk:ptp=IEEE1588-2008:" << lastGm << ":" << kPtpDomain << "\r\na=mediaclk:direct=0\r\n";
      else
        sdp << "a=ts-refclk:local\r\na=mediaclk:direct=0\r\n";
      const std::string body = sdp.str();
      std::vector<uint8_t> p = {(uint8_t)(del ? 0x24 : 0x20), 0, (uint8_t)(sapHash >> 8), (uint8_t)sapHash};
      in_addr me{};
      inet_pton(AF_INET, ip.c_str(), &me);
      const auto* mb = (const uint8_t*)&me;
      p.insert(p.end(), mb, mb + 4);
      const char type[] = "application/sdp";
      p.insert(p.end(), type, type + sizeof type);  // with its terminating 0
      p.insert(p.end(), body.begin(), body.end());
      sockaddr_in to{};
      to.sin_family = AF_INET;
      to.sin_port = htons((u_short)sapPort);
      inet_pton(AF_INET, sapAddr.c_str(), &to.sin_addr);
      sendto(so, (const char*)p.data(), (int)p.size(), 0, (sockaddr*)&to, sizeof to);
      lastSap = Clock::now();
    };
    auto closeSock = [&] {
      if (so == INVALID_SOCKET) return;
      sendSap(true);
      closesocket(so);
      so = INVALID_SOCKET;
    };

    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons((u_short)s.port);
    to.sin_addr = dst;
    std::string ifName, want;
    auto adapterAt = Clock::now(), dropAt = Clock::now(), statusAt = Clock::time_point{};
    int dropped = 0, droppedLast = 0;
    while (!stopFlag) {
      // the adapter: the AES67 one, or the one to the real network (looked at once a second, or when the choice changes)
      if (so == INVALID_SOCKET || ifGen != g_ifGen.load() || Clock::now() - adapterAt > std::chrono::seconds(1)) {
        adapterAt = Clock::now();
        want = chosenIp(&ifName);
        if (want == "-") {
          closeSock();
          set("waiting", missingText(ifName), "", false, "");
          std::this_thread::sleep_for(std::chrono::milliseconds(500));
          continue;
        }
        if (want.empty()) want = autoSendIp(dst);
        if (want.empty()) {
          closeSock();
          set("waiting", "No network connection to send on.", "", false, "");
          std::this_thread::sleep_for(std::chrono::milliseconds(500));
          continue;
        }
      }
      if (so == INVALID_SOCKET || want != ip || ifGen != g_ifGen.load()) {
        closeSock();
        ip = want;
        ifGen = g_ifGen.load();
        so = WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
        sockaddr_in me{};
        me.sin_family = AF_INET;
        inet_pton(AF_INET, ip.c_str(), &me.sin_addr);
        DWORD ttl = 32, loop = 1;
        if (so == INVALID_SOCKET || bind(so, (sockaddr*)&me, sizeof me) != 0 ||
            setsockopt(so, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&me.sin_addr, sizeof me.sin_addr) != 0) {
          if (so != INVALID_SOCKET) closesocket(so);
          so = INVALID_SOCKET;
          set("waiting", "Could not open a network socket on " + ip + ".", ip, false, "");
          std::this_thread::sleep_for(std::chrono::seconds(1));
          continue;
        }
        setsockopt(so, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof ttl);
        setsockopt(so, IPPROTO_IP, IP_MULTICAST_LOOP, (const char*)&loop, sizeof loop);
        u_long nb = 1;  // never wait for the adapter (Wi-Fi can hold a send for seconds): drop the packet instead
        ioctlsocket(so, FIONBIO, &nb);
        haveNext = false;
        sapDue = true;
      }

      // the media clock: PTP time if a master is followed, else this PC's
      int64_t ns = 0;
      const bool locked = ptp().now(ns, gm);
      if (!locked) {
        ns = freeNs();
        gm.clear();
      }
      if (locked != lastPtp || gm != lastGm) {  // the clock changed: say so in the announcement, and realign
        lastPtp = locked;
        lastGm = gm;
        sdpVer++;
        sapDue = true;
        haveNext = false;
      }
      const int64_t now = (ns / 1000000000LL) * kAudioRate + (ns % 1000000000LL) * kAudioRate / 1000000000LL;
      if (!haveNext || now - next > kAudioRate / 10 || next - now > kAudioRate / 10) {
        next = now - now % kFrames - kFrames;  // (re)align, e.g. after the clock stepped or the PC stalled
        haveNext = true;
      }
      // every packet whose last sample time has passed
      for (int sent = 0; next + kFrames <= now && sent < 50; sent++) {
        uint8_t* p = pkt.data();
        const uint32_t ts = (uint32_t)next;
        p[0] = 0x80;
        p[1] = kPt;
        p[2] = (uint8_t)(seq >> 8);
        p[3] = (uint8_t)seq;
        p[4] = (uint8_t)(ts >> 24);
        p[5] = (uint8_t)(ts >> 16);
        p[6] = (uint8_t)(ts >> 8);
        p[7] = (uint8_t)ts;
        p[8] = (uint8_t)(ssrc >> 24);
        p[9] = (uint8_t)(ssrc >> 16);
        p[10] = (uint8_t)(ssrc >> 8);
        p[11] = (uint8_t)ssrc;
        uint8_t* q = p + 12;
        for (int i = 0; i < kFrames; i++) {
          if (chunkPos >= kChunk) {
            tap->read(chunk.data(), kChunk);
            chunkPos = 0;
          }
          for (int c = 0; c < 2; c++) {
            const float x = std::clamp(chunk[2 * chunkPos + c], -1.f, 1.f);
            const int32_t v = (int32_t)std::lrintf(x * 8388607.f);
            *q++ = (uint8_t)(v >> 16);
            *q++ = (uint8_t)(v >> 8);
            *q++ = (uint8_t)v;
          }
          chunkPos++;
        }
        if (sendto(so, (const char*)p, (int)pkt.size(), 0, (sockaddr*)&to, sizeof to) < 0) dropped++;
        seq++;
        next += kFrames;
      }
      if (sapDue || Clock::now() - lastSap > std::chrono::seconds(5)) {
        sendSap(false);
        sapDue = false;
      }
      if (Clock::now() - dropAt > std::chrono::seconds(5)) {  // packets the adapter would not take, per 5 s
        dropAt = Clock::now();
        droppedLast = dropped;
        dropped = 0;
      }
      // wake twice per packet time, so each packet leaves within about 0.5 ms of its last sample
      if (Clock::now() - statusAt < std::chrono::milliseconds(200)) {
        timer.sleepUntil(std::chrono::steady_clock::now() + kWake);
        continue;
      }
      statusAt = Clock::now();
      std::string warn;
      if (droppedLast > 0)
        warn = "The network adapter " + (ifName.empty() ? ip : ifName + " (" + ip + ")") + " is not keeping up: " +
               std::to_string(droppedLast) + " packets were dropped in 5 seconds, so the sound breaks up. AES67 needs a "
               "wired network (not Wi-Fi). ";
      if (!locked) {
        const std::string pe = ptp().lastError();
        warn += !pe.empty() ? pe
                            : "No PTP clock on this network, so the stream is timed by this PC and Dante will not play "
                              "it. Is a Dante device with AES67 mode on connected to " +
                                  (ifName.empty() ? ip : ifName + " (" + ip + ")") + "?";
      }
      while (!warn.empty() && warn.back() == ' ') warn.pop_back();
      set("live", warn, ip, locked, lastGm);
      timer.sleepUntil(std::chrono::steady_clock::now() + kWake);
    }
    closeSock();
  }
};

std::string aes67DefaultSendAddr(int mix) { return "239.69.200." + std::to_string(std::clamp(mix, 1, 254)); }

bool aes67CheckSend(const Aes67SendSettings& s, std::string& err) {
  in_addr a{};
  if (inet_pton(AF_INET, s.addr.c_str(), &a) != 1 || !isMulticast(a)) {
    err = "The address must be a multicast address, such as 239.69.200.1.";
    return false;
  }
  if ((ntohl(a.s_addr) >> 24) != 239) {
    err = "Use a 239.x.x.x address: those stay on the local network.";
    return false;
  }
  if (s.port < 1024 || s.port > 65535 || s.port % 2) {
    err = "The port must be an even number from 1024 to 65534 (5004 is usual).";
    return false;
  }
  if (s.name.empty()) {
    err = "The stream needs a name.";
    return false;
  }
  return true;
}

Aes67Sender::Aes67Sender(std::function<std::shared_ptr<AudioTap>()> tap) : d_(std::make_unique<Impl>()) {
  d_->makeTap = std::move(tap);
}

Aes67Sender::~Aes67Sender() { stop(); }

void Aes67Sender::start(const Aes67SendSettings& s) {
  if (d_->running && d_->cfg == s) return;
  stop();
  d_->cfg = s;
  {
    std::lock_guard<std::mutex> l(g_ownMu);
    g_own.insert(s.addr + ":" + std::to_string(s.port));
  }
  d_->set("waiting", "Starting.", "", false, "");
  d_->stopFlag = false;
  d_->running = true;
  d_->th = std::thread([this, s] { d_->run(s); });
}

void Aes67Sender::stop() {
  if (!d_->running) return;
  d_->stopFlag = true;
  if (d_->th.joinable()) d_->th.join();
  d_->running = false;
  {
    std::lock_guard<std::mutex> l(g_ownMu);
    auto it = g_own.find(d_->cfg.addr + ":" + std::to_string(d_->cfg.port));
    if (it != g_own.end()) g_own.erase(it);
  }
  d_->set("off", "", "", false, "");
}

Aes67SendStatus Aes67Sender::status() {
  std::lock_guard<std::mutex> l(d_->m);
  return d_->st;
}

// ------------------------------------------------------------------ public
bool isAes67Id(const std::string& id) { return id.rfind("aes67:", 0) == 0; }

void aes67Start() { sap().start(); }

void aes67SetAdapter(const std::string& id, const std::string& name) {
  {
    std::lock_guard<std::mutex> l(g_ifMu);
    if (id == g_ifId && name == g_ifName) return;
    g_ifId = id;
    g_ifName = name;
  }
  g_ifGen++;
}

std::string aes67AdapterIp() { return chosenIp(); }

bool aes67SetSap(const std::string& addr, int port) {
  in_addr a{};
  if (inet_pton(AF_INET, addr.c_str(), &a) != 1 || port < 1 || port > 65535) return false;
  {
    std::lock_guard<std::mutex> l(g_sapMu);
    if (addr == g_sapAddr && port == g_sapPort) return true;
    g_sapAddr = addr;
    g_sapPort = port;
  }
  g_sapGen++;
  return true;
}

std::vector<Aes67Stream> aes67Streams() {
  sap().start();
  return sap().list();
}

void aes67Receive(const std::string& id, const std::string& name, AudioRing& ring, std::atomic<int>& chL,
                  std::atomic<int>& chR, std::atomic<int>& devCh, std::atomic<int>& devRate, std::atomic<bool>& stop,
                  const std::function<void(const char*, const std::string&)>& status) {
  winperf::RtScope rt("Pro Audio");
  sap().start();
  std::vector<char> buf(65536);
  std::vector<float> L, R;
  auto pause = [&](int ms) {
    for (int i = 0; i < ms / 50 && !stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };

  while (!stop) {
    Aes67Stream st;
    if (!resolve(id, name, st)) {
      status("error", "This AES67 stream setting is not valid. Choose the stream again.");
      pause(2000);
      continue;
    }
    std::string ifName;
    const std::string ifIp = chosenIp(&ifName);
    const unsigned gen = g_ifGen.load();
    if (ifIp == "-") {
      status("waiting", missingText(ifName));
      pause(2000);
      continue;
    }
    McastSocket sock;
    std::string err;
    if (!sock.open(st.addr, st.port, ifIp, err)) {
      status("waiting", err);
      pause(2000);
      continue;
    }
    const int chans = st.channels, bps = st.enc == "L24" ? 3 : 2, frameBytes = chans * bps;
    devCh = chans;
    devRate = st.rate;
    status("waiting", "Waiting for audio from " + st.addr + ":" + std::to_string(st.port) +
                          (ifIp.empty() ? std::string() : " on " + ifName + " (" + ifIp + ")") +
                          " (is the stream sending, and is multicast reaching this PC?).");

    bool live = false, haveSeq = false;
    uint16_t nextSeq = 0;
    uint32_t ssrc = 0;
    int lastFrames = 48;
    auto lastData = Clock::now(), lastCheck = Clock::now();
    bool moved = false;
    while (!stop && !moved) {
      const auto now = Clock::now();
      if (g_ifGen.load() != gen) break;  // another adapter was chosen: reopen on it
      if (now - lastCheck > std::chrono::seconds(5)) {
        lastCheck = now;
        if (chosenIp() != ifIp) break;  // the chosen adapter's address changed (or it went away)
        sock.join();
        Aes67Stream again;  // the sender moved the stream to a new address: reopen there
        if (resolve(id, name, again) && again.id != st.id) moved = true;
      }
      in_addr from{};
      const int n = sock.recv(buf.data(), (int)buf.size(), &from);
      if (n < 0) {
        status("waiting", "Network receive error. Reconnecting.");
        pause(500);
        break;
      }
      const auto t = Clock::now();
      if (n >= 12) {
        const auto* p = (const uint8_t*)buf.data();
        if ((p[0] >> 6) != 2) continue;  // not RTP v2
        const bool padding = p[0] & 0x20, ext = p[0] & 0x10;
        const int cc = p[0] & 0x0F, pt = p[1] & 0x7F;
        const uint16_t seq = (uint16_t)(p[2] << 8 | p[3]);
        const uint32_t ss = (uint32_t)p[8] << 24 | (uint32_t)p[9] << 16 | (uint32_t)p[10] << 8 | p[11];
        if (st.pt >= 0 && pt != st.pt) continue;
        int off = 12 + cc * 4, len = n;
        if (ext) {
          if (off + 4 > n) continue;
          off += 4 + 4 * ((p[off + 2] << 8) | p[off + 3]);
        }
        if (padding) len -= p[n - 1];
        if (off >= len) continue;
        // follow one sender; another one takes over only when the first has gone quiet
        if (haveSeq && ss != ssrc) {
          if (t - lastData < std::chrono::milliseconds(500)) continue;
          haveSeq = false;
        }
        const int frames = (len - off) / frameBytes;
        if (frames <= 0) continue;
        int lost = 0;
        if (haveSeq) {
          const int16_t d = (int16_t)(seq - nextSeq);
          if (d < 0 && d > -100) continue;  // late or a duplicate (the same stream on two adapters)
          lost = d > 0 ? d : 0;             // a big jump back: the sender restarted its numbering, follow it
        }
        haveSeq = true;
        ssrc = ss;
        nextSeq = (uint16_t)(seq + 1);
        if (lost > 0 && lost <= 50) {  // keep the timing: fill lost packets with silence
          L.assign((size_t)lost * lastFrames, 0.f);
          R.assign(L.size(), 0.f);
          ring.write(L.data(), R.data(), (int)L.size(), st.rate);
        }
        lastFrames = frames;
        const int cl = chL.load(), cr = chR.load();
        const int a = cl < chans ? cl : 0, b = cr < chans ? cr : a;
        L.resize(frames);
        R.resize(frames);
        const uint8_t* q = p + off;
        for (int i = 0; i < frames; i++, q += frameBytes) {
          const uint8_t* x = q + a * bps;
          const uint8_t* y = q + b * bps;
          if (bps == 3) {
            L[i] = (float)((int32_t)((uint32_t)x[0] << 24 | (uint32_t)x[1] << 16 | (uint32_t)x[2] << 8) >> 8) / 8388608.f;
            R[i] = (float)((int32_t)((uint32_t)y[0] << 24 | (uint32_t)y[1] << 16 | (uint32_t)y[2] << 8) >> 8) / 8388608.f;
          } else {
            L[i] = (float)(int16_t)(x[0] << 8 | x[1]) / 32768.f;
            R[i] = (float)(int16_t)(y[0] << 8 | y[1]) / 32768.f;
          }
        }
        ring.write(L.data(), R.data(), frames, st.rate);
        lastData = t;
        if (!live) {
          live = true;
          status("live", "");
        }
      }
      if (live && Clock::now() - lastData > std::chrono::seconds(1)) {
        live = false;
        haveSeq = false;
        status("waiting", "No audio from the AES67 stream (has the sender stopped, or did multicast stop arriving?).");
      }
    }
    devCh = 0;
  }
}
