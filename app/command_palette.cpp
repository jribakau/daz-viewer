#include "app/command_palette.hpp"

#include <QAction>
#include <QApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QScreen>
#include <QStringList>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>

namespace fv::app {

namespace {
// Its size: as wide as a long label, its shortcut and its menu's name side by side, and at most this share
// of the window's height; it stands this share of the window's height below its top (the old app's 12vh)
constexpr int    kWidth        = 680;
constexpr double kMostHeight   = 0.7;
constexpr double kFromTop      = 0.12;
constexpr int    kLeastHeight  = 240;
constexpr int    kPageCommands = 10;  // Page Up and Page Down move this many
// What a row holds of its command: its place in the list gathered, -1 for a group's heading
constexpr int kCommandRole = Qt::UserRole;
constexpr int kHeading     = -1;
// The list's columns: the label, the menu it is in (while searching), the shortcut
enum Column : int { kLabelColumn, kGroupColumn, kKeysColumn, kColumns };
// What goes between a menu and its submenu in a command's group
constexpr char kMenuPath[] = " › ";

void gather(const QMenu& menu, const QString& group, std::vector<PaletteCommand>& out) {
  for(QAction* action : menu.actions()) {
    if(action->isSeparator() || !action->isVisible())
      continue;
    if(const QMenu* sub = action->menu()) {
      gather(*sub, group + QString::fromUtf8(kMenuPath) + plainLabel(sub->title()), out);
      continue;
    }
    QStringList keys;
    for(const QKeySequence& key : action->shortcuts())
      keys << key.toString(QKeySequence::NativeText);
    const QString label = plainLabel(action->text());
    const QString tip   = plainLabel(action->toolTip());
    out.push_back({.text    = {.label = label, .group = group, .keywords = tip == label ? QString() : tip},
                   .keys    = keys.join(QStringLiteral(", ")),
                   .enabled = action->isEnabled(),
                   .checked = action->isCheckable() && action->isChecked(),
                   .run     = [action = QPointer(action)] {
                     if(action && action->isEnabled())
                       action->trigger();
                   }});
  }
}
}  // namespace

std::vector<PaletteCommand> menuCommands(const QMenuBar& bar) {
  std::vector<PaletteCommand> out;
  for(QAction* action : bar.actions())
    if(const QMenu* menu = action->menu(); menu && action->isVisible())
      gather(*menu, plainLabel(menu->title()), out);
  return out;
}

CommandPalette::CommandPalette(QWidget* window, std::function<std::vector<PaletteCommand>()> gather)
    : QWidget(window, Qt::Popup | Qt::FramelessWindowHint)
    , m_window(window)
    , m_gather(std::move(gather)) {
  m_field = new QLineEdit;
  m_field->setPlaceholderText(tr("Type a command or search the shortcuts…"));
  m_field->setClearButtonEnabled(true);
  m_field->installEventFilter(this);
  m_list = new QTreeWidget;
  m_list->setColumnCount(kColumns);
  m_list->setHeaderHidden(true);
  m_list->setRootIsDecorated(false);
  m_list->setUniformRowHeights(true);
  m_list->setFocusPolicy(Qt::NoFocus);  // the field keeps the keys
  m_list->header()->setStretchLastSection(false);
  m_list->header()->setSectionResizeMode(kLabelColumn, QHeaderView::Stretch);
  m_list->header()->setSectionResizeMode(kGroupColumn, QHeaderView::ResizeToContents);
  m_list->header()->setSectionResizeMode(kKeysColumn, QHeaderView::ResizeToContents);
  auto* foot =
      new QLabel(tr("↑ ↓ move · Enter runs · Esc closes. In the view: a click selects (Esc selects "
                    "nothing), a drag orbits, a middle drag pans, the wheel dollies, F frames the scene."));
  foot->setWordWrap(true);
  foot->setEnabled(false);  // dimmed: a hint
  auto* column = new QVBoxLayout(this);
  column->addWidget(m_field);
  column->addWidget(m_list, 1);
  column->addWidget(foot);
  connect(m_field, &QLineEdit::textChanged, this, &CommandPalette::search);
  connect(m_list, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
    if(item->data(kLabelColumn, kCommandRole).toInt() == kHeading)
      return;
    m_list->setCurrentItem(item);
    runCurrent();
  });
}

