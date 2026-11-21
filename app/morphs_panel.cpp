#include "app/morphs_panel.hpp"

#include "engine/daz/editable.hpp"
#include "engine/session/session.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <format>

namespace fv::app {

namespace {
// A row's height, px: a heading's and a dial's alike, so the list is laid out by arithmetic
constexpr int kRowHeight = 26;
// a dial row's parts, px: its star's width, the gap between parts, the number's width, the share of
// what is left that its label takes, and the slider's track's and handle's sizes
constexpr int    kStarWidth    = 18;
constexpr int    kGap          = 6;
constexpr int    kNumberWidth  = 44;
constexpr double kLabelShare   = 0.42;
constexpr int    kTrackHeight  = 4;
constexpr int    kHandleRadius = 6;
constexpr int    kAppliedMark  = 3;  // the mark where a dial is applied, its formulas taken in, when that's elsewhere
constexpr int    kIndent       = 6;  // a heading's text from the left
// a dial's number's places, and how far a value applied may be from it before the row says so
constexpr int   kDecimals    = 2;
constexpr float kAppliedNear = 1e-4f;
// a dial that does nothing by itself is drawn this faint
constexpr qreal kWeakOpacity = 0.55;
// a starred dial's star
constexpr QRgb kStarColour = 0xffe0b030;
// How long values set wait for the others of the same frame before they are sent, ms: a drag's mouse
// moves come far faster than a figure is reshaped and drawn
constexpr int kSendIntervalMs = 16;
// what the settings keep the stars, the dials changed last and the tab under
constexpr char kFavouritesKey[] = "morphs/favorites";
constexpr char kRecentKey[]     = "morphs/recent";
constexpr char kTabKey[]        = "morphs/tab";

std::vector<std::string> stringsOf(const QStringList& list) {
  std::vector<std::string> out;
  for(const QString& item : list)
    out.push_back(item.toStdString());
  return out;
}
QStringList listOf(const std::vector<std::string>& strings) {
  QStringList out;
  for(const std::string& item : strings)
    out.push_back(QString::fromStdString(item));
  return out;
}

// Closes a number's editor on Escape without taking what was typed
class EscapeCancels final : public QObject {
public:
  explicit EscapeCancels(QLineEdit* editor)
      : QObject(editor) {}
  bool eventFilter(QObject* watched, QEvent* event) override {
    if(event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
      watched->setProperty("cancelled", true);
      static_cast<QWidget*>(watched)->clearFocus();
      return true;
    }
    return QObject::eventFilter(watched, event);
  }
};
}  // namespace

DialList::DialList(Hooks hooks)
    : m_hooks(std::move(hooks)) {
  viewport()->setMouseTracking(true);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  verticalScrollBar()->setSingleStep(kRowHeight);
  setFrameShape(QFrame::NoFrame);
}

void DialList::setRows(const std::vector<MorphDial>* dials, std::vector<MorphRow> rows) {
  // the dial dragged, or typed into, stays where it is on the screen as the rows about it come and go
  const auto rowOf = [](const std::vector<MorphRow>& in, uint32_t dial) {
    for(size_t r = 0; r < in.size(); ++r)
      if(in[r].kind == MorphRow::Kind::Dial && in[r].dial == dial)
        return int(r);
    return -1;
  };
  const std::optional<uint32_t> editing = m_editor ? std::optional<uint32_t>(m_editor->property("dial").toUInt()) : std::nullopt;
  const std::optional<uint32_t> pinned = m_drag ? m_drag : editing;
  const int                     before = pinned && m_dials == dials ? rowOf(m_rows, *pinned) : -1;
  m_dials                              = dials;
  m_rows                               = std::move(rows);
  updateScroll();
  if(pinned && before >= 0)
    if(const int after = rowOf(m_rows, *pinned); after >= 0 && after != before)
      verticalScrollBar()->setValue(verticalScrollBar()->value() + (after - before) * kRowHeight);
  if(m_editor) {
    if(const int row = editing ? rowOf(m_rows, *editing) : -1; row >= 0)
      m_editor->setGeometry(layoutOf(row).number);
    else {
      m_editor->setProperty("cancelled", true);
      m_editor->deleteLater();
      m_editor = nullptr;
    }
  }
  viewport()->update();
}

void DialList::toTop() {
  verticalScrollBar()->setValue(0);
}

void DialList::updateScroll() {
  verticalScrollBar()->setPageStep(viewport()->height());
  verticalScrollBar()->setRange(0, std::max(0, int(m_rows.size()) * kRowHeight - viewport()->height()));
}

void DialList::resizeEvent(QResizeEvent* event) {
  QAbstractScrollArea::resizeEvent(event);
  updateScroll();
}

DialList::Layout DialList::layoutOf(int row) const {
  const int top   = row * kRowHeight - verticalScrollBar()->value();
  const int width = viewport()->width();
  Layout    out;
  out.star        = QRect(0, top, kStarWidth, kRowHeight);
  const int rest  = width - kStarWidth - kNumberWidth - 2 * kGap;
  const int label = int(rest * kLabelShare);
  out.label       = QRect(kStarWidth, top, label, kRowHeight);
  out.track       = QRect(kStarWidth + label + kGap, top, std::max(0, rest - label - kGap), kRowHeight);
  out.number      = QRect(width - kNumberWidth - kGap, top, kNumberWidth, kRowHeight);
  return out;
}

int DialList::rowAt(int y) const {
  const int row = (y + verticalScrollBar()->value()) / kRowHeight;
  return row >= 0 && row < int(m_rows.size()) ? row : -1;
}

float DialList::valueAtX(uint32_t dial, int x, const QRect& track) const {
  const MorphDial& d = (*m_dials)[dial];
  const float t = track.width() > 2 * kHandleRadius ?
                      std::clamp(float(x - track.left() - kHandleRadius) / float(track.width() - 2 * kHandleRadius), 0.0f, 1.0f) :
                      0.0f;
  // to the number's places, as the old slider's step of 0.01 had it
  const float scale = std::pow(10.0f, float(kDecimals));
  return std::clamp(std::round((d.min + t * (d.max - d.min)) * scale) / scale, d.min, d.max);
}

void DialList::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(viewport());
  painter.setRenderHint(QPainter::Antialiasing);
  const QPalette& colours = palette();
  if(!m_dials)
    return;
  const int first = std::max(0, verticalScrollBar()->value() / kRowHeight);
  const int last = std::min(int(m_rows.size()), (verticalScrollBar()->value() + viewport()->height()) / kRowHeight + 1);
  for(int row = first; row < last; ++row) {
    const MorphRow& item = m_rows[size_t(row)];
    const Layout    at   = layoutOf(row);
    if(item.kind == MorphRow::Kind::Heading) {
      QFont bold = font();
      bold.setBold(true);
      painter.setFont(bold);
      painter.setPen(colours.color(QPalette::Text));
      QString text = QString::fromStdString(item.heading);
      if(item.open)
        text = QString::fromUtf8(*item.open ? "▾ " : "▸ ") + text + QStringLiteral("  (%1)").arg(item.count);
      painter.drawText(QRect(kIndent, at.star.top(), viewport()->width() - kIndent, kRowHeight),
                       Qt::AlignVCenter | Qt::AlignLeft, text);
      painter.setFont(font());
      continue;
    }
    const MorphDial& dial  = (*m_dials)[item.dial];
    const float      value = m_hooks.value(item.dial), applied = m_hooks.applied(item.dial);
    painter.setOpacity(dialIsWeak(dial) ? kWeakOpacity : 1.0);
    // the star: a starred dial's always, the rest only under the pointer
    if(m_hooks.starred(item.dial) || row == m_hover) {
      painter.setPen(m_hooks.starred(item.dial) ? QColor::fromRgba(kStarColour) : colours.color(QPalette::PlaceholderText));
      painter.drawText(at.star, Qt::AlignCenter, QString::fromUtf8(m_hooks.starred(item.dial) ? "★" : "☆"));
    }
    painter.setPen(colours.color(QPalette::Text));
    painter.drawText(at.label.adjusted(0, 0, -kGap, 0), Qt::AlignVCenter | Qt::AlignLeft,
                     fontMetrics().elidedText(QString::fromStdString(dialLabel(dial)), Qt::ElideRight, at.label.width() - kGap));
    // the track, filled from 0 (or its start) to the value
    const QRect track = at.track.adjusted(kHandleRadius, 0, -kHandleRadius, 0);
    const auto  xOf   = [&](float v) {
      const float t = dial.max > dial.min ? std::clamp((v - dial.min) / (dial.max - dial.min), 0.0f, 1.0f) : 0.0f;
      return track.left() + int(std::lround(t * float(track.width())));
    };
    const int mid = at.track.center().y();
    painter.setPen(Qt::NoPen);
    painter.setBrush(colours.color(QPalette::Mid));
    painter.drawRoundedRect(QRect(track.left(), mid - kTrackHeight / 2, track.width(), kTrackHeight),
                            kTrackHeight / 2.0, kTrackHeight / 2.0);
    const int zero = xOf(dial.min < 0.0f && dial.max > 0.0f ? 0.0f : dial.min), here = xOf(value);
    painter.setBrush(colours.color(QPalette::Highlight));
    painter.drawRect(QRect(std::min(zero, here), mid - kTrackHeight / 2, std::abs(here - zero), kTrackHeight));
    if(std::abs(applied - value) > kAppliedNear) {
      painter.setBrush(Qt::NoBrush);
      painter.setPen(colours.color(QPalette::Highlight));
      painter.drawEllipse(QPoint(xOf(applied), mid), kAppliedMark, kAppliedMark);
      painter.setPen(Qt::NoPen);
    }
    painter.setBrush(colours.color(QPalette::Button));
    painter.setPen(colours.color(QPalette::Mid));
    painter.drawEllipse(QPoint(here, mid), kHandleRadius, kHandleRadius);
    painter.setPen(colours.color(QPalette::Text));
    painter.drawText(at.number, Qt::AlignVCenter | Qt::AlignRight, QString::number(value, 'f', kDecimals));
    painter.setOpacity(1.0);
  }
}

