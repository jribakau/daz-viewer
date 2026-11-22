#include "app/sun_dial.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace fv::app {

namespace {
// the dial's view, in its units (the horizon's radius 1): a margin round the twilight band for the camera
constexpr double kHalfView = 1.32;
// its rings: the twilight band down to the lowest the dial takes the sun, and 30 and 60 degrees up
constexpr double kLowRing = (90.0 - scene::kDialLowestDeg) / 90.0;
constexpr double kRings[] = {2.0 / 3.0, 1.0 / 3.0};
// the sizes of what it draws, in its units
constexpr double kSunRadius    = 0.085;
constexpr double kStopRadius   = 0.045;
constexpr double kFigureRadius = 0.045;
constexpr double kCameraWidth  = 0.14;
constexpr double kCameraHeight = 0.09;
constexpr double kLabelAt      = 0.9;
// a click this near a stop's centre is the stop's, in its units
constexpr double kStopReach = 0.07;
// where the camera stands below the horizon, degrees: on the rim's band
constexpr double kCameraElevation = -20.0;
// the angles a drag takes are rounded to a tenth of a degree (the old app's)
constexpr double kAngleStep = 10.0;
// the arrow keys' steps, degrees, and with Shift
constexpr double kKeyStep       = 1.0;
constexpr double kShiftKeyStep  = 10.0;
constexpr int    kPreferredSide = 210;  // pixels: the old app's dial's
// the sun's and the arc's warm colour
const QColor     kWarm(0xe0, 0xa0, 0x30);
constexpr double kHighest = 90.0;
}  // namespace

SunDial::SunDial(std::function<void(double, double, bool)> moved, std::function<void(double)> stopped, QWidget* parent)
    : QWidget(parent)
    , m_moved(std::move(moved))
    , m_stopped(std::move(stopped)) {
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(false);
  setCursor(Qt::CrossCursor);
  setToolTip(tr("Drag the sun to place it; Shift keeps its height. The camera is where the view looks from"));
  QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  policy.setHeightForWidth(true);
  setSizePolicy(policy);
}

void SunDial::show(const Shown& shown) {
  m_shown = shown;
  update();
}

QString SunDial::said() const {
  return QString::fromStdString(scene::lightFromView(m_shown.azimuth, m_shown.elevation, m_shown.view));
}

QSize SunDial::sizeHint() const {
  return {kPreferredSide, kPreferredSide};
}

QPointF SunDial::pixelOf(glm::dvec2 dial) const {
  const double side  = std::min(width(), height());
  const double scale = side / (2.0 * kHalfView);
  return {width() * 0.5 + dial.x * scale, height() * 0.5 + dial.y * scale};
}

glm::dvec2 SunDial::dialOf(QPointF pixel) const {
  const double side  = std::min(width(), height());
  const double scale = side / (2.0 * kHalfView);
  return {(pixel.x() - width() * 0.5) / scale, (pixel.y() - height() * 0.5) / scale};
}

