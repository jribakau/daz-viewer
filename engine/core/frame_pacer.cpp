#include "engine/core/frame_pacer.hpp"

#include <algorithm>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fv::core {

namespace {
constexpr int64_t kNsPerSecond = 1'000'000'000;
#ifdef _WIN32
constexpr int64_t kNsPerTimerUnit = 100;  // a waitable timer's due time counts in 100 ns
#endif
}  // namespace

FramePacer::FramePacer() {
#ifdef _WIN32
  m_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
}

FramePacer::~FramePacer() {
#ifdef _WIN32
  if(m_timer)
    CloseHandle(m_timer);
#endif
}

void FramePacer::setLimit(uint32_t fps) {
  m_limit = fps == 0 ? 0 : std::clamp(fps, kMinLimit, kMaxLimit);
  m_period = m_limit == 0 ? std::chrono::nanoseconds{0} : std::chrono::nanoseconds{(kNsPerSecond + m_limit / 2) / m_limit};
}

FramePacer::Clock::time_point FramePacer::nextStart(Clock::time_point now) {
  if(m_limit == 0 || m_lastStart == Clock::time_point{})
    m_lastStart = now;
  else
    m_lastStart = std::max(m_lastStart + m_period, now);
  return m_lastStart;
}

void FramePacer::waitUntil(Clock::time_point when) {
  const Clock::duration remaining = when - Clock::now();
  if(remaining <= Clock::duration::zero())
    return;
#ifdef _WIN32
  if(m_timer) {
    LARGE_INTEGER due{};
    due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / kNsPerTimerUnit;  // relative
    if(SetWaitableTimerEx(m_timer, &due, 0, nullptr, nullptr, nullptr, 0)) {
      WaitForSingleObject(m_timer, INFINITE);
      // the timer keeps another clock than steady_clock's, and may end a hair early: the rest, a few
      // microseconds at most, is yielded away
      while(Clock::now() < when)
        std::this_thread::yield();
      return;
    }
  }
#endif
  std::this_thread::sleep_until(when);
}

}  // namespace fv::core
