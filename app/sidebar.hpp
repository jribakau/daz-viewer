#pragma once

#include <QDockWidget>
#include <QStringList>

#include <functional>
#include <vector>

class QFrame;
class QMainWindow;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace fv::app {

/// The sidebar (the old app's): the panel of the tab in use, beside a rail of tabs at the window's
/// edge. Clicking the tab in use folds the panel away to the rail, and any tab opens it again. A panel
/// is never narrower than it needs (Section), and scrolls when it is taller than the window. The tab
/// in use and whether it is folded are kept between runs (QSettings, "sidebar/"); its width and
/// whether it shows are the window's saved state.
class Sidebar final : public QDockWidget {
public:
  explicit Sidebar(QMainWindow* window);

  /// Adds `panel` as a tab, `label` on the rail with `tip`, saved as `id`; before restore()
  void addTab(const QString& id, const QString& label, const QString& tip, QWidget* panel);
  /// The tab in use and the fold as the last run left them, once the tabs are in and the window's
  /// state is restored
  void restore();
  /// Shows the tab saved as `id`, unfolded, as a smoke run asks for it: not kept as the one in use
  void showTab(const QString& id);
  /// A tab as the rail shows it
  struct Tab {
    QString id, label, tip;
  };
  /// The tabs, in the rail's order
  std::vector<Tab> tabs() const;
  /// Shows the tab saved as `id` as a click on it does, the sidebar too when it is hidden, and keeps it as
  /// the one in use; never folds it away (the command palette's)
  void openTab(const QString& id);
  /// What to call with the id of the tab that shows whenever it changes: empty while none shows (the
  /// panel folded away, the sidebar hidden)
  void setTabListener(std::function<void(const QString&)> listener) { m_tabListener = std::move(listener); }

private:
  /// The rail's `tab` clicked: shows it, or folds the panel away when it is the one shown
  void choose(int tab);
  void setFolded(bool folded);
  /// Checks the rail's tab in use, none while folded; and tells the tab listener which shows
  void showChoice();

  QMainWindow*                        m_window = nullptr;
  QStackedWidget*                     m_pages  = nullptr;
  QWidget*                            m_rail   = nullptr;
  QFrame*                             m_edge   = nullptr;  // the line between the panel and the rail
  QVBoxLayout*                        m_tabs   = nullptr;  // the rail's buttons
  std::vector<QToolButton*>           m_buttons;
  QStringList                         m_ids;
  bool                                m_folded    = false;
  int                                 m_openWidth = 0;  // px, the panel's and the rail's before it was folded
  std::function<void(const QString&)> m_tabListener;
  QString                             m_toldTab;  // the tab the listener was last told shows
};

}  // namespace fv::app
