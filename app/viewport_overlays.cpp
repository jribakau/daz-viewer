#include "app/viewport_overlays.hpp"

#include "app/viewport_widget.hpp"
#include "engine/doc/document.hpp"
#include "engine/render/device.hpp"
#include "engine/render/readback.hpp"
#include "engine/scene/color.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QEvent>
#include <QFontDatabase>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::app {

namespace {

// --- how the panels look (the old app's glass cards)
constexpr int    kMargin      = 10;    // px between a panel and the viewport's edge (the old CSS's)
constexpr int    kPadX        = 10;    // px inside a panel, across
constexpr int    kPadY        = 7;     // and down
constexpr int    kCorner      = 8;     // px, a panel's corners' radius
constexpr int    kFontPx      = 11;    // the stats' and the card's monospaced text
constexpr double kLineSpacing = 1.45;  // of the font's size, a line's height
constexpr int    kGraphHeight = 56;    // px, the frame graph's (FrameTimeGraph.svelte's HEIGHT)
constexpr int    kGraphGap    = 4;     // px above the graph's caption
constexpr int    kTableIndent = 12;    // px between the function table's columns
constexpr int    kGlassGrey   = 20;    // the glass's grey, of 255
const QColor     kGlass(kGlassGrey, kGlassGrey, kGlassGrey, 175);
const QColor     kGlassLine(255, 255, 255, 40);
const QString    kMsColumn = QStringLiteral("000.00");  // as wide as the function table's widest time
const QColor     kText(230, 230, 230);
const QColor     kMuted(150, 150, 150);
const QColor     kAccent(77, 163, 255);  // the GPU's line, the old app's --accent
const QColor     kWarn(229, 165, 75);    // the 60 and 30 fps lines
constexpr double kSixtyFpsMs  = 1000.0 / 60.0;
constexpr double kThirtyFpsMs = 1000.0 / 30.0;

// --- the axis gizmo (ViewGizmo.svelte): an 84 px circle, its view box -1 to 1
constexpr int   kGizmoSide      = 84;
constexpr float kGizmoReach     = 0.72f;  // the ends' distance from the middle, of the box's half
constexpr float kGizmoBack      = 0.98f;  // the background circle's radius
constexpr float kPositiveRadius = 0.2f;
constexpr float kNegativeRadius = 0.14f;
constexpr float kAxisWidth      = 0.06f;
constexpr float kRingWidth      = 0.05f;
constexpr float kFarZ           = -0.2f;  // an end pointing this far away is drawn dimmer
constexpr int   kBackAlpha      = 90;     // the background's alpha, and under the pointer
constexpr int   kBackHoverAlpha = 180;
constexpr int   kFarAlpha       = 150;
constexpr int   kHollowAlpha    = 205;  // a negative end's fill
const QColor    kLetterColor(13, 13, 13);
const QColor    kAxisColors[3] = {QColor(229, 97, 106), QColor(124, 199, 107), QColor(77, 163, 255)};
constexpr char  kAxisNames[3]  = {'X', 'Y', 'Z'};
// each axis's end's view: its positive end's, its negative end's
constexpr session::ViewPreset kAxisViews[3][2] = {{session::ViewPreset::Right, session::ViewPreset::Left},
                                                  {session::ViewPreset::Top, session::ViewPreset::Bottom},
                                                  {session::ViewPreset::Front, session::ViewPreset::Back}};

// --- the pixel readout's card (PixelReadoutCard.svelte)
constexpr int    kCardWidth     = 236;
constexpr int    kCardGap       = 14;  // px between the mark and the card
constexpr int    kCardInset     = 4;   // px the card keeps from the viewport's top and bottom
constexpr int    kCloseSide     = 18;
constexpr double kCrossInset    = 5.5;  // px, the close button's cross inside it
constexpr double kCrossWidth    = 1.4;
constexpr int    kSwatchSide    = 9;
constexpr int    kSwatchGap     = 5;  // px between a swatch and its value
constexpr double kSwatchRound   = 2.0;
constexpr int    kMarkSide      = 15;   // the ring's window, about the pixel
constexpr double kMarkInset     = 2.5;  // the ring inside it
constexpr double kMarkWidth     = 1.5;  // its white, over a dark edge this much wider
constexpr double kMarkEdge      = 2.0;
constexpr int    kMarkEdgeAlpha = 160;
constexpr int    kTitlePx       = 12;
constexpr int    kLightPx       = 13;
constexpr int    kNotePx        = 10;

// --- timing
constexpr int kPollMs = 250;  // the stats and the gizmo's view, the old graph's poll

// The settings' keys of the View menu's toggles
constexpr char kStatsKey[]     = "view/stats";
constexpr char kFunctionsKey[] = "view/statsFunctions";
constexpr char kGizmoKey[]     = "view/gizmo";
constexpr char kGridKey[]      = "view/grid";

QFont monoFont(int px) {
  QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setPixelSize(px);
  return font;
}

int lineHeight(int px) {
  return int(std::ceil(double(px) * kLineSpacing));
}

void paintGlass(QPainter& painter, const QRect& rect) {
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(kGlassLine, 1.0));
  painter.setBrush(kGlass);
  painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), kCorner, kCorner);
}

