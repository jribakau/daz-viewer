#include "app/display_menu.hpp"

#include "app/viewport_widget.hpp"
#include "engine/doc/document.hpp"
#include "engine/render/device.hpp"
#include "engine/render/shaders/display_modes.h"
#include "engine/render/shaders/still_keep.h"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QActionGroup>
#include <QEvent>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace fv::app {

namespace {
using render::DisplayMode;
namespace io = render::shaderio;

constexpr char kDisplayKey[] = "view/display";  // the settings' key of the mode chosen (its displayKey)
constexpr int  kPollMs       = 250;             // how often the legend reads the viewport: Time's breakdown changes
// --- the legend's panel
constexpr int    kLegendWidth  = 260;    // px: the old Display menu's width
constexpr int    kTitlePx      = 11;     // px, its title's text
constexpr int    kTextPx       = 10;     // px, its labels' (the old menu's legend's 10 px)
constexpr int    kBarHeight    = 10;     // px, a ramp's or a band's swatch (the old .ramp i)
constexpr int    kGap          = 4;      // px between its rows
constexpr int    kRampSteps    = 64;     // the ramp's colours across: smooth at its width
constexpr int    kTableShare   = 44;     // px, Time's table's share column
constexpr int    kTableCost    = 48;     // and its cost column
constexpr double kSwatchCorner = 2.0;    // px, a swatch's corners (the old 2 px radius)
constexpr double kChannelMax   = 255.0;  // a colour's channel at its fullest, as Qt takes it

// --- the views' scales, as the shaders draw them (display_modes.h)
// Density: half a millimetre to half a metre, a stop a tenth of the ramp (the old menu's DENSITY_STOPS)
const char* const kDensityStops[] = {"½ mm", "5 mm", "5 cm", "50 cm"};
// Time: an eighth of the frame's average pixel to eight times it (the old menu's TIME_STOPS)
const char* const kTimeStops[] = {"⅛×", "½×", "2×", "8×"};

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

// A display value (sRGB-encoded, 0 to 1) as Qt's colour
QColor colorOf(glm::vec3 encoded) {
  const auto channel = [](float c) { return int(std::lround(std::clamp(double(c), 0.0, 1.0) * kChannelMax)); };
  return QColor(channel(encoded.x), channel(encoded.y), channel(encoded.z));
}

// Viridis across the ramp, as the shaders' viridis gives it
std::vector<QColor> viridisRamp() {
  std::vector<QColor> ramp;
  for(int i = 0; i < kRampSteps; ++i)
    ramp.push_back(colorOf(io::viridis(float(i) / float(kRampSteps - 1))));
  return ramp;
}
}  // namespace

// ---- DisplayLegend

DisplayLegend::DisplayLegend(QWidget* owner)
    : OverlayPanel(owner, false) {}

void DisplayLegend::setContent(QString title, DisplayLegendContent content) {
  m_title   = std::move(title);
  m_content = std::move(content);
  update();
}

