#include "app/planet_map.hpp"

#include "engine/session/session.hpp"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace fv::app {

namespace {

constexpr double kPi     = 3.14159265358979323846;
constexpr double kDegree = kPi / 180.0;
/// A window is drawn again this long after it last changed (a drag's, the wheel's), ms
constexpr int kRedrawDelayMs = 120;
/// The nearest the map comes, metres a pixel
constexpr double kNearestMetres = 5.0;
/// The image is drawn as fine as the screen's pixels, up to this many across (a few hundred milliseconds)
constexpr double kMostImagePixels = 2400.0;
/// The image's least side, pixels
constexpr int kLeastImagePixels = 16;
/// A drag shorter than this, pixels, is a click
constexpr int kClickReach = 3;
/// What the wheel zooms by: the window e^-(this times its turn, eighths of a degree) as tall, a notch's 120
/// some five sixths
constexpr double kWheelZoom = 0.0015;
/// Round the figures: this many kilometres of the planet across the window's height
constexpr double kRoundFiguresKm = 40.0;
/// The window's rows: its own size before the dialog is laid out, pixels
constexpr int kMapWidth  = 1100;
constexpr int kMapHeight = 680;
/// The zoom buttons' step
constexpr double kZoomStep = 0.5;
/// How far outside the map a place may stand and still be drawn, pixels (its circle and name)
constexpr double kPlaceMargin = 10.0;
/// How long a copied latitude and longitude is said, ms
constexpr int kCopiedLifeMs = 2500;

// colours: the grid's and the labels', and each feature kind's (the old map's)
const QColor                        kBackground(0x10, 0x20, 0x2e);
const QColor                        kGrid(255, 255, 255, 41);
const QColor                        kEquator(255, 255, 255, 77);
const QColor                        kGridLabel(255, 255, 255, 140);
const QColor                        kLabelOutline(0, 0, 0, 191);
const QColor                        kSite(0x8a, 0xc6, 0xff);
const QColor                        kNamedPlace(0xff, 0xd5, 0x6a);
const QColor                        kPlace(0xf2, 0xf2, 0xf2);
const std::map<std::string, QColor> kFeatureColours = {
    {"land", QColor(0xd9, 0xc5, 0x8a)}, {"sea", QColor(0x5f, 0xb2, 0xe8)},   {"range", QColor(0xc9, 0xb8, 0xa4)},
    {"peak", QColor(0xf0, 0xe2, 0xcf)}, {"basin", QColor(0x7c, 0xc3, 0xe0)}, {"plain", QColor(0xa8, 0xd0, 0x7a)},
};
/// A region by its amount of places: none, fewer, as elsewhere, more (the old map's)
QColor regionColour(double amount) {
  constexpr double kFew = 0.35;
  return amount < kFew ? QColor(0xff, 0x7a, 0x50) :
         amount < 1.0  ? QColor(0xe0, 0xa3, 0x47) :
         amount > 1.0  ? QColor(0x57, 0xc2, 0x7a) :
                         QColor(0xbd, 0xbd, 0xbd);
}

QString km(double metres) {
  constexpr double kKm = 1000.0, kWhole = 10000.0;
  return metres >= kKm ? QString("%1 km").arg(metres / kKm, 0, 'f', metres >= kWhole ? 0 : 1) :
                         QString("%1 m").arg(std::lround(metres));
}

/// What the map shows over the image, each a button over it
enum Layer : uint8_t { Grid, Features, Regions, Places, Rivers, Roads, kLayers };

}  // namespace

class PlanetMapDialog::Canvas final : public QWidget {
public:
  Canvas(session::Session& session, std::function<void(const QString&)> tell, std::function<void()> moved)
      : m_session(session)
      , m_tell(std::move(tell))
      , m_moved(std::move(moved)) {
    setMouseTracking(true);
    setMinimumSize(kLeastImagePixels * 8, kLeastImagePixels * 8);
    setCursor(Qt::CrossCursor);
    m_redraw.setSingleShot(true);
    m_redraw.setInterval(kRedrawDelayMs);
    connect(&m_redraw, &QTimer::timeout, this, [this] { ask(); });
    m_layers.fill(true);
  }