QColor swatchOf(const glm::vec3& linear) {
  const uint32_t rgb = scene::srgbFromLinear(linear);
  return QColor(int(rgb >> 16) & 0xff, int(rgb >> 8) & 0xff, int(rgb) & 0xff);
}

}  // namespace

// ---- OverlayPanel

OverlayPanel::OverlayPanel(QWidget* owner, bool takesClicks)
    : QWidget(owner,
              Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus
                  | (takesClicks ? Qt::WindowFlags() : Qt::WindowTransparentForInput)) {
  setAttribute(Qt::WA_TranslucentBackground);
  setAttribute(Qt::WA_ShowWithoutActivating);
  setAttribute(Qt::WA_NoSystemBackground);
  if(!takesClicks)
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void OverlayPanel::placeOver(const QWidget& viewport, const QRect& rect, bool shown) {
  const bool visible = shown && viewport.isVisible() && !viewport.window()->isMinimized() && !rect.isEmpty();
  if(!visible) {
    hide();
    return;
  }
  setGeometry(QRect(viewport.mapToGlobal(rect.topLeft()), rect.size()));
  if(!isVisible())
    QWidget::show();
}

// ---- StatsPanel

StatsPanel::StatsPanel(QWidget* owner)
    : OverlayPanel(owner, false) {}

void StatsPanel::setContent(QStringList                         lines,
                            std::vector<double>                 interval,
                            std::vector<double>                 gpu,
                            std::vector<std::array<QString, 3>> table) {
  m_lines    = std::move(lines);
  m_interval = std::move(interval);
  m_gpu      = std::move(gpu);
  m_table    = std::move(table);
  update();
}

QSize StatsPanel::wanted() const {
  const QFontMetrics metrics(monoFont(kFontPx));
  const int          line  = lineHeight(kFontPx);
  int                width = int(kGraphFrames);
  for(const QString& text : m_lines)
    width = std::max(width, metrics.horizontalAdvance(text));
  int tableWidth = 0;
  for(const auto& row : m_table)
    tableWidth = std::max(tableWidth, metrics.horizontalAdvance(row[0]) + 2 * (metrics.horizontalAdvance(kMsColumn) + kTableIndent));
  width             = std::max(width, tableWidth);
  const int caption = m_interval.empty() ? 0 : kGraphGap + line + kGraphHeight;
  const int table   = m_table.empty() ? 0 : kGraphGap + line * int(m_table.size() + 1);
  return {width + 2 * kPadX, line * int(m_lines.size()) + caption + table + 2 * kPadY};
}

void StatsPanel::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  paintGlass(painter, rect());
  const QFont        font = monoFont(kFontPx);
  const QFontMetrics metrics(font);
  painter.setFont(font);
  const int line = lineHeight(kFontPx);
  int       y    = kPadY;
  painter.setPen(kText);
  for(const QString& text : m_lines) {
    painter.drawText(QRect(kPadX, y, width() - 2 * kPadX, line), Qt::AlignLeft | Qt::AlignVCenter, text);
    y += line;
  }
  if(!m_interval.empty()) {
    // the caption: the last frame, the slowest, the GPU's last, and the graph's top
    const double scale   = graphScale(m_interval);
    const double slowest = *std::ranges::max_element(m_interval);
    y += kGraphGap;
    const QString head =
        QStringLiteral("frame %1 ms · slowest %2 · ")
            .arg(QString::fromStdString(formatMs(m_interval.back())), QString::fromStdString(formatMs(slowest)));
    const QString gpu = QStringLiteral("GPU %1 ms").arg(QString::fromStdString(formatMs(m_gpu.empty() ? 0.0 : m_gpu.back())));
    const QString tail = QStringLiteral(" · top %1").arg(QString::fromStdString(formatMs(scale)));
    int           x    = kPadX;
    painter.setPen(kText);
    painter.drawText(QPoint(x, y + metrics.ascent()), head);
    x += metrics.horizontalAdvance(head);
    painter.setPen(kAccent);
    painter.drawText(QPoint(x, y + metrics.ascent()), gpu);
    x += metrics.horizontalAdvance(gpu);
    painter.setPen(kText);
    painter.drawText(QPoint(x, y + metrics.ascent()), tail);
    y += line;
    // bars a frame each from the right, the newest last; the GPU's line; 60 and 30 fps
    const int  top      = y;
    const int  x0       = kPadX + int(kGraphFrames) - int(m_interval.size());
    const auto heightOf = [&](double ms) { return std::min(ms, scale) / scale * double(kGraphHeight); };
    painter.setRenderHint(QPainter::Antialiasing, false);
    for(size_t i = 0; i < m_interval.size(); ++i) {
      const double h = heightOf(m_interval[i]);
      painter.fillRect(QRectF(x0 + int(i), top + kGraphHeight - h, 1.0, h), kMuted);
    }
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    for(size_t i = 0; i < m_gpu.size() && i < m_interval.size(); ++i) {
      const QPointF at(x0 + double(i) + 0.5, top + kGraphHeight - heightOf(m_gpu[i]));
      if(i == 0)
        path.moveTo(at);
      else
        path.lineTo(at);
    }
    painter.setPen(QPen(kAccent, 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);
    painter.setPen(QPen(kWarn, 1.0, Qt::DashLine));
    for(const double ms : {kSixtyFpsMs, kThirtyFpsMs})
      if(ms < scale) {
        const double at = std::round(top + kGraphHeight - heightOf(ms)) + 0.5;
        painter.drawLine(QPointF(kPadX, at), QPointF(kPadX + double(kGraphFrames), at));
      }
    y = top + kGraphHeight;
  }
  if(!m_table.empty()) {
    y += kGraphGap;
    const int column = metrics.horizontalAdvance(kMsColumn) + kTableIndent;
    const int right  = width() - kPadX;
    painter.setPen(kMuted);
    painter.drawText(QRect(right - 2 * column, y, column, line), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("CPU ms"));
    painter.drawText(QRect(right - column, y, column, line), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("GPU ms"));
    y += line;
    painter.setPen(kText);
    for(const auto& row : m_table) {
      painter.drawText(QRect(kPadX, y, right - 2 * column - kPadX, line), Qt::AlignLeft | Qt::AlignVCenter, row[0]);
      painter.drawText(QRect(right - 2 * column, y, column, line), Qt::AlignRight | Qt::AlignVCenter, row[1]);
      painter.drawText(QRect(right - column, y, column, line), Qt::AlignRight | Qt::AlignVCenter, row[2]);
      y += line;
    }
  }
}

// ---- AxisGizmo

AxisGizmo::AxisGizmo(QWidget* owner)
    : OverlayPanel(owner, true) {
  setMouseTracking(true);
  setCursor(Qt::PointingHandCursor);
}

void AxisGizmo::setView(const scene::CameraView& view) {
  if(view == m_view)
    return;
  m_view = view;
  update();
}

std::vector<AxisGizmo::End> AxisGizmo::ends() const {
  // the camera's frame: right, up, and back toward the eye
  const scene::RayFrame ray     = scene::rayFrame(m_view, {}, 1, 1);
  const glm::vec3       right   = glm::normalize(ray.right);
  const glm::vec3       up      = glm::normalize(ray.up);
  const glm::vec3       towards = -glm::normalize(ray.forward);
  std::vector<End>      out;
  for(int axis = 0; axis < 3; ++axis)
    for(const bool positive : {true, false}) {
      glm::vec3 d(0.0f);
      d[axis] = positive ? 1.0f : -1.0f;
      out.push_back({.at       = {glm::dot(d, right), glm::dot(d, up), glm::dot(d, towards)},
                     .axis     = axis,
                     .positive = positive,
                     .view     = kAxisViews[axis][positive ? 0 : 1]});
    }
  std::ranges::sort(out, [](const End& a, const End& b) { return a.at.z < b.at.z; });
  return out;
}

std::optional<AxisGizmo::End> AxisGizmo::endAt(QPointF point) const {
  const double half = double(width()) / 2.0;
  const auto   box  = (point - QPointF(half, half)) / half;  // in the view box, -1 to 1, y down
  auto         all  = ends();
  for(auto it = all.rbegin(); it != all.rend(); ++it) {  // the nearest first
    const QPointF centre(it->at.x * kGizmoReach, -it->at.y * kGizmoReach);
    const double  radius = it->positive ? kPositiveRadius : kNegativeRadius;
    if(QLineF(centre, box).length() <= radius)
      return *it;
  }
  return std::nullopt;
}

void AxisGizmo::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const double half = double(width()) / 2.0;
  painter.translate(half, half);
  painter.scale(half, half);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(kGlassGrey, kGlassGrey, kGlassGrey, m_hover ? kBackHoverAlpha : kBackAlpha));
  painter.drawEllipse(QPointF(0, 0), kGizmoBack, kGizmoBack);
  QFont letters = font();
  letters.setBold(true);
  letters.setPixelSize(kFontPx);
  for(const End& end : ends()) {
    const QPointF at(end.at.x * kGizmoReach, -end.at.y * kGizmoReach);
    QColor        color = kAxisColors[end.axis];
    if(end.at.z < kFarZ)
      color.setAlpha(kFarAlpha);
    const bool hovered = m_hover && *m_hover == end.axis * 2 + (end.positive ? 0 : 1);
    if(end.positive) {
      painter.setPen(QPen(color, kAxisWidth, Qt::SolidLine, Qt::RoundCap));
      painter.drawLine(QPointF(0, 0), at);
      painter.setPen(hovered ? QPen(Qt::white, kRingWidth) : Qt::NoPen);
      painter.setBrush(color);
      painter.drawEllipse(at, kPositiveRadius, kPositiveRadius);
      // its letter, in pixels: the box's scale would blur it
      painter.save();
      painter.resetTransform();
      painter.setFont(letters);
      painter.setPen(kLetterColor);
      const QPointF pixel(half + at.x() * half, half + at.y() * half);
      const double  box = kPositiveRadius * half;
      painter.drawText(QRectF(pixel.x() - box, pixel.y() - box, 2 * box, 2 * box), Qt::AlignCenter,
                       QString(QChar(kAxisNames[end.axis])));
      painter.restore();
    } else {
      painter.setPen(QPen(hovered ? QColor(Qt::white) : color, kRingWidth));
      painter.setBrush(QColor(kGlassGrey, kGlassGrey, kGlassGrey, kHollowAlpha));
      painter.drawEllipse(at, kNegativeRadius, kNegativeRadius);
    }
  }
}

