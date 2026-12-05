#include "usb_in.h"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

#include "winperf.h"

namespace {
using Clock = std::chrono::steady_clock;

template <class T>
void rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

std::string utf8(const wchar_t* w) {
  if (!w) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return {};
  std::string s((size_t)n - 1, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

struct ComScope {
  bool mine = false;
  ComScope() { mine = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
  ~ComScope() {
    if (mine) CoUninitialize();
  }
};

void mfStart() {  // Media Foundation for the whole process, once; it stays up until the program ends
  static std::once_flag once;
  std::call_once(once, [] { MFStartup(MF_VERSION, MFSTARTUP_LITE); });
}

std::string codecName(const GUID& g) {
  const DWORD c = g.Data1;
  if (c < 0x100) return "RGB";  // the RGB subtypes carry a D3DFORMAT number, not a FourCC
  std::string s;
  for (int i = 0; i < 4; i++) {
    const char ch = (char)((c >> (8 * i)) & 0xFF);
    if (ch > ' ') s.push_back(ch);
  }
  return s;
}
bool compressed(const std::string& codec) { return codec == "MJPG" || codec == "H264" || codec == "HEVC"; }
double round2(double v) { return std::round(v * 100.0) / 100.0; }

// One native format of the camera, with the index of its media type.
struct Native {
  DWORD index = 0;
  UsbCamFormat f;
};

std::vector<Native> nativeFormats(IMFMediaTypeHandler* h) {
  std::vector<Native> out;
  DWORD n = 0;
  if (FAILED(h->GetMediaTypeCount(&n))) return out;
  for (DWORD i = 0; i < n && i < 512; i++) {
    IMFMediaType* t = nullptr;
    if (FAILED(h->GetMediaTypeByIndex(i, &t))) continue;
    GUID sub = GUID_NULL;
    UINT32 w = 0, hh = 0, fn = 0, fd = 1;
    t->GetGUID(MF_MT_SUBTYPE, &sub);
    MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &w, &hh);
    MFGetAttributeRatio(t, MF_MT_FRAME_RATE, &fn, &fd);
    t->Release();
    if (w < 16 || hh < 16 || fn == 0 || fd == 0) continue;
    Native nv;
    nv.index = i;
    nv.f.w = (int)w;
    nv.f.h = (int)hh;
    nv.f.fps = round2((double)fn / fd);
    nv.f.codec = codecName(sub);
    out.push_back(nv);
  }
  return out;
}

// The format to run: the size asked for (else the largest up to 1080p), at the frame rate asked for (else the
// highest). For the same size and rate an uncompressed format wins, as it needs no decoding.
const Native* pick(const std::vector<Native>& v, const UsbCamSettings& want) {
  if (v.empty()) return nullptr;
  std::vector<const Native*> c;
  if (want.w > 0 && want.h > 0)
    for (auto& n : v)
      if (n.f.w == want.w && n.f.h == want.h) c.push_back(&n);
  if (c.empty()) {
    long best = -1;
    for (auto& n : v) {
      const long a = (long)n.f.w * n.f.h;
      if (a <= 1920L * 1080L && a > best) best = a;
    }
    if (best < 0)
      for (auto& n : v) best = std::max(best, (long)n.f.w * n.f.h);
    for (auto& n : v)
      if ((long)n.f.w * n.f.h == best) c.push_back(&n);
  }
  auto score = [&](const Native* n) {
    const double r = want.fps > 0 ? -std::fabs(n->f.fps - want.fps) : n->f.fps;
    return r * 10.0 + (compressed(n->f.codec) ? 0.0 : 1.0);
  };
  return *std::max_element(c.begin(), c.end(), [&](const Native* a, const Native* b) { return score(a) < score(b); });
}

// Video capture devices: (activate, id, name). The caller releases the activates.
struct Dev {
  IMFActivate* act = nullptr;
  std::string id, name;
};
std::vector<Dev> enumDevices() {
  std::vector<Dev> out;
  IMFAttributes* a = nullptr;
  if (FAILED(MFCreateAttributes(&a, 1))) return out;
  a->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  IMFActivate** devs = nullptr;
  UINT32 n = 0;
  if (SUCCEEDED(MFEnumDeviceSources(a, &devs, &n))) {
    for (UINT32 i = 0; i < n; i++) {
      Dev d;
      d.act = devs[i];
      WCHAR* s = nullptr;
      UINT32 len = 0;
      if (SUCCEEDED(d.act->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &s, &len))) {
        d.name = utf8(s);
        CoTaskMemFree(s);
      }
      if (SUCCEEDED(d.act->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &s, &len))) {
        d.id = utf8(s);
        CoTaskMemFree(s);
      }
      out.push_back(std::move(d));
    }
    CoTaskMemFree(devs);
  }
  a->Release();
  return out;
}

// The first stream's media type handler of a source.
IMFMediaTypeHandler* typeHandler(IMFMediaSource* src) {
  IMFPresentationDescriptor* pd = nullptr;
  IMFStreamDescriptor* sd = nullptr;
  IMFMediaTypeHandler* h = nullptr;
  BOOL sel = FALSE;
  if (SUCCEEDED(src->CreatePresentationDescriptor(&pd)) && SUCCEEDED(pd->GetStreamDescriptorByIndex(0, &sel, &sd)))
    sd->GetMediaTypeHandler(&h);
  rel(sd);
  rel(pd);
  return h;
}

// Receives the source reader's results (asynchronous mode), so the capture thread never blocks on a camera that
// sends nothing and can always be stopped. Reference counted: the reader may still call it after we let go.
class ReadCb : public IMFSourceReaderCallback {
 public:
  HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  STDMETHODIMP QueryInterface(REFIID iid, void** pv) override {
    if (!pv) return E_POINTER;
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFSourceReaderCallback)) {
      *pv = static_cast<IMFSourceReaderCallback*>(this);
      AddRef();
      return S_OK;
    }
    *pv = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++ref_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG r = --ref_;
    if (r == 0) delete this;
    return r;
  }
  STDMETHODIMP OnReadSample(HRESULT hr, DWORD, DWORD flags, LONGLONG, IMFSample* s) override {
    std::lock_guard<std::mutex> l(m_);
    if (sample_) sample_->Release();
    sample_ = s;
    if (s) s->AddRef();
    hr_ = hr;
    flags_ = flags;
    ready_ = true;
    SetEvent(ev);
    return S_OK;
  }
  STDMETHODIMP OnFlush(DWORD) override { return S_OK; }
  STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
  // The result of the last read, if it has arrived. The caller releases *s.
  bool take(IMFSample** s, HRESULT* hr, DWORD* flags) {
    std::lock_guard<std::mutex> l(m_);
    if (!ready_) return false;
    *s = sample_;
    sample_ = nullptr;
    *hr = hr_;
    *flags = flags_;
    ready_ = false;
    return true;
  }

 private:
  ~ReadCb() {
    if (sample_) sample_->Release();
    CloseHandle(ev);
  }
  std::atomic<ULONG> ref_{1};
  std::mutex m_;
  IMFSample* sample_ = nullptr;
  HRESULT hr_ = S_OK;
  DWORD flags_ = 0;
  bool ready_ = false;
};

