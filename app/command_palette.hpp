#pragma once

#include "app/command_search.hpp"

#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

class QLabel;
class QLineEdit;
class QMenuBar;
class QTreeWidget;

namespace fv::app {

/// One thing the command palette runs: a menu's action, or a sidebar tab shown
struct PaletteCommand {
  Searchable            text;             ///< what it is found by, and its label and group shown
  QString               keys;             ///< its shortcuts as a menu shows them, ", " between
  bool                  enabled = true;   ///< whether it can run now: one that can't is listed dimmed
  bool                  checked = false;  ///< a toggle that is on
  std::function<void()> run;
};

/// Every action of `bar`'s menus as the palette lists them, in their menus' order: each under its menu's
/// path ("View › Frame guide"), its tooltip among the words it is found by; separators and hidden ones
/// left out. Each runs as a click on it would, if it still can.
std::vector<PaletteCommand> menuCommands(const QMenuBar& bar);

/// The command palette (the old app's CommandPalette.svelte, Help › Commands: Ctrl+K, F1 or ?): every
/// menu action and sidebar tab by name with its shortcut, found by typing a few letters of it
/// (searchCommands). With nothing typed it is the list of them by group, which reads as the keyboard's
/// shortcuts. The arrow keys move, Enter or a click runs, Escape or a click outside closes. One that
/// can't run now is listed, dimmed. A popup over the window's top, gathered anew each time it opens.
class CommandPalette final : public QWidget {
  Q_OBJECT

public:
  /// A palette over `window`, its commands from `gather` each time it opens
  CommandPalette(QWidget* window, std::function<std::vector<PaletteCommand>()> gather);

  /// Gathers the commands and opens over the window's top, its search field taking the keys
  void open();
  /// The commands listed now, best first (searched, or every one by group): the list's
  const std::vector<int>& rows() const { return m_rows; }
  /// What is listed now, as the palette has it
  const std::vector<PaletteCommand>& commands() const { return m_commands; }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  /// Lists the commands the field's text finds
  void search();
  /// The current row `by` commands on (headings passed over), round the ends
  void move(int by);
  /// Runs the current command, once the palette has closed, if it can run now
  void runCurrent();

  QWidget*                                     m_window = nullptr;
  std::function<std::vector<PaletteCommand>()> m_gather;
  QLineEdit*                                   m_field = nullptr;
  QTreeWidget*                                 m_list  = nullptr;
  std::vector<PaletteCommand>                  m_commands;
  std::vector<int>                             m_rows;  // the list's rows' commands, by their place in m_commands
};

}  // namespace fv::app
