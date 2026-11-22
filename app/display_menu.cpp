#include "app/display_menu.hpp"

#include "app/viewport_widget.hpp"
#include "engine/doc/document.hpp"
#include "engine/render/device.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QActionGroup>
#include <QEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace fv::app {

namespace {
using render::DisplayMode;

constexpr char kDisplayKey[] = "view/display";              // the settings' key of the mode chosen (its displayKey)
constexpr char kFoldedKey[]  = "view/displayLegendFolded";  // and whether its legend is folded to its title
// --- the legend's panel
constexpr int    kLegendWidth  = 260;    // px: the old Display menu's width
constexpr int    kTitlePx      = 11;     // px, its title's text
constexpr int    kTextPx       = 10;     // px, its labels' (the old menu's legend's 10 px)
constexpr int    kBarHeight    = 10;     // px, a ramp's or a band's swatch (the old .ramp i)
constexpr int    kGap          = 4;      // px between its rows
constexpr int    kTableShare   = 44;     // px, Time's table's share column
constexpr int    kTableCost    = 48;     // and its cost column
constexpr double kSwatchCorner = 2.0;    // px, a swatch's corners (the old 2 px radius)
constexpr double kPercent      = 100.0;  // a share as Time's breakdown shows it
// The fold's mark at the title's right: open, and folded
const QString kOpenMark   = QStringLiteral("▾");
const QString kFoldedMark = QStringLiteral("▸");

// A mode's menu entry: its label, and what it shows (the old Display menu's titles)
struct ModeEntry {
  DisplayMode mode;
  const char* label;
  const char* tip;
};
const ModeEntry kEntries[] = {
    {DisplayMode::Shaded, QT_TRANSLATE_NOOP("DisplayMenu", "&Shaded"), QT_TRANSLATE_NOOP("DisplayMenu", "Materials, lights and shadows")},
    {DisplayMode::Clay, QT_TRANSLATE_NOOP("DisplayMenu", "&Clay"),
     QT_TRANSLATE_NOOP("DisplayMenu", "One neutral material, to judge shape and pose")},
    {DisplayMode::Wire, QT_TRANSLATE_NOOP("DisplayMenu", "&Wire"),
     QT_TRANSLATE_NOOP("DisplayMenu", "The picture with its polygons' edges over it in red")},
    {DisplayMode::Normals, QT_TRANSLATE_NOOP("DisplayMenu", "&Normals"),
     QT_TRANSLATE_NOOP("DisplayMenu", "Surface normals as colours, their normal and detail maps with them")},
    {DisplayMode::Exposure, QT_TRANSLATE_NOOP("DisplayMenu", "&Exposure"),
     QT_TRANSLATE_NOOP("DisplayMenu",
                       "The picture in false colour: a band for each stop of exposure around middle grey, and "
                       "what it clips or crushes in colours of their own, to read which lights blow out "
                       "and where a face sits")},
    {DisplayMode::Material, QT_TRANSLATE_NOOP("DisplayMenu", "&Material"),
     QT_TRANSLATE_NOOP("DisplayMenu",
                       "A colour for each material: which surface each pixel is, an eye's moisture from its "
                       "cornea, one garment layer from the next")},
    {DisplayMode::Object, QT_TRANSLATE_NOOP("DisplayMenu", "&Object"),
     QT_TRANSLATE_NOOP("DisplayMenu", "A colour for each part of each prop: a figure's body, each garment, the hair")},
    {DisplayMode::Density, QT_TRANSLATE_NOOP("DisplayMenu", "&Density"),
     QT_TRANSLATE_NOOP("DisplayMenu",
                       "How large the mesh's triangles are, from half a millimetre (violet) to half a metre "
                       "(yellow): where an item came in with less detail, or a mesh is cut finer than it shows")},
    {DisplayMode::Facing, QT_TRANSLATE_NOOP("DisplayMenu", "&Facing"),
     QT_TRANSLATE_NOOP("DisplayMenu",
                       "In magenta, where a surface's shading normal (with its normal and detail maps) turns "
                       "away from you though the surface faces you: dark specks and odd highlights come "
                       "from there")},
    {DisplayMode::Time, QT_TRANSLATE_NOOP("DisplayMenu", "&Time"),
     QT_TRANSLATE_NOOP("DisplayMenu",
                       "How long each pixel took the GPU against the frame's average, from an eighth "
                       "(violet) to eight times (yellow), and in the legend what took most of the frame: "
                       "where to look first when a scene is slow. Each pixel is timed by the GPU's clock, so "
                       "a cheap one that ran beside dear ones reads dearer, in blocks")},
    {DisplayMode::Samples, QT_TRANSLATE_NOOP("DisplayMenu", "Sam&ples"),
     QT_TRANSLATE_NOOP("DisplayMenu",
                       "On a refining still, how many samples each pixel needs before its noise settles under "
                       "Keep detail's threshold, from the fewest Keep detail trusts (violet) to the still's cap "
                       "(yellow): where the denoiser's image is shown, and where the samples' own. The moving "
                       "view shows the picture")},
};

QString nameOf(DisplayMode mode) {
  const std::string_view name = render::displayName(mode);
  return QString::fromUtf8(name.data(), qsizetype(name.size()));
}
}  // namespace


