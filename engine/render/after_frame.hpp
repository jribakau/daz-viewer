#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace fv::render {

/// Work that waits for a frame to be done on the GPU (a settled hair's compaction, which reads what that
/// frame asked): armed while the frame is recorded, told the frame's value on the frame timeline once it is
/// submitted, and due once the timeline is known to have passed it. A device gone idle passes every value
/// (kAllDone): what waited is due, and a timeline made anew after it (a swapchain rebuilt) counts from its
/// start again without anything waiting on its old values.
class AfterFrame {
public:
  /// What a release with the device idle says is done: every frame
  static constexpr uint64_t kAllDone = std::numeric_limits<uint64_t>::max();

  /// The work waits for the frame being recorded
  void arm() { m_armed = true; }
  /// The frame being recorded is submitted, done once the timeline reaches `signal`
  void submitted(uint64_t signal) {
    if(m_armed)
      m_after = signal;
    m_armed = false;
  }
  /// The frame timeline has reached `frame` (kAllDone with the device idle): the work is due if its frame
  /// is done
  void completed(uint64_t frame) {
    if(m_after && *m_after <= frame) {
      m_after.reset();
      m_due = true;
    }
  }
  /// Whether its frame is done, and the work not yet: it stays due until done()
  bool due() const { return m_due; }
  /// The work is done (or given up)
  void done() { m_due = false; }
  /// Whether it waits on a frame or is due: a frame is still to come for it
  bool pending() const { return m_armed || m_after || m_due; }
  /// Nothing waits any more (what was to be done was dropped)
  void reset() { *this = {}; }

private:
  bool                    m_armed = false;  // the frame being recorded is the one it waits for
  std::optional<uint64_t> m_after;          // the frame it waits for, once submitted
  bool                    m_due = false;
};

}  // namespace fv::render
