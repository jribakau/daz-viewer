#include "app/wardrobe_list.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <regex>

namespace fv::app {

namespace {
// the shelves in the order the tab lists them, and their titles
constexpr std::array kShelves     = {Shelf::Hair, Shelf::Clothing, Shelf::Props, Shelf::Body};
constexpr std::array kShelfTitles = {std::string_view("Hair"), std::string_view("Clothing"), std::string_view("Props"),
                                     std::string_view("Body")};
static_assert(kShelfTitles.size() == kShelves.size());

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

// A library path as two are told apart: forward slashes, no leading one, lower case
std::string pathKey(std::string_view path) {
  std::string key = lowered(path);
  std::ranges::replace(key, '\\', '/');
  key.erase(0, key.find_first_not_of('/'));
  return key;
}
}  // namespace

std::string_view shelfTitle(Shelf shelf) {
  return kShelfTitles[size_t(shelf)];
}

bool saysBrowOrLash(std::string_view label) {
  // the old app's BROW_OR_LASH: brows and lashes by a whole word, "eye" before it or not
  static const std::regex browOrLash("(^|[^a-z])(eye)?(brow|lash)(s|es)?($|[^a-z])", std::regex::ECMAScript | std::regex::icase);
  return std::regex_search(std::string(label), browOrLash);
}

Shelf shelfOf(const WornPiece& piece) {
  if(piece.body || saysBrowOrLash(piece.label))
    return Shelf::Body;
  if(piece.hair)
    return Shelf::Hair;
  return piece.prop ? Shelf::Props : Shelf::Clothing;
}

std::string fileTitle(std::string_view path) {
  const size_t slash = path.find_last_of("/\\");
  std::string  name(slash == std::string_view::npos ? path : path.substr(slash + 1));
  const size_t dot = name.rfind('.');
  return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

std::vector<WornShelf> wornShelves(std::span<const WornPiece> pieces) {
  // each row: the pieces of one file together, the first's heading
  std::vector<WornEntry>   entries;
  std::vector<std::string> files;  // each row's file, as told apart; empty for a piece of the figure's own
  for(size_t p = 0; p < pieces.size(); ++p) {
    const WornPiece&  piece = pieces[p];
    const std::string file  = piece.asset.empty() ? std::string() : pathKey(piece.asset);
    const auto        same  = file.empty() ? files.end() : std::ranges::find(files, file);
    if(same != files.end()) {
      WornEntry& entry = entries[size_t(same - files.begin())];
      entry.pieces.push_back(p);
      entry.label = fileTitle(pieces[entry.pieces.front()].asset);  // a set is named for its file
      continue;
    }
    entries.push_back({.key = piece.key, .label = piece.label.empty() ? fileTitle(piece.asset) : piece.label, .pieces = {p}});
    files.push_back(file);
  }
  std::vector<WornShelf> shelves;
  for(const Shelf shelf : kShelves) {
    WornShelf under{.shelf = shelf};
    for(const WornEntry& entry : entries)
      if(shelfOf(pieces[entry.pieces.front()]) == shelf)
        under.entries.push_back(entry);
    if(!under.entries.empty())
      shelves.push_back(std::move(under));
  }
  return shelves;
}

size_t wardrobeCount(std::span<const WornShelf> shelves) {
  size_t count = 0;
  for(const WornShelf& shelf : shelves)
    if(shelf.shelf != Shelf::Body)
      count += shelf.entries.size();
  return count;
}

const WornEntry* entryOf(std::span<const WornShelf> shelves, std::span<const WornPiece> pieces, std::string_view key) {
  for(const WornShelf& shelf : shelves)
    for(const WornEntry& entry : shelf.entries)
      if(std::ranges::any_of(entry.pieces, [&](size_t p) { return p < pieces.size() && pieces[p].key == key; }))
        return &entry;
  return nullptr;
}

}  // namespace fv::app
