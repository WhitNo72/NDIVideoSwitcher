#include "netif.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;

static std::string narrow(const wchar_t* w) {
  if (!w) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return {};
  std::string s((size_t)n - 1, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

static std::vector<NetAdapter> enumerate() {
  std::vector<NetAdapter> out;
  ULONG len = 32 * 1024;
  std::vector<unsigned char> buf;
  ULONG r = ERROR_BUFFER_OVERFLOW;
  for (int tries = 0; tries < 3 && r == ERROR_BUFFER_OVERFLOW; tries++) {
    buf.resize(len);
    r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                                 GAA_FLAG_INCLUDE_GATEWAYS,
                             nullptr, (IP_ADAPTER_ADDRESSES*)buf.data(), &len);
  }
  if (r != NO_ERROR) return out;
  for (auto* a = (IP_ADAPTER_ADDRESSES*)buf.data(); a; a = a->Next) {
    if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    NetAdapter n;
    n.id = a->AdapterName ? a->AdapterName : "";
    n.name = narrow(a->FriendlyName);
    n.description = narrow(a->Description);
    n.up = a->OperStatus == IfOperStatusUp;
    n.gateway = a->FirstGatewayAddress != nullptr;
    for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
      if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
      char ip[INET_ADDRSTRLEN] = {};
      inet_ntop(AF_INET, &((sockaddr_in*)u->Address.lpSockaddr)->sin_addr, ip, sizeof ip);
      n.ips.push_back(ip);
    }
    if (!n.ips.empty()) out.push_back(std::move(n));
  }
  return out;
}

std::vector<NetAdapter> netAdapters() {
  static std::mutex mu;
  static std::vector<NetAdapter> cache;
  static std::chrono::steady_clock::time_point at;
  std::lock_guard<std::mutex> l(mu);
  const auto now = std::chrono::steady_clock::now();
  if (cache.empty() || now - at > std::chrono::seconds(2)) {
    cache = enumerate();
    at = now;
  }
  return cache;
}

std::string adapterIp(const std::string& id, const std::string& name) {
  if (id.empty() && name.empty()) return {};
  const auto list = netAdapters();
  const NetAdapter* hit = nullptr;
  for (auto& a : list)
    if (!id.empty() && a.id == id) hit = &a;
  if (!hit)
    for (auto& a : list)
      if (!name.empty() && a.name == name) hit = &a;
  if (!hit || !hit->up || hit->ips.empty()) return {};
  for (auto& ip : hit->ips)
    if (ip.rfind("169.254.", 0) != 0) return ip;  // prefer a real address over a self-assigned one
  return hit->ips.front();
}

bool pointNdiAt(const std::string& ip, const std::string& dir, std::string& err) {
  err.clear();
  if (ip.empty()) return true;
  json cfg = json::object();
  {
    // The PC's own settings (groups, discovery servers, ...) stay in force: start from them.
    const char* pd = std::getenv("ProgramData");
    const fs::path sys = fs::path(pd ? pd : "C:\\ProgramData") / "NDI" / "ndi-config.v1.json";
    std::ifstream in(sys);
    if (in) {
      json j = json::parse(in, nullptr, false);
      if (j.is_object()) cfg = j;
    }
  }
  if (!cfg.contains("ndi") || !cfg["ndi"].is_object()) cfg["ndi"] = json::object();
  cfg["ndi"]["adapters"] = {{"allowed", json::array({ip})}};
  std::error_code ec;
  fs::create_directories(fs::u8path(dir), ec);
  {
    std::ofstream o(fs::u8path(dir) / "ndi-config.v1.json");
    if (!o) {
      err = "could not write the NDI settings file in " + dir;
      return false;
    }
    o << cfg.dump(2);
  }
  const std::wstring wdir = fs::u8path(dir).wstring();
  SetEnvironmentVariableW(L"NDI_CONFIG_DIR", wdir.c_str());
  _wputenv_s(L"NDI_CONFIG_DIR", wdir.c_str());  // NDI may read either copy of the environment
  return true;
}

bool isLoopback(const std::string& a) {
  return a.rfind("127.", 0) == 0 || a == "::1" || a.rfind("::ffff:127.", 0) == 0;
}