void AxisGizmo::mouseMoveEvent(QMouseEvent* event) {
  const auto         end   = endAt(event->position());
  std::optional<int> hover = end ? std::optional(end->axis * 2 + (end->positive ? 0 : 1)) : std::nullopt;
  if(hover != m_hover) {
    m_hover = hover;
    update();
    static const char* kNames[] = {"Front", "Back", "Right", "Left", "Top", "Bottom", "Three-quarter"};
    if(end)
      QToolTip::showText(event->globalPosition().toPoint(), tr("%1 view").arg(tr(kNames[size_t(end->view)])), this);
    else
      QToolTip::hideText();
  }
}

void AxisGizmo::mousePressEvent(QMouseEvent* event) {
  if(event->button() == Qt::LeftButton)
    if(const auto end = endAt(event->position()))
      emit viewChosen(end->view);
}

void AxisGizmo::leaveEvent(QEvent* /*event*/) {
  m_hover.reset();
  update();
}

// ---- ReadoutCard and its mark

ReadoutCard::ReadoutCard(QWidget* owner)
    : OverlayPanel(owner, true) {}

void ReadoutCard::setContent(QString title, std::optional<Brightness> light, QString note, std::vector<ReadoutRow> rows) {
  m_title = std::move(title);
  m_light = std::move(light);
  m_note  = std::move(note);
  m_rows  = std::move(rows);
  update();
}

