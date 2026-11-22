#include "app/sidebar.hpp"

#include <QFrame>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

namespace fv::app {

namespace {
constexpr char kTabKey[]    = "sidebar/tab";        // the tab in use, by its id
constexpr char kFoldedKey[] = "sidebar/folded";     // the panel folded away to the rail
constexpr char kWidthKey[]  = "sidebar/openWidth";  // px, its width before it was folded
constexpr int  kPanelGap    = 6;                    // px about a panel's sections
}  // namespace

Sidebar::Sidebar(QMainWindow* window)
    : QDockWidget(tr("Sidebar"), window)
    , m_window(window) {
  setObjectName("sidebar");                      // its width, and whether it shows, in the window's saved state
  setFeatures(QDockWidget::DockWidgetClosable);  // docked at the edge; shown and hidden from the View menu
  setTitleBarWidget(new QWidget(this));          // the rail says what it is

  m_pages = new QStackedWidget;
  m_edge  = new QFrame;
  m_edge->setFrameShape(QFrame::VLine);
  m_edge->setFrameShadow(QFrame::Sunken);
  m_rail = new QWidget;
  m_tabs = new QVBoxLayout(m_rail);
  m_tabs->setContentsMargins(0, 0, 0, 0);
  m_tabs->addStretch();

  auto* content = new QWidget;
  auto* row     = new QHBoxLayout(content);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  row->addWidget(m_pages, 1);
  row->addWidget(m_edge);
  row->addWidget(m_rail);
  setWidget(content);
  connect(this, &QDockWidget::visibilityChanged, this, [this](bool) { showChoice(); });  // hidden: no tab shows
}

void Sidebar::addTab(const QString& id, const QString& label, const QString& tip, QWidget* panel) {
  // the panel scrolls when taller than the window, and is never narrower than its widest section
  panel->setContentsMargins(kPanelGap, kPanelGap, kPanelGap, kPanelGap);
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(panel);
  scroll->setMinimumWidth(panel->minimumSizeHint().width() + style()->pixelMetric(QStyle::PM_ScrollBarExtent));
  const int tab = m_pages->addWidget(scroll);
  m_ids.append(id);

  auto* button = new QToolButton;
  button->setText(label);
  button->setToolTip(tip);
  button->setCheckable(true);
  button->setAutoRaise(true);
  button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(button, &QToolButton::clicked, this, [this, tab] { choose(tab); });
  m_tabs->insertWidget(m_tabs->count() - 1, button);  // above the stretch
  m_buttons.push_back(button);
  showChoice();
}

void Sidebar::restore() {
  const QSettings saved;
  const qsizetype tab = m_ids.indexOf(saved.value(kTabKey).toString());
  if(tab >= 0)
    m_pages->setCurrentIndex(int(tab));
  m_openWidth = saved.value(kWidthKey, 0).toInt();
  setFolded(saved.value(kFoldedKey, false).toBool());
  showChoice();
}

void Sidebar::showTab(const QString& id) {
  const qsizetype tab = m_ids.indexOf(id);
  if(tab < 0)
    return;
  m_pages->setCurrentIndex(int(tab));
  setFolded(false);
  showChoice();
}

std::vector<Sidebar::Tab> Sidebar::tabs() const {
  std::vector<Tab> tabs;
  for(size_t i = 0; i < m_buttons.size(); ++i)
    tabs.push_back({m_ids.value(qsizetype(i)), m_buttons[i]->text(), m_buttons[i]->toolTip()});
  return tabs;
}

void Sidebar::openTab(const QString& id) {
  const qsizetype tab = m_ids.indexOf(id);
  if(tab < 0)
    return;
  show();
  if(m_folded || int(tab) != m_pages->currentIndex())
    choose(int(tab));
}

void Sidebar::choose(int tab) {
  if(tab == m_pages->currentIndex() && !m_folded)
    setFolded(true);
  else {
    m_pages->setCurrentIndex(tab);
    setFolded(false);
  }
  showChoice();
  QSettings saved;
  saved.setValue(kTabKey, m_ids.value(tab));
  saved.setValue(kFoldedKey, m_folded);
  saved.setValue(kWidthKey, m_openWidth);
}

void Sidebar::setFolded(bool folded) {
  if(folded == m_folded)
    return;
  if(folded)
    m_openWidth = width();
  m_folded = folded;
  m_pages->setVisible(!folded);
  m_edge->setVisible(!folded);
  // folded, only the rail's width; open, any the window gives it, back to what it had
  setMaximumWidth(folded ? m_rail->sizeHint().width() : QWIDGETSIZE_MAX);
  if(!folded && m_openWidth > 0)
    m_window->resizeDocks({this}, {m_openWidth}, Qt::Horizontal);
}

void Sidebar::showChoice() {
  for(size_t i = 0; i < m_buttons.size(); ++i)
    m_buttons[i]->setChecked(!m_folded && int(i) == m_pages->currentIndex());
  const QString shown = m_folded || !isVisible() ? QString() : m_ids.value(m_pages->currentIndex());
  if(shown != m_toldTab) {
    m_toldTab = shown;
    if(m_tabListener)
      m_tabListener(shown);
  }
}

}  // namespace fv::app
