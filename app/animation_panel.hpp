#pragma once

#include "app/controls.hpp"

#include <QTimer>
#include <QWidget>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSlider;
class QToolButton;

namespace fv::session {
class Session;
}

namespace fv::app {

/// A strip of the timeline: the keys of a prop as marks along it and the time shown as a line. A click
/// shows its time (a drag scrubs); a key is picked by a click on it, and dragged to another frame.
class KeyStrip final : public QWidget {
public:
  /// An empty strip: show() gives it its keys and time
  KeyStrip();
  /// Shows `keys` (seconds, in order) and `time` on a timeline `end` seconds long, `fps` frames a second
  void show(std::vector<float> keys, float time, float end, float fps);
  /// The key picked; none
  std::optional<float> picked() const { return m_picked; }
  /// What to call with a time clicked or scrubbed to, on a frame
  std::function<void(float)> onSeek;
  /// What to call once a key is dragged from one time to another
  std::function<void(float, float)> onMove;

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

private:
  /// The time on a frame under x
  float timeAt(int x) const;

  std::vector<float>   m_keys;
  float                m_time = 0.0f, m_end = 0.0f, m_fps = 1.0f;
  std::optional<float> m_picked;    // the key picked, by its time
  std::optional<float> m_dragFrom;  // a key being dragged, and where to
  float                m_dragTo    = 0.0f;
  bool                 m_scrubbing = false;
};

/// The sidebar's Animation tab (the old app's AnimationPanel, and the keys it hadn't): the clips in the
/// scene, each with the prop it moves (a model's own, one playing at a time on it; a DAZ animation on a
/// figure, imported or opened from the Library's Poses, taken off again by its row's ×); the transport
/// (play and pause, a frame either way, the start and the end, the time scrubbed to the millisecond, Rest
/// pose) and how it plays (speed, loop, frame rate, the timeline's length); the selected prop's keys on a
/// strip (set, taken off, moved, gone to, auto-keyed as it is edited); and its frames rendered
/// (FrameSequence). While the timeline plays, a timer moves it on (session::Session::tickAnimation) at the
/// rate the frames are drawn. Play and Pause are kept between runs, and a scene opened plays as last chosen
/// (the old app's). Its Gaits put an idle, a walk or a light run made from the figure's skeleton on it as
/// a loop (session::Session::putGait), and walk it by the keys (View › Walk the figure).
class AnimationPanel final : public QWidget {
public:
  /// The panel of `session`'s timeline; `renderFrames` asks for the frames to save (File › Save Animation
  /// Frames), `walk` starts or stops walking the figure by the keys (View › Walk the figure)
  AnimationPanel(session::Session& session, std::function<void()> renderFrames, std::function<void()> walk);
  ~AnimationPanel() override;

  /// What moves in the document, read again: after an edit, an open, a selection
  void refresh();
  /// Where the timeline is and how it plays, read again: as it moves
  void showTime();
  /// Once the scene opened is drawn, puts the DAZ animation at library path `file` on its first DAZ figure,
  /// playing, as Import does: an unattended run's (--animation)
  void putAnimationWhenDrawn(const QString& file);
  /// Plays what moves in the scene opened for the run, and says in the log, as the window goes, how many
  /// of its frames were drawn while it played: an unattended run's (--play)
  void playForRun();
  /// The figure an animation goes on, a gait or a walk: the one selected, else the last selected, else
  /// the only character or the only figure (morphTarget, the Morphs and Pose tabs'); kNoFigure for none
  uint32_t figure();

private:
  /// The prop whose keys the strip shows: the one selected; 0 for none
  uint32_t keyed() const;
  /// The clips in the scene, listed again when they changed
  void listClips();
  /// Asks for a DAZ animation and puts it on the figure
  void importAnimation();
  /// The clip listed at `row` played: its prop's from the start
  void playRow(int row);
  /// The clip listed at `row` taken off: a DAZ animation off its figure, a model's clip stopped
  void takeOff(int row);
  /// The key picked on the strip, else the one at the time shown; none
  std::optional<float> keyHere() const;

  session::Session&     m_session;
  std::function<void()> m_renderFrames;
  std::function<void()> m_walkByKeys;
  Controls              m_controls;     // speed, loop, frame rate, length
  QTimer                m_ticker;       // while it plays
  QTimer                m_scrub;        // the slider's newest time, sent at most a display's frame apart
  int                   m_scrubTo = 0;  // that time, in the slider's steps (milliseconds)
  QLabel*               m_empty   = nullptr;
  QListWidget*          m_clips   = nullptr;
  QToolButton*          m_import  = nullptr;
  QToolButton*          m_takeOff = nullptr;
  QPushButton*          m_play    = nullptr;
  QToolButton *         m_start = nullptr, *m_back = nullptr, *m_on = nullptr, *m_end = nullptr, *m_rest = nullptr;
  QSlider*              m_time     = nullptr;
  QLabel*               m_timeText = nullptr;
  QLabel*               m_keysOf   = nullptr;
  KeyStrip*             m_strip    = nullptr;
  QToolButton *m_key = nullptr, *m_unkey = nullptr, *m_previous = nullptr, *m_next = nullptr, *m_clear = nullptr;
  QCheckBox*   m_autoKey = nullptr;
  QPushButton* m_render  = nullptr;
  std::vector<QToolButton*> m_gaits;          // an idle, a walk and a light run put on the figure
  QPushButton*              m_walk = nullptr;  // walking it by the keys
  /// Each listed clip: its prop, and its place among its model's clips (-1 for a figure's DAZ animation)
  struct Row {
    uint32_t prop = 0;
    int32_t  clip = 0;
  };
  std::vector<Row> m_rows;
  std::string      m_listed;  // what the list shows, to list it again only when that changes
  uint32_t         m_lastFigure = 0;
  // --play: whether it plays for the run, and how many frames were drawn from when it began playing
  bool                                  m_forRun = false;
  std::optional<uint64_t>               m_runDrawn;
  uint64_t                              m_runFrames = 0;
  std::chrono::steady_clock::time_point m_runSince, m_runLast;
};

}  // namespace fv::app