void DialList::mousePressEvent(QMouseEvent* event) {
  const int row = rowAt(event->position().toPoint().y());
  if(row < 0 || event->button() != Qt::LeftButton)
    return;
  const MorphRow& item = m_rows[size_t(row)];
  const QPoint    at   = event->position().toPoint();
  if(item.kind == MorphRow::Kind::Heading) {
    if(item.open)
      m_hooks.fold(item.heading);  // a pack's heading is its section's name
    return;
  }
  const Layout layout = layoutOf(row);
  if(layout.star.contains(at)) {
    m_hooks.star(item.dial);
    viewport()->update();
  } else if(layout.track.contains(at)) {
    m_drag = item.dial;
    m_hooks.set(item.dial, valueAtX(item.dial, at.x(), layout.track), false);
  }
}

void DialList::mouseMoveEvent(QMouseEvent* event) {
  const QPoint at  = event->position().toPoint();
  const int    row = rowAt(at.y());
  if(row != m_hover) {
    m_hover = row;
    viewport()->update();
  }
  if(m_drag) {
    // the dragged dial's row, wherever the rows have moved it to
    for(size_t r = 0; r < m_rows.size(); ++r)
      if(m_rows[r].kind == MorphRow::Kind::Dial && m_rows[r].dial == *m_drag) {
        m_hooks.set(*m_drag, valueAtX(*m_drag, at.x(), layoutOf(int(r)).track), false);
        break;
      }
  }
}