void CommandPalette::open() {
  m_commands = m_gather();
  m_field->blockSignals(true);
  m_field->clear();
  m_field->blockSignals(false);
  search();
  const QRect frame  = m_window->geometry();
  const int   height = std::max(kLeastHeight, int(double(frame.height()) * kMostHeight));
  const int   width  = std::min(kWidth, frame.width());
  setGeometry(frame.x() + (frame.width() - width) / 2, frame.y() + int(double(frame.height()) * kFromTop), width,
              std::min(height, frame.height() - int(double(frame.height()) * kFromTop)));
  show();
  raise();
  activateWindow();
  m_field->setFocus();
}

void CommandPalette::search() {
  const QString query = m_field->text();
  // with nothing typed, the groups as headings, every command in its menu's order; a search is one list,
  // best first, each saying where it is
  const bool              grouped = query.trimmed().isEmpty();
  std::vector<Searchable> texts;
  for(const PaletteCommand& command : m_commands)
    texts.push_back(command.text);
  const std::vector<size_t> found = searchCommands(texts, query);
  m_list->clear();
  m_rows.clear();
  const QColor dimmed = palette().color(QPalette::Disabled, QPalette::Text);
  QString      group;
  for(const size_t i : found) {
    const PaletteCommand& command = m_commands[i];
    if(grouped && (m_rows.empty() || command.text.group != group)) {
      group       = command.text.group;
      auto* title = new QTreeWidgetItem(m_list, {group});
      title->setData(kLabelColumn, kCommandRole, kHeading);
      title->setFlags(Qt::ItemIsEnabled);
      QFont bold = title->font(kLabelColumn);
      bold.setBold(true);
      title->setFont(kLabelColumn, bold);
      title->setFirstColumnSpanned(true);
    }
    const QString label = command.checked ? tr("%1 ✓").arg(command.text.label) : command.text.label;
    auto*         item  = new QTreeWidgetItem(m_list, {label, grouped ? QString() : command.text.group, command.keys});
    item->setData(kLabelColumn, kCommandRole, int(i));
    item->setToolTip(kLabelColumn, command.text.keywords);
    item->setTextAlignment(kKeysColumn, Qt::AlignRight | Qt::AlignVCenter);
    if(!command.enabled)
      for(int c = 0; c < kColumns; ++c)
        item->setForeground(c, dimmed);
    else
      item->setForeground(kGroupColumn, dimmed);
    m_rows.push_back(int(i));
  }
  if(m_rows.empty()) {
    auto* none = new QTreeWidgetItem(m_list, {tr("No command matches “%1”").arg(query.trimmed())});
    none->setData(kLabelColumn, kCommandRole, kHeading);
    none->setFlags(Qt::NoItemFlags);
    none->setFirstColumnSpanned(true);
    return;
  }
  move(0);
}

void CommandPalette::move(int by) {
  if(m_rows.empty())
    return;
  // the commands' items in the list's order, headings passed over
  std::vector<QTreeWidgetItem*> items;
  for(int i = 0; i < m_list->topLevelItemCount(); ++i)
    if(QTreeWidgetItem* item = m_list->topLevelItem(i); item->data(kLabelColumn, kCommandRole).toInt() != kHeading)
      items.push_back(item);
  const auto at   = std::ranges::find(items, m_list->currentItem());
  const int  from = at == items.end() ? 0 : int(at - items.begin());
  // a step goes round the ends, as the old app's arrows did; a page stops at them
  const int count = int(items.size());
  const int to    = std::abs(by) <= 1 ? (from + by + count) % count : std::clamp(from + by, 0, count - 1);
  m_list->setCurrentItem(items[size_t(to)]);
  m_list->scrollToItem(items[size_t(to)]);
}

void CommandPalette::runCurrent() {
  const QTreeWidgetItem* item = m_list->currentItem();
  const int              i    = item ? item->data(kLabelColumn, kCommandRole).toInt() : kHeading;
  if(i == kHeading || !m_commands[size_t(i)].enabled)
    return;
  std::function<void()> run = m_commands[size_t(i)].run;
  close();
  // once the palette is gone, so a command that opens a dialog gets the focus
  QTimer::singleShot(0, m_window, std::move(run));
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
  if(watched != m_field || event->type() != QEvent::KeyPress)
    return QWidget::eventFilter(watched, event);
  switch(static_cast<QKeyEvent*>(event)->key()) {
    case Qt::Key_Down:
      move(1);
      return true;
    case Qt::Key_Up:
      move(-1);
      return true;
    case Qt::Key_PageDown:
      move(kPageCommands);
      return true;
    case Qt::Key_PageUp:
      move(-kPageCommands);
      return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      runCurrent();
      return true;
    case Qt::Key_Escape:
      close();
      return true;
    default:
      return QWidget::eventFilter(watched, event);
  }
}

}  // namespace fv::app