QSize ReadoutCard::wanted() const {
  int height = kPadY + lineHeight(kTitlePx);
  if(m_light)
    height += lineHeight(kLightPx) + lineHeight(kNotePx);
  if(!m_rows.empty())
    height += kGraphGap + lineHeight(kFontPx) * int(m_rows.size()) + lineHeight(kNotePx);
  return {kCardWidth, height + kPadY};
}

QRect ReadoutCard::closeButton() const {
  return {width() - kPadX - kCloseSide + kCardInset, kPadY - 1, kCloseSide, kCloseSide};
}

void ReadoutCard::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  paintGlass(painter, rect());
  const int inner = width() - 2 * kPadX;
  int       y     = kPadY;
  QFont     title = font();
  title.setPixelSize(kTitlePx);
  title.setBold(true);
  painter.setFont(title);
  painter.setPen(kText);
  const QRect close = closeButton();
  painter.drawText(QRect(kPadX, y, close.left() - kPadX - kCardInset, lineHeight(kTitlePx)), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(title).elidedText(m_title, Qt::ElideRight, close.left() - kPadX - kCardInset));
  painter.setPen(QPen(kMuted, kCrossWidth));
  const QRectF cross = QRectF(close).adjusted(kCrossInset, kCrossInset, -kCrossInset, -kCrossInset);
  painter.drawLine(cross.topLeft(), cross.bottomRight());
  painter.drawLine(cross.topRight(), cross.bottomLeft());
  y += lineHeight(kTitlePx);
  if(m_light) {
    QFont big = monoFont(kLightPx);
    painter.setFont(big);
    painter.setPen(kText);
    painter.drawText(QRect(kPadX, y, inner, lineHeight(kLightPx)), Qt::AlignLeft | Qt::AlignVCenter,
                     QString::fromStdString(m_light->candelas));
    painter.setFont(monoFont(kFontPx));
    painter.setPen(kMuted);
    painter.drawText(QRect(kPadX, y, inner, lineHeight(kLightPx)), Qt::AlignRight | Qt::AlignVCenter,
                     QString::fromStdString(m_light->stops));
    y += lineHeight(kLightPx);
    painter.setFont(monoFont(kNotePx));
    painter.drawText(QRect(kPadX, y, inner, lineHeight(kNotePx)), Qt::AlignLeft | Qt::AlignVCenter, m_note);
    y += lineHeight(kNotePx);
  }
  if(!m_rows.empty()) {
    y += kGraphGap;
    const QFont mono = monoFont(kFontPx);
    painter.setFont(mono);
    const QFontMetrics metrics(mono);
    for(const ReadoutRow& row : m_rows) {
      const int h = lineHeight(kFontPx);
      painter.setPen(kMuted);
      painter.drawText(QRect(kPadX, y, inner, h), Qt::AlignLeft | Qt::AlignVCenter, QString::fromStdString(row.label));
      painter.setPen(kText);
      const QString value = QString::fromStdString(row.value);
      painter.drawText(QRect(kPadX, y, inner, h), Qt::AlignRight | Qt::AlignVCenter, value);
      if(row.swatch) {
        const int x = width() - kPadX - metrics.horizontalAdvance(value) - kSwatchSide - kSwatchGap;
        painter.setPen(QPen(kGlassLine, 1.0));
        painter.setBrush(swatchOf(*row.swatch));
        painter.drawRoundedRect(QRectF(x, y + (h - kSwatchSide) / 2.0, kSwatchSide, kSwatchSide), kSwatchRound, kSwatchRound);
      }
      y += h;
    }
    painter.setPen(kMuted);
    painter.setFont(monoFont(kNotePx));
    painter.drawText(QRect(kPadX, y, inner, lineHeight(kNotePx)), Qt::AlignLeft | Qt::AlignVCenter,
                     tr("At its first hit, as the paths see it, textures applied"));
  }
}