void DialList::mouseReleaseEvent(QMouseEvent* event) {
  if(event->button() != Qt::LeftButton || !m_drag)
    return;
  const uint32_t dial = *std::exchange(m_drag, std::nullopt);
  m_hooks.set(dial, m_hooks.value(dial), true);
}

void DialList::mouseDoubleClickEvent(QMouseEvent* event) {
  const int row = rowAt(event->position().toPoint().y());
  if(row < 0 || m_rows[size_t(row)].kind != MorphRow::Kind::Dial)
    return;
  const Layout   layout = layoutOf(row);
  const uint32_t dial   = m_rows[size_t(row)].dial;
  if(layout.track.contains(event->position().toPoint()))
    m_hooks.set(dial, (*m_dials)[dial].rest, true);  // back to its rest
  else if(layout.number.contains(event->position().toPoint()) || layout.label.contains(event->position().toPoint()))
    edit(row);
}

void DialList::leaveEvent(QEvent* event) {
  m_hover = -1;
  viewport()->update();
  QAbstractScrollArea::leaveEvent(event);
}

bool DialList::viewportEvent(QEvent* event) {
  if(event->type() == QEvent::ToolTip) {
    const auto* help = static_cast<QHelpEvent*>(event);
    const int   row  = rowAt(help->pos().y());
    if(row >= 0 && m_rows[size_t(row)].kind == MorphRow::Kind::Dial) {
      const Layout layout = layoutOf(row);
      QString      tip    = m_hooks.tip(m_rows[size_t(row)].dial);
      if(layout.star.contains(help->pos()))
        tip = m_hooks.starred(m_rows[size_t(row)].dial) ? tr("Remove from favourites") : tr("Add to favourites");
      QToolTip::showText(help->globalPos(), tip, viewport());
    } else
      QToolTip::hideText();
    return true;
  }
  return QAbstractScrollArea::viewportEvent(event);
}

