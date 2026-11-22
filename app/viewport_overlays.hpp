#pragma once

#include "app/readout_text.hpp"
#include "engine/render/frame_profiler.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/view_presets.hpp"

#include <glm/glm.hpp>

#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

class QAction;
class QMainWindow;
class QMenu;
class QPainter;

namespace fv::render {
class Device;
}
namespace fv::session {
class Session;
}

namespace fv::app {

class ViewportWidget;

/// A see-through panel over the viewport: a frameless window of its own above the main window, which Qt
/// paints with an alpha (the viewport is a native window Qt never paints, so a child widget can't be
/// seen through over it), kept where its owner places it on the viewport. The engine never sees it, so
/// it is never in a saved image. One that takes no clicks lets them through to the viewport.
class OverlayPanel : public QWidget {
  Q_OBJECT

public:
  /// A panel over `owner`'s viewport, a tool window of `owner`'s; one that `takesClicks` is clicked,
  /// one that doesn't lets its clicks through to what is under it
  OverlayPanel(QWidget* owner, bool takesClicks);
  /// Puts it at `rect` of the viewport `viewport` (in its coordinates), shown when `shown`
  void placeOver(const QWidget& viewport, const QRect& rect, bool shown);

  /// How the panels look (the old app's glass cards: its CSS's margin, the readout card's padding)
  static constexpr int kMargin = 10;  ///< px between a panel and the viewport's edge
  static constexpr int kPadX   = 10;  ///< px inside a panel, across
  static constexpr int kPadY   = 7;   ///< and down
  /// How often the panels read the viewport, ms: the stats, a reading that refines, Display › Time's
  /// breakdown (the old frame graph's poll)
  static constexpr int kPollMs = 250;
  /// The panels' monospaced text at `px` pixels, and a line of it's height
  static QFont textFont(int px);
  static int   textLine(int px);
  /// Their text's colours: --text, and --muted
  static QColor textColor();
  static QColor mutedColor();
  /// A panel's glass over `rect`: its fill and its edge
  static void paintPanel(QPainter& painter, const QRect& rect);
};

/// The stats overlay's panel (the old app's StatsOverlay and FrameTimeGraph): what the viewport draws
/// and how fast, its frame times' graph, GPU memory, and each stretch of a frame's time
class StatsPanel final : public OverlayPanel {
  Q_OBJECT

public:
  explicit StatsPanel(QWidget* owner);
  /// Lines over the graph, the graph's frames (ms, oldest first), and the function table's rows
  /// (name, CPU ms, GPU ms) when it shows
  void setContent(QStringList lines, std::vector<double> interval, std::vector<double> gpu, std::vector<std::array<QString, 3>> table);
  /// The size it wants for what it shows
  QSize wanted() const;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  QStringList                         m_lines;
  std::vector<double>                 m_interval, m_gpu;
  std::vector<std::array<QString, 3>> m_table;
};

/// The axis gizmo (the old app's ViewGizmo): the world's axes as the camera sees them, in the
/// viewport's top right corner; a click on an axis's end looks along it
class AxisGizmo final : public OverlayPanel {
  Q_OBJECT

public:
  explicit AxisGizmo(QWidget* owner);
  /// The camera it shows the axes for
  void setView(const scene::CameraView& view);

signals:
  /// An axis's end was clicked: the view from that side
  void viewChosen(session::ViewPreset preset);

protected:
  void paintEvent(QPaintEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;

private:
  /// An axis's end as the camera sees it
  struct End {
    glm::vec3           at;                                     ///< across, up, and toward the eye (-1 to 1)
    int                 axis     = 0;                           ///< 0 X, 1 Y, 2 Z
    bool                positive = true;                        ///< its positive end, or its negative
    session::ViewPreset view     = session::ViewPreset::Front;  ///< the view from that side, which a click looks along
  };
  std::vector<End> ends() const;  ///< far ones first, so the near draw over them
  /// The end under `point`, the nearest first; none
  std::optional<End> endAt(QPointF point) const;

  scene::CameraView  m_view;
  std::optional<int> m_hover;  ///< the end under the pointer, by axis * 2 + (negative)
};

/// The pixel readout's card (the old app's PixelReadoutCard): what the click met and how bright the
/// picture is there; its close button hides it
class ReadoutCard final : public OverlayPanel {
  Q_OBJECT

public:
  explicit ReadoutCard(QWidget* owner);
  /// What it shows: a title, the brightness, its note, and the material's rows; none but the title while reading
  void setContent(QString title, std::optional<Brightness> light, QString note, std::vector<ReadoutRow> rows);
  /// The size it wants for what it shows
  QSize wanted() const;

signals:
  /// Its close button was clicked: the reading is put away (clicks still read out)
  void closed();

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;

private:
  /// Where its close button is, in its top right corner
  QRect closeButton() const;

