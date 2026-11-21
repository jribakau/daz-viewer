#pragma once

#include "app/controls.hpp"

#include <QWidget>

namespace fv::session {
class Session;
}

namespace fv::app {

/// The sidebar's Light tab: what surrounds the scene (scene::Surroundings), in sections for presets
/// (LightPreset), the environment, the sun, the background and the ground. It edits the document's,
/// through the session, and is drawn at once.
class LightPanel final : public QWidget {
public:
  explicit LightPanel(session::Session& session, QWidget* parent = nullptr);
  /// Shows the document's surroundings again: a file has set them
  void refresh() { m_controls.refresh(); }

private:
  session::Session& m_session;
  Controls          m_controls;
};

/// The sidebar's Camera tab: the view's lens, and how the picture is developed (scene::Look). It edits
/// the document's, through the session.
class CameraPanel final : public QWidget {
public:
  explicit CameraPanel(session::Session& session, QWidget* parent = nullptr);
  /// Shows the document's lens and look again: a file has set them
  void refresh() { m_controls.refresh(); }

private:
  session::Session& m_session;
  Controls          m_controls;
};

}  // namespace fv::app