void DialList::edit(int row) {
  const uint32_t   dial = m_rows[size_t(row)].dial;
  const MorphDial& d    = (*m_dials)[dial];
  if(m_editor)
    m_editor->clearFocus();  // the one open takes what was typed
  auto* editor = new QLineEdit(viewport());
  m_editor     = editor;
  editor->setProperty("dial", dial);
  editor->setAlignment(Qt::AlignRight);
  editor->setText(QString::number(m_hooks.value(dial), 'f', kDecimals));
  editor->setGeometry(layoutOf(row).number);
  editor->installEventFilter(new EscapeCancels(editor));
  editor->selectAll();
  editor->show();
  editor->setFocus();
  // taken on Enter or when it is left, limited to the dial's range; a word that isn't a number is no value
  connect(editor, &QLineEdit::editingFinished, this, [this, editor, dial, min = d.min, max = d.max] {
    if(editor->property("done").toBool())
      return;
    editor->setProperty("done", true);
    if(!editor->property("cancelled").toBool()) {
      bool        number = false;
      const float typed  = editor->text().trimmed().replace(',', '.').toFloat(&number);
      if(number && std::isfinite(typed))
        m_hooks.set(dial, std::clamp(typed, min, max), true);
    }
    if(m_editor == editor)
      m_editor = nullptr;
    editor->deleteLater();
  });
}

