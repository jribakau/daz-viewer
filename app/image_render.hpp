#pragma once

#include "app/still_sequence.hpp"
#include "engine/render/picture.hpp"
#include "engine/render/render_settings.hpp"

#include <QSize>
#include <QString>

#include <functional>
#include <optional>

namespace fv::render {
class Device;
}

namespace fv::app {

class FrameSequence;
class Turntable;

/// File › Render Image (the old app's Export › Image): the picture at any size, offscreen at that size
/// (render::Viewport::setPictureSize: the path tracer and the develop pass at it, a large one's samples
/// traced a band of rows at a time), framed by its own shape about the view, refined to its still and
/// saved as a PNG, a JPEG or an EXR; or a turntable or the animation's frames at that size (Turntable,
/// FrameSequence). Its sizes are the old app's presets, the view's own (in the frame guide's shape), or
/// any typed, at most render::kMostPictureSide a side. Before it begins the GPU's memory is checked for
/// the picture's images (render::roomForPicture, as a scene's build is checked) and a size it hasn't the
/// room for is refused, as the dialog warns while it is chosen. What was chosen is kept in the settings.
class ImageRender final : public StillSequence {
  Q_OBJECT

public:
  /// What the dialog reads of the app: the frame guide's aspect (0 for none), and the render settings
  struct Reads {
    std::function<float()>                  frameAspect;
    std::function<render::RenderSettings()> settings;
    std::function<QString()> shows;  ///< what the picture shows, for its file's name: the selected prop's
  };

  ImageRender(QMainWindow&      window,
              session::Session& session,
              render::Viewport& viewport,
              render::Device&   device,
              Turntable&        turntable,
              FrameSequence&    frames,
              Reads             reads);

  /// Asks the size, the format and what to render, then where, and renders it
  void dialog();
  /// Renders one picture `size` big (made to fit render::kMostPictureSide) to `path`, as its extension
  /// says (.png, .jpg, .exr), once the GPU's memory is checked for it
  /// @return false when it isn't begun: one is under way, the name says no format, or the GPU hasn't the
  /// memory (a notice says so)
  bool render(const QString& path, QSize size);
  /// Once the scene opened is drawn, renders one picture `size` big to `path`: an unattended run's
  /// (--render-image)
  void renderWhenDrawn(const QString& path, QSize size);

  /// What a picture `size` big asks of the GPU's memory past the picture drawn now, with what is left
  render::PictureRoom roomFor(QSize size) const;

protected:
  void put(size_t index) override;
  void putBack() override {}
  void waiting() override;

private:
  render::Device& m_device;
  Turntable&      m_turntable;
  FrameSequence&  m_frames;
  Reads           m_reads;
  QString         m_whenDrawnPath;  // renderWhenDrawn's, until the scene is drawn
  QSize           m_whenDrawnSize;
};

}  // namespace fv::app
