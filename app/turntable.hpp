#pragma once

#include "app/still_sequence.hpp"
#include "engine/scene/camera.hpp"

#include <QString>

#include <cstdint>
#include <vector>

namespace fv::app {

/// File › Save Turntable (the old app's Export › Image › Render: Turntable): the view turned about its
/// target round the world's up in equal steps from where it stands (session::turntableViews), each frame
/// refined to its still and saved as a numbered file (StillSequence); once it ends the view goes back to
/// where it stood.
class Turntable final : public StillSequence {
  Q_OBJECT

public:
  /// The frames a turntable may have, the old app's choices, and the one offered first
  static constexpr uint32_t kFrameChoices[] = {12, 24, 36, 72};
  static constexpr uint32_t kDefaultFrames  = 36;

  /// Turns `session`'s view and saves what `viewport` draws, telling `window`, which it is a child of
  Turntable(QMainWindow& window, session::Session& session, render::Viewport& viewport);

  /// Asks how many frames, as what, and into which folder, then saves them
  void dialog();
  /// Saves `frames` views into `folder` as `format`, named `<base>_0001.<ext>` on (four digits at least)
  void start(const QString& folder, const QString& base, uint32_t frames, io::ImageFileFormat format);
  /// Once the scene opened is drawn, saves `frames` views into `folder` as PNGs: an unattended run's
  /// (--turntable)
  void startWhenDrawn(const QString& folder, uint32_t frames);

protected:
  void put(size_t index) override;
  void putBack() override;
  void waiting() override;

private:
  scene::CameraView              m_before;           // the view it turns from, set back at its end
  std::vector<scene::CameraView> m_views;            // its frames' views
  QString                        m_whenDrawnFolder;  // startWhenDrawn's, until the scene is drawn
  uint32_t                       m_whenDrawnFrames = 0;
};

}  // namespace fv::app
