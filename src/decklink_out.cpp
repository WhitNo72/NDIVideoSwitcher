#include "decklink_out.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef HAVE_DECKLINK
#include <objbase.h>

#include "DeckLinkAPI_h.h"

static BMDDisplayMode pickMode(const Format& f) {
  double fps = (double)f.fpsN / f.fpsD;
  auto is = [&](double v) { return std::fabs(fps - v) < 0.01; };
  if (f.w == 1920 && f.h == 1080) {
    if (is(23.976)) return bmdModeHD1080p2398;
    if (is(24)) return bmdModeHD1080p24;
    if (is(25)) return bmdModeHD1080p25;
    if (is(29.97)) return bmdModeHD1080p2997;
    if (is(30)) return bmdModeHD1080p30;
    if (is(50)) return bmdModeHD1080p50;
    if (is(59.94)) return bmdModeHD1080p5994;
    if (is(60)) return bmdModeHD1080p6000;
  } else if (f.w == 3840 && f.h == 2160) {
    if (is(23.976)) return bmdMode4K2160p2398;
    if (is(24)) return bmdMode4K2160p24;
    if (is(25)) return bmdMode4K2160p25;
    if (is(29.97)) return bmdMode4K2160p2997;
    if (is(30)) return bmdMode4K2160p30;
    if (is(50)) return bmdMode4K2160p50;
    if (is(59.94)) return bmdMode4K2160p5994;
    if (is(60)) return bmdMode4K2160p60;
  } else if (f.w == 1280 && f.h == 720) {
    if (is(50)) return bmdModeHD720p50;
    if (is(59.94)) return bmdModeHD720p5994;
    if (is(60)) return bmdModeHD720p60;
  }
  return bmdModeUnknown;
}

struct DeckLinkOutput::Impl : public IDeckLinkVideoOutputCallback {
  IDeckLink* dev = nullptr;
  IDeckLinkOutput* out = nullptr;
  Format fmt;
  std::function<FramePtr()> video;
  std::shared_ptr<AudioFifo> audio;
  std::function<void()> onFrame;
  BMDTimeValue frameDur = 1;
  BMDTimeScale ts = 30;
  uint64_t next = 0;
  std::atomic<bool> running{false};
  bool audioOn = false;
  bool ok = false;
  std::vector<float> fl;
  std::vector<int16_t> pcm;

  int preroll = 3;

  Impl(int idx, const Format& f, std::function<FramePtr()> v, std::shared_ptr<AudioFifo> a,
       std::function<void()> t, int pre)
      : fmt(f), video(std::move(v)), audio(std::move(a)), onFrame(std::move(t)), preroll(std::clamp(pre, 2, 6)) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IDeckLinkIterator* it = nullptr;
    if (FAILED(CoCreateInstance(CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL, IID_IDeckLinkIterator, (void**)&it)) ||
        !it) {
      std::fprintf(stderr, "[decklink] driver not found (install Blackmagic Desktop Video)\n");
      return;
    }
    IDeckLink* d = nullptr;
    int i = 0;
    while (it->Next(&d) == S_OK) {
      if (i++ == idx) {
        dev = d;
        break;
      }
      d->Release();
    }
    it->Release();
    if (!dev) {
      std::fprintf(stderr, "[decklink] device %d not found\n", idx);
      return;
    }
    if (dev->QueryInterface(IID_IDeckLinkOutput, (void**)&out) != S_OK || !out) {
      std::fprintf(stderr, "[decklink] device %d has no output\n", idx);
      return;
    }
    BMDDisplayMode mode = pickMode(fmt);
    if (mode == bmdModeUnknown) {
      std::fprintf(stderr, "[decklink] %dx%d @ %.2f is not a supported DeckLink output mode here\n", fmt.w, fmt.h,
                   (double)fmt.fpsN / fmt.fpsD);
      return;
    }
    out->SetScheduledFrameCompletionCallback(this);
    if (out->EnableVideoOutput(mode, bmdVideoOutputFlagDefault) != S_OK) {
      std::fprintf(stderr, "[decklink] device %d rejected the video mode\n", idx);
      return;
    }
    audioOn = out->EnableAudioOutput(bmdAudioSampleRate48kHz, bmdAudioSampleType16bitInteger, 2,
                                     bmdAudioOutputStreamTimestamped) == S_OK;
    if (!audioOn) std::fprintf(stderr, "[decklink] device %d: audio output unavailable, video only\n", idx);

