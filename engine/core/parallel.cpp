#include "engine/core/parallel.hpp"

#include <windows.h>

#include <semaphore>

namespace fv::core {

namespace {
std::counting_semaphore<>& lateSlots() {
  static std::counting_semaphore<> slots{std::ptrdiff_t(backgroundThreads())};
  return slots;
}
}  // namespace

void lowerThisThreadsPriority(Urgency urgency) {
  SetThreadPriority(GetCurrentThread(), urgency == Urgency::Late ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_BELOW_NORMAL);
}

namespace detail {
bool takeLateSlot(std::chrono::milliseconds wait) {
  return lateSlots().try_acquire_for(wait);
}

void releaseLateSlot() {
  lateSlots().release();
}
}  // namespace detail

}  // namespace fv::core