  bool layer(Layer l) const { return m_layers[l]; }
  void setLayer(Layer l, bool on) {
    m_layers[l] = on;
    if(l == Rivers || l == Roads)
      m_redraw.start();
    update();
  }
  /// The whole planet, once round
  void showWhole() {
    m_window = world::wholePlanet(width(), height());
    changed();
  }
  /// Forty kilometres round the figures
  void showFigures() {
    if(!m_map)
      return;
    m_window = world::viewAround(m_map->site, (kRoundFiguresKm / radiusKm()) / kDegree, width(), height());
    changed();
  }
  void zoomBy(double factor) {
    if(!m_window)
      return;
    m_window = world::zoomAt(*m_window, width(), height(), width() / 2.0, height() / 2.0, factor, least());
    changed();
  }
  /// Another planet: none of the last one's image
  void restart() {
    m_map.reset();
    m_image = QImage();
    m_window.reset();
    resizeEvent(nullptr);
  }
  /// What is under the pointer, as the footer says it
  QString readout() const {
    if(!m_hover || !m_window)
      return tr("Drag to move, the wheel to come nearer; a click copies the latitude and longitude");
    QString text = QString::fromStdString(world::formatLatLon(*m_hover, degreesAPixel()));
    if(m_map) {
      QStringList in;
      for(const world::MapMarks::Region& r : m_map->marks.regions)
        if(world::distanceFromLineKm(*m_hover, r.from, r.to, radiusKm()) < r.widthKm)
          in << (r.name.empty() ? tr("a region") : QString::fromStdString(r.name));
      if(!in.isEmpty())
        text += tr(" · in %1").arg(in.join(", "));
    }
    return text;
  }
  QString scale() const { return tr("%1 a pixel").arg(km(degreesAPixel() * kDegree * radiusKm() * 1000.0)); }
  double  radiusKm() const {
    if(m_map && m_map->radiusKm > 0.0)
      return m_map->radiusKm;
    return std::max(m_session.document().stage.backdrop.radiusKm, 1e-3);
  }
  QString error() const { return m_error; }

protected:
  void resizeEvent(QResizeEvent*) override {
    if(width() <= 0 || height() <= 0)
      return;
    m_window = m_window ? world::viewAround(world::centreOf(*m_window), m_window->north - m_window->south, width(), height()) :
                          world::wholePlanet(width(), height());
    changed();
  }

  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.fillRect(rect(), kBackground);
    if(!m_window)
      return;
    const world::MapWindow& v = *m_window;
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    // the last image, where its window lies in this one
    if(!m_image.isNull() && m_imageWindow) {
      const world::MapWindow& s     = *m_imageWindow;
      const double            span  = v.east - v.west;
      const double            tall  = v.north - v.south;
      const double            shift = 360.0 * std::round((v.west + v.east - s.west - s.east) / 720.0);
      const QRectF            to(((s.west + shift - v.west) / span) * width(), ((v.north - s.north) / tall) * height(),
                                 ((s.east - s.west) / span) * width(), ((s.north - s.south) / tall) * height());
      p.drawImage(to, m_image);
    } else {
      p.setPen(kGridLabel);
      p.drawText(rect(), Qt::AlignCenter, m_error.isEmpty() ? tr("Drawing the map…") : m_error);
    }
    const double tall = v.north - v.south;
    const auto   px   = [&](glm::dvec2 at, int turn) {
      return QPointF(((at.y + 360.0 * turn - v.west) / (v.east - v.west)) * width(), ((v.north - at.x) / tall) * height());
    };
    const auto nearestTurn = [&](double lon) { return int(std::lround(((v.west + v.east) / 2.0 - lon) / 360.0)); };
    const auto at          = [&](glm::dvec2 ll) { return px(ll, nearestTurn(ll.y)); };
    const auto label       = [&](QPointF where, const QString& text, const QColor& colour, bool centred) {
      QFont font = p.font();
      font.setBold(true);
      p.setFont(font);
      const QRectF  box  = p.fontMetrics().boundingRect(text);
      const QPointF from = centred ? where - QPointF(box.width() / 2.0, 0.0) : where;
      QPainterPath  path;
      path.addText(from, font, text);
      p.strokePath(path, QPen(kLabelOutline, 3.0));
      p.fillPath(path, colour);
    };
    // a ring's paths, once a turn either side where it reaches into the window
    const auto ringPaths = [&](const std::vector<glm::dvec2>& ring) {
      std::vector<QPainterPath> out;
      if(ring.size() < 3)
        return out;
      double lo = ring[0].y, hi = ring[0].y;
      for(const glm::dvec2& r : ring) {
        lo = std::min(lo, r.y);
        hi = std::max(hi, r.y);
      }
      for(int turn = -1; turn <= 1; turn++)
        if(hi + 360.0 * turn >= v.west && lo + 360.0 * turn <= v.east) {
          QPainterPath path(px(ring[0], turn));
          for(size_t k = 1; k < ring.size(); k++)
            path.lineTo(px(ring[k], turn));
          path.closeSubpath();
          out.push_back(path);
        }
      return out;
    };
    const auto midOf = [](glm::dvec2 a, glm::dvec2 b) {
      const double lon = b.y + 360.0 * std::round((a.y - b.y) / 360.0);
      return glm::dvec2((a.x + b.x) / 2.0, (a.y + lon) / 2.0);
    };

