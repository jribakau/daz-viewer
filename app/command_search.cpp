#include "app/command_search.hpp"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

namespace fv::app {

namespace {
// The scores of a match, best first: the old app's four (its 4 to 1), then the fuzzy ones below them
constexpr int kLabelStarts    = 70;  // the label begins with what was typed
constexpr int kWordStarts     = 60;  // a word of the label begins with the first word typed
constexpr int kLabelHolds     = 50;  // the label holds what was typed
constexpr int kWordsAnywhere  = 40;  // every word typed is in its label, group or keywords
constexpr int kInitials       = 30;  // what was typed is letters of the label's words' beginnings, in order
constexpr int kLettersInOrder = 20;  // what was typed is letters of the label, in order
constexpr int kNothingTyped   = 1;   // everything, as the list has it

// Whether `letters` are each in `text` in their order: on the beginnings of its words alone when
// `initials` (a word's first letter, or one after another of its first letters: "rim" for Render Image)
bool inOrder(const QString& letters, const QString& text, bool initials) {
  if(letters.isEmpty())
    return false;
  qsizetype at = 0;
  for(qsizetype i = 0; i < text.size() && at < letters.size(); ++i) {
    const bool wordStart = i == 0 || !text[i - 1].isLetterOrNumber();
    // with initials, a letter after a match on a word's start may go on along that word
    const bool goesOn = initials && i > 0 && at > 0 && text[i - 1] == letters[at - 1] && text[i].isLetterOrNumber();
    if(text[i] == letters[at] && (!initials || wordStart || goesOn))
      ++at;
  }
  return at == letters.size();
}
}  // namespace

int scoreCommand(const Searchable& command, const QString& query) {
  const QString typed = query.trimmed().toLower();
  if(typed.isEmpty())
    return kNothingTyped;
  const QString label = command.label.toLower();
  const QString hay = label + QLatin1Char(' ') + command.group.toLower() + QLatin1Char(' ') + command.keywords.toLower();
  const QStringList words = typed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if(std::ranges::all_of(words, [&](const QString& word) { return hay.contains(word); })) {
    if(label.startsWith(typed))
      return kLabelStarts;
    const QStringList labelWords = label.split(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")), Qt::SkipEmptyParts);
    if(std::ranges::any_of(labelWords, [&](const QString& word) { return word.startsWith(words.front()); }))
      return kWordStarts;
    if(label.contains(typed))
      return kLabelHolds;
    return kWordsAnywhere;
  }
  QString letters = typed;
  letters.remove(QLatin1Char(' '));
  if(inOrder(letters, label, true))
    return kInitials;
  if(inOrder(letters, label, false))
    return kLettersInOrder;
  return 0;
}

std::vector<size_t> searchCommands(std::span<const Searchable> list, const QString& query) {
  std::vector<int> scores(list.size());
  std::ranges::transform(list, scores.begin(), [&](const Searchable& command) { return scoreCommand(command, query); });
  std::vector<size_t> found;
  for(size_t i = 0; i < list.size(); ++i)
    if(scores[i] > 0)
      found.push_back(i);
  std::ranges::stable_sort(found, [&](size_t a, size_t b) { return scores[a] > scores[b]; });
  return found;
}

QString plainLabel(const QString& menuText) {
  QString label;
  label.reserve(menuText.size());
  for(qsizetype i = 0; i < menuText.size(); ++i) {
    if(menuText[i] != QLatin1Char('&')) {
      label += menuText[i];
      continue;
    }
    // "&&" is one & shown; a lone & is a mnemonic's mark
    if(i + 1 < menuText.size() && menuText[i + 1] == QLatin1Char('&')) {
      label += QLatin1Char('&');
      ++i;
    }
  }
  for(const QString& dots : {QStringLiteral("..."), QStringLiteral("…")})
    if(label.endsWith(dots))
      label.chop(dots.size());
  return label.trimmed();
}

}  // namespace fv::app