// ---- DisplayLegend

DisplayLegend::DisplayLegend(QWidget* owner)
    : OverlayPanel(owner, true) {
  setMouseTracking(true);  // its parts' hover texts
}

void DisplayLegend::setContent(QString title, DisplayLegendContent content, bool folded) {
  m_title   = std::move(title);
  m_content = std::move(content);
  m_folded  = folded;
  update();
}

QRect DisplayLegend::titleLine() const {
  return {kPadX, kPadY, kLegendWidth - 2 * kPadX, textLine(kTitlePx)};
}

QSize DisplayLegend::wanted() const {
  const int text  = textLine(kTextPx);
  int       lines = textLine(kTitlePx);
  if(m_folded && folds())
    return {kLegendWidth, lines + 2 * kPadY};
  if(!m_content.ramp.empty())
    lines += kGap + kBarHeight + text;
  if(!m_content.bands.empty())
    lines += kGap + kBarHeight + text;
  if(!m_content.note.isEmpty()) {
    const QFontMetrics metrics(textFont(kTextPx));
    const int          width = kLegendWidth - 2 * kPadX - (m_content.noteSwatch ? kBarHeight + kGap : 0);
    lines += kGap + metrics.boundingRect(QRect(0, 0, width, 0), Qt::TextWordWrap, m_content.note).height();
  }
  if(!m_content.table.empty())
    lines += kGap + text * int(m_content.table.size());
  return {kLegendWidth, lines + 2 * kPadY};
}