    if(m_layers[Grid]) {
      const double step    = world::gridStep(tall);
      const double lonStep = world::gridStep(((v.east - v.west) * height()) / std::max(width(), 1));
      for(double l = std::ceil(v.south / step) * step; l <= v.north + 1e-9; l += step) {
        const double y = ((v.north - l) / tall) * height();
        p.setPen(QPen(std::abs(l) < 1e-9 ? kEquator : kGrid, 1.0));
        p.drawLine(QPointF(0, y), QPointF(width(), y));
        p.setPen(kGridLabel);
        p.drawText(QPointF(4, y - 3), QString("%1°").arg(l, 0, 'g', 6));
      }
      for(double l = std::ceil(v.west / lonStep) * lonStep; l <= v.east + 1e-9; l += lonStep) {
        const double x = ((l - v.west) / (v.east - v.west)) * width();
        p.setPen(QPen(kGrid, 1.0));
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
        p.setPen(kGridLabel);
        p.drawText(QPointF(x + 3, 12), QString("%1°").arg(world::wrapLongitude(l), 0, 'g', 6));
      }
    }
    if(m_map) {
      const world::MapMarks& marks = m_map->marks;
      if(m_layers[Features])
        for(const world::MapMarks::Feature& f : marks.features) {
          const auto   found  = kFeatureColours.find(f.kind);
          const QColor colour = found == kFeatureColours.end() ? QColor(0xcc, 0xcc, 0xcc) : found->second;
          QPen         pen(colour, 1.2);
          pen.setDashPattern({5.0, 4.0});
          p.setPen(pen);
          p.setBrush(Qt::NoBrush);
          for(const QPainterPath& path : ringPaths(world::outline(f.from, f.to, f.widthKm, radiusKm())))
            p.drawPath(path);
          label(at(midOf(f.from, f.to)), QString::fromStdString(f.name.empty() ? f.kind : f.name), colour, true);
        }
      if(m_layers[Regions])
        for(const world::MapMarks::Region& r : marks.regions) {
          const QColor colour = regionColour(r.amount);
          QColor       fill   = colour;
          fill.setAlphaF(0.1f);
          p.setPen(QPen(colour, 1.6));
          p.setBrush(fill);
          for(const QPainterPath& path : ringPaths(world::outline(r.from, r.to, r.widthKm, radiusKm())))
            p.drawPath(path);
          label(at(midOf(r.from, r.to)) + QPointF(0, 14),
                QString("%1 ×%2").arg(r.name.empty() ? tr("a region") : QString::fromStdString(r.name)).arg(r.amount),
                colour, true);
        }
      if(m_layers[Places])
        for(const world::MapMarks::Place& place : marks.places) {
          const QPointF q = at(place.at);
          if(q.x() < -kPlaceMargin || q.x() > width() + kPlaceMargin || q.y() < -kPlaceMargin || q.y() > height() + kPlaceMargin)
            continue;
          p.setPen(QPen(QColor(0, 0, 0, 179), 1.0));
          p.setBrush(place.name.empty() ? kPlace : kNamedPlace);
          p.drawEllipse(q, place.name.empty() ? 2.5 : 4.0, place.name.empty() ? 2.5 : 4.0);
          if(!place.name.empty())
            label(q + QPointF(7, 4), QString::fromStdString(place.name), Qt::white, false);
        }
      // where the figures stand
      const QPointF s = at(m_map->site);
      p.setPen(QPen(kSite, 2.0));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(s, 7.0, 7.0);
      for(const QPointF d : {QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1)})
        p.drawLine(s + d * 11.0, s + d * 16.0);
      label(s + QPointF(12, -9), tr("The figures"), Qt::white, false);
    }
  }

  void mousePressEvent(QMouseEvent* e) override {
    if(e->button() != Qt::LeftButton || !m_window)
      return;
    m_drag = Drag{.from = e->position(), .window = *m_window};
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    if(!m_window)
      return;
    m_hover = world::latLonAt(*m_window, width(), height(), e->position().x(), e->position().y());
    if(m_drag) {
      const QPointF d = e->position() - m_drag->from;
      if(std::abs(d.x()) + std::abs(d.y()) > kClickReach)
        m_drag->moved = true;
      if(m_drag->moved) {
        m_window = world::panBy(m_drag->window, width(), height(), d.x(), d.y());
        changed();
        return;
      }
    }
    m_moved();
  }
  void mouseReleaseEvent(QMouseEvent* e) override {
    if(!m_drag || !m_window)
      return;
    const bool moved = m_drag->moved;
    m_drag.reset();
    if(moved) {
      m_window = world::square(*m_window, width(), height());
      changed();
      return;
    }
    const QString text = QString::fromStdString(world::formatLatLon(
        world::latLonAt(*m_window, width(), height(), e->position().x(), e->position().y()), degreesAPixel()));
    QApplication::clipboard()->setText(text);
    m_tell(tr("Copied %1: a planet file's place").arg(text));
  }
  void leaveEvent(QEvent*) override {
    m_hover.reset();
    m_moved();
  }
  void wheelEvent(QWheelEvent* e) override {
    if(!m_window)
      return;
    m_window = world::zoomAt(*m_window, width(), height(), e->position().x(), e->position().y(),
                             std::exp(-double(e->angleDelta().y()) * kWheelZoom), least());
    changed();
    e->accept();
  }

