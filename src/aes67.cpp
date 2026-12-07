#include "aes67.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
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
      if (ids.insert(e.s.id).second) out.push_back(e.s);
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
}  // namespace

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
