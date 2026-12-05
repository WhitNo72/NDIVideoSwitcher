#pragma once
#include <functional>
#include <memory>

#include "audio.h"
#include "common.h"

// Outputs video + embedded stereo audio to the Nth Blackmagic DeckLink device
// (e.g. a DeckLink Mini Monitor). `onFrame` fires once per frame the card
// completes, which the mixer uses as its clock, so the mix runs locked to the
// card instead of a software timer. Without the DeckLink SDK at build time this
// is a stub that only logs.
class DeckLinkOutput {
 public:
  DeckLinkOutput(int deviceIndex, const Format& fmt, std::function<FramePtr()> video,
                 std::shared_ptr<AudioFifo> audio, std::function<void()> onFrame, int preroll = 3);
  ~DeckLinkOutput();
  bool ok() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
