#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::app {

/// A piece a figure wears, as the Wardrobe tab lists it (daz::EditableFigure::Item, with what its
/// surfaces and the Library say of it)
struct WornPiece {
  std::string key;    ///< daz::EditableFigure::Item::key
  std::string label;  ///< its node's label
  std::string asset;  ///< the library path of the file it was put on from; empty: the figure's own file's
  bool        shown = true;
  bool        hair  = false;  ///< the Library has its file as hair, or each of its surfaces is a hair's
  bool        prop  = false;  ///< the Library has its file as a prop
  bool        body  = false;  ///< each of its surfaces is the figure's own (its eyes, mouth, lashes, brows)
};

/// The headings of the Wardrobe tab's list, in its order (the old app's wornShelves)
enum class Shelf : uint8_t { Hair, Clothing, Props, Body };
/// What a heading says
std::string_view shelfTitle(Shelf shelf);

/// A row of the list: one piece, or the pieces put on from one file (a hair's cap, base and curls), in
/// the order they went on
struct WornEntry {
  std::string         key;     ///< its first piece's
  std::string         label;   ///< the piece's label, or for several the file's title
  std::vector<size_t> pieces;  ///< into the pieces listed
};
/// A heading and its rows
struct WornShelf {
  Shelf                  shelf = Shelf::Clothing;
  std::vector<WornEntry> entries;
};

/// Whether a label names brows or lashes ("G9 Eyebrows Card", "Genesis 9 Eyelashes"), which are part of the
/// face, not what a figure wears: by a whole word, so "Brown" isn't
bool saysBrowOrLash(std::string_view label);
/// The heading a piece goes under: brows, lashes and what is part of the body the Body's, then hair, a
/// prop, the rest clothing
Shelf shelfOf(const WornPiece& piece);
/// A library file's title: its name without its folders and extension
std::string fileTitle(std::string_view path);

/// The Wardrobe tab's list: under each heading that has any, in the order they went on, the rows, the
/// pieces of one file together however far apart they are (a set goes under its first piece's heading);
/// pieces of the figure's own file stay apart
std::vector<WornShelf> wornShelves(std::span<const WornPiece> pieces);
/// The rows the tab counts as worn: what is put on (hair, clothing, props), not the body's
size_t wardrobeCount(std::span<const WornShelf> shelves);
/// The row a piece of `key` is in; none
const WornEntry* entryOf(std::span<const WornShelf> shelves, std::span<const WornPiece> pieces, std::string_view key);

}  // namespace fv::app
