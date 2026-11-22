#pragma once

#include "engine/core/worker.hpp"
#include "engine/io/image_write.hpp"

#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

class QComboBox;
class QMainWindow;
class QProgressDialog;
class QWidget;

namespace fv::render {
class Viewport;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// Stills saved one by one as numbered files in a folder the user picks: what File › Save Turntable,
/// File › Save Animation Frames and File › Render Image share (the old app's runSequence). Each frame is
/// put in place (put(): a view turned, a time shown), drawn (drawn()), refined to its still and saved as
/// File › Save Image saves one (PNG, JPEG or EXR: the picture shown, at the view's size, cropped to the
/// frame guide; or at a size of its own, setPictureSize, framed by its own shape), the picture read back
/// on the render thread and written on a thread of the sequence's own, then the next. It steps on the UI
/// thread's timer, never waiting on it. A progress window says which frame it is on and how far its
/// still has come, and cancels it; once it ends what it moved goes back (putBack()), the picture to the
/// view's size, and a notice says what came of it. The timeline is stopped while it runs, and plays again
/// once it ends if it played (the old app's sequencePlayback); a dForce hair settles out of sight
/// meanwhile, never drawn as it moves (render::Viewport::setUnwatched).
class StillSequence : public QObject {
  Q_OBJECT

public:
  ~StillSequence() override;

  /// Whether one is under way
  bool running() const { return m_count > 0; }
  /// Stops the one under way between its frames, what it saved kept
  void cancel() { m_cancelled = true; }
  /// From now on what comes of one goes to the log, never to a dialog, and no progress is shown (an
  /// unattended run's)
  void setUnattended(bool unattended) { m_unattended = unattended; }
  /// Draws the next one begun at `size` rather than the view's (render::Viewport::setPictureSize: File ›
  /// Render Image's), framed by its own shape; once it ends, the view's again. None: the view's size.
  void setPictureSize(std::optional<QSize> size) { m_pictureSize = size; }

  /// A box of the formats offered (PNG first, then JPEG and EXR), the one of extension `chosen` current
  static QComboBox* formatBox(const QString& chosen, QWidget* parent);
  /// The format a formatBox has current
  static io::ImageFileFormat formatOf(const QComboBox& box);
  /// A format's files' extension
  static const char* extensionOf(io::ImageFileFormat format);

signals:
  /// One has ended, said already: `saved` frames written, or it `failed`
  void finished(uint32_t saved, bool failed);

protected:
  /// How a kind of sequence is spoken of
  struct Words {
    QString     title;      ///< its windows' title ("Save Turntable")
    QString     putting;    ///< its progress before its first frame ("Turning…")
    QString     stopped;    ///< it stopped short: %1 the frames saved and where, %2 why
    QString     cancelled;  ///< it was cancelled: %1 the frames saved and where
    std::string log;        ///< what its lines in the log begin with ("Turntable")
  };

  /// A sequence of `session`'s that saves what `viewport` draws, telling `window`, which it is a child of
  StillSequence(QMainWindow& window, session::Session& session, render::Viewport& viewport, Words words);

  /// Saves `count` frames into `folder` as `format`, named `<base>_0001.<ext>` on (four digits at least):
  /// each put in place by put()
  void begin(const QString& folder, const QString& base, size_t count, io::ImageFileFormat format);
  /// Saves one picture to `file` as `format`, put in place by put(0); cancelled, nothing is saved
  void beginOne(const QString& file, io::ImageFileFormat format);
  /// Frame `index` put in place
  virtual void put(size_t index) = 0;
  /// Whether what put() asked for is drawn, so that its still is the one waited for: at once by default
  /// (a view, which the viewport draws as it is sent)
  virtual bool drawn() const { return true; }
  /// What the frames moved, back where it stood, once the sequence ends
  virtual void putBack() = 0;
  /// The timer's while none is under way, once waitForScene asked: a start waiting for the scene opened
  virtual void waiting() {}
  /// Runs waiting() on the timer until a sequence begins (an unattended run's start, once its scene is drawn)
  void waitForScene();
  /// Whether the scene opened is drawn and the view has drawn a sample of it
  bool sceneShown() const;
  /// A sequence's files' name: what it shows (the document's name), `kind`, and when it was made, so
  /// one never stands in for the last by accident
  QString baseName(const QString& kind) const;
  /// Asks for the folder its files go in, beginning in the one under settings key `key` (Pictures at first)
  QString askFolder(const QString& caption, const char* key) const;
  /// Whether what comes of one goes to the log alone (setUnattended)
  bool unattended() const { return m_unattended; }

  QMainWindow&      m_window;
  session::Session& m_session;
  render::Viewport& m_viewport;

private:
  /// Where a frame is
  enum class Step : uint8_t {
    Put,       ///< it is to be put in place
    Drawing,   ///< put: until it is drawn (drawn())
    Showing,   ///< drawn: until the viewport has presented it
    Refining,  ///< presented: until its still is done
    Saving,    ///< read back and being written
  };

  /// The timer's: the next step of the frame under way
  void step();
  /// The frame under way is read back and written; what came of it comes back to `written`
  void save();
  /// A frame's file is written, or failed to be (`error`)
  void written(const std::string& error);
  /// Ends it: what moved back, the window or the log told, `error` why it stopped short
  void end(const std::string& error);
  /// Frame `index`'s file
  QString fileOf(size_t index) const;

  Words                                 m_words;
  bool                                  m_unattended = false;
  std::optional<QSize>                  m_pictureSize;  // setPictureSize's, for the next one begun
  std::optional<QSize>                  m_drawnAt;      // the one under way's picture size, when not the view's
  QString                               m_single;       // beginOne's file; empty for a sequence
  QSize                                 m_lastSize;     // the last frame's picture, as written
  QTimer                                m_timer;
  QPointer<QProgressDialog>             m_progress;
  size_t                                m_count = 0;  // its frames; none when none is under way
  QString                               m_folder, m_base;
  io::ImageFileFormat                   m_format    = io::ImageFileFormat::Png;
  size_t                                m_frame     = 0;  // the frame under way
  Step                                  m_step      = Step::Put;
  bool                                  m_waited    = false;  // the frame under way wasn't drawn at once
  uint64_t                              m_shownFrom = 0;      // the viewport's presents when it was put, or drawn
  std::chrono::steady_clock::time_point m_since;              // when the frame under way was put
  uint32_t                              m_saved       = 0;
  uint32_t                              m_unconverged = 0;  // of those, saved before their still was done
  bool                                  m_cancelled   = false;
  bool                                  m_resume = false;  // the timeline played as it began: it plays once it ends
  core::Worker                          m_writer;  // last, so it stops first: the file it is writing is finished
};

}  // namespace fv::app
