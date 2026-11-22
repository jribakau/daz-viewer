#include "app/notices.hpp"

#include <nvutils/logger.hpp>

#include <QColor>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMargins>
#include <QMainWindow>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fv::app {

namespace {
// The cards' place on the viewport: this far in from its right and bottom edges, px (the old app's 14)
constexpr int kMargin = 14;
// The widest a card is, px, and the least the viewport keeps beside them (the old app's min(520, ...))
constexpr int kMostWidth = 520;
// Between cards, px
constexpr int kGap = 8;
// A card's corners, px, its icon's side, its padding (the old app's 8 px 6 px 8 px 11 px) and the gap
// between what is in it (its 9 px)
constexpr int      kCorner   = 8;
constexpr int      kIconSide = 16;
constexpr QMargins kPadding{11, 8, 6, 8};
constexpr int      kSpacing = 9;
// The room a card keeps for its dismiss button, px: the text wraps short of it
constexpr int kButtonRoom = 28;
// A card's fill: the panel's colour, nearly opaque, so the picture under it shows a little (the old app's 94%)
constexpr int kCardAlpha = 240;
// An error's card's border: a red that reads on a light panel and a dark one alike (the old app's --error)
constexpr QColor kErrorLine(220, 70, 60);

// A notice's card: its icon, its text and its dismiss button on a rounded fill, its border the error's
// colour for one; the pointer over it holds the notice
class NoticeCard final : public QWidget {
public:
  NoticeCard(const NoticeList::Notice& notice, std::function<void()> dismiss, std::function<void(bool)> hovered)
      : m_kind(notice.kind)
      , m_hovered(std::move(hovered)) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(kPadding);
    row->setSpacing(kSpacing);
    auto*                        icon   = new QLabel;
    const QStyle::StandardPixmap pixmap = notice.kind == NoticeKind::Error   ? QStyle::SP_MessageBoxCritical :
                                          notice.kind == NoticeKind::Warning ? QStyle::SP_MessageBoxWarning :
                                                                               QStyle::SP_MessageBoxInformation;
    icon->setPixmap(style()->standardIcon(pixmap).pixmap(kIconSide, kIconSide));
    icon->setAlignment(Qt::AlignTop);
    auto* text = new QLabel(notice.text);
    text->setWordWrap(true);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);  // a path or a message copied for a search
    text->setMaximumWidth(kMostWidth - kIconSide - kButtonRoom - kPadding.left() - kPadding.right() - 2 * kSpacing);
    auto* close = new QToolButton;
    close->setText(QStringLiteral("×"));
    close->setAutoRaise(true);
    close->setToolTip(QObject::tr("Dismiss"));
    QObject::connect(close, &QToolButton::clicked, close, std::move(dismiss));
    row->addWidget(icon, 0, Qt::AlignTop);
    row->addWidget(text, 1);
    row->addWidget(close, 0, Qt::AlignTop);
  }

protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QColor fill = palette().color(QPalette::Window);
    fill.setAlpha(kCardAlpha);
    const QColor line = m_kind == NoticeKind::Error ? kErrorLine : palette().color(QPalette::Mid);
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), kCorner, kCorner);
    painter.fillPath(path, fill);
    painter.setPen(line);
    painter.drawPath(path);
  }
  void enterEvent(QEnterEvent*) override { m_hovered(true); }
  void leaveEvent(QEvent*) override { m_hovered(false); }

private:
  NoticeKind                m_kind;
  std::function<void(bool)> m_hovered;
};

const char* kindName(NoticeKind kind) {
  return kind == NoticeKind::Error ? "error" : kind == NoticeKind::Warning ? "warning" : "note";
}
}  // namespace

// ---- Notices

Notices::Notices(QMainWindow& window, QWidget& viewport)
    : QObject(&window)
    , m_window(window)
    , m_viewport(viewport) {
  m_panel  = new OverlayPanel(&window, true);
  m_layout = new QVBoxLayout(m_panel);
  m_layout->setContentsMargins(0, 0, 0, 0);
  m_layout->setSpacing(kGap);
  m_expiry.setSingleShot(true);
  connect(&m_expiry, &QTimer::timeout, this, [this] {
    if(m_list.expire(NoticeList::Clock::now()))
      rebuild();
    schedule();
  });
  viewport.installEventFilter(this);
  window.installEventFilter(this);
}