void ReadoutCard::mousePressEvent(QMouseEvent* event) {
  if(event->button() == Qt::LeftButton && closeButton().contains(event->position().toPoint()))
    emit closed();
}

ReadoutMark::ReadoutMark(QWidget* owner)
    : OverlayPanel(owner, false) {}

void ReadoutMark::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const QRectF ring = QRectF(rect()).adjusted(kMarkInset, kMarkInset, -kMarkInset, -kMarkInset);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(QColor(0, 0, 0, kMarkEdgeAlpha), kMarkWidth + kMarkEdge));
  painter.drawEllipse(ring);
  painter.setPen(QPen(Qt::white, kMarkWidth));
  painter.drawEllipse(ring);
}

// ---- ViewportOverlays

ViewportOverlays::ViewportOverlays(QMainWindow& window, ViewportWidget& viewport, session::Session& session, render::Device& device)
    : QObject(&window)
    , m_window(window)
    , m_viewport(viewport)
    , m_session(session)
    , m_device(device) {
  m_stats = new StatsPanel(&window);
  m_gizmo = new AxisGizmo(&window);
  m_card  = new ReadoutCard(&window);
  m_mark  = new ReadoutMark(&window);
  connect(m_gizmo, &AxisGizmo::viewChosen, this, [this](session::ViewPreset preset) {
    m_session.setView(session::presetView(m_session.document().stage.view, preset));
  });
  connect(m_card, &ReadoutCard::closed, this, [this] {
    m_reading.reset();
    place();
  });
  m_viewport.setClickTaker([this](QPointF point) { return click(point); });
  viewport.installEventFilter(this);
  window.installEventFilter(this);
  connect(&m_timer, &QTimer::timeout, this, &ViewportOverlays::poll);
  m_timer.start(kPollMs);
}

QAction* ViewportOverlays::toggle(QMenu* menu, const QString& text, const char* key, bool fallback, const QString& tip) {
  QAction* action = menu->addAction(text);
  action->setCheckable(true);
  action->setChecked(QSettings().value(key, fallback).toBool());
  action->setToolTip(tip);
  connect(action, &QAction::toggled, this, [this, key](bool on) {
    QSettings().setValue(key, on);
    poll();
    place();
  });
  return action;
}

