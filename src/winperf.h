#pragma once
// Windows scheduling helpers for the real-time threads. Header-only, no effect on the logic.
#include <windows.h>
#include <avrt.h>
#include <chrono>
#include <thread>

#ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
#endif
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#endif

namespace winperf {

// Windows 11 puts background or occluded processes on efficiency cores and stops honouring timeBeginPeriod.
// A live switcher usually sits behind other windows, so opt out of both, and run a little above normal.
inline void processTuning() {
  PROCESS_POWER_THROTTLING_STATE st{};
  st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  st.StateMask = 0;  // control bit set + state bit clear = throttling off
  SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof(st));
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
}

// Multimedia Class Scheduler Service for the calling thread ("Pro Audio" / "Playback") while in scope.
class RtScope {
 public:
  explicit RtScope(const char* task) {
    DWORD idx = 0;
    h_ = AvSetMmThreadCharacteristicsA(task, &idx);
    if (h_) AvSetMmThreadPriority(h_, AVRT_PRIORITY_HIGH);
  }
  ~RtScope() {
    if (h_) AvRevertMmThreadCharacteristics(h_);
  }
  RtScope(const RtScope&) = delete;
  RtScope& operator=(const RtScope&) = delete;

 private:
  HANDLE h_ = nullptr;
};

// Sleeps until a steady_clock time point on a high-resolution waitable timer (about 0.5 ms accuracy,
// no busy-wait). Falls back to the standard sleep if the timer cannot be created.
class PrecisionTimer {
 public:
  PrecisionTimer() {
    h_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  }
  ~PrecisionTimer() {
    if (h_) CloseHandle(h_);
  }
  PrecisionTimer(const PrecisionTimer&) = delete;
  PrecisionTimer& operator=(const PrecisionTimer&) = delete;

  void sleepUntil(std::chrono::steady_clock::time_point t) {
    const auto d = t - std::chrono::steady_clock::now();
    if (d <= std::chrono::steady_clock::duration::zero()) return;
    if (!h_) {
      std::this_thread::sleep_until(t);
      return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count() / 100);
    if (SetWaitableTimer(h_, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(h_, INFINITE);
  }

 private:
  HANDLE h_ = nullptr;
};

}  // namespace winperf
