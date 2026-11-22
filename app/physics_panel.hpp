#pragma once

#include "app/controls.hpp"

#include <QWidget>

#include <cstdint>
#include <functional>

class QLabel;

namespace fv::session {
class Session;
}

namespace fv::app {

/// The sidebar's Physics tab (the old app's PhysicsPanel): what happens to the figure the Morphs tab edits
/// by itself, so far its Rain: rain on its skin (doc::Prop::rain), the drops merging into beads and the
/// heavy ones running down the way gravity pulls in its pose, leaving a wet track; what hangs under a chin
/// or a fingertip drips off. How hard it rained, how long, how long since it stopped, and other drops of the
/// same rain (its seed); what the last pass left, and whether one is under way. Every change goes through
/// the session: an undo step, a drag one.
class PhysicsPanel final : public QWidget {
public:
  /// `figure` gives the figure the Morphs tab edits (0 for none)
  PhysicsPanel(session::Session& session, std::function<uint32_t()> figure, QWidget* parent = nullptr);
  /// Shows the figure's rain again: after an edit, a selection, a pass asked for or landed
  void refresh();

private:
  session::Session&         m_session;
  std::function<uint32_t()> m_figure;
  Controls                  m_controls;
  QLabel*                   m_none = nullptr;  // said while there is no figure to rain on
};

/// What a rain pass left, as the Physics tab says it ("120 beads, 8 runs, 2 dripped off"); "Falling…" while one
/// is under way; empty before one
QString rainSaid(int beads, int runs, int dripped, int landed, bool busy);

}  // namespace fv::app
