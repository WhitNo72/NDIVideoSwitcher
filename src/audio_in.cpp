#include "audio_in.h"

#include <windows.h>
// initguid: define the property keys used below in this file (they are only declared otherwise)
#include <initguid.h>
#include <mmdeviceapi.h>  // before the devpkey header: it brings DEFINE_PROPERTYKEY
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmreg.h>
#include <ksmedia.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include "aes67.h"
#include "winperf.h"

namespace {
using Clock = std::chrono::steady_clock;

std::string utf8(const wchar_t* w) {
  if (!w) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return {};
  std::string s((size_t)n - 1, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

template <class T>
void rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

// COM for the calling thread, if it does not have it already.
struct ComScope {
  bool mine = false;
  ComScope() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    mine = SUCCEEDED(hr);  // RPC_E_CHANGED_MODE: the thread already has COM (STA), which also works
  }
  ~ComScope() {
    if (mine) CoUninitialize();
  }
};

// Sample format of a shared-mode stream.
enum class Fmt { Unsupported, F32, I16, I24, I32 };
Fmt fmtOf(const WAVEFORMATEX* wf) {
  WORD tag = wf->wFormatTag;
  if (tag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22)  // the KSDATAFORMAT_SUBTYPE_* GUIDs carry the tag here
    tag = (WORD)reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf)->SubFormat.Data1;
  if (tag == WAVE_FORMAT_IEEE_FLOAT && wf->wBitsPerSample == 32) return Fmt::F32;
  if (tag == WAVE_FORMAT_PCM) {
    if (wf->wBitsPerSample == 16) return Fmt::I16;
    if (wf->wBitsPerSample == 24) return Fmt::I24;
    if (wf->wBitsPerSample == 32) return Fmt::I32;
  }
  return Fmt::Unsupported;
}

float sampleAt(const BYTE* p, Fmt f) {
  switch (f) {
    case Fmt::F32: {
      float v;
      std::memcpy(&v, p, 4);
      return v;
    }
    case Fmt::I16: {
      int16_t v;
      std::memcpy(&v, p, 2);
      return v / 32768.f;
    }
    case Fmt::I24: {
      const int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
      return v / 8388608.f;
    }
    case Fmt::I32: {
      int32_t v;
      std::memcpy(&v, p, 4);
      return (float)(v / 2147483648.0);
    }
    default:
      return 0.f;
  }
}

std::string hrText(HRESULT hr) {
  if (hr == E_ACCESSDENIED)
    return "Windows refused access to the device. Turn on Settings > Privacy & security > Microphone > "
           "\"Let desktop apps access your microphone\".";
  if (hr == AUDCLNT_E_DEVICE_IN_USE) return "Another program is using the device in exclusive mode.";
  if (hr == AUDCLNT_E_UNSUPPORTED_FORMAT) return "The device's format is not supported.";
  char b[64];
  std::snprintf(b, sizeof b, "Windows audio error 0x%08lX.", (unsigned long)hr);
  return b;
}
}  // namespace

// ------------------------------------------------------------------ device list
// Active endpoints of one direction (eCapture or eRender), sorted by name.
static std::vector<AudioDeviceInfo> listEndpoints(EDataFlow flow) {
  ComScope com;
  std::vector<AudioDeviceInfo> out;
  IMMDeviceEnumerator* en = nullptr;
  IMMDeviceCollection* col = nullptr;
  if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                 (void**)&en)) &&
      SUCCEEDED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col))) {
    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n && i < 128; i++) {
      IMMDevice* d = nullptr;
      if (FAILED(col->Item(i, &d))) continue;
      AudioDeviceInfo info;
      LPWSTR id = nullptr;
      if (SUCCEEDED(d->GetId(&id))) {
        info.id = utf8(id);
        CoTaskMemFree(id);
      }
      IPropertyStore* ps = nullptr;
      if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) info.name = utf8(v.pwszVal);
        PropVariantClear(&v);
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PKEY_AudioEngine_DeviceFormat, &v)) && v.vt == VT_BLOB &&
            v.blob.cbSize >= sizeof(WAVEFORMATEX)) {
          const auto* wf = reinterpret_cast<const WAVEFORMATEX*>(v.blob.pBlobData);
          info.channels = wf->nChannels;
          info.rate = (int)wf->nSamplesPerSec;
        }
        PropVariantClear(&v);
        ps->Release();
      }
      d->Release();
      if (!info.id.empty()) out.push_back(std::move(info));
    }
  }
  rel(col);
  rel(en);
  std::sort(out.begin(), out.end(), [](const AudioDeviceInfo& a, const AudioDeviceInfo& b) { return a.name < b.name; });
  return out;
}