    ts = fmt.fpsN;
    frameDur = fmt.fpsD;
    running = true;
    if (audioOn) out->BeginAudioPreroll();
    for (int k = 0; k < preroll; k++) scheduleOne();  // preroll: this is the card's output delay
    if (audioOn) out->EndAudioPreroll();
    if (out->StartScheduledPlayback(0, ts, 1.0) != S_OK) {
      std::fprintf(stderr, "[decklink] device %d failed to start playback\n", idx);
      running = false;
      return;
    }
    ok = true;
    std::printf("[decklink] device %d running (audio %s)\n", idx, audioOn ? "on" : "off");
  }

  ~Impl() {
    running = false;
    if (out) {
      out->StopScheduledPlayback(0, nullptr, 0);
      if (audioOn) out->DisableAudioOutput();
      out->DisableVideoOutput();
      out->SetScheduledFrameCompletionCallback(nullptr);
      out->Release();
    }
    if (dev) dev->Release();
  }

  void scheduleOne() {
    IDeckLinkMutableVideoFrame* f = nullptr;
    if (out->CreateVideoFrame(fmt.w, fmt.h, fmt.w * 4, bmdFormat8BitBGRA, bmdFrameFlagDefault, &f) != S_OK) return;
    const size_t bytes = (size_t)fmt.w * fmt.h * 4;
    FramePtr s = video ? video() : nullptr;
    // DeckLink SDK 14.2+: pixel memory is reached through IDeckLinkVideoBuffer (GetBytes is no longer on the frame).
    IDeckLinkVideoBuffer* buf = nullptr;
    if (f->QueryInterface(IID_IDeckLinkVideoBuffer, (void**)&buf) != S_OK || !buf) {
      f->Release();
      return;
    }
    void* p = nullptr;
    buf->StartAccess(bmdBufferAccessWrite);
    buf->GetBytes(&p);
    if (p) {
      if (s && s->w == fmt.w && s->h == fmt.h)
        std::memcpy(p, s->px.data(), bytes);
      else
        std::memset(p, 0, bytes);
    }
    buf->EndAccess(bmdBufferAccessWrite);
    buf->Release();
    out->ScheduleVideoFrame(f, (BMDTimeValue)next * frameDur, frameDur, ts);
    f->Release();

    if (audioOn) {  // exactly the number of samples that belong to this frame
      const int64_t s0 = (int64_t)next * kAudioRate * fmt.fpsD / fmt.fpsN;
      const int64_t s1 = (int64_t)(next + 1) * kAudioRate * fmt.fpsD / fmt.fpsN;
      const int n = (int)(s1 - s0);
      fl.assign((size_t)n * 2, 0.f);
      if (audio) audio->pop(fl.data(), n);
      pcm.resize((size_t)n * 2);
      for (size_t k = 0; k < pcm.size(); k++) pcm[k] = (int16_t)(std::clamp(fl[k], -1.f, 1.f) * 32767.f);
      uint32_t written = 0;
      out->ScheduleAudioSamples(pcm.data(), (uint32_t)n, (BMDTimeValue)s0, kAudioRate, &written);
    }
    next++;
  }

  // IDeckLinkVideoOutputCallback
  HRESULT STDMETHODCALLTYPE ScheduledFrameCompleted(IDeckLinkVideoFrame*, BMDOutputFrameCompletionResult) override {
    if (onFrame) onFrame();  // tick the mixer: the card is the clock
    if (running) scheduleOne();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE ScheduledPlaybackHasStopped() override { return S_OK; }
  // IUnknown (lifetime is owned by DeckLinkOutput)
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
};

#else  // ---------------------------------------------------- no SDK: stub

struct DeckLinkOutput::Impl {
  bool ok = false;
  Impl(int idx, const Format&, std::function<FramePtr()>, std::shared_ptr<AudioFifo>, std::function<void()>, int) {
    std::fprintf(stderr, "[decklink] built without the DeckLink SDK (-DDECKLINK_SDK_DIR=...); device %d disabled\n", idx);
  }
};
#endif

DeckLinkOutput::DeckLinkOutput(int deviceIndex, const Format& fmt, std::function<FramePtr()> video,
                               std::shared_ptr<AudioFifo> audio, std::function<void()> onFrame, int preroll)
    : p_(new Impl(deviceIndex, fmt, std::move(video), std::move(audio), std::move(onFrame), preroll)) {}
DeckLinkOutput::~DeckLinkOutput() = default;
bool DeckLinkOutput::ok() const { return p_ && p_->ok; }