void DisplayLegend::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  paintPanel(painter, rect());
  m_tips.clear();
  const int width = kLegendWidth - 2 * kPadX;
  int       y     = kPadY;
  // the title, and the fold's mark at its right
  const QRect        title = titleLine();
  const QFont        big   = textFont(kTitlePx);
  const QFontMetrics bigMetrics(big);
  const int          mark = folds() ? bigMetrics.horizontalAdvance(kOpenMark) + kGap : 0;
  painter.setFont(big);
  painter.setPen(textColor());
  painter.drawText(title.adjusted(0, 0, -mark, 0), Qt::AlignLeft | Qt::AlignVCenter,
                   bigMetrics.elidedText(m_title, Qt::ElideRight, title.width() - mark));
  if(folds()) {
    painter.setPen(mutedColor());
    painter.drawText(title, Qt::AlignRight | Qt::AlignVCenter, m_folded ? kFoldedMark : kOpenMark);
    m_tips.emplace_back(title, m_folded ? tr("Show the legend") : tr("Fold the legend to this line"));
  }
  y += textLine(kTitlePx);
  if(m_folded && folds())
    return;
  const QFont        small = textFont(kTextPx);
  const QFontMetrics smallMetrics(small);
  const int          line = textLine(kTextPx);
  painter.setFont(small);
  painter.setPen(Qt::NoPen);
  // a ramp, its labels spread under it, the first at its left and the last at its right
  if(!m_content.ramp.empty()) {
    y += kGap;
    m_tips.emplace_back(QRect(kPadX, y, width, kBarHeight + line), m_content.rampTip);
    const double step = double(width) / double(m_content.ramp.size());
    for(size_t i = 0; i < m_content.ramp.size(); ++i) {
      painter.setBrush(m_content.ramp[i]);
      painter.drawRect(QRectF(kPadX + step * double(i), y, step + 1.0, kBarHeight));
    }
    y += kBarHeight;
    painter.setPen(mutedColor());
    const size_t labels = m_content.rampLabels.size();
    for(size_t i = 0; i < labels; ++i) {
      const Qt::Alignment align = i == 0 ? Qt::AlignLeft : i + 1 == labels ? Qt::AlignRight : Qt::AlignHCenter;
      const double        at    = labels > 1 ? double(width) * double(i) / double(labels - 1) : 0.0;
      const QRectF        box =
          i == 0 || i + 1 == labels ? QRectF(kPadX, y, width, line) : QRectF(kPadX + at - width / 2.0, y, width, line);
      painter.drawText(box, align | Qt::AlignVCenter, m_content.rampLabels[i]);
    }
    painter.setPen(Qt::NoPen);
    y += line;
  }
  // a row of bands, each its label under it
  if(!m_content.bands.empty()) {
    y += kGap;
    const double cell = double(width) / double(m_content.bands.size());
    for(size_t i = 0; i < m_content.bands.size(); ++i) {
      const LegendBand& band = m_content.bands[i];
      const double      x    = kPadX + cell * double(i);
      painter.setPen(Qt::NoPen);
      painter.setBrush(band.color);
      painter.drawRoundedRect(QRectF(x + 1.0, y, cell - 2.0, kBarHeight), kSwatchCorner, kSwatchCorner);
      painter.setPen(mutedColor());
      painter.drawText(QRectF(x, y + kBarHeight, cell, line), Qt::AlignHCenter | Qt::AlignVCenter, band.label);
      m_tips.emplace_back(QRectF(x, y, cell, kBarHeight + line).toAlignedRect(), band.tip);
    }
    painter.setPen(Qt::NoPen);
    y += kBarHeight + line;
  }
  // a note, a swatch before it
  if(!m_content.note.isEmpty()) {
    y += kGap;
    int x = kPadX;
    if(m_content.noteSwatch) {
      painter.setBrush(*m_content.noteSwatch);
      painter.drawRoundedRect(QRectF(x, y + (line - kBarHeight) / 2.0, kBarHeight, kBarHeight), kSwatchCorner, kSwatchCorner);
      x += kBarHeight + kGap;
    }
    painter.setPen(mutedColor());
    const QRect box = painter.boundingRect(QRect(x, y, kPadX + width - x, 0), Qt::TextWordWrap, m_content.note);
    painter.drawText(QRect(x, y, kPadX + width - x, box.height()), Qt::TextWordWrap, m_content.note);
    y += box.height();
  }
  // Time's breakdown: what, its share, its cost; the whole of what on hover, where it is cut short
  if(!m_content.table.empty()) {
    y += kGap;
    const int what = width - kTableShare - kTableCost;
    for(const LegendRow& row : m_content.table) {
      const QRect name(kPadX, y, what, line);
      const QRect share(kPadX + what, y, kTableShare, line);
      const QRect cost(kPadX + what + kTableShare, y, kTableCost, line);
      painter.setPen(textColor());
      painter.drawText(name, Qt::AlignLeft | Qt::AlignVCenter, smallMetrics.elidedText(row.what, Qt::ElideRight, what));
      painter.drawText(share, Qt::AlignRight | Qt::AlignVCenter, row.share);
      painter.setPen(mutedColor());
      painter.drawText(cost, Qt::AlignRight | Qt::AlignVCenter, row.cost);
      m_tips.emplace_back(name, row.what);
      m_tips.emplace_back(share, timeShareTip());
      m_tips.emplace_back(cost, timeCostTip());
      y += line;
    }
  }
}

QString DisplayLegend::tipAt(QPoint point) const {
  for(const auto& [area, tip] : m_tips)
    if(area.contains(point))
      return tip;
  return {};
}

void DisplayLegend::mouseMoveEvent(QMouseEvent* event) {
  const QPoint at = event->position().toPoint();
  setCursor(folds() && titleLine().contains(at) ? Qt::PointingHandCursor : Qt::ArrowCursor);
  QString tip = tipAt(at);
  if(tip == m_tipShown)
    return;
  m_tipShown = std::move(tip);
  if(m_tipShown.isEmpty())
    QToolTip::hideText();
  else
    QToolTip::showText(event->globalPosition().toPoint(), m_tipShown, this);
}