  QString                   m_title;
  std::optional<Brightness> m_light;
  QString                   m_note;
  std::vector<ReadoutRow>   m_rows;
};

/// The ring on the pixel read out
class ReadoutMark final : public OverlayPanel {
  Q_OBJECT

public:
  explicit ReadoutMark(QWidget* owner);

protected:
  void paintEvent(QPaintEvent* event) override;
};

/// The viewport's overlays, and the View menu's toggles for them (the old app's viewport bar's Display):
/// performance stats and their function times, the axis gizmo, the standard views, the ground grid (the
/// engine's, over the picture), and the pixel readout, which a click in the viewport then makes in place
/// of a selection. Kept in the settings.
class ViewportOverlays final : public QObject {
  Q_OBJECT

public:
  ViewportOverlays(QMainWindow& window, ViewportWidget& viewport, session::Session& session, render::Device& device);

  /// The View menu's toggles and its Views
  void addToMenu(QMenu* view);
  /// A left click at `point` of the viewport: read out there when the readout is on
  /// @return whether it was taken (the readout's), so it selects nothing
  bool click(QPointF point);
  /// Reads the pixel under `at` (fractions of the view from its top left), once drawn, and logs what the
  /// card says: an unattended run's (--readout)
  void readOnceDrawn(glm::vec2 at);
  /// Shows the stats for the run, and logs what they say at its end: an unattended run's (--stats)
  void showStatsForRun();
  /// Draws the ground grid for the run, not kept in the settings: an unattended run's (--grid)
  void showGridForRun();
  /// From now on no panel is shown, so an unattended run puts no window over the user's; they read and
  /// log as they would. The grid is off for the run, whatever the settings say, unless it asks for it
  /// (showGridForRun): it is a pass of each frame the run's times would count.
  void setUnattended(bool unattended);
  /// What the stats panel says now, a line each
  QStringList statsLines() const;
  /// Where the stats panel is over the viewport, in its coordinates, while it shows; empty while it
  /// doesn't: what the Display legend keeps clear of
  QRect statsArea() const;
  /// How much of the viewport's bottom right the stats panel takes, px with its margin: none while it
  /// is hidden (what stands there, the notices, stands above it)
  int takenBelow() const;

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  /// Every panel where it goes on the viewport, shown or not
  void place();
  /// The timer's: the stats, a reading that refines
  void poll();
  /// The stats panel from what the viewport says now, when it shows
  void updateStats();
  /// Reads the pixel under `at` (fractions of the view): what it meets and the light there
  void read(glm::vec2 at);
  /// The card, from the last reading
  void showReading();
  /// What `pick` met, as the card's title names it: its surface and its prop
  QString surfaceName(const render::Pick& pick) const;
  /// A toggle of the View menu's, kept in the settings under `key`
  QAction* toggle(QMenu* menu, const QString& text, const char* key, bool fallback, const QString& tip);

  QMainWindow&      m_window;
  ViewportWidget&   m_viewport;
  session::Session& m_session;
  render::Device&   m_device;
  StatsPanel*       m_stats         = nullptr;
  AxisGizmo*        m_gizmo         = nullptr;
  ReadoutCard*      m_card          = nullptr;
  ReadoutMark*      m_mark          = nullptr;
  QAction*          m_showStats     = nullptr;
  QAction*          m_functionTimes = nullptr;
  QAction*          m_showGizmo     = nullptr;
  QAction*          m_showGrid      = nullptr;
  QAction*          m_readout       = nullptr;
  QTimer            m_timer;

  // the graph's frames, and the history's count they go up to
  std::vector<double> m_interval, m_gpu;
  uint64_t            m_framesSeen = 0;

  // the pixel read out: where (in the viewport's points and as fractions), and what came back
  struct Reading {
    QPointF                     point;
    glm::vec2                   at{0.0f};
    uint64_t                    asked = 0;    ///< which request this is, so a late answer to an earlier is dropped
    std::optional<render::Pick> pick;         ///< what it met, its surface read with it
    bool                        lit = false;  ///< the light's reading came back
    glm::vec3                   radiance{0.0f};
    double                      exposed = 0.0;
    uint32_t                    samples = 0;
    uint32_t                    readAt  = 0;  ///< the viewport's samples when it was asked
  };
  std::optional<Reading>   m_reading;
  uint64_t                 m_asked = 0;
  std::optional<glm::vec2> m_readWhenDrawn;       // readOnceDrawn's, until read
  bool                     m_logReading = false;  // the next reading's card goes to the log too
  bool                     m_logStats   = false;  // the stats go to the log as the window closes
  bool                     m_unattended = false;  // setUnattended's
};

}  // namespace fv::app
