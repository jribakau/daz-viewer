#pragma once

#include "engine/core/worker.hpp"
#include "engine/io/image_write.hpp"
#include "engine/render/readback.hpp"

#include <QObject>
#include <QString>

#include <cstdint>
#include <filesystem>
#include <string>

class QMainWindow;

namespace fv::render {
class Viewport;
}

namespace fv::app {

/// How a picture saved as `format` is read back: the developed picture for a PNG or a JPEG, the light
/// it was developed from for an EXR
render::CaptureKind captureKindOf(io::ImageFileFormat format);
/// The picture `capture` holds encoded as `format` and written to `path`: on a writer's thread
/// @return what went wrong, for the user; empty once it is written
std::string writeCapture(const std::filesystem::path& path, io::ImageFileFormat format, const render::Capture& capture);

/// File › Save Image: the picture the viewport shows, as a PNG or a JPEG (as shown: tone mapped, the look
/// applied, 8-bit sRGB) or an OpenEXR (the light it was developed from, exposed and white balanced, in
/// linear half floats), cropped to the frame guide when there is one, at the view's own resolution. The
/// viewport reads it back on its render thread, a thread of the saver's own converts, encodes and writes
/// it, and the window is told what came of it: a notice (Notices), an error's staying until dismissed, when it
/// failed. The folder and the format last chosen are kept in the settings.
class ImageSaver final : public QObject {
  Q_OBJECT

public:
  /// Saves what `viewport` draws, telling `window`, which it is a child of and which outlives the
  /// viewport's drawing
  ImageSaver(QMainWindow& window, render::Viewport& viewport);

  /// Asks where to save the picture, in the folder and format last chosen, then saves it there (save)
  void saveDialog();
  /// Saves the next picture drawn to `path`, as its extension says (.png, .jpg or .jpeg, .exr)
  void save(const QString& path);
  /// From now on what comes of a save goes to the log, never to a dialog (an unattended run's)
  void setUnattended(bool unattended) { m_unattended = unattended; }

signals:
  /// A save has ended, said already: the file `saved`, or not
  void finished(bool saved);

private:
  /// What came of a save, for the window
  struct Outcome {
    QString     path;
    std::string error;  ///< empty when it was written
    uint32_t    width      = 0;
    uint32_t    height     = 0;
    uint32_t    samples    = 0;
    uint32_t    maxSamples = 0;
  };
  /// Tells the window, or the log, what came of a save
  void report(const Outcome& outcome);

  QMainWindow&      m_window;
  render::Viewport& m_viewport;
  bool              m_unattended = false;
  core::Worker      m_writer;  // last, so it stops first: the file it is writing is finished, then told
};

}  // namespace fv::app
