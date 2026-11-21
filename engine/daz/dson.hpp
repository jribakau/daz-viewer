#pragma once

#include <simdjson.h>

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fv::daz {

/// A place in a DSON file's tree: an object, an array, a number, a string. A view into its DsonFile,
/// good while the file lives.
using Element = simdjson::dom::element;

/// A DAZ Scene Object Notation file read whole: a .duf (a scene, a character, a preset) or a .dsf (an
/// asset: a figure, its geometry, its morphs), JSON, gzipped or not. Parsed by simdjson into a tree
/// that never changes and keeps each object's keys in the file's order, which decides how a material's
/// channels override each other. Its `*_library` arrays' entries are found by id (entry()).
///
/// Held by shared_ptr: the elements it gives out point into it.
class DsonFile {
public:
  /// Parses `bytes`, the file as it is on disk; `name` is its path in the content library, which a
  /// reference made in it ("#id") means. With `skipped` named, every member of that name whose value
  /// is an object or an array has it empty: what a skim doesn't read and needn't parse (a morph's
  /// "deltas", nearly all of a hair's 40 MB morph file).
  /// @return the file, or why it couldn't be read
  [[nodiscard]] static std::expected<std::shared_ptr<const DsonFile>, std::string> parse(std::span<const std::byte> bytes,
                                                                                         std::string      name,
                                                                                         std::string_view skipped = {});
  DsonFile(const DsonFile&)            = delete;
  DsonFile& operator=(const DsonFile&) = delete;

  Element            root() const { return m_root; }
  const std::string& name() const { return m_name; }
  /// The entry with `id` in its `library` array ("node_library"), or with no library given in any of
  /// its *_library arrays; the first of that id wins, as DAZ Studio takes it
  std::optional<Element> entry(std::string_view id, std::string_view library = {}) const;

private:
  DsonFile() = default;

  simdjson::dom::document m_document;
  Element                 m_root;
  std::string             m_name;
  // each *_library array's entries by id, the arrays in the file's order
  std::vector<std::pair<std::string, std::unordered_map<std::string, Element>>> m_libraries;
};

/// A gzip file's bytes inflated, or `bytes` as they are when they aren't gzip; `padding` more bytes
/// after them, zero, which a parser may read past the end (simdjson's SIMDJSON_PADDING)
/// @return the bytes, or why a gzip stream couldn't be inflated
[[nodiscard]] std::expected<std::vector<std::byte>, std::string> inflated(std::span<const std::byte> bytes, size_t padding = 0);

/// An object's member `key`; none when `e` isn't an object or hasn't it
std::optional<Element> member(Element e, std::string_view key);
/// A string member, or `fallback`
std::string_view textOf(Element e, std::string_view key, std::string_view fallback = {});
/// A number member (whole or not), or `fallback`
double numberOf(Element e, std::string_view key, double fallback = 0.0);

/// The most numbers a table's row may hold: a polygon's group, material and vertices (DSON's polygons
/// are triangles and quads, a few n-gons)
constexpr size_t kMostRowCells = 64;
/// The most a strand hair's polyline may: its group, its material and its points (a strand of DAZ's
/// is tens of points, a long one's a few hundred)
constexpr size_t kMostStrandCells = 4096;

/// Calls `row` with each row of a table of numbers (`[[x, y, z], [x, y, z], ...]`, as DSON keeps its
/// vertices, polygons, strands, UVs, weights and deltas), a row of up to `mostCells` numbers at a time
/// @return false when `table` isn't one: an array of arrays of numbers, none of them too long
bool eachRow(Element table, const std::function<void(std::span<const double>)>& row, size_t mostCells = kMostRowCells);

}  // namespace fv::daz