QSize DisplayLegend::wanted() const {
  const int text  = textLine(kTextPx);
  int       lines = textLine(kTitlePx);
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
  const int width = kLegendWidth - 2 * kPadX;
  int       y     = kPadY;
  painter.setPen(textColor());
  painter.setFont(textFont(kTitlePx));
  painter.drawText(QRect(kPadX, y, width, textLine(kTitlePx)), Qt::AlignLeft | Qt::AlignVCenter, m_title);
  y += textLine(kTitlePx);
  const QFont small = textFont(kTextPx);
  const int   line  = textLine(kTextPx);
  painter.setFont(small);
  painter.setPen(Qt::NoPen);
  // a ramp, its labels spread under it, the first at its left and the last at its right
  if(!m_content.ramp.empty()) {
    y += kGap;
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
      const QRectF        box   = i == 0          ? QRectF(kPadX, y, width, line) :
                                  i + 1 == labels ? QRectF(kPadX, y, width, line) :
                                                    QRectF(kPadX + at - width / 2.0, y, width, line);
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
      const double x = kPadX + cell * double(i);
      painter.setPen(Qt::NoPen);
      painter.setBrush(m_content.bands[i].first);
      painter.drawRoundedRect(QRectF(x + 1.0, y, cell - 2.0, kBarHeight), kSwatchCorner, kSwatchCorner);
      painter.setPen(mutedColor());
      painter.drawText(QRectF(x, y + kBarHeight, cell, line), Qt::AlignHCenter | Qt::AlignVCenter, m_content.bands[i].second);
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
  // Time's breakdown: what, its share, its cost
  if(!m_content.table.empty()) {
    y += kGap;
    const int what = width - kTableShare - kTableCost;
    for(const auto& row : m_content.table) {
      painter.setPen(textColor());
      painter.drawText(QRect(kPadX, y, what, line), Qt::AlignLeft | Qt::AlignVCenter,
                       QFontMetrics(small).elidedText(row[0], Qt::ElideRight, what));
      painter.drawText(QRect(kPadX + what, y, kTableShare, line), Qt::AlignRight | Qt::AlignVCenter, row[1]);
      painter.setPen(mutedColor());
      painter.drawText(QRect(kPadX + what + kTableShare, y, kTableCost, line), Qt::AlignRight | Qt::AlignVCenter, row[2]);
      y += line;
    }
  }
}

// ---- DisplayMenu

DisplayMenu::DisplayMenu(QMainWindow&                            window,
                         ViewportWidget&                         viewport,
                         session::Session&                       session,
                         const render::Device&                   device,
                         std::function<render::RenderSettings()> settings)
    : QObject(&window)
    , m_window(window)
    , m_viewport(viewport)
    , m_session(session)
    , m_device(device)
    , m_settings(std::move(settings)) {
  m_legend = new DisplayLegend(&window);
  window.installEventFilter(this);
  viewport.installEventFilter(this);
  connect(&m_timer, &QTimer::timeout, this, &DisplayMenu::refresh);
  m_timer.start(kPollMs);
  // the mode chosen last, drawn from the first frame on
  const QString saved = QSettings().value(kDisplayKey).toString();
  if(const std::optional<DisplayMode> mode = render::displayModeOf(saved.toStdString()))
    m_mode = *mode;
  if(m_mode == DisplayMode::Time && !m_device.shaderClock())
    m_mode = DisplayMode::Shaded;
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
  if(unattended)
    choose(DisplayMode::Shaded, true);  // a run draws the picture unless it asks otherwise (showForRun)
  refresh();
}

void DisplayMenu::refresh() {
  const render::Viewport::Stats stats = m_viewport.viewport().stats();
  if(m_logDrawn && stats.display == m_mode && stats.frames > 0) {
    m_logDrawn = false;
    LOGI("Display: %s is drawn\n", nameOf(m_mode).toStdString().c_str());
  }
  DisplayLegendContent content = legendOf(m_mode, stats);
  const bool           shown   = !m_unattended && !content.empty();
  m_legend->setContent(tr("Display › %1").arg(nameOf(m_mode)), std::move(content));
  const QSize view  = m_viewport.size();
  const QSize panel = m_legend->wanted();
  m_legend->placeOver(m_viewport,
                      QRect(OverlayPanel::kMargin, view.height() - OverlayPanel::kMargin - panel.height(),
                            panel.width(), panel.height()),
                      shown);
}

DisplayLegendContent DisplayMenu::legendOf(DisplayMode mode, const render::Viewport::Stats& stats) const {
  DisplayLegendContent content;
  switch(mode) {
    case DisplayMode::Exposure:
      content.bands.emplace_back(colorOf(io::kCrushedColor), tr("Crush"));
      for(int band = 0; band < io::kFalseColorBands; ++band) {
        const int stop = band - io::kFalseColorBands / 2;
        content.bands.emplace_back(colorOf(io::exposureBandColor(band)),
                                   stop > 0 ? QStringLiteral("+%1").arg(stop) : QString::number(stop));
      }
      content.bands.emplace_back(colorOf(io::kClippedColor), tr("Clip"));
      break;
    case DisplayMode::Density:
      content.ramp = viridisRamp();
      for(const char* stop : kDensityStops)
        content.rampLabels.push_back(QString::fromUtf8(stop));
      break;
    case DisplayMode::Facing:
      content.noteSwatch = colorOf(io::kFacingAwayColor);
      content.note       = tr("the shading normal turns away from you");
      break;
    case DisplayMode::Time: {
      if(!m_device.shaderClock()) {
        content.note = tr("This GPU's driver has no shader clock, so there is no Time view.");
        break;
      }
      if(stats.display != DisplayMode::Time) {
        content.note = tr("Making the Time view's shader: the picture is shaded meanwhile.");
        break;
      }
      content.ramp = viridisRamp();
      for(const char* stop : kTimeStops)
        content.rampLabels.push_back(QString::fromUtf8(stop));
      for(const render::PixelTimeShare& part : m_viewport.viewport().pixelTimes())
        content.table.push_back({partName(part), QStringLiteral("%1%").arg(std::lround(part.share * 100.0)),
                                 QStringLiteral("%1×").arg(part.cost, 0, 'f', 1)});
      break;
    }
    case DisplayMode::Samples: {
      const render::RenderSettings settings = m_settings ? m_settings() : render::RenderSettings{};
      if(!settings.stillDenoiser)
        content.note = tr("The map is made from the still denoiser's guides: turn on Denoise in the Render tab to see it.");
      else if(!(settings.keepDetail > 0.0f))
        content.note =
            tr("Keep detail is 0: no pixel settles as sampled, so each needs the cap. Raise Keep detail in "
               "the Render tab to see a map.");
      else {
        content.ramp       = viridisRamp();
        content.rampLabels = {QString::number(io::kStillKeepMinSamples),
                              tr("%1 (cap)").arg(std::max(stats.maxSamples, uint32_t(io::kStillKeepMinSamples)))};
      }
      break;
    }
    default:
      break;
  }
  return content;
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
        for(const auto& band : content.bands)
          says << band.second;
        if(!content.note.isEmpty())
          says << content.note;
        LOGI("Display: %s's legend: %s\n", nameOf(m_mode).toStdString().c_str(),
             says.join(QStringLiteral(", ")).toStdString().c_str());
        for(const auto& row : content.table)
          LOGI("Display:   %s %s %s\n", row[0].toStdString().c_str(), row[1].toStdString().c_str(), row[2].toStdString().c_str());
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
