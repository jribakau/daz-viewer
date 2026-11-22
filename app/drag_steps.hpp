#pragma once

#include <QObject>
#include <QTimer>

#include <cstdint>
#include <string>
#include <vector>

namespace fv::session {
class Session;
}

namespace fv::app {

/// --drag-steps: once the scene opened is drawn, drags as the tabs drag, each a run of steps that waits for
/// the one before to be drawn: a dial of its first DAZ figure (the Morphs tab's slider), a bone of it (the
/// Pose tab's), the roughness of its first material (the Material tab's), then the figure moved (the Scene
/// tab's). The log says how soon each step was drawn after it was set, and what posing and building it took,
/// each kind's steps' median and their range; a polish of the last (Viewport::kPolishDelay) follows in it.
class DragSteps : public QObject {
public:
  /// Starts once the scene is drawn; `steps` of each kind
  DragSteps(session::Session& session, int steps, QObject* parent);

private:
  /// What is dragged, in turn
  enum class Kind : uint8_t { Dial, Pose, Material, Move, Done };
  /// A step drawn: from its version made to drawn, its flatten's and its build's
  struct Drawn {
    double drawnMs = 0, flattenMs = 0, buildMs = 0, shapedMs = 0;
  };

  void poll();
  /// Sets step `step` of the kind dragged; false when the scene has nothing to drag of it
  bool set(int step);
  /// Says in the log what the kind's steps came to
  void report() const;

  session::Session&  m_session;
  QTimer             m_timer;
  int                m_steps = 0;
  Kind               m_kind  = Kind::Dial;
  int                m_step  = -1;  // the step on its way; -1 before the first
  uint32_t           m_prop  = 0;   // the figure dragged
  std::string        m_what;        // what of it, for the log
  std::vector<Drawn> m_drawn;       // this kind's steps
};

}  // namespace fv::app