void SunDial::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const double   side  = std::min(width(), height());
  const double   scale = side / (2.0 * kHalfView);
  const QPointF  centre(width() * 0.5, height() * 0.5);
  const QPalette pal    = palette();
  const auto     circle = [&](double r) {
    return QRectF(centre.x() - r * scale, centre.y() - r * scale, 2 * r * scale, 2 * r * scale);
  };
  // the twilight band, the sky, its rings and its axes
  p.setPen(QPen(pal.color(QPalette::Mid), 1.0));
  p.setBrush(pal.color(QPalette::Window));
  p.drawEllipse(circle(kLowRing));
  p.setBrush(pal.color(QPalette::Base));
  p.drawEllipse(circle(1.0));
  QPen dashed(pal.color(QPalette::Mid), 1.0, Qt::DashLine);
  p.setPen(dashed);
  p.setBrush(Qt::NoBrush);
  for(double r : kRings)
    p.drawEllipse(circle(r));
  p.setPen(QPen(pal.color(QPalette::Mid), 0.8));
  p.drawLine(pixelOf({-1, 0}), pixelOf({1, 0}));
  p.drawLine(pixelOf({0, -1}), pixelOf({0, 1}));
  p.setPen(pal.color(QPalette::PlaceholderText));
  QFont small = font();
  small.setPointSizeF(std::max(6.0, font().pointSizeF() * 0.8));
  p.setFont(small);
  const auto label = [&](glm::dvec2 at, const QString& text) {
    const QPointF here = pixelOf(at);
    p.drawText(QRectF(here.x() - 40, here.y() - 8, 80, 16), Qt::AlignCenter, text);
  };
  label({0, kLabelAt}, tr("Front"));
  label({0, -kLabelAt}, tr("Back"));
  // the figure, facing the front
  p.setPen(QPen(pal.color(QPalette::Text), 1.2));
  p.setBrush(pal.color(QPalette::Text));
  p.drawEllipse(circle(kFigureRadius));
  // the day's arc and its stops
  if(m_shown.arc) {
    QPainterPath path;
    for(size_t i = 0; i < m_shown.arc->size(); ++i) {
      const QPointF at = pixelOf(scene::dialPoint((*m_shown.arc)[i].azimuth, (*m_shown.arc)[i].elevation));
      if(i == 0)
        path.moveTo(at);
      else
        path.lineTo(at);
    }
    QColor arc = kWarm;
    arc.setAlphaF(0.45f);
    p.setPen(QPen(arc, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
  }
  p.setPen(QPen(kWarm, 1.5));
  p.setBrush(pal.color(QPalette::Window));
  for(const scene::DialStop& stop : m_shown.stops) {
    const QPointF at = pixelOf(scene::dialPoint(stop.place.azimuth, stop.place.elevation));
    p.drawEllipse(at, kStopRadius * scale, kStopRadius * scale);
  }
  // the camera, where the view looks from
  if(m_shown.view) {
    const QPointF at = pixelOf(scene::dialPoint(*m_shown.view, kCameraElevation));
    p.save();
    p.translate(at);
    p.rotate(-*m_shown.view);
    p.setPen(Qt::NoPen);
    p.setBrush(pal.color(QPalette::Text));
    p.drawRoundedRect(QRectF(-kCameraWidth * 0.5 * scale, -kCameraHeight * 0.5 * scale, kCameraWidth * scale, kCameraHeight * scale),
                      2, 2);
    p.restore();
  }
  // the sun, on the band where it went down when it is lower, its ray to the figure
  const QPointF sun = pixelOf(scene::dialPoint(m_shown.azimuth, std::max(m_shown.elevation, scene::kDialLowestDeg)));
  QColor        ray = kWarm;
  ray.setAlphaF(0.6f);
  p.setPen(QPen(ray, 1.2));
  p.drawLine(sun, centre);
  p.setPen(QPen(m_shown.off ? kWarm : pal.color(QPalette::Window), 1.5));
  p.setBrush(m_shown.off ? pal.color(QPalette::Window) : kWarm);
  p.drawEllipse(sun, kSunRadius * scale, kSunRadius * scale);
  if(hasFocus()) {
    p.setPen(QPen(pal.color(QPalette::Highlight), 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(circle(kLowRing));
  }
}

void SunDial::dragTo(QPointF pixel, bool keepHeight, bool began) {
  const glm::dvec2        at        = dialOf(pixel);
  const scene::DialAngles to        = scene::dialAngles(at.x, at.y, m_shown.azimuth);
  const double            azimuth   = std::round(to.azimuth * kAngleStep) / kAngleStep;
  const double            elevation = keepHeight ? m_height : std::round(to.elevation * kAngleStep) / kAngleStep;
  m_moved(azimuth, elevation, began);
}

void SunDial::mousePressEvent(QMouseEvent* event) {
  if(event->button() != Qt::LeftButton)
    return;
  // a stop takes its own click
  const glm::dvec2 at = dialOf(event->position());
  for(const scene::DialStop& stop : m_shown.stops)
    if(glm::distance(at, scene::dialPoint(stop.place.azimuth, stop.place.elevation)) <= kStopReach) {
      m_stopped(stop.hour);
      return;
    }
  m_dragging = true;
  m_height   = m_shown.elevation;
  setCursor(Qt::ClosedHandCursor);
  dragTo(event->position(), event->modifiers() & Qt::ShiftModifier, true);
}

void SunDial::mouseMoveEvent(QMouseEvent* event) {
  if(m_dragging)
    dragTo(event->position(), event->modifiers() & Qt::ShiftModifier, false);
}

void SunDial::mouseReleaseEvent(QMouseEvent*) {
  m_dragging = false;
  setCursor(Qt::CrossCursor);
}

void SunDial::keyPressEvent(QKeyEvent* event) {
  const double by = event->modifiers() & Qt::ShiftModifier ? kShiftKeyStep : kKeyStep;
  double       da = 0.0, de = 0.0;
  switch(event->key()) {
    case Qt::Key_Left:
      da = -by;
      break;
    case Qt::Key_Right:
      da = by;
      break;
    case Qt::Key_Up:
      de = by;
      break;
    case Qt::Key_Down:
      de = -by;
      break;
    default:
      QWidget::keyPressEvent(event);
      return;
  }
  m_moved(scene::wrapAzimuth(std::round(m_shown.azimuth) + da),
          std::clamp(std::round(m_shown.elevation) + de, scene::kDialLowestDeg, kHighest), true);
}

}  // namespace fv::app
