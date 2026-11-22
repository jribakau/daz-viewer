#pragma once

#include <QObject>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace fv::session {
class Session;
}

namespace fv::app {

/// --drag-steps: once the scene opened is drawn, drags as the tabs drag, each a run of steps that waits for
/// the one before to be drawn: a dial of its first DAZ figure (the Morphs tab's slider), a bone of it (the
/// Pose tab's), the bone again once the polish after that drag is due (Viewport::kPolishDelay: its first
/// step refits what the polish compacted), the roughness of its first material (the Material tab's), the
/// figure moved, then hidden and shown again (the Scene tab's: the showing timed). The log says how soon
/// each step was drawn after it was set, and what posing and building it took, each kind's steps' median
/// and their range; a polish of the last follows in it.
class DragSteps : public QObject {
public:
  /// Starts once the scene is drawn; `steps` of each kind
  DragSteps(session::Session& session, int steps, QObject* parent);

private:
  /// What is dragged, in turn
  enum class Kind : uint8_t { Dial, Pose, Repose, Material, Move, Show, Done };
  /// A step drawn, its times in ms
  struct Drawn {
    double drawnMs   = 0;  ///< from its version made to drawn
    double flattenMs = 0;  ///< its flatten's (posing and placing)
    double buildMs   = 0;  ///< its GPU build's
    double shapedMs  = 0;  ///< its reshape's (a dial's, a pose's)
  };

  /// Looks whether the step on its way is drawn: if so, notes its times and sets the next (of the next kind
  /// once this kind's are done)
  void poll();
  /// The steps of the kind dragged: Show's hide and show in turn, the shows timed
  int stepsOfKind() const;
  /// Sets step `step` of the kind dragged; false when the scene has nothing to drag of it
  bool set(int step);
  /// Says in the log what the kind's steps came to
  void report() const;

  session::Session&                     m_session;
  QTimer                                m_timer;
  int                                   m_steps = 0;
  Kind                                  m_kind  = Kind::Dial;
  int                                   m_step  = -1;  // the step on its way; -1 before the first
  uint32_t                              m_prop  = 0;   // the figure dragged
  std::string                           m_what;        // what of it, for the log
  std::vector<Drawn>                    m_drawn;       // this kind's steps
  std::chrono::steady_clock::time_point m_waitUntil;   // before the next kind starts (Repose's, for the polish)
};

}  // namespace fv::app
