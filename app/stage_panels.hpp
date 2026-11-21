#pragma once

#include "app/controls.hpp"
#include "app/light_presets.hpp"

#include <QWidget>

namespace fv::session {
class Session;
}

namespace fv::app {

/// The sidebar's Light tab: what surrounds the scene (scene::Surroundings), in sections for presets
/// (LightPreset), the environment, the sun, the background and the ground. It edits the document's,
/// through the session, and is drawn at once; an HDR image once it is loaded.
class LightPanel final : public QWidget {
public:
  explicit LightPanel(session::Session& session, QWidget* parent = nullptr);
  /// Shows the document's surroundings again: a file or an image loaded has set them
  void refresh() { m_controls.refresh(); }

private:
  /// Asks for an HDR image to light the scene with, and has the session load it
  void chooseImage();

  session::Session&        m_session;
  Controls                 m_controls;
  std::filesystem::path    m_sampleImages;  // the samples' HDRIs, where the presets' are; empty without
  std::vector<LightPreset> m_presets;
};

/// The sidebar's Camera tab: the view's lens and its depth of field, and how the picture is developed (scene::Look): the
/// exposure and tone map, and the image's white balance and grade. It edits the document's, through
/// the session; the still isn't traced again, only developed.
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