void DisplayLegend::mousePressEvent(QMouseEvent* event) {
  if(event->button() != Qt::LeftButton || !folds() || !titleLine().contains(event->position().toPoint()))
    return;
  QToolTip::hideText();
  m_tipShown.clear();  // the title's says otherwise now: shown again as the pointer moves
  emit foldClicked();
}

void DisplayLegend::leaveEvent(QEvent* /*event*/) {
  m_tipShown.clear();
  QToolTip::hideText();
}

// ---- DisplayMenu

DisplayMenu::DisplayMenu(QMainWindow&                            window,
                         ViewportWidget&                         viewport,
                         session::Session&                       session,
                         const render::Device&                   device,
                         const ViewportOverlays&                 overlays,
                         std::function<render::RenderSettings()> settings)
    : QObject(&window)
    , m_window(window)
    , m_viewport(viewport)
    , m_session(session)
    , m_device(device)
    , m_overlays(overlays)
    , m_settings(std::move(settings)) {
  m_legend = new DisplayLegend(&window);
  window.installEventFilter(this);
  viewport.installEventFilter(this);
  connect(&m_timer, &QTimer::timeout, this, &DisplayMenu::refresh);
  m_timer.start(OverlayPanel::kPollMs);
  // the mode chosen last, drawn from the first frame on, and its legend as it was left
  const QSettings saved;
  if(const std::optional<DisplayMode> mode = render::displayModeOf(saved.value(kDisplayKey).toString().toStdString()))
    m_mode = *mode;
  if(m_mode == DisplayMode::Time && !m_device.shaderClock())
    m_mode = DisplayMode::Shaded;
  m_folded = saved.value(kFoldedKey, false).toBool();
  connect(m_legend, &DisplayLegend::foldClicked, this, [this] {
    m_folded = !m_folded;
    if(!m_unattended)
      QSettings().setValue(kFoldedKey, m_folded);
    refresh();
  });
  m_viewport.viewport().setDisplay(m_mode);
}

void DisplayMenu::addToMenu(QMenu* view) {
  QMenu* menu  = view->addMenu(tr("&Display"));
  auto*  group = new QActionGroup(menu);
  m_actions.assign(render::kDisplayModes.size(), nullptr);
  for(const ModeEntry& entry : kEntries) {
    // the views that check the scene, a group of their own (the old menu's second row)
    if(entry.mode == DisplayMode::Material)
      menu->addSeparator();
    QAction* action = menu->addAction(tr(entry.label));
    action->setCheckable(true);
    action->setToolTip(tr(entry.tip));
    group->addAction(action);
    if(entry.mode == DisplayMode::Time && !m_device.shaderClock()) {
      action->setEnabled(false);
      action->setToolTip(tr("This GPU's driver has no shader clock (VK_KHR_shader_clock), so there is no Time view"));
    }
    connect(action, &QAction::triggered, this, [this, mode = entry.mode] { choose(mode, false); });
    m_actions[size_t(entry.mode)] = action;
  }
  menu->setToolTipsVisible(true);
  if(QAction* chosen = m_actions[size_t(m_mode)])
    chosen->setChecked(true);
  refresh();
}

void DisplayMenu::choose(DisplayMode mode, bool forRun) {
  m_mode = mode;
  if(!forRun) {
    const std::string_view key = render::displayKey(mode);
    QSettings().setValue(kDisplayKey, QString::fromUtf8(key.data(), qsizetype(key.size())));
  }
  if(QAction* action = size_t(mode) < m_actions.size() ? m_actions[size_t(mode)] : nullptr) {
    const QSignalBlocker quiet(action);
    action->setChecked(true);
  }
  // sent though it may be the mode on: Time chosen again after its pipeline failed is made again
  m_viewport.viewport().setDisplay(mode);
  refresh();
}

void DisplayMenu::showForRun(DisplayMode mode) {
  if(mode == DisplayMode::Time && !m_device.shaderClock()) {
    LOGW("Display: this GPU has no shader clock, so there is no Time view\n");
    return;
  }
  choose(mode, true);
  m_logDrawn  = true;
  m_logLegend = true;
}

