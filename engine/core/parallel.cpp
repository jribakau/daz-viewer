#include "engine/core/parallel.hpp"

#include <windows.h>

namespace fv::core {

void lowerThisThreadsPriority() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

}  // namespace fv::core