std::vector<AudioDeviceInfo> audioCaptureDevices() {
  static std::mutex m;
  static std::vector<AudioDeviceInfo> cache;
  static Clock::time_point at;
  std::lock_guard<std::mutex> l(m);
  if (at.time_since_epoch().count() != 0 && Clock::now() - at < std::chrono::seconds(2)) return cache;
  at = Clock::now();
  std::vector<AudioDeviceInfo> out = listEndpoints(eCapture);
  for (const auto& s : aes67Streams())  // network streams after the sound devices
    out.push_back({s.id, s.name, s.channels, s.rate});
  cache = std::move(out);
  return cache;
}

std::vector<AudioDeviceInfo> audioRenderDevices() {
  static std::mutex m;
  static std::vector<AudioDeviceInfo> cache;
  static Clock::time_point at;
  std::lock_guard<std::mutex> l(m);
  if (at.time_since_epoch().count() != 0 && Clock::now() - at < std::chrono::seconds(2)) return cache;
  at = Clock::now();
  cache = listEndpoints(eRender);
  return cache;
}

// ------------------------------------------------------------------ playback
struct AudioRender::Impl {
  std::string id, name;
  std::shared_ptr<AudioTap> tap;
  std::atomic<bool> stop{false};
  std::thread t;
  std::mutex m;
  StreamStatus st;
  void set(const char* s, const std::string& e = "") {
    std::lock_guard<std::mutex> l(m);
    st.state = s;
    st.error = e;
  }
  void loop();
};

AudioRender::AudioRender(const std::string& id, const std::string& name, std::shared_ptr<AudioTap> tap)
    : p_(new Impl) {
  p_->id = id;
  p_->name = name;
  p_->tap = std::move(tap);
  p_->set("waiting");
  p_->t = std::thread([this] { p_->loop(); });
}

AudioRender::~AudioRender() {
  p_->stop = true;
  if (p_->t.joinable()) p_->t.join();
}

StreamStatus AudioRender::status() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->st;
}

