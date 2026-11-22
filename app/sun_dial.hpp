#pragma once

#include "engine/scene/sun_dial.hpp"

#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

namespace fv::app {

/// The sun's direction drawn from above and dragged (the old app's SunDial.svelte, its geometry
/// scene/sun_dial.hpp): the horizon is the rim, the zenith the centre, the figure's front at the bottom.
/// The camera stands on the rim where the view looks from, so where the sun is against it reads as the
/// picture's light. Under the physical sky the day's arc is drawn through the sun, its time stops on it to
/// click. Shift keeps the height while dragging round; the arrow keys step it, Shift ten times.
class SunDial final : public QWidget {
public:
  /// What the dial shows
  struct Shown {
    double                                       azimuth   = 0.0;  ///< degrees, as the sun's
    double                                       elevation = 0.0;
    std::optional<double>                        view;   ///< where the view's camera looks from (viewAzimuth); none
    std::optional<std::vector<scene::DialPlace>> arc;    ///< the physical sky's day (dayArc)
    std::vector<scene::DialStop>                 stops;  ///< its stops (dayStops)
    bool off = false;  ///< the sun is off: drawn hollow (its place still sets the sky)
  };
  /// `moved` gets the sun's new place, `began` true for the first of a drag (a click, a key: each its own);
  /// `stopped` the hour of a stop clicked
  SunDial(std::function<void(double azimuth, double elevation, bool began)> moved,
          std::function<void(double hour)>                                  stopped,
          QWidget*                                                          parent = nullptr);

  void show(const Shown& shown);
  /// Where the light comes from as the picture has it ("Side light from the camera's left, 12° up")
  QString said() const;

  QSize sizeHint() const override;
  int   heightForWidth(int width) const override { return width; }
  bool  hasHeightForWidth() const override { return true; }

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  /// A place on the dial (its horizon radius 1, y down) in the widget's pixels, and back
  QPointF    pixelOf(glm::dvec2 dial) const;
  glm::dvec2 dialOf(QPointF pixel) const;
  /// The sun moved to where `pixel` is
  void dragTo(QPointF pixel, bool keepHeight, bool began);

  std::function<void(double, double, bool)> m_moved;
  std::function<void(double)>               m_stopped;
  Shown                                     m_shown;
  bool                                      m_dragging = false;
  double                                    m_height   = 0.0;  ///< what a drag with Shift held keeps
};

}  // namespace fv::app