void ViewportOverlays::addToMenu(QMenu* view) {
  QMenu* views = view->addMenu(tr("Vie&ws"));
  struct Named {
    session::ViewPreset preset;
    const char*         text;
    QKeySequence        keys;
  };
  const Named named[] = {{session::ViewPreset::Front, QT_TR_NOOP("&Front"), QKeySequence(Qt::Key_1)},
                         {session::ViewPreset::Back, QT_TR_NOOP("&Back"), QKeySequence(Qt::CTRL | Qt::Key_1)},
                         {session::ViewPreset::Right, QT_TR_NOOP("&Right"), QKeySequence(Qt::Key_3)},
                         {session::ViewPreset::Left, QT_TR_NOOP("&Left"), QKeySequence(Qt::CTRL | Qt::Key_3)},
                         {session::ViewPreset::Top, QT_TR_NOOP("&Top"), QKeySequence(Qt::Key_7)},
                         {session::ViewPreset::Bottom, QT_TR_NOOP("B&ottom"), QKeySequence(Qt::CTRL | Qt::Key_7)},
                         {session::ViewPreset::ThreeQuarter, QT_TR_NOOP("Three-&quarter"), QKeySequence()}};
  for(const Named& n : named)
    views->addAction(tr(n.text), n.keys, this, [this, preset = n.preset] {
      m_session.setView(session::presetView(m_session.document().stage.view, preset));
    });
  view->addSeparator();
  QAction* grid = m_showGrid = toggle(view, tr("&Grid"), kGridKey, false,
                                      tr("A grid on the floor the scene stands on, a line every 10 cm and every metre, its X axis red and "
                                         "its Z axis blue: over the picture, never in a saved one"));
  grid->setShortcut(QKeySequence(Qt::Key_G));
  connect(grid, &QAction::toggled, this, [this](bool on) { m_viewport.viewport().setGrid(on); });
  m_viewport.viewport().setGrid(grid->isChecked());
  m_showGizmo = toggle(view, tr("A&xis gizmo"), kGizmoKey, true,
                       tr("The world's axes in the viewport's corner; click an axis to look along it"));
  m_showStats = toggle(view, tr("Performance &stats"), kStatsKey, false,
                       tr("Frame rate, the GPU's and the CPU's time, the time a camera move takes to show, GPU memory and a "
                          "graph of the last frames, in the viewport's corner"));
  m_functionTimes = toggle(view, tr("&Function times"), kFunctionsKey, false,
                           tr("The performance stats' table of each pass's CPU and GPU time"));
  m_readout       = view->addAction(tr("&Pixel readout"));
  m_readout->setCheckable(true);
  m_readout->setToolTip(
      tr("A click in the viewport reads that pixel instead of selecting: the surface there, its material as the "
         "path tracer sees it with its textures, and how bright the picture is there, in cd/m² and in stops "
         "from mid grey. It reads again as the still refines"));
  connect(m_readout, &QAction::toggled, this, [this](bool on) {
    if(!on)
      m_reading.reset();
    place();
  });
  view->setToolTipsVisible(true);
  place();
}

bool ViewportOverlays::click(QPointF point) {
  if(!m_readout || !m_readout->isChecked() || m_viewport.width() <= 0 || m_viewport.height() <= 0)
    return false;
  m_reading = Reading{.point = point};
  read({float(point.x()) / float(m_viewport.width()), float(point.y()) / float(m_viewport.height())});
  return true;
}

void ViewportOverlays::readOnceDrawn(glm::vec2 at) {
  m_readWhenDrawn = at;
  if(m_readout)
    m_readout->setChecked(true);
}

void ViewportOverlays::showStatsForRun() {
  if(m_showStats) {
    const QSignalBlocker quiet(m_showStats);  // not kept in the settings: the run's alone
    m_showStats->setChecked(true);
  }
  m_logStats = true;
  place();
}

void ViewportOverlays::showGridForRun() {
  if(!m_showGrid)
    return;
  const QSignalBlocker quiet(m_showGrid);  // not kept in the settings: the run's alone
  m_showGrid->setChecked(true);
  m_viewport.viewport().setGrid(true);
}

void ViewportOverlays::read(glm::vec2 at) {
  if(!m_reading)
    m_reading = Reading{.point = QPointF(at.x * float(m_viewport.width()), at.y * float(m_viewport.height()))};
  const uint64_t asked = ++m_asked;
  m_reading->at        = at;
  m_reading->asked     = asked;
  m_reading->readAt    = m_viewport.viewport().stats().samples;
  showReading();
  place();
  // what the ray meets there, and the light the picture shows there: each back on the render thread,
  // then here
  render::Viewport& viewport = m_viewport.viewport();
  viewport.pick(at, [this, asked](render::Pick pick) {
    QMetaObject::invokeMethod(
        this,
        [this, asked, pick] {
          if(!m_reading || m_reading->asked != asked)
            return;
          m_reading->pick = pick;
          m_reading->surface.reset();
          if(const auto scene = m_viewport.drawnScene(); scene && pick.hit && pick.placement)
            m_reading->surface = render::sampleSurface(*scene, *pick.placement, pick.primitive, pick.barycentrics,
                                                       m_session.document().stage.view.eye);
          showReading();
        },
        Qt::QueuedConnection);
  });
  viewport.capture(
      render::CaptureKind::Linear,
      [this, asked](render::Capture capture) {
        // the light as the develop pass takes it into its tone map, and back through its exposure
        const std::vector<float> exposed = render::linearRgb(capture);
        glm::vec3                light(0.0f);
        if(exposed.size() >= 3) {
          light = glm::vec3(exposed[0], exposed[1], exposed[2]);
        }
        glm::mat3 rows(1.0f);
        for(int r = 0; r < 3; ++r)
          for(int c = 0; c < 3; ++c)
            rows[c][r] = capture.rows[size_t(r)][c];
        const float     det      = glm::determinant(rows);
        const glm::vec3 radiance = std::abs(det) > 0.0f ? glm::inverse(rows) * light : glm::vec3(0.0f);
        const bool      ok       = capture.error.empty() && exposed.size() >= 3;
        QMetaObject::invokeMethod(
            this,
            [this, asked, ok, radiance, exposedLuminance = luminance(light), samples = capture.samples] {
              if(!m_reading || m_reading->asked != asked)
                return;
              m_reading->lit      = ok;
              m_reading->radiance = radiance;
              m_reading->exposed  = exposedLuminance;
              m_reading->samples  = samples;
              showReading();
            },
            Qt::QueuedConnection);
      },
      at);
}

