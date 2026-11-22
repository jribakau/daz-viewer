#pragma once

#include "app/display_legend.hpp"
#include "app/viewport_overlays.hpp"
#include "engine/render/display_mode.hpp"
#include "engine/render/pixel_times.hpp"
#include "engine/render/render_settings.hpp"

#include <QObject>
#include <QRect>
#include <QString>
#include <QTimer>

#include <functional>
#include <optional>
#include <utility>
#include <vector>

class QAction;
class QMainWindow;
class QMenu;

namespace fv::render {
class Device;
}
namespace fv::session {
class Session;
}

namespace fv::app {

class ViewportWidget;

/// The legend of the View › Display mode on, in the viewport's bottom left corner: a see-through panel of
/// its own, never in a saved image. Its title names the mode; a click on it folds the legend to that line
/// and back. Hovering a part of it says what it stands for, as the old menu's titles did.
class DisplayLegend final : public OverlayPanel {
  Q_OBJECT

public:
  /// A legend over `owner`'s viewport, a tool window of `owner`'s
  explicit DisplayLegend(QWidget* owner);
  /// Shows `title` over `content`, folded to the title when `folded` (and there is something to fold)
  void setContent(QString title, DisplayLegendContent content, bool folded);
  /// The size it wants for what it shows
  QSize wanted() const;

signals:
  /// Its title was clicked: the legend folds, or opens
  void foldClicked();

protected:
  void paintEvent(QPaintEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;

private:
  /// Whether its title folds and opens it: it has more than its title to show
  bool folds() const { return !m_content.empty(); }
  /// Its title's line, which a click folds or opens
  QRect titleLine() const;
  /// What the part of it under `point` stands for; empty over none
  QString tipAt(QPoint point) const;

  QString              m_title;           ///< "Display › Time"
  DisplayLegendContent m_content;         ///< what shows under it
  bool                 m_folded = false;  ///< folded to its title
  /// Its parts' hover texts where the last paint put them, the title's first
  std::vector<std::pair<QRect, QString>> m_tips;
  QString                                m_tipShown;  ///< the hover text shown, so a move within its part keeps it
};

/// View › Display (the old app's viewport bar's Display): how the viewport draws the scene, as a mode of
/// render::DisplayMode's, and the legend of the one on, which names it. Kept in the settings, as the old
/// app kept it, the legend folded or not with it.
class DisplayMenu final : public QObject {
  Q_OBJECT

public:
  /// @param overlays the viewport's other panels: the legend keeps clear of the stats
  /// @param settings the render settings as the Render tab has them: what the Samples legend says
  DisplayMenu(QMainWindow&                            window,
              ViewportWidget&                         viewport,
              session::Session&                       session,
              const render::Device&                   device,
              const ViewportOverlays&                 overlays,
              std::function<render::RenderSettings()> settings);

  /// The View menu's Display submenu
  void addToMenu(QMenu* view);
  /// Draws `mode` for the run, not kept in the settings, and logs once it is drawn, and at the window's
  /// close what its legend says: an unattended run's (--display)
  void showForRun(render::DisplayMode mode);
  /// From now on the legend isn't shown, so an unattended run puts no window over the user's
  void setUnattended(bool unattended);
  /// The mode chosen
  render::DisplayMode mode() const { return m_mode; }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  /// Draws `mode`, kept in the settings unless `forRun`
  void choose(render::DisplayMode mode, bool forRun);
  /// The legend from the mode and what the viewport says now, placed over the viewport
  void refresh();
  /// What the legend of the mode on says now
  DisplayLegendContent legendOf(render::DisplayMode mode, const render::Viewport::Stats& stats) const;
  /// What a line of Time's breakdown is called: a prop's name, the background, the ground
  QString partName(const render::PixelTimeShare& part) const;

  QMainWindow&                            m_window;
  ViewportWidget&                         m_viewport;
  session::Session&                       m_session;
  const render::Device&                   m_device;
  const ViewportOverlays&                 m_overlays;
  std::function<render::RenderSettings()> m_settings;
  DisplayLegend*                          m_legend = nullptr;
  std::vector<QAction*>                   m_actions;  ///< a mode each, in kDisplayModes' order
  render::DisplayMode                     m_mode   = render::DisplayMode::Shaded;  ///< the mode chosen
  bool                                    m_folded = false;  ///< the legend folded to its title, kept in the settings
  QTimer                                  m_timer;           ///< the legend's poll (OverlayPanel::kPollMs)
  bool                                    m_unattended = false;  ///< setUnattended's
  bool                                    m_logDrawn   = false;  ///< showForRun's: the log says once it is drawn
  bool                                    m_logLegend  = false;  ///< and what its legend says at the close
};

}  // namespace fv::app
