#pragma once

#include <QObject>
#include <QTimer>

#include <chrono>
#include <vector>

namespace fv::render {
class Viewport;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// --sky-compare: once the scene opened is drawn and its first still refined (what starts with it, the
/// denoiser's start and a dForce hair's settle, left out), times its still refining to its last sample
/// under the Studio environment put on in place of the file's own light (an undo step), then under the
/// file's own again (the physical sky's, in a sky scene: the step undone), and says in the log how long
/// each took and what a sample of each cost the GPU: the sky's cost a frame, and its still's against the
/// studio's. A still that starts over (a settled bake of the sky's) is timed from its last start.
class SkyCompare : public QObject {
public:
  SkyCompare(session::Session& session, render::Viewport& viewport, QObject* parent);

private:
  enum class Phase : uint8_t { Opening, Warm, Studio, File, Done };
  using Clock = std::chrono::steady_clock;
  void poll();
  /// Says what the phase's still came to, and starts the next
  void finish();

  session::Session&   m_session;
  render::Viewport&   m_viewport;
  QTimer              m_timer;
  Phase               m_phase = Phase::Opening;
  Clock::time_point   m_started;      ///< the still's last start
  uint32_t            m_samples = 0;  ///< its samples last seen
  std::vector<double> m_traceMs;      ///< the GPU's time a sample, as each frame read it
  double              m_studioMs = 0, m_studioTraceMs = 0;
};

}  // namespace fv::app
