#pragma once

#include <QObject>
#include <QTimer>

#include <chrono>
#include <cstdint>

namespace fv::session {
class Session;
}

namespace fv::app {

/// --walk: once the scene opened is drawn, walks its first DAZ figure by the keys as View › Walk the figure
/// does (ahead, then a light run curving right, then let go and standing at ease), stops, and undoes the
/// walk; says in the log how far it went, how many frames were drawn a second and how many reshapes landed
/// a second while it walked, and what the walk and its undo left.
class WalkSmoke : public QObject {
public:
  WalkSmoke(session::Session& session, QObject* parent);

private:
  using Clock = std::chrono::steady_clock;
  enum class Phase : uint8_t { Opening, Walking, Done };
  void poll();

  session::Session& m_session;
  QTimer            m_timer;
  Phase             m_phase  = Phase::Opening;
  uint32_t          m_figure = 0;
  uint64_t          m_drawn  = 0;  ///< the versions drawn as it set off
  Clock::time_point m_started;
};

}  // namespace fv::app