void AudioRender::Impl::loop() {
  winperf::RtScope rt("Pro Audio");
  ComScope com;
  IMMDeviceEnumerator* en = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                              (void**)&en))) {
    set("error", "Windows audio is not available.");
    return;
  }
  HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  auto pause = [&](int ms) {
    for (int i = 0; i < ms / 50 && !stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };
  auto getDevice = [&](const std::string& s, IMMDevice** dev) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w((size_t)std::max(n, 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    DWORD state = 0;
    if (SUCCEEDED(en->GetDevice(w.c_str(), dev)) && (FAILED((*dev)->GetState(&state)) || state != DEVICE_STATE_ACTIVE))
      rel(*dev);
  };
  // What we hand Windows: 48 kHz stereo float. AUTOCONVERTPCM lets the audio engine convert it to the device's format.
  WAVEFORMATEXTENSIBLE fmt{};
  fmt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  fmt.Format.nChannels = 2;
  fmt.Format.nSamplesPerSec = kAudioRate;
  fmt.Format.wBitsPerSample = 32;
  fmt.Format.nBlockAlign = 8;
  fmt.Format.nAvgBytesPerSec = kAudioRate * 8;
  fmt.Format.cbSize = 22;
  fmt.Samples.wValidBitsPerSample = 32;
  fmt.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
  fmt.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

  while (!stop) {
    IMMDevice* dev = nullptr;
    if (!id.empty()) getDevice(id, &dev);
    if (!dev && !name.empty())
      for (const auto& d : audioRenderDevices())
        if (d.name == name) {
          getDevice(d.id, &dev);
          break;
        }
    if (!dev) {
      set("waiting", "The sound device is not connected. A screen's sound appears when the screen is on.");
      pause(1000);
      continue;
    }
    IAudioClient* ac = nullptr;
    IAudioRenderClient* rc = nullptr;
    UINT32 size = 0;
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac);
    if (SUCCEEDED(hr))
      hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED,
                          AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                              AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                          200000 /* 20 ms */, 0, &fmt.Format, nullptr);
    if (SUCCEEDED(hr)) hr = ac->SetEventHandle(ev);
    if (SUCCEEDED(hr)) hr = ac->GetBufferSize(&size);
    if (SUCCEEDED(hr)) hr = ac->GetService(__uuidof(IAudioRenderClient), (void**)&rc);
    if (SUCCEEDED(hr)) {  // start from a buffer of silence
      BYTE* data = nullptr;
      if (SUCCEEDED(rc->GetBuffer(size, &data))) rc->ReleaseBuffer(size, AUDCLNT_BUFFERFLAGS_SILENT);
      hr = ac->Start();
    }
    if (FAILED(hr)) {
      set("waiting", hrText(hr));
      rel(rc);
      rel(ac);
      rel(dev);
      pause(1000);
      continue;
    }
    set("live");
    while (!stop) {
      WaitForSingleObject(ev, 200);
      UINT32 pad = 0;
      if (FAILED(hr = ac->GetCurrentPadding(&pad))) break;
      const UINT32 avail = size - pad;
      if (avail == 0) continue;
      BYTE* data = nullptr;
      if (FAILED(hr = rc->GetBuffer(avail, &data))) break;
      tap->read(reinterpret_cast<float*>(data), (int)avail);
      rc->ReleaseBuffer(avail, 0);
    }
    ac->Stop();
    rel(rc);
    rel(ac);
    rel(dev);
    if (!stop) {  // AUDCLNT_E_DEVICE_INVALIDATED (screen switched off) and the like: open it again
      set("waiting", "The sound device stopped (" + hrText(hr) + ") Reconnecting.");
      pause(500);
    }
  }
  CloseHandle(ev);
  rel(en);
}

// ------------------------------------------------------------------ capture
struct AudioCapture::Impl {
  std::thread t;
  std::mutex m;
  StreamStatus st;
  void set(const char* s, const std::string& e = "") {
    std::lock_guard<std::mutex> l(m);
    st.state = s;
    st.error = e;
  }
};

AudioCapture::AudioCapture(AudioRing& ring) : ring_(ring), p_(new Impl) {}
AudioCapture::~AudioCapture() { stop(); }

void AudioCapture::start(const std::string& id, const std::string& name, int chL, int chR) {
  stop();
  id_ = id;
  name_ = name;
  setChannels(chL, chR);
  stop_ = false;
  p_->set("waiting");
  p_->t = std::thread([this] { loop(); });
}

void AudioCapture::stop() {
  stop_ = true;
  if (p_->t.joinable()) p_->t.join();
  devCh_ = 0;
  devRate_ = 0;
  p_->set("idle");
}

void AudioCapture::setChannels(int chL, int chR) {
  chL_ = std::clamp(chL, 0, 63);
  chR_ = std::clamp(chR, 0, 63);
}

StreamStatus AudioCapture::status() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->st;
}