private:
  struct Drag {
    QPointF          from;
    world::MapWindow window;
    bool             moved = false;
  };

  /// The nearest the window comes: kNearestMetres a pixel, in degrees tall
  double least() const {
    return height() > 0 ? ((kNearestMetres * height() / (radiusKm() * 1000.0)) / kDegree) : world::kLeastWindow;
  }
  double degreesAPixel() const {
    return m_window && height() > 0 ? (m_window->north - m_window->south) / height() : 1.0;
  }
  /// The window changed: shown at once over the last image, drawn again a moment after it stops
  void changed() {
    update();
    m_moved();
    m_redraw.start();
  }
  /// Has the session draw the window, as fine as the screen's pixels
  void ask() {
    if(!m_window || width() <= 0 || height() <= 0)
      return;
    const double           scale = std::min(devicePixelRatioF(), kMostImagePixels / width());
    world::ChartView       view{.west   = m_window->west,
                                .east   = m_window->east,
                                .south  = m_window->south,
                                .north  = m_window->north,
                                .width  = std::max(kLeastImagePixels, int(std::lround(width() * scale))),
                                .height = std::max(kLeastImagePixels, int(std::lround(height() * scale))),
                                .rivers = m_layers[Rivers],
                                .roads  = m_layers[Roads]};
    const world::MapWindow asked = *m_window;
    QPointer<Canvas>       alive(this);
    m_session.drawPlanetMap(view, [alive, asked](world::PlanetMap map) {
      if(!alive)
        return;
      if(!map.error.empty()) {
        alive->m_error = QString::fromStdString(map.error);
        alive->update();
        return;
      }
      QImage image(map.view.width, map.view.height, QImage::Format_RGB888);
      for(int row = 0; row < map.view.height; row++)
        std::copy_n(map.rgb.data() + size_t(row) * size_t(map.view.width) * 3, size_t(map.view.width) * 3, image.scanLine(row));
      alive->m_image       = std::move(image);
      alive->m_imageWindow = asked;
      alive->m_error.clear();
      alive->m_map = std::move(map);
      alive->m_map->rgb.clear();  // (the image holds it)
      alive->update();
      alive->m_moved();
    });
  }

  session::Session&                   m_session;
  std::function<void(const QString&)> m_tell;
  std::function<void()>               m_moved;
  QTimer                              m_redraw;
  std::optional<world::MapWindow>     m_window;
  QImage                              m_image;
  std::optional<world::MapWindow>     m_imageWindow;  // the window the image is of
  std::optional<world::PlanetMap>     m_map;          // its marks, its site and radius
  QString                             m_error;
  std::array<bool, kLayers>           m_layers{};
  std::optional<glm::dvec2>           m_hover;
  std::optional<Drag>                 m_drag;
};