MorphsPanel::MorphsPanel(session::Session& session)
    : m_session(session) {
  const QSettings saved;
  m_options.favourites = stringsOf(saved.value(kFavouritesKey).toStringList());
  m_options.recent     = stringsOf(saved.value(kRecentKey).toStringList());
  m_options.tab        = MorphTab(std::clamp(saved.value(kTabKey, 0).toInt(), 0, int(kMorphTabCount) - 1));
  m_sendTimer.setSingleShot(true);
  connect(&m_sendTimer, &QTimer::timeout, this, [this] { send(); });

  m_empty = new QLabel(tr("No figure selected.\nSelect a DAZ figure in the Scene tab or the viewport."));
  m_empty->setAlignment(Qt::AlignCenter);
  m_empty->setWordWrap(true);

  m_search = new QLineEdit;
  m_search->setClearButtonEnabled(true);
  m_more = new QToolButton;
  m_more->setText(tr("More"));
  m_more->setToolTip(tr("Resets"));
  m_more->setPopupMode(QToolButton::InstantPopup);
  auto* more = new QMenu(m_more);
  m_more->setMenu(more);
  connect(more, &QMenu::aboutToShow, this, [this, more] {
    more->clear();
    const bool acrossTabs = m_options.show != MorphShow::All || m_options.onlyChanged || !m_options.filter.empty();
    if(!acrossTabs && m_options.tab == MorphTab::Shape) {
      QAction* sliders = more->addAction(tr("Reset these sliders"), this, [this] { resetSliders(); });
      sliders->setToolTip(tr("These sliders back to 0: the character as it loaded (Ctrl+Z brings them back)"));
    }
    QAction* all = more->addAction(tr("Reset all dials"), this, [this] { resetAll(); });
    all->setToolTip(tr("Every dial back to its default, the character's own shape included: the base figure (Ctrl+Z brings it back)"));
    more->setToolTipsVisible(true);
  });
  auto* top = new QHBoxLayout;
  top->setContentsMargins(0, 0, 0, 0);
  top->addWidget(m_search, 1);
  top->addWidget(m_more);

  m_tabBar = new QTabBar;
  m_tabBar->setExpanding(false);
  m_tabBar->setUsesScrollButtons(true);
  m_tabBar->setDrawBase(false);
  m_tabBar->setElideMode(Qt::ElideNone);
  for(const MorphTabName& name : morphTabNames())
    m_tabBar->addTab(QString::fromUtf8(name.label.data(), qsizetype(name.label.size())));

  m_section         = new QComboBox;
  const auto toggle = [this](const QString& text, const QString& tip) {
    auto* button = new QToolButton;
    button->setText(text);
    button->setToolTip(tip);
    button->setCheckable(true);
    button->setAutoRaise(true);
    return button;
  };
  m_changed    = toggle(tr("Changed"), tr("Changed: every dial that isn't at its default, whichever tab it is in"));
  m_favourites = toggle(QString::fromUtf8("★"), tr("Favourites"));
  m_recent     = toggle(tr("Recent"), tr("Recent: the dials changed last"));
  m_showAll   = toggle(tr("Show all"), tr("Show all: also list the dials that do nothing by themselves on this figure. "
                                          "Search, Changed, Favourites and Recent always list them"));
  auto* views = new QHBoxLayout;
  views->setContentsMargins(0, 0, 0, 0);
  views->addWidget(m_section, 1);
  for(QToolButton* button : {m_changed, m_favourites, m_recent, m_showAll})
    views->addWidget(button);

  m_list = new DialList(
      {.value   = [this](uint32_t d) { return valueOf(d); },
       .applied = [this](uint32_t d) { return appliedOf(d); },
       .starred = [this](uint32_t d) { return std::ranges::contains(m_options.favourites, m_dials[d].name); },
       .set     = [this](uint32_t d, float value, bool done) { set(d, value, done); },
       .star =
           [this](uint32_t d) {
             m_options.favourites = toggleFavourite(m_options.favourites, m_dials[d].name);
             QSettings().setValue(kFavouritesKey, listOf(m_options.favourites));
             if(m_options.show == MorphShow::Favourites)
               showRows();
           },
       .fold =
           [this](const std::string& section) {
             if(!m_options.expanded.erase(section))
               m_options.expanded.insert(section);
             showRows();
           },
       .tip = [this](uint32_t d) { return tipOf(d); }});
  m_nothing = new QLabel;
  m_nothing->setAlignment(Qt::AlignCenter);
  m_nothing->setWordWrap(true);

  m_controls   = new QWidget;
  auto* column = new QVBoxLayout(m_controls);
  column->setContentsMargins(0, 0, 0, 0);
  column->addLayout(top);
  column->addWidget(m_tabBar);
  column->addLayout(views);
  column->addWidget(m_nothing);
  column->addWidget(m_list, 1);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(m_empty);
  layout->addWidget(m_controls, 1);

  // a new view starts at its top, and lists the dials moved in it no longer
  const auto newView = [this] {
    m_options.held.clear();
    m_list->toTop();
    showRows();
  };
  connect(m_search, &QLineEdit::textChanged, this, [this, newView](const QString& text) {
    m_options.filter = text.toStdString();
    newView();
  });
  connect(m_tabBar, &QTabBar::tabBarClicked, this, [this, newView](int index) {
    if(index < 0)
      return;
    // a tab opened stands for itself: what looked across the tabs stands aside
    m_options.tab         = MorphTab(index);
    m_options.section     = m_sections[*m_options.tab];
    m_options.show        = MorphShow::All;
    m_options.onlyChanged = false;
    const QSignalBlocker quiet(m_search);
    m_search->clear();
    m_options.filter.clear();
    QSettings().setValue(kTabKey, index);
    newView();
  });
  connect(m_section, &QComboBox::activated, this, [this, newView](int index) {
    m_options.section = m_section->itemData(index).toString().toStdString();
    if(m_options.tab)
      m_sections[*m_options.tab] = m_options.section;
    newView();
  });
  connect(m_changed, &QToolButton::clicked, this, [this, newView](bool on) {
    m_options.onlyChanged = on;
    newView();
  });
  connect(m_favourites, &QToolButton::clicked, this,
          [this](bool on) { setShow(on ? MorphShow::Favourites : MorphShow::All); });
  connect(m_recent, &QToolButton::clicked, this, [this](bool on) { setShow(on ? MorphShow::Recent : MorphShow::All); });
  connect(m_showAll, &QToolButton::clicked, this, [this, newView](bool on) {
    m_options.showAll = on;
    newView();
  });
  refresh();
}