void ViewportOverlays::showReading() {
  if(!m_reading)
    return;
  const Reading& r = *m_reading;
  QString        title;
  if(!r.pick)
    title = tr("Reading…");
  else if(!r.pick->hit)
    title = tr("Nothing: the background");
  else {
    // the surface, then the prop: "Skin · Leyla"
    const doc::Prop* prop  = m_session.document().scene->find(r.pick->prop);
    const auto       drawn = m_viewport.drawnScene();
    QStringList      names;
    if(drawn && r.surface && r.surface->material < drawn->materials.size()
       && !drawn->materials[r.surface->material].name.empty())
      names << QString::fromStdString(drawn->materials[r.surface->material].name);
    if(prop)
      names << QString::fromStdString(prop->name);
    title = names.isEmpty() ? tr("A surface") : names.join(QStringLiteral(" · "));
  }
  std::optional<Brightness> light;
  QString                   note;
  if(r.lit) {
    light = brightness(r.radiance, r.exposed, r.samples, r.samples == 0);
    note  = QString::fromStdString(light->note);
    if(r.pick && r.pick->hit)
      note += tr(" · %1 m away").arg(QString::fromStdString(figures(r.pick->distance)));
  }
  std::vector<ReadoutRow> rows = r.surface ? materialRows(*r.surface) : std::vector<ReadoutRow>{};
  m_card->setContent(title, light, note, rows);
  if(m_logReading && r.pick && r.lit) {
    m_logReading = false;
    LOGI("Pixel readout: %s; %s, %s, %s\n", title.toStdString().c_str(), light->candelas.c_str(), light->stops.c_str(),
         note.toStdString().c_str());
    for(const ReadoutRow& row : rows)
      LOGI("Pixel readout:   %s %s\n", row.label.c_str(), row.value.c_str());
  }
  place();
}

void ViewportOverlays::poll() {
  updateStats();
  m_gizmo->setView(m_session.document().stage.view);
  const render::Viewport::Stats stats = m_viewport.viewport().stats();
  if(m_readWhenDrawn && !m_session.sceneInfo().loading && m_session.sceneInfo().triangles > 0 && stats.samples > 0) {
    m_logReading = true;
    read(*std::exchange(m_readWhenDrawn, std::nullopt));
  }
  // a reading refines with the still: read again as its samples come in
  if(m_reading && m_reading->lit && stats.samples != m_reading->readAt && stats.samples > 0)
    read(m_reading->at);
}

QStringList ViewportOverlays::statsLines() const {
  const render::Viewport::Stats      stats = m_viewport.viewport().stats();
  const render::FrameProfiler::Times times = m_viewport.viewport().profile();
  const session::Session::SceneInfo& scene = m_session.sceneInfo();
  QString                            mode;
  if(stats.denoisedFromWidth > 0)
    mode = tr("moving: DLSS-RR from %1 × %2").arg(stats.denoisedFromWidth).arg(stats.denoisedFromHeight);
  else if(stats.samples < stats.maxSamples)
    mode = tr("refining: %1 of %2 samples").arg(stats.samples).arg(stats.maxSamples);
  else
    mode = stats.stillDenoisedFrom > 0 ? tr("refined, denoised at %1").arg(stats.stillDenoisedFrom) : tr("refined");
  const QString pace = stats.idle ? tr("idle") : tr("%1 fps").arg(stats.frameMs > 0 ? 1000.0 / stats.frameMs : 0.0, 0, 'f', 0);
  QStringList lines;
  lines << tr("%1 · %2 · %3 × %4").arg(mode, pace).arg(stats.width).arg(stats.height);
  const size_t frame = size_t(render::FrameProfiler::Section::Frame);
  QString      timing;
  if(times.seen[frame])
    timing = tr("GPU %1 ms · CPU %2 ms · ")
                 .arg(QString::fromStdString(formatMs(times.gpuMs[frame])), QString::fromStdString(formatMs(times.cpuMs[frame])));
  timing += stats.inputSamples > 0 ?
                tr("input → present %1 ms (last %2)").arg(stats.inputMs, 0, 'f', 0).arg(stats.inputLastMs, 0, 'f', 0) :
                tr("input → present –");
  lines << timing;
  const render::GpuMemory memory = render::gpuMemory(m_device.allocator());
  constexpr double        kGb    = 1024.0 * 1024.0 * 1024.0;
  if(memory.budgetBytes > 0)
    lines << tr("GPU memory %1 / %2 GB").arg(double(memory.usedBytes) / kGb, 0, 'f', 1).arg(double(memory.budgetBytes) / kGb, 0, 'f', 1);
  if(scene.triangles > 0)
    lines << tr("%1 tris · %2 instances · %3 BLAS")
                 .arg(QLocale().toString(qulonglong(scene.triangles)))
                 .arg(scene.instances)
                 .arg(scene.blases);
  return lines;
}

