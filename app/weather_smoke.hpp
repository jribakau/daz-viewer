#pragma once

#include <QObject>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <vector>

namespace fv::render {
class Viewport;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// --weather: once the scene opened is drawn and its first still has a few samples, puts the weather on as the Light
/// and Physics tabs would (haze thinning with height in patches, rain with a wind, the floor wet where there
/// is one, rain on the skin of its first DAZ figure), each an undo step; says in the log what a sample of the
/// still cost the GPU before and with it, and what the rain left on the skin once its pass lands; then undoes
/// it all.
class WeatherSmoke : public QObject {
public:
  WeatherSmoke(session::Session& session, render::Viewport& viewport, QObject* parent);

private:
  enum class Phase : uint8_t { Opening, Clear, Weather, Done };
  using Clock = std::chrono::steady_clock;
  void poll();

  session::Session&   m_session;
  render::Viewport&   m_viewport;
  QTimer              m_timer;
  Phase               m_phase    = Phase::Opening;
  uint32_t            m_samples  = 0;  ///< the still's samples last seen
  uint32_t            m_figure   = 0;  ///< the figure rained on; 0 none
  int                 m_steps    = 0;  ///< the undo steps it made
  bool                m_skinSaid = false;
  std::vector<double> m_traceMs;  ///< the GPU's time a sample, as each frame read it
  double              m_clearMs = 0;
  Clock::time_point   m_started;
};

}  // namespace fv::app
