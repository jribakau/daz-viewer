#pragma once

#include <exception>
#include <stop_token>

namespace fv::core {

/// What work that was asked to stop throws where it looks (throwIfStopped): an import of a document
/// the user moved on from, or one under way as the app closes. Not a failure: whoever started the
/// work catches it and drops what it would have made. A parallelFor's job may throw it too, and it
/// reaches the parallelFor's caller.
struct Cancelled : std::exception {
  const char* what() const noexcept override { return "stopped"; }
};

/// Throws Cancelled once `stop` is requested; a token of no stop source never is
inline void throwIfStopped(const std::stop_token& stop) {
  if(stop.stop_requested())
    throw Cancelled();
}

}  // namespace fv::core
