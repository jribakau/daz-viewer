#pragma once

#include <QString>

#include <cstddef>
#include <span>
#include <vector>

namespace fv::app {

/// What the command palette finds a command by: its label, the menu or group it is in, and more words
struct Searchable {
  QString label;
  QString group;
  QString keywords;
};

/// How well `command` matches what was typed, `query` (the old app's commandSearch.ts, made fuzzy): 0 for
/// no match, higher for a better one. Every word typed in its label, group or keywords matches: best when
/// the label begins with what was typed, then when a word of it begins with the first word typed, then
/// when the label holds what was typed, then anywhere. Failing that, what was typed (its spaces aside) as
/// letters of the label in order matches too, below those: best on its words' first letters ("ri" for
/// Render Image), else anywhere in it ("rndr"). Nothing typed matches everything alike. Case is ignored.
int scoreCommand(const Searchable& command, const QString& query);

/// The commands of `list` that match `query`, best first, by their place in it: equal ones keep the
/// list's order (a menu's)
std::vector<size_t> searchCommands(std::span<const Searchable> list, const QString& query);

/// A menu's text as the palette shows it: its mnemonic's & taken out ("&&" kept as one), and the dots
/// of an item that asks something first ("Save &As..." is "Save As")
QString plainLabel(const QString& menuText);

}  // namespace fv::app
