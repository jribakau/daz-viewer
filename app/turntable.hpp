#pragma once

#include "engine/core/worker.hpp"
#include "engine/io/image_write.hpp"
#include "engine/scene/camera.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <vector>

class QMainWindow;
class QProgressDialog;

namespace fv::render {
class Viewport;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// File › Save Turntable (the old app's Export › Image › Render: Turntable): the view turned about its
/// target round the world's up in equal steps from where it stands (session::turntableViews), each
/// frame refined to its still and saved as a numbered file (PNG, JPEG or EXR, as File › Save Image saves
/// one: the picture shown, at the view's size, cropped to the frame guide) in a folder the user picks.
/// It steps on the UI thread's timer, never waiting on it: a frame's view is set, its still waited for
/// (the viewport idle once it has drawn the view), the picture read back on the render thread and
/// written on a thread of the turntable's own, then the next. A progress dialog says which frame it is
/// on and cancels it; once it ends the view goes back to where it stood, and the status bar says what
/// came of it.
class Turntable final : public QObject {
  Q_OBJECT

public:
  /// The frames a turntable may have, the old app's choices, and the one offered first
  static constexpr uint32_t kFrameChoices[] = {12, 24, 36, 72};
  static constexpr uint32_t kDefaultFrames  = 36;

  /// Turns `session`'s view and saves what `viewport` draws, telling `window`, which it is a child of
  Turntable(QMainWindow& window, session::Session& session, render::Viewport& viewport);
  ~Turntable() override;

  /// Asks how many frames, as what, and into which folder, then saves them
  void dialog();
  /// Saves `frames` views into `folder` as `format`, named `<base>_0001.<ext>` on (four digits at least)
  void start(const QString& folder, const QString& base, uint32_t frames, io::ImageFileFormat format);
  /// Once the scene opened is drawn, saves `frames` views into `folder` as PNGs: an unattended run's
  /// (--turntable)
  void startWhenDrawn(const QString& folder, uint32_t frames);
  /// Whether a turntable is under way
  bool running() const { return !m_views.empty(); }
  /// Stops the one under way between its frames, what it saved kept
  void cancel() { m_cancelled = true; }
  /// From now on what comes of one goes to the log, never to a dialog, and no progress is shown (an
  /// unattended run's)
  void setUnattended(bool unattended) { m_unattended = unattended; }

signals:
  /// A turntable has ended, said already: `saved` frames written, or it `failed`
  void finished(uint32_t saved, bool failed);

private:
  /// Where a turntable's frame is
  enum class Step : uint8_t {
    Turn,      ///< its view is to be set
    Drawing,   ///< set: until the viewport has drawn it
    Refining,  ///< drawn: until its still is done
    Saving,    ///< read back and being written
  };

  /// The timer's: the next step of the frame under way
  void step();
  /// The frame under way is read back and written; what came of it comes back to `written`
  void save();
  /// A frame's file is written, or failed to be (`error`)
  void written(const std::string& error);
  /// Ends the turntable: the view back, the window or the log told, `error` why it stopped short
  void end(const std::string& error);
  /// Frame `index`'s file
  QString fileOf(size_t index) const;

  QMainWindow&                          m_window;
  session::Session&                     m_session;
  render::Viewport&                     m_viewport;
  bool                                  m_unattended = false;
  QTimer                                m_timer;
  QPointer<QProgressDialog>             m_progress;
  scene::CameraView                     m_before;  // the view it turns from, set back at its end
  std::vector<scene::CameraView>        m_views;   // its frames' views; none when none is under way
  QString                               m_folder, m_base;
  io::ImageFileFormat                   m_format    = io::ImageFileFormat::Png;
  size_t                                m_frame     = 0;  // the frame under way
  Step                                  m_step      = Step::Turn;
  uint64_t                              m_drawnFrom = 0;  // the viewport's frames when its view was set
  std::chrono::steady_clock::time_point m_since;          // when the frame under way began refining
  uint32_t                              m_saved       = 0;
  uint32_t                              m_unconverged = 0;  // of those, saved before their still was done
  bool                                  m_cancelled   = false;
  QString                               m_whenDrawnFolder;  // startWhenDrawn's, until the scene is drawn
  uint32_t                              m_whenDrawnFrames = 0;
  core::Worker                          m_writer;  // last, so it stops first: the file it is writing is finished
};

}  // namespace fv::app
