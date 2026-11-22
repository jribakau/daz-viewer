#pragma once

#include "engine/core/worker.hpp"
#include "engine/io/image_write.hpp"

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

/// File › Save Animation Frames (the old app's Export › Image › Render: Clip sequence, now the whole
/// timeline): a range of the timeline's frames, each shown (a figure reshaped, the scene built), refined
/// to its still and saved as a numbered file (PNG, JPEG or EXR, as File › Save Image saves one: the
/// picture shown, at the view's size, cropped to the frame guide) in a folder the user picks. It steps on
/// the UI thread's timer as the turntable does (app/turntable.*), never waiting on it: a frame's time is
/// sought, its version drawn, its still waited for, the picture read back on the render thread and written
/// on a thread of its own, then the next. A progress window says which frame it is on and cancels it; once
/// it ends the timeline goes back to where it stood, playing again if it played, and the status bar says
/// what came of it.
class FrameSequence final : public QObject {
  Q_OBJECT

public:
  /// Shows `session`'s timeline frame by frame and saves what `viewport` draws, telling `window`, which it
  /// is a child of
  FrameSequence(QMainWindow& window, session::Session& session, render::Viewport& viewport);
  ~FrameSequence() override;

  /// Asks which frames, at what rate, as what, and into which folder, then saves them
  void dialog();
  /// Saves the frames at `times` (seconds) into `folder` as `format`, named `<base>_0001.<ext>` on
  void start(const QString& folder, const QString& base, std::vector<float> times, io::ImageFileFormat format);
  /// Once the scene opened is drawn and something in it moves, saves its first `frames` frames into
  /// `folder` as PNGs: an unattended run's (--frames)
  void startWhenDrawn(const QString& folder, uint32_t frames);
  /// Whether a sequence is under way
  bool running() const { return !m_times.empty(); }
  /// Stops the one under way between its frames, what it saved kept
  void cancel() { m_cancelled = true; }
  /// From now on what comes of one goes to the log, never to a dialog, and no progress is shown (an
  /// unattended run's)
  void setUnattended(bool unattended) { m_unattended = unattended; }

signals:
  /// A sequence has ended, said already: `saved` frames written, or it `failed`
  void finished(uint32_t saved, bool failed);

private:
  /// Where a frame is
  enum class Step : uint8_t {
    Seek,      ///< its time is to be shown
    Drawing,   ///< shown: until its version is drawn (a figure reshaped, the scene built)
    Showing,   ///< drawn: until the viewport has presented a frame of it
    Refining,  ///< presented: until its still is done
    Saving,    ///< read back and being written
  };

  /// The timer's: the next step of the frame under way
  void step();
  /// The frame under way is read back and written; what came of it comes back to `written`
  void save();
  /// A frame's file is written, or failed to be (`error`)
  void written(const std::string& error);
  /// Ends it: the timeline back, the window or the log told, `error` why it stopped short
  void end(const std::string& error);
  /// Frame `index`'s file
  QString fileOf(size_t index) const;

  QMainWindow&                          m_window;
  session::Session&                     m_session;
  render::Viewport&                     m_viewport;
  bool                                  m_unattended = false;
  QTimer                                m_timer;
  QPointer<QProgressDialog>             m_progress;
  std::vector<float>                    m_times;                 // its frames' times; none when none is under way
  float                                 m_timeBefore    = 0.0f;  // where the timeline stood, set back at its end
  bool                                  m_playingBefore = false;
  bool                                  m_shownBefore   = false;
  QString                               m_folder, m_base;
  io::ImageFileFormat                   m_format    = io::ImageFileFormat::Png;
  size_t                                m_frame     = 0;  // the frame under way
  Step                                  m_step      = Step::Seek;
  uint64_t                              m_shownFrom = 0;  // the viewport's presents of a stage when the frame was drawn
  std::chrono::steady_clock::time_point m_since;          // when the frame under way was sought
  uint32_t                              m_saved       = 0;
  uint32_t                              m_unconverged = 0;  // of those, saved before their still was done
  bool                                  m_cancelled   = false;
  QString                               m_whenDrawnFolder;  // startWhenDrawn's, until the scene is drawn
  uint32_t                              m_whenDrawnFrames = 0;
  core::Worker                          m_writer;  // last, so it stops first: the file it is writing is finished
};

}  // namespace fv::app