void DisplayMenu::setUnattended(bool unattended) {
  m_unattended = unattended;
  if(unattended) {
    choose(DisplayMode::Shaded, true);  // a run draws the picture unless it asks otherwise (showForRun)
    m_folded = false;                   // and its legend whole, as it logs it
  }
  refresh();
}

void DisplayMenu::refresh() {
  const render::Viewport::Stats stats = m_viewport.viewport().stats();
  if(m_logDrawn && stats.display == m_mode && stats.frames > 0) {
    m_logDrawn = false;
    LOGI("Display: %s is drawn\n", nameOf(m_mode).toStdString().c_str());
  }
  // every mode but the picture is named, so one kept from the last run is never a surprise
  const bool shown = !m_unattended && m_mode != DisplayMode::Shaded;
  m_legend->setContent(tr("Display › %1").arg(nameOf(m_mode)), legendOf(m_mode, stats), m_folded);
  constexpr int margin = OverlayPanel::kMargin;
  const QSize   view   = m_viewport.size();
  const QSize   panel  = m_legend->wanted();
  QRect         place(margin, view.height() - margin - panel.height(), panel.width(), panel.height());
  // above the stats panel where the two would meet: a narrow viewport's bottom corners
  const QRect statsPanel = m_overlays.statsArea();
  if(!statsPanel.isEmpty() && place.intersects(statsPanel.adjusted(-margin, -margin, margin, margin)))
    place.moveTop(std::max(margin, statsPanel.top() - margin - panel.height()));
  m_legend->placeOver(m_viewport, place, shown);
}

DisplayLegendContent DisplayMenu::legendOf(DisplayMode mode, const render::Viewport::Stats& stats) const {
  const render::RenderSettings settings = m_settings ? m_settings() : render::RenderSettings{};
  LegendFacts                  facts{.mode          = mode,
                                     .note          = stats.displayNote,
                                     .shaderClock   = m_device.shaderClock(),
                                     .stillDenoiser = settings.stillDenoiser,
                                     .keepDetail    = settings.keepDetail,
                                     .stillSamples  = settings.stillSamples};
  if(mode == DisplayMode::Time && stats.display == DisplayMode::Time)
    for(const render::PixelTimeShare& part : m_viewport.viewport().pixelTimes())
      facts.time.push_back({.what  = partName(part),
                            .share = QStringLiteral("%1%").arg(std::lround(part.share * kPercent)),
                            .cost  = QStringLiteral("%1×").arg(part.cost, 0, 'f', 1)});
  return legendContent(facts);
}

QString DisplayMenu::partName(const render::PixelTimeShare& part) const {
  switch(part.kind) {
    case render::PixelTimeKind::Sky:
      return tr("Background");
    case render::PixelTimeKind::Ground:
      return tr("Ground");
    case render::PixelTimeKind::Rest:
      return tr("Everything else");
    case render::PixelTimeKind::Prop:
      break;
  }
  if(const doc::Prop* prop = m_session.document().scene->find(part.prop))
    return QString::fromStdString(prop->name);
  return tr("A prop");
}

bool DisplayMenu::eventFilter(QObject* watched, QEvent* event) {
  switch(event->type()) {
    case QEvent::Close:
      // the window's: what the run's legend came to
      if(watched == &m_window && std::exchange(m_logLegend, false)) {
        const DisplayLegendContent content = legendOf(m_mode, m_viewport.viewport().stats());
        QStringList                says;
        for(const QString& label : content.rampLabels)
          says << label;
        for(const LegendBand& band : content.bands)
          says << band.label;
        if(!content.note.isEmpty())
          says << content.note;
        LOGI("Display: %s's legend: %s\n", nameOf(m_mode).toStdString().c_str(),
             says.join(QStringLiteral(", ")).toStdString().c_str());
        for(const LegendRow& row : content.table)
          LOGI("Display:   %s %s %s\n", row.what.toStdString().c_str(), row.share.toStdString().c_str(),
               row.cost.toStdString().c_str());
      }
      break;
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::WindowStateChange:
      refresh();
      break;
    default:
      break;
  }
  return QObject::eventFilter(watched, event);
}

}  // namespace fv::app