PlanetMapDialog::PlanetMapDialog(session::Session& session, std::function<void(const QString&)> tell, QWidget* parent)
    : QDialog(parent)
    , m_session(session) {
  setWindowTitle(tr("Planet map"));
  auto* column = new QVBoxLayout(this);
  auto* header = new QHBoxLayout;
  m_title      = new QLabel;
  header->addWidget(m_title);
  header->addStretch(1);
  m_readout = new QLabel;
  m_scale   = new QLabel;
  m_canvas  = new Canvas(session, std::move(tell), [this] {
    m_readout->setText(m_canvas->readout());
    m_scale->setText(m_canvas->scale());
    const session::Session::PlanetInfo info = m_session.planet();
    m_title->setText(tr("<b>%1</b> · %2 km in radius")
                         .arg(info.name.empty() ? tr("Seed %1").arg(m_session.document().stage.backdrop.seed) :
                                                  QString::fromStdString(info.name))
                         .arg(m_canvas->radiusKm(), 0, 'g', 4));
  });
  m_canvas->resize(kMapWidth, kMapHeight);
  // what the map shows over the image
  static constexpr std::array<std::pair<const char*, const char*>, kLayers> kLayerNames = {{
      {"Grid", "Lines of latitude and longitude"},
      {"Features", "What the planet file puts on its land: land, seas, ranges, peaks, basins, plains, each as far as it reaches"},
      {"Regions", "Where the planet file says people lived more or less: green more, orange fewer, red none"},
      {"Places", "The places the planet file names, by name"},
      {"Rivers", "Rivers, drawn a pixel wide at the least"},
      {"Roads", "Roads and tracks, drawn a pixel wide at the least: what people left on it"},
  }};
  for(int l = 0; l < kLayers; l++) {
    auto* button = new QToolButton;
    button->setText(tr(kLayerNames[size_t(l)].first));
    button->setToolTip(tr(kLayerNames[size_t(l)].second));
    button->setCheckable(true);
    button->setChecked(true);
    connect(button, &QToolButton::toggled, this, [this, l](bool on) { m_canvas->setLayer(Layer(l), on); });
    header->addWidget(button);
  }
  column->addLayout(header);
  column->addWidget(m_canvas, 1);
  auto* footer = new QHBoxLayout;
  auto* whole  = new QPushButton(tr("Whole planet"));
  whole->setToolTip(tr("The whole planet, once round"));
  connect(whole, &QPushButton::clicked, this, [this] { m_canvas->showWhole(); });
  auto* figures = new QPushButton(tr("Round the figures"));
  figures->setToolTip(tr("Forty kilometres round where the figures stand"));
  connect(figures, &QPushButton::clicked, this, [this] { m_canvas->showFigures(); });
  auto* nearer = new QToolButton;
  nearer->setText("+");
  nearer->setToolTip(tr("Nearer"));
  connect(nearer, &QToolButton::clicked, this, [this] { m_canvas->zoomBy(kZoomStep); });
  auto* further = new QToolButton;
  further->setText("−");
  further->setToolTip(tr("Further"));
  connect(further, &QToolButton::clicked, this, [this] { m_canvas->zoomBy(1.0 / kZoomStep); });
  footer->addWidget(whole);
  footer->addWidget(figures);
  footer->addWidget(nearer);
  footer->addWidget(further);
  footer->addStretch(1);
  footer->addWidget(m_readout);
  footer->addWidget(m_scale);
  column->addLayout(footer);
  resize(kMapWidth, kMapHeight);
}

void PlanetMapDialog::planetChanged() {
  m_canvas->restart();
}

}  // namespace fv::app
