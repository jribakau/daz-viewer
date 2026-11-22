#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::app {

/// What a worn piece is, by its file's path and its label (the old app's kindOf)
enum class WornKind : uint8_t {
  Clothing,  ///< anything else
  Hair,      ///< a hair folder, or "hair", "brow" or "lash" in its path or label, outside an anatomy folder
  Anatomy,   ///< an anatomy folder, or eyes, a mouth, tears, teeth, genitals in its path or label
};
/// What the piece labelled `label` of the file at library path `file` is (the figure's own file's for a
/// piece of it: a "Full Load" character's hair is hair, her eyes anatomy)
WornKind wornKindOf(std::string_view file, std::string_view label);

/// A piece a figure wears, as the Wardrobe tab lists it (daz::EditableFigure::Item, with what its
/// file, its surfaces and the Library say of it)
struct WornPiece {
  std::string key;           ///< daz::EditableFigure::Item::key
  std::string label;         ///< its node's label
  std::string asset;         ///< the library path of the file it was put on from; empty: the figure's own file's
  bool        shown = true;  ///< drawn: not one of the figure's hidden items
  bool hair = false;  ///< its file and label say hair (wornKindOf), the Library has its file as hair, or it is strands
  bool prop = false;  ///< the Library has its file as a prop
  bool anatomy = false;  ///< its file and label say it is part of the body (wornKindOf): eyes, a mouth, a geograft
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
/// The heading a piece goes under (the old app's wornShelf): brows, lashes and anatomy the Body's, then
/// hair, a prop, the rest clothing
Shelf shelfOf(const WornPiece& piece);
/// A library file's title: its name without its folders and extension
std::string fileTitle(std::string_view path);

/// The Wardrobe tab's list: under each heading that has any, in the order they went on, the rows, the
/// pieces of one file together however far apart they are (a set goes under its first piece's heading);
/// pieces of the figure's own file stay apart
std::vector<WornShelf> wornShelves(std::span<const WornPiece> pieces);
/// A material preset of a worn piece's product, as the Colour list offers it
struct ColourFile {
  std::string path;  ///< its library path
  std::string name;  ///< what the Library calls it
};
/// The colours a row offers (the old app's colorChoices), in `files`' order: those that land on its
/// surfaces (`lands`, one a file: a preset for another piece of an outfit, or a shader preset, doesn't),
/// each colour once: of the files of one name but for the renderer words in it, the Iray one, else
/// Filament's, else 3Delight's (the old app's pickFile)
/// @return places in `files`
std::vector<size_t> colourChoices(std::span<const ColourFile> files, std::span<const uint8_t> lands);

/// The rows the tab counts as worn: what is put on (hair, clothing, props), not the body's
size_t wardrobeCount(std::span<const WornShelf> shelves);
/// The row a piece of `key` is in; none
const WornEntry* entryOf(std::span<const WornShelf> shelves, std::span<const WornPiece> pieces, std::string_view key);

}  // namespace fv::app