void MorphsPanel::setShow(MorphShow show) {
  m_options.show = show;
  m_options.held.clear();
  m_list->toTop();
  showRows();
}

void MorphsPanel::refresh() {
  takeFigure();
  showRows();
}

void MorphsPanel::takeFigure() {
  // what was set goes to the figure it was set on, before another is taken
  if(m_session.selected() != m_prop)
    send();
  const doc::Scene& scene  = *m_session.document().scene;
  const doc::Prop*  prop   = scene.find(m_session.selected());
  const bool        figure = prop && prop->figure && prop->shaping;
  if(!figure) {
    m_prop = 0;
    m_figure.reset();
    m_dials.clear();
    m_places.clear();
    m_values.clear();
    m_applied.clear();
    return;
  }
  if(prop->id != m_prop || prop->figure != m_figure) {
    m_pending.clear();
    m_prop   = prop->id;
    m_figure = prop->figure;
    m_dials.clear();
    for(const daz::DialInfo& info : m_figure->dials())
      m_dials.push_back({.name         = info.name,
                         .label        = info.label,
                         .folder       = info.folder,
                         .group        = info.group,
                         .region       = info.region,
                         .presentation = info.presentation,
                         .min          = info.min,
                         .max          = info.max,
                         .rest         = info.rest,
                         .inert        = !info.moves,
                         .items        = info.items});
    m_places.clear();
    for(const MorphDial& dial : m_dials)
      m_places.push_back(placeOf(dial));
    m_options.held.clear();
    m_list->toTop();
  }
  // each dial as the document has it: the user's value, else where the figure's file stands it
  const std::vector<daz::DialInfo>& infos = m_figure->dials();
  m_values.resize(infos.size());
  m_applied.resize(infos.size());
  const bool applied = prop->shape && prop->shape->applied.size() == infos.size();
  for(size_t d = 0; d < infos.size(); ++d) {
    const auto set = prop->shaping->dials.find(infos[d].name);
    m_values[d]    = set != prop->shaping->dials.end() ? set->second : infos[d].loaded;
    m_applied[d]   = applied ? prop->shape->applied[d] : m_values[d];
  }
}

float MorphsPanel::valueOf(uint32_t dial) const {
  if(const auto pending = m_pending.find(dial); pending != m_pending.end())
    return pending->second;
  return dial < m_values.size() ? m_values[dial] : 0.0f;
}

float MorphsPanel::appliedOf(uint32_t dial) const {
  // a value set and not yet reshaped is taken as applied: what drives it can't be told yet
  if(const auto pending = m_pending.find(dial); pending != m_pending.end())
    return pending->second;
  return dial < m_applied.size() ? m_applied[dial] : 0.0f;
}

bool MorphsPanel::changed(uint32_t dial) const {
  const float rest = m_dials[dial].rest;
  return valueOf(dial) != rest || appliedOf(dial) != rest;
}