std::string hrText(HRESULT hr) {
  if (hr == E_ACCESSDENIED)
    return "Windows refused access to the camera. Turn on Settings > Privacy & security > Camera > "
           "\"Let desktop apps access your camera\".";
  if (hr == MF_E_HW_MFT_FAILED_START_STREAMING || hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED ||
      hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
    return "The camera could not start; another program may be using it.";
  char b[64];
  std::snprintf(b, sizeof b, "Windows media error 0x%08lX.", (unsigned long)hr);
  return b;
}
}  // namespace

// ------------------------------------------------------------------ camera list
std::vector<UsbCamInfo> usbCameras() {
  static std::mutex m;
  static std::vector<UsbCamInfo> cache;
  static std::map<std::string, std::vector<UsbCamFormat>> formats;  // by id: read once per camera
  static Clock::time_point at;
  std::lock_guard<std::mutex> l(m);
  if (at.time_since_epoch().count() != 0 && Clock::now() - at < std::chrono::seconds(2)) return cache;
  at = Clock::now();
  ComScope com;
  mfStart();
  std::vector<UsbCamInfo> out;
  for (auto& d : enumDevices()) {
    UsbCamInfo info;
    info.id = d.id;
    info.name = d.name;
    auto it = formats.find(d.id);
    if (it == formats.end()) {  // open the device once to list its formats (it does not start streaming)
      std::vector<UsbCamFormat> fl;
      IMFMediaSource* src = nullptr;
      if (SUCCEEDED(d.act->ActivateObject(IID_PPV_ARGS(&src)))) {
        if (IMFMediaTypeHandler* h = typeHandler(src)) {
          for (auto& n : nativeFormats(h)) {
            auto same = std::find_if(fl.begin(), fl.end(), [&](const UsbCamFormat& f) {
              return f.w == n.f.w && f.h == n.f.h && f.fps == n.f.fps;
            });
            if (same == fl.end()) fl.push_back(n.f);
            else if (compressed(same->codec) && !compressed(n.f.codec)) *same = n.f;
          }
          h->Release();
        }
        src->Shutdown();
        src->Release();
        d.act->ShutdownObject();
        std::sort(fl.begin(), fl.end(), [](const UsbCamFormat& a, const UsbCamFormat& b) {
          const long aa = (long)a.w * a.h, bb = (long)b.w * b.h;
          return aa != bb ? aa > bb : a.fps > b.fps;
        });
        it = formats.emplace(d.id, std::move(fl)).first;  // only cached when the device could be opened
      }
    }
    if (it != formats.end()) info.formats = it->second;
    d.act->Release();
    if (!info.id.empty()) out.push_back(std::move(info));
  }
  std::sort(out.begin(), out.end(), [](const UsbCamInfo& a, const UsbCamInfo& b) { return a.name < b.name; });
  cache = std::move(out);
  return cache;
}