void AudioCapture::loop() {
  if (isAes67Id(id_)) {  // an AES67 network stream, not a Windows sound device
    aes67Receive(id_, name_, ring_, chL_, chR_, devCh_, devRate_, stop_,
                 [this](const char* s, const std::string& e) { p_->set(s, e); });
    return;
  }
  winperf::RtScope rt("Pro Audio");
  ComScope com;
  IMMDeviceEnumerator* en = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                              (void**)&en))) {
    p_->set("error", "Windows audio is not available.");
    return;
  }
  HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::vector<float> L, R;

  // Sleeps in small steps so stop() is never held up.
  auto pause = [&](int ms) {
    for (int i = 0; i < ms / 50 && !stop_; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };

  while (!stop_) {
    // ---- find the device: by id, else by name (a re-plugged USB device or reinstalled DVS gets a new id)
    IMMDevice* dev = nullptr;
    if (!id_.empty()) {
      const int n = MultiByteToWideChar(CP_UTF8, 0, id_.c_str(), -1, nullptr, 0);
      std::wstring w((size_t)std::max(n, 1), L'\0');
      MultiByteToWideChar(CP_UTF8, 0, id_.c_str(), -1, w.data(), n);
      DWORD state = 0;
      if (SUCCEEDED(en->GetDevice(w.c_str(), &dev)) && (FAILED(dev->GetState(&state)) || state != DEVICE_STATE_ACTIVE))
        rel(dev);
    }
    if (!dev && !name_.empty())
      for (const auto& d : audioCaptureDevices())
        if (d.name == name_) {
          const int n = MultiByteToWideChar(CP_UTF8, 0, d.id.c_str(), -1, nullptr, 0);
          std::wstring w((size_t)std::max(n, 1), L'\0');
          MultiByteToWideChar(CP_UTF8, 0, d.id.c_str(), -1, w.data(), n);
          en->GetDevice(w.c_str(), &dev);
          break;
        }
    if (!dev) {
      p_->set("waiting", "The device is not connected (or is disabled in Windows).");
      pause(1000);
      continue;
    }

    // ---- open it, shared mode, event driven
    IAudioClient* ac = nullptr;
    IAudioCaptureClient* cap = nullptr;
    WAVEFORMATEX* wf = nullptr;
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac);
    if (SUCCEEDED(hr)) hr = ac->GetMixFormat(&wf);
    Fmt fmt = Fmt::Unsupported;
    if (SUCCEEDED(hr)) {
      fmt = fmtOf(wf);
      if (fmt == Fmt::Unsupported) hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    }
    if (SUCCEEDED(hr))
      hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 200000 /* 20 ms */, 0, wf,
                          nullptr);
    if (SUCCEEDED(hr)) hr = ac->SetEventHandle(ev);
    if (SUCCEEDED(hr)) hr = ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
    if (SUCCEEDED(hr)) hr = ac->Start();
    if (FAILED(hr)) {
      p_->set(hr == E_ACCESSDENIED ? "error" : "waiting", hrText(hr));
      rel(cap);
      rel(ac);
      rel(dev);
      if (wf) CoTaskMemFree(wf);
      pause(hr == E_ACCESSDENIED ? 3000 : 1000);
      continue;
    }
    const int chans = wf->nChannels, rate = (int)wf->nSamplesPerSec, bytes = wf->wBitsPerSample / 8,
              frameBytes = wf->nBlockAlign;
    devCh_ = chans;
    devRate_ = rate;
    p_->set("waiting", "Waiting for audio from the device.");

    // ---- read until stopped or the device goes away
    bool live = false;
    auto lastData = Clock::now();
    while (!stop_) {
      WaitForSingleObject(ev, 100);
      UINT32 pk = 0;
      while (SUCCEEDED(hr = cap->GetNextPacketSize(&pk)) && pk > 0) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        hr = cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(hr)) break;
        if (frames > 0) {
          L.assign(frames, 0.f);
          R.assign(frames, 0.f);
          const int cl = chL_.load(), cr = chR_.load();
          const int a = cl < chans ? cl : 0, b = cr < chans ? cr : a;  // a missing channel falls back
          if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data)
            for (UINT32 i = 0; i < frames; i++) {
              const BYTE* f = data + (size_t)i * frameBytes;
              L[i] = sampleAt(f + (size_t)a * bytes, fmt);
              R[i] = sampleAt(f + (size_t)b * bytes, fmt);
            }
          ring_.write(L.data(), R.data(), (int)frames, rate);
          lastData = Clock::now();
          if (!live) {
            live = true;
            p_->set("live");
          }
        }
        cap->ReleaseBuffer(frames);
      }
      if (FAILED(hr)) break;  // AUDCLNT_E_DEVICE_INVALIDATED etc.: reopen
      if (live && Clock::now() - lastData > std::chrono::seconds(1)) {
        live = false;
        p_->set("waiting", "No audio from the device (is its clock running?).");
      }
    }
    ac->Stop();
    rel(cap);
    rel(ac);
    rel(dev);
    CoTaskMemFree(wf);
    devCh_ = 0;
    if (!stop_) {
      p_->set("waiting", "The device stopped (" + hrText(hr) + ") Reconnecting.");
      pause(500);
    }
  }
  CloseHandle(ev);
  rel(en);
}