QString MorphsPanel::tipOf(uint32_t dial) const {
  const MorphDial& d     = m_dials[dial];
  const QString    label = QString::fromStdString(d.label), name = QString::fromStdString(d.name);
  QString          what = label != name && !label.isEmpty() ? tr("%1 (%2)").arg(label, name) : name;
  if(std::abs(appliedOf(dial) - valueOf(dial)) > kAppliedNear)
    what = tr("%1: applied at %2 with what drives it").arg(what).arg(appliedOf(dial), 0, 'f', kDecimals);
  const std::string reason = dialReason(d);
  what += reason.empty() ? QString() : tr(". %1").arg(QString::fromStdString(reason));
  return what + tr(". Double-click the slider to reset it to %1, the number to type one").arg(d.rest, 0, 'f', kDecimals);
}

void MorphsPanel::showRows() {
  const bool shown = m_prop != 0;
  m_empty->setVisible(!shown || m_dials.empty());
  m_controls->setVisible(shown && !m_dials.empty());
  if(shown && m_dials.empty())
    m_empty->setText(tr("This model has no morph dials."));
  else if(!shown)
    m_empty->setText(tr("No figure selected.\nSelect a DAZ figure in the Scene tab or the viewport."));
  if(!shown || m_dials.empty()) {
    m_list->setRows(nullptr, {});
    return;
  }
  const IsChanged isChanged = [this](uint32_t d) { return changed(d); };
  m_tabs                    = morphTabs(m_dials, m_places, isChanged, m_options.showAll, m_options.held);
  // the tab left open, or the first with dials where this figure has none in it
  const auto           tab  = std::ranges::find(m_tabs, m_options.tab.value_or(MorphTab::Shape), &MorphTabCount::tab);
  const MorphTabCount* open = tab != m_tabs.end() ? &*tab : m_tabs.empty() ? nullptr : &m_tabs.front();
  if(open && open->tab != m_options.tab) {
    m_options.tab     = open->tab;
    m_options.section = m_sections[open->tab];
  }
  if(open && !m_options.section.empty()
     && std::ranges::none_of(open->sections, [&](const MorphSectionCount& s) { return s.section == m_options.section; }))
    m_options.section.clear();
  const bool acrossTabs = m_options.show != MorphShow::All || m_options.onlyChanged || !m_options.filter.empty();

  // the tabs: those with dials, a changed one marked
  {
    const QSignalBlocker quiet(m_tabBar);
    for(const MorphTabName& name : morphTabNames()) {
      const auto counted = std::ranges::find(m_tabs, name.tab, &MorphTabCount::tab);
      const int  index   = int(name.tab);
      m_tabBar->setTabVisible(index, counted != m_tabs.end());
      if(counted == m_tabs.end())
        continue;
      const QString label = QString::fromUtf8(name.label.data(), qsizetype(name.label.size()));
      m_tabBar->setTabText(index, counted->changed > 0 ? label + QString::fromUtf8(" •") : label);
      QString tip =
          tr("%1: %2 dials").arg(QString::fromUtf8(name.title.data(), qsizetype(name.title.size()))).arg(counted->count);
      if(counted->changed > 0)
        tip += tr(", %1 changed").arg(counted->changed);
      if(counted->hidden > 0)
        tip += tr(", %1 more with Show all").arg(counted->hidden);
      m_tabBar->setTabToolTip(index, tip);
    }
    if(open)
      m_tabBar->setCurrentIndex(int(open->tab));
  }
  // its sections, when it has more than one and nothing looks across the tabs
  QString key;
  if(!acrossTabs && open && open->sections.size() > 1)
    for(const MorphSectionCount& s : open->sections)
      key += QString::fromStdString(std::format("{}|{}|{}\n", s.section, s.count, s.changed));
  if(key != m_sectionKey) {
    m_sectionKey = key;
    const QSignalBlocker quiet(m_section);
    m_section->clear();
    if(!key.isEmpty()) {
      m_section->addItem(tr("All · %1").arg(open->count), QString());
      for(const MorphSectionCount& s : open->sections)
        m_section->addItem(QString::fromUtf8(s.changed > 0 ? "● " : "")
                               + tr("%1 · %2").arg(QString::fromStdString(s.section)).arg(s.count),
                           QString::fromStdString(s.section));
    }
  }
  m_section->setVisible(!key.isEmpty());
  if(!key.isEmpty()) {
    const QSignalBlocker quiet(m_section);
    m_section->setCurrentIndex(std::max(0, m_section->findData(QString::fromStdString(m_options.section))));
  }

  // the views across the tabs, and Show all for a tab that leaves dials out
  size_t total = 0, changedCount = 0;
  for(uint32_t d = 0; d < m_dials.size(); ++d) {
    ++total;
    changedCount += changed(d) ? 1 : 0;
  }
  m_search->setPlaceholderText(tr("Search %1 morphs").arg(total));
  m_changed->setText(tr("Changed %1").arg(changedCount));
  m_changed->setChecked(m_options.onlyChanged);
  m_favourites->setChecked(m_options.show == MorphShow::Favourites);
  m_recent->setChecked(m_options.show == MorphShow::Recent);
  m_showAll->setVisible(!acrossTabs && open && (m_options.showAll || open->hidden > 0));
  m_showAll->setChecked(m_options.showAll);
  m_showAll->setText(open && open->hidden > 0 ? tr("Show all (%1)").arg(open->hidden) : tr("Show all"));

  MorphListOptions options = m_options;
  if(acrossTabs)
    options.tab.reset();
  std::vector<MorphRow> rows = morphRows(m_dials, m_places, isChanged, options);
  QString               nothing;
  if(rows.empty()) {
    if(!m_options.filter.empty())
      nothing = tr("No morph matches \"%1\".").arg(m_search->text().trimmed());
    else if(m_options.show == MorphShow::Favourites)
      nothing = tr("No favourites yet. Star a dial to keep it here.");
    else if(m_options.show == MorphShow::Recent)
      nothing = tr("No dials changed yet.");
    else if(m_options.onlyChanged)
      nothing = tr("Every dial is at its default.");
    else
      nothing = tr("Nothing here for this figure.");
  }
  m_nothing->setText(nothing);
  m_nothing->setVisible(!nothing.isEmpty());
  m_list->setRows(&m_dials, std::move(rows));
}