// ------------------------------------------------------------------ receiver
struct UsbCamReceiver::Impl {
  VideoFn onVideo;
  UsbCamSettings cfg;
  std::thread t;
  std::atomic<bool> stop{false};
  std::atomic<bool> mirror{false};
  std::mutex m;  // guards st, fmt, src
  StreamStatus st;
  std::string fmt;
  IMFMediaSource* src = nullptr;  // the open camera: stop() shuts it down so the capture thread ends promptly

  void set(const char* s, const std::string& e = "") {
    std::lock_guard<std::mutex> l(m);
    st.state = s;
    st.error = e;
  }
  void pause(int ms) {
    for (int i = 0; i < ms / 50 && !stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }

  void loop() {
    winperf::RtScope rt("Capture");
    ComScope com;
    mfStart();
    FramePool pool(4);
    while (!stop) {
      // ---- find the camera: by id, else by name (the id changes if it is moved to another USB port)
      IMFActivate* act = nullptr;
      {
        auto devs = enumDevices();
        for (auto& d : devs)
          if (!act && !cfg.id.empty() && d.id == cfg.id) act = d.act;
        for (auto& d : devs)
          if (!act && !cfg.name.empty() && d.name == cfg.name) act = d.act;
        for (auto& d : devs)
          if (d.act != act) d.act->Release();
      }
      if (!act) {
        set("waiting", "The camera is not connected.");
        pause(1000);
        continue;
      }
      IMFMediaSource* source = nullptr;
      IMFSourceReader* rd = nullptr;
      IMFMediaType* out = nullptr;
      ReadCb* cb = new ReadCb;
      HRESULT hr = act->ActivateObject(IID_PPV_ARGS(&source));
      std::string fmtText;
      if (SUCCEEDED(hr)) {  // choose the camera's own format before the reader is made
        hr = E_FAIL;
        if (IMFMediaTypeHandler* h = typeHandler(source)) {
          const auto natives = nativeFormats(h);
          if (const Native* n = pick(natives, cfg)) {
            IMFMediaType* t = nullptr;
            if (SUCCEEDED(hr = h->GetMediaTypeByIndex(n->index, &t))) {
              hr = h->SetCurrentMediaType(t);
              t->Release();
            }
            char b[96];
            std::snprintf(b, sizeof b, "%d x %d, %g fps %s", n->f.w, n->f.h, n->f.fps, n->f.codec.c_str());
            fmtText = b;
          }
          h->Release();
        }
      }
      if (SUCCEEDED(hr)) {
        IMFAttributes* ra = nullptr;
        MFCreateAttributes(&ra, 3);
        ra->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);  // decodes MJPG, converts to RGB32
        ra->SetUINT32(MF_LOW_LATENCY, TRUE);
        ra->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, cb);
        hr = MFCreateSourceReaderFromMediaSource(source, ra, &rd);
        ra->Release();
      }
      if (SUCCEEDED(hr)) hr = MFCreateMediaType(&out);
      if (SUCCEEDED(hr)) {
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        hr = rd->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, out);
      }
      if (FAILED(hr)) {
        set(hr == E_ACCESSDENIED ? "error" : "waiting", hrText(hr));
        rel(out);
        rel(rd);
        if (source) source->Shutdown();
        rel(source);
        act->ShutdownObject();
        act->Release();
        cb->Release();
        pause(hr == E_ACCESSDENIED ? 3000 : 1500);
        continue;
      }
      {
        std::lock_guard<std::mutex> l(m);
        src = source;
        fmt = fmtText;
        st.state = "waiting";
        st.error = "Starting the camera.";
      }

