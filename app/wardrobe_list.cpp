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

WornKind wornKindOf(std::string_view file, std::string_view label) {
  // the old app's kindOf (figure_wardrobe.cpp), over "<file>/<label>" in lower case
  static const std::regex hair(R"(/hair/|\bhair\b|brow|lash)", std::regex::ECMAScript | std::regex::optimize);
  static const std::regex anatomyFolder(R"(/anatomy/)", std::regex::ECMAScript | std::regex::optimize);
  static const std::regex anatomy(R"(/anatomy/|\beyes?\b|mouth|tear|genital|anatomical|teeth)",
                                  std::regex::ECMAScript | std::regex::optimize);
  std::string             path = lowered(file);
  std::ranges::replace(path, '\\', '/');
  path += '/';
  path += lowered(label);
  if(std::regex_search(path, hair) && !std::regex_search(path, anatomyFolder))
    return WornKind::Hair;
  return std::regex_search(path, anatomy) ? WornKind::Anatomy : WornKind::Clothing;
}

Shelf shelfOf(const WornPiece& piece) {
  if(piece.anatomy || saysBrowOrLash(piece.label))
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

namespace {
// What renderer a preset's file is for, by its path (the old app's rendererOf), the most wanted first
enum class Renderer : uint8_t { Iray, Filament, Delight, Unsaid };
Renderer rendererOf(std::string_view path) {
  const std::string             lower = lowered(path);
  std::vector<std::string_view> parts;
  for(size_t start = 0; start <= lower.size();) {
    const size_t slash = lower.find_first_of("/\\", start);
    parts.push_back(std::string_view(lower).substr(start, slash == std::string::npos ? std::string::npos : slash - start));
    if(slash == std::string::npos)
      break;
    start = slash + 1;
  }
  const auto any = [&](auto is) { return std::ranges::any_of(parts, is); };
  if(any([](std::string_view p) { return p.find("iray") != std::string_view::npos || p == "mdl"; }))
    return Renderer::Iray;
  if(any([](std::string_view p) { return p.find("filament") != std::string_view::npos; }))
    return Renderer::Filament;
  if(any([](std::string_view p) { return p.find("3delight") != std::string_view::npos; }))
    return Renderer::Delight;
  return Renderer::Unsaid;
}

// A preset's name as two files of one colour for other renderers share it: lower case, its words but
// those that name a renderer or say it is a material (the old app's NOISE, those of them)
std::string colourKey(std::string_view name) {
  static constexpr std::string_view kNoise[] = {"iray", "3delight", "3dl",      "mdl",      "filament",
                                                "mat",  "mats",     "material", "materials"};
  std::string                       out, word;
  const auto                        flush = [&] {
    if(!word.empty() && !std::ranges::contains(kNoise, word))
      out += (out.empty() ? "" : " ") + word;
    word.clear();
  };
  for(const char c : lowered(name))
    if(std::isalnum(static_cast<unsigned char>(c)))
      word.push_back(c);
    else
      flush();
  flush();
  return out;
}
}  // namespace

std::vector<size_t> colourChoices(std::span<const ColourFile> files, std::span<const uint8_t> lands) {
  std::vector<size_t>      out;
  std::vector<std::string> keys;  // each chosen one's colour
  for(size_t f = 0; f < files.size(); ++f) {
    if(f >= lands.size() || !lands[f])
      continue;
    std::string key = colourKey(files[f].name);
    if(key.empty())
      key = lowered(files[f].name);
    const auto same = std::ranges::find(keys, key);
    if(same == keys.end()) {
      out.push_back(f);
      keys.push_back(std::move(key));
      continue;
    }
    // the same colour for another renderer: the more wanted one, in the first one's place
    size_t& kept = out[size_t(same - keys.begin())];
    if(rendererOf(files[f].path) < rendererOf(files[kept].path))
      kept = f;
  }
  return out;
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