void MorphsPanel::set(uint32_t dial, float value, bool done) {
  if(!m_figure || dial >= m_dials.size())
    return;
  m_pending[dial] = std::clamp(value, m_dials[dial].min, m_dials[dial].max);
  m_options.held.insert(m_dials[dial].name);  // moved here: it stays listed, back at its rest too
  if(done) {
    m_sendTimer.stop();
    send();
  } else if(!m_sendTimer.isActive())
    m_sendTimer.start(kSendIntervalMs);
  m_list->viewport()->update();
}

void MorphsPanel::send() {
  if(m_pending.empty() || !m_figure || m_prop == 0) {
    m_pending.clear();
    return;
  }
  doc::DialValues          changes;
  std::vector<std::string> names;
  for(const auto& [dial, value] : m_pending) {
    changes[m_dials[dial].name] = value;
    names.push_back(m_dials[dial].name);
  }
  const MorphDial& first = m_dials[m_pending.begin()->first];
  const bool       one   = m_pending.size() == 1;
  m_pending.clear();
  m_options.recent = pushRecentMorphs(m_options.recent, names);
  QSettings().setValue(kRecentKey, listOf(m_options.recent));
  // a drag of one dial is one step
  m_session.setDials(m_prop, changes, one ? std::format("Set {}", dialLabel(first)) : std::string("Set dials"),
                     one ? std::format("dial {} {}", m_prop, first.name) : std::string());
}

void MorphsPanel::resetSliders() {
  doc::DialValues zero;
  for(uint32_t d = 0; d < m_dials.size(); ++d)
    if(m_dials[d].presentation == kBodySliderPresentation && valueOf(d) != 0.0f)
      zero[m_dials[d].name] = 0.0f;
  if(!zero.empty())
    m_session.setDials(m_prop, zero, "Reset the body sliders");
}

void MorphsPanel::resetAll() {
  m_sendTimer.stop();
  m_pending.clear();
  m_options.held.clear();
  m_session.resetDials(m_prop);
}

}  // namespace fv::app