      // ---- read frames until stopped or the camera goes away
      UINT32 w = 0, h = 0;
      LONG stride = 0;
      auto readType = [&] {
        IMFMediaType* cur = nullptr;
        if (SUCCEEDED(rd->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) {
          MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
          stride = (LONG)MFGetAttributeUINT32(cur, MF_MT_DEFAULT_STRIDE, (UINT32)(w * 4));
          cur->Release();
        }
      };
      readType();
      bool live = false, pending = false;
      HRESULT why = S_OK;
      auto lastFrame = Clock::now();
      while (!stop) {
        if (!pending) {  // ask for the next frame; it arrives in the callback
          hr = rd->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, nullptr, nullptr, nullptr);
          if (FAILED(hr)) {
            why = hr;
            break;
          }
          pending = true;
        }
        WaitForSingleObject(cb->ev, 100);
        DWORD flags = 0;
        IMFSample* sample = nullptr;
        if (!cb->take(&sample, &hr, &flags)) {  // nothing yet
          if (Clock::now() - lastFrame > std::chrono::seconds(3)) {
            set("waiting", live ? "The camera stopped sending pictures." : "The camera is not sending pictures yet.");
            live = false;
            lastFrame = Clock::now();
          }
          continue;
        }
        pending = false;
        if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
          rel(sample);
          why = FAILED(hr) ? hr : E_FAIL;
          break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) readType();
        if (!sample) continue;
        IMFMediaBuffer* buf = nullptr;
        if (w >= 16 && h >= 16 && SUCCEEDED(sample->GetBufferByIndex(0, &buf))) {
          BYTE* p = nullptr;
          LONG pitch = 0;
          IMF2DBuffer* b2 = nullptr;
          bool locked2d = false, locked = false;
          if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&p, &pitch))) {
            locked2d = true;  // p is the top row; a negative pitch means the rows go upwards in memory
          } else {
            DWORD maxLen = 0, len = 0;
            if (SUCCEEDED(buf->Lock(&p, &maxLen, &len))) {
              locked = true;
              pitch = stride;
              if (pitch < 0) p += (size_t)(-pitch) * (h - 1);  // bottom-up: start at the top row
              if ((size_t)len < (size_t)std::abs(pitch) * h) p = nullptr;  // short buffer: skip it
            }
          }
          if (p) {
            auto f = pool.acquire((int)w, (int)h);
            const bool flip = mirror.load();
            for (UINT32 y = 0; y < h; y++) {
              const uint32_t* s = reinterpret_cast<const uint32_t*>(p + (ptrdiff_t)pitch * (ptrdiff_t)y);
              uint32_t* d = reinterpret_cast<uint32_t*>(f->px.data()) + (size_t)y * w;
              if (flip)  // mirrored: the row is written right to left
                for (UINT32 x = 0; x < w; x++) d[w - 1 - x] = s[x] | 0xFF000000u;
              else
                for (UINT32 x = 0; x < w; x++) d[x] = s[x] | 0xFF000000u;  // RGB32 is BGRX: make it opaque
            }
            lastFrame = Clock::now();
            if (!live) {
              live = true;
              set("live");
            }
            if (onVideo) onVideo(f);
          }
          if (locked2d) b2->Unlock2D();
          if (locked) buf->Unlock();
          rel(b2);
          buf->Release();
        }
        sample->Release();
      }
      {
        std::lock_guard<std::mutex> l(m);
        src = nullptr;
        fmt.clear();
      }
      if (pending) rd->Flush((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM);  // cancels the outstanding read
      rel(out);
      rel(rd);
      source->Shutdown();
      rel(source);
      act->ShutdownObject();
      act->Release();
      cb->Release();  // the reader lets go of its own reference when it is done
      if (!stop) {
        set("waiting", "The camera stopped (" + hrText(why) + ") Reconnecting.");
        pause(1000);
      }
    }
  }
};

UsbCamReceiver::UsbCamReceiver(VideoFn onVideo) : p_(new Impl) { p_->onVideo = std::move(onVideo); }
UsbCamReceiver::~UsbCamReceiver() { stop(); }

bool UsbCamReceiver::start(const UsbCamSettings& s, std::string& error) {
  stop();
  error.clear();
  if (s.id.empty() && s.name.empty()) {
    error = "Choose a camera.";
    return false;
  }
  Impl& d = *p_;
  d.cfg = s;
  d.mirror = s.mirror;
  d.stop = false;
  d.set("waiting", "Opening the camera.");
  d.t = std::thread([&d] { d.loop(); });
  return true;
}

void UsbCamReceiver::stop() {
  Impl& d = *p_;
  d.stop = true;
  {
    std::lock_guard<std::mutex> l(d.m);
    if (d.src) d.src->Shutdown();  // a ReadSample waiting for a frame returns at once
  }
  if (d.t.joinable()) d.t.join();
  std::lock_guard<std::mutex> l(d.m);
  d.st = StreamStatus();
  d.fmt.clear();
}

void UsbCamReceiver::setMirror(bool on) { p_->mirror = on; }

StreamStatus UsbCamReceiver::status() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->st;
}

std::string UsbCamReceiver::format() {
  std::lock_guard<std::mutex> l(p_->m);
  return p_->fmt;
}
