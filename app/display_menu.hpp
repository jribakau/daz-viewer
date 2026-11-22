#pragma once

#include "app/viewport_overlays.hpp"
#include "engine/render/display_mode.hpp"
#include "engine/render/pixel_times.hpp"
#include "engine/render/render_settings.hpp"

#include <QObject>
#include <QString>
#include <QTimer>

#include <array>
#include <functional>
#include <optional>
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

/// What a View › Display mode's legend shows (the old Display menu's, under its buttons): a ramp, a row of
/// bands, a note, Display › Time's breakdown
struct DisplayLegendContent {
  /// A ramp's colours left to right, and its labels spread under it; none: no ramp
  std::vector<QColor>  ramp;
  std::vector<QString> rampLabels;
  /// Swatches in a row, each with its label under it (Exposure's bands)
  std::vector<std::pair<QColor, QString>> bands;
  /// A swatch and its note (Facing's); a note alone without a swatch
  std::optional<QColor> noteSwatch;
  QString               note;
  /// Lines of a table: what, its share, its cost (Time's breakdown)
  std::vector<std::array<QString, 3>> table;

  bool empty() const { return ramp.empty() && bands.empty() && note.isEmpty() && table.empty(); }
};

/// The legend of the View › Display mode on, in the viewport's bottom left corner: a see-through panel
/// of its own, never in a saved image
class DisplayLegend final : public OverlayPanel {
  Q_OBJECT

public:
  explicit DisplayLegend(QWidget* owner);
  void setContent(QString title, DisplayLegendContent content);
  /// The size it wants for what it shows
  QSize wanted() const;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  QString              m_title;
  DisplayLegendContent m_content;
};

/// View › Display (the old app's viewport bar's Display): how the viewport draws the scene, as a mode of
/// render::DisplayMode's, and the legend of the one on. Kept in the settings, as the old app kept it.
class DisplayMenu final : public QObject {
  Q_OBJECT

public:
  /// @param settings the render settings as the Render tab has them: what the Samples legend says
  DisplayMenu(QMainWindow&                            window,
              ViewportWidget&                         viewport,
              session::Session&                       session,
              const render::Device&                   device,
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
  std::function<render::RenderSettings()> m_settings;
  DisplayLegend*                          m_legend = nullptr;
  std::vector<QAction*>                   m_actions;  // a mode each, in kDisplayModes' order
  render::DisplayMode                     m_mode = render::DisplayMode::Shaded;
  QTimer                                  m_timer;
  bool                                    m_unattended = false;
  bool                                    m_logDrawn   = false;  // showForRun's: the log says once it is drawn
  bool                                    m_logLegend  = false;  // and what its legend says at the close
};

}  // namespace fv::app
