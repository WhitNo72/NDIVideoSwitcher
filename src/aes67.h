#pragma once
// AES67 audio over the network, received directly (no Dante Virtual Soundcard). Dante devices with AES67 mode on
// (Yamaha, Behringer Wing, Allen & Heath... Dante cards) and other AES67 gear send RTP multicast streams and
// announce them with SAP. The streams appear in the sound device list as "AES67: <name>", and an external audio
// strip that picks one receives it like a sound card: any one channel or pair goes into an AudioRing, and the mix
// threads resample and drift-correct it, so following the PTP clock is not needed.
//
// A stream is named by an id that carries everything needed to receive it, so a saved strip works even before
// (or without) the stream's announcement: aes67:<address>:<port>:<L24|L16>:<rate>:<channels>:<payload type>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

class AudioRing;

struct Aes67Stream {
  std::string id;    // aes67:...
  std::string name;  // "AES67: " + the session name from the announcement
  std::string addr;  // destination (multicast) address
  int port = 0;
  std::string enc;   // L24 | L16
  int rate = 0, channels = 0, pt = -1;
  std::string origin;  // sender's address, from the announcement
};

// Announced AES67 streams on any network adapter (L16 / L24 audio only). Starts listening on first use.
std::vector<Aes67Stream> aes67Streams();
// Starts listening for announcements now, so the list is filled by the time someone opens it.
void aes67Start();
bool isAes67Id(const std::string& id);

// The network adapter AES67 streams are received on (and announcements listened for): its Windows id and friendly
// name, as in netAdapters(). Both empty = every connected adapter. Takes effect at once: running strips reconnect.
void aes67SetAdapter(const std::string& id, const std::string& name);
// IPv4 address in use for AES67: "" = every adapter, "-" = the chosen adapter is not connected.
std::string aes67AdapterIp();

// Where stream announcements (SAP) are listened for: an IPv4 address (normally a multicast group) and UDP port.
// False, and nothing changes, if either is not valid. Takes effect at once: the stream list fills again.
constexpr const char* kAes67SapAddr = "239.255.255.255";  // administratively scoped (what Dante uses)
constexpr int kAes67SapPort = 9875;
bool aes67SetSap(const std::string& addr, int port);

// Receives the stream until `stop` is set, reconnecting as needed. If an announced stream has the same name but a
// new address (the sender restarted), that one is used. status(state, error): state is waiting | live | error.
void aes67Receive(const std::string& id, const std::string& name, AudioRing& ring, std::atomic<int>& chL,
                  std::atomic<int>& chR, std::atomic<int>& devCh, std::atomic<int>& devRate, std::atomic<bool>& stop,
                  const std::function<void(const char*, const std::string&)>& status);
