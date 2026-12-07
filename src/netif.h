#pragma once
// Network adapters: listing them for the UI, finding the IPv4 address of the one chosen, and pointing NDI at it.
#include <string>
#include <vector>

struct NetAdapter {
  std::string id;    // Windows adapter name (a GUID): stays the same when the address changes
  std::string name;  // friendly name, e.g. "Ethernet 2"
  std::string description;  // driver description, e.g. "Intel(R) Ethernet Connection"
  std::vector<std::string> ips;  // IPv4 addresses
  bool up = false;
  bool gateway = false;  // has a default gateway: the adapter to the real network, not a virtual one
};

// Adapters with IPv4, loopback excluded. Cached for 2 s.
std::vector<NetAdapter> netAdapters();

// IPv4 address of the adapter with this id (or, if the id is not found, this friendly name). "" when it is
// missing, down or has no address.
std::string adapterIp(const std::string& id, const std::string& name);

// Writes <dir>\ndi-config.v1.json: the PC's own NDI settings (C:\ProgramData\NDI\ndi-config.v1.json, as set by
// NDI Access Manager) with "adapters.allowed" set to `ip`, and points NDI_CONFIG_DIR at <dir>. Must run before
// NDIlib_initialize. With an empty ip it does nothing, so NDI uses the system settings and every adapter.
bool pointNdiAt(const std::string& ip, const std::string& dir, std::string& err);

// True for 127.x.x.x, ::1 and ::ffff:127.x.x.x.
bool isLoopback(const std::string& addr);