void ViewportOverlays::updateStats() {
  if(!m_showStats || !m_showStats->isChecked())
    return;
  const auto recent = m_viewport.viewport().frameTimes(m_framesSeen);
  if(recent.next < m_framesSeen) {  // a viewport begun again counts anew
    m_interval.clear();
    m_gpu.clear();
  }
  appendFrames(m_interval, recent.interval);
  appendFrames(m_gpu, recent.gpu);
  m_framesSeen = recent.next;
  std::vector<std::array<QString, 3>> table;
  if(m_functionTimes && m_functionTimes->isChecked()) {
    const render::FrameProfiler::Times times = m_viewport.viewport().profile();
    for(size_t s = 1; s < render::FrameProfiler::kSections; ++s)
      if(times.seen[s])
        table.push_back({QString::fromUtf8(render::FrameProfiler::name(render::FrameProfiler::Section(s))),
                         QString::fromStdString(formatMs(times.cpuMs[s])), QString::fromStdString(formatMs(times.gpuMs[s]))});
  }
  m_stats->setContent(statsLines(), m_interval, m_gpu, std::move(table));
  place();
}

void ViewportOverlays::place() {
  const QSize view  = m_viewport.size();
  const bool  shown = !m_unattended;
  const bool  stats = shown && m_showStats && m_showStats->isChecked();
  const QSize panel = m_stats->wanted();
  m_stats->placeOver(m_viewport,
                     QRect(view.width() - kMargin - panel.width(), view.height() - kMargin - panel.height(),
                           panel.width(), panel.height()),
                     stats);
  m_gizmo->placeOver(m_viewport, QRect(view.width() - kMargin - kGizmoSide, kMargin, kGizmoSide, kGizmoSide),
                     shown && m_showGizmo && m_showGizmo->isChecked());
  const bool reading = shown && m_reading && m_readout && m_readout->isChecked();
  if(!reading) {
    m_card->placeOver(m_viewport, {}, false);
    m_mark->placeOver(m_viewport, {}, false);
    return;
  }
  const QPoint point = m_reading->point.toPoint();
  m_mark->placeOver(m_viewport, QRect(point.x() - kMarkSide / 2, point.y() - kMarkSide / 2, kMarkSide, kMarkSide), true);
  const QSize card = m_card->wanted();
  // beside the mark, on its left near the viewport's right edge; within its top and bottom
  const int left = point.x() + kCardGap + card.width() > view.width() ? point.x() - kCardGap - card.width() : point.x() + kCardGap;
  const int top = std::clamp(point.y() + kCardGap, kCardInset, std::max(kCardInset, view.height() - card.height() - kCardInset));
  m_card->placeOver(m_viewport, QRect(std::max(kCardInset, left), top, card.width(), card.height()), true);
}

bool ViewportOverlays::eventFilter(QObject* watched, QEvent* event) {
  switch(event->type()) {
    case QEvent::Close:
      // the window's, before it stops the viewport: what the run's stats came to
      if(watched == &m_window && std::exchange(m_logStats, false)) {
        updateStats();
        for(const QString& line : statsLines())
          LOGI("Stats: %s\n", line.toStdString().c_str());
        const render::FrameProfiler::Times times = m_viewport.viewport().profile();
        for(size_t s = 0; s < render::FrameProfiler::kSections; ++s)
          if(times.seen[s])
            LOGI("Stats:   %s: CPU %s ms, GPU %s ms\n", render::FrameProfiler::name(render::FrameProfiler::Section(s)),
                 formatMs(times.cpuMs[s]).c_str(), formatMs(times.gpuMs[s]).c_str());
        LOGI("Stats: the graph holds %zu frames\n", m_interval.size());
      }
      break;
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::WindowStateChange:
      place();
      break;
    default:
      break;
  }
  return QObject::eventFilter(watched, event);
}

}  // namespace fv::app
