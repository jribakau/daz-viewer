#pragma once

#include "app/notice_list.hpp"
#include "app/viewport_overlays.hpp"

#include <QObject>
#include <QString>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>

class QLabel;
class QMainWindow;
class QVBoxLayout;

namespace fv::app {

/// The notices over the viewport's bottom right corner (the old app's Notices.svelte), each a card with
/// its kind's icon, its text (which can be selected and copied) and a button that dismisses it; the
/// pointer over one holds it. A see-through window of its own (OverlayPanel), so never in a saved
/// picture. In an unattended run they go to the log alone: an error's at error level, which fails it.
class Notices final : public QObject {
  Q_OBJECT

public:
  /// Notices over `viewport` of `window`, which they are a child of
  Notices(QMainWindow& window, QWidget& viewport);

  /// Puts up `text` as `kind` for `life` (an error stays until dismissed), and says it in the log
  void notify(const QString& text, NoticeKind kind = NoticeKind::Info, std::chrono::milliseconds life = NoticeList::kDefaultLife);
  /// The notices up, oldest first
  const NoticeList& list() const { return m_list; }
  /// Takes every notice down (Esc in the viewport doesn't: a dismiss is the card's)
  void dismissAll();
  /// From now on they go to the log alone (an unattended run's)
  void setUnattended(bool unattended);
  /// What to ask how much of the viewport's bottom right is taken (the stats panel's height, px), so the
  /// notices stand above it
  void setTakenBelow(std::function<int()> taken) { m_takenBelow = std::move(taken); }
  /// Puts the cards where they go again: the viewport moved, or what is under them
  void place();

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  /// The cards made again from the list
  void rebuild();
  /// The timer set for the next notice to go
  void schedule();

  QMainWindow&                 m_window;
  QWidget&                     m_viewport;
  OverlayPanel*                m_panel  = nullptr;
  QVBoxLayout*                 m_layout = nullptr;
  NoticeList                   m_list;
  std::map<uint64_t, QWidget*> m_cards;  // each notice's card, by its id: in the order they came
  QTimer                       m_expiry;
  bool                         m_unattended = false;
  std::function<int()>         m_takenBelow;
};

/// Puts up `text` as `kind` among `window`'s notices (Notices, a child of it), or says it in the log when
/// it has none: what the window's parts tell the user with
void notify(QWidget& window, const QString& text, NoticeKind kind = NoticeKind::Info, std::chrono::milliseconds life = NoticeList::kDefaultLife);

}  // namespace fv::app