void Notices::notify(const QString& text, NoticeKind kind, std::chrono::milliseconds life) {
  const std::string said = text.toStdString();
  switch(kind) {
    case NoticeKind::Error:
      LOGE("Notice (%s): %s\n", kindName(kind), said.c_str());
      break;
    case NoticeKind::Warning:
      LOGW("Notice (%s): %s\n", kindName(kind), said.c_str());
      break;
    case NoticeKind::Info:
      LOGI("Notice (%s): %s\n", kindName(kind), said.c_str());
      break;
  }
  if(m_unattended)
    return;
  m_list.add(text, kind, life, NoticeList::Clock::now());
  rebuild();
  schedule();
}

void Notices::dismissAll() {
  for(const NoticeList::Notice& notice : std::vector(m_list.notices()))
    m_list.dismiss(notice.id);
  rebuild();
  schedule();
}

void Notices::setUnattended(bool unattended) {
  m_unattended = unattended;
  if(unattended)
    dismissAll();
}

void Notices::rebuild() {
  // the cards of notices gone come down; the others stay as they are, so the one under the pointer keeps
  // its hold and gets the leave that lets it go (a card made again never would)
  for(auto card = m_cards.begin(); card != m_cards.end();) {
    if(std::ranges::contains(m_list.notices(), card->first, &NoticeList::Notice::id)) {
      ++card;
      continue;
    }
    QWidget* gone = card->second;
    card          = m_cards.erase(card);
    m_layout->removeWidget(gone);
    gone->hide();
    gone->deleteLater();
  }
  // a card for each new one, the newest last: ids grow, so the cards' order is the list's
  for(const NoticeList::Notice& notice : m_list.notices()) {
    const uint64_t id = notice.id;
    if(m_cards.contains(id))
      continue;
    auto* card = new NoticeCard(
        notice,
        [this, id] {
          // after the click that asked for it is done with the card
          QMetaObject::invokeMethod(
              this,
              [this, id] {
                m_list.dismiss(id);
                rebuild();
                schedule();
              },
              Qt::QueuedConnection);
        },
        [this, id](bool over) {
          if(over)
            m_list.hold(id);
          else
            m_list.release(id, NoticeList::Clock::now());
          schedule();
        });
    m_layout->addWidget(card, 0, Qt::AlignRight);
    m_cards.emplace(id, card);
  }
  place();
}

void Notices::schedule() {
  const std::optional<NoticeList::Clock::time_point> next = m_list.nextExpiry();
  if(!next) {
    m_expiry.stop();
    return;
  }
  const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(*next - NoticeList::Clock::now());
  m_expiry.start(int(std::max<int64_t>(0, wait.count())));
}

void Notices::place() {
  if(m_list.notices().empty() || m_unattended) {
    m_panel->placeOver(m_viewport, {}, false);
    return;
  }
  const QSize view  = m_viewport.size();
  const int   below = m_takenBelow ? m_takenBelow() : 0;
  const int   width = std::min(kMostWidth, std::max(0, view.width() - 2 * kMargin));
  m_panel->setMaximumWidth(width);
  m_layout->activate();
  const QSize wanted = m_panel->sizeHint().boundedTo(QSize(width, view.height()));
  m_panel->placeOver(m_viewport,
                     QRect(view.width() - kMargin - wanted.width(), view.height() - kMargin - below - wanted.height(),
                           wanted.width(), wanted.height()),
                     true);
}

void notify(QWidget& window, const QString& text, NoticeKind kind, std::chrono::milliseconds life) {
  if(Notices* notices = window.findChild<Notices*>(Qt::FindDirectChildrenOnly)) {
    notices->notify(text, kind, life);
    return;
  }
  const std::string said = text.toStdString();
  if(kind == NoticeKind::Error)
    LOGE("Notice (%s): %s\n", kindName(kind), said.c_str());
  else
    LOGI("Notice (%s): %s\n", kindName(kind), said.c_str());
}

bool Notices::eventFilter(QObject* watched, QEvent* event) {
  switch(event->type()) {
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
