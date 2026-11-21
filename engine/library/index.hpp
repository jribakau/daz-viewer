#pragma once

#include "engine/library/kind.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace fv::library {

/// A file's product when it has none
constexpr uint32_t kNoProduct = std::numeric_limits<uint32_t>::max();

/// A file of the content library a user loads: a .duf (a figure, a prop, a preset, a scene) or a
/// script material preset (.dsa), outside the library's data/ and Runtime/ folders
struct File {
  std::string path;       ///< its library path: in its content folder, forward slashes; UTF-8
  std::string name;       ///< what it is called: its file name without the extension, DAZ's sorting "!" left off
  std::string thumbnail;  ///< the library path of its picture beside it ("x.duf.png", "x.png", "x.tip.png"); empty for none
  /// What told its kind: its product's content type for it ("Preset/Pose"), else the type it declares
  /// ("preset_pose"); empty when only its folders did
  std::string type;
  std::string search;                ///< its name, lowercase: what a search looks in
  uint32_t    root    = 0;           ///< its content folder, by index in Index::roots
  uint32_t    product = kNoProduct;  ///< its product, by index in Index::products
  Kind        kind    = Kind::Other;
};

/// A product: what DAZ's install metadata (a Runtime/Support/*.dsx manifest) says was installed
/// together, or, for files no manifest lists, the folder they share (Vendor/Product, without a
/// figure's, a category's or a material folder's names)
struct Product {
  std::string name;
  std::string artist;    ///< empty
  std::string store;     ///< whose store sells it ("DAZ 3D"); empty
  std::string token;     ///< the store's id for it ("100017"); empty
  std::string manifest;  ///< its manifest's library path; empty for a folder of files no manifest lists
  /// Its picture's library path: the store's, beside its manifest, else one of its files' thumbnails
  /// (a figure's, a piece's first); empty for none
  std::string           image;
  std::string           search;     ///< its name, artist and id, lowercase: what a search looks in
  uint32_t              root  = 0;  ///< its content folder, by index in Index::roots
  KindSet               kinds = 0;  ///< the kinds of its files
  std::vector<uint32_t> files;      ///< its files, by index in Index::files: by kind, then name
};

/// The content library's products and files, as the Library lists them
struct Index {
  /// How the index was made: how much was read anew and how much the cache kept, and how long it took
  struct Stats {
    size_t folders       = 0;                    ///< folders listed
    size_t manifests     = 0;                    ///< product manifests found
    size_t manifestsRead = 0;                    ///< of them, read anew: new or changed since the cache was written
    size_t heads         = 0;                    ///< files no manifest types, whose own head says what they are
    size_t headsRead     = 0;                    ///< of them, read anew
    double listMs = 0, readMs = 0, totalMs = 0;  ///< listing the folders, reading the files, all of it
    bool   cancelled = false;                    ///< stopped before it was done: the index is empty
  };

  std::vector<std::filesystem::path> roots;     ///< the content folders, in the order searched
  std::vector<Product>               products;  ///< by name
  std::vector<File>                  files;     ///< by library path, a path in the first folder that has it
  Stats                              stats;

  /// Where a library path of the content folder `root` is on disk
  std::filesystem::path onDisk(uint32_t root, std::string_view path) const;
};

/// Indexes the content folders `roots` (searched in order, as daz::Library searches them): lists their
/// files on core::parallelFor's threads, a folder each, reads their products' manifests and, for the
/// files no manifest types, the type each declares, and sorts each by its kind (classify()). What was
/// read is kept in `cacheFolder` between runs (daz/disk_cache), checked against each file's size and
/// time, so a second index reads only what changed; none for nowhere.
/// @param stop stops it early: the index is then empty, and the cache isn't written
Index buildIndex(std::vector<std::filesystem::path> roots, const std::filesystem::path& cacheFolder, std::stop_token stop = {});

/// What the Library shows: files of `kinds`, and only those whose names (or their product's) hold
/// every word of `text`, in any case
struct Query {
  KindSet     kinds = kAllKinds;
  std::string text;
};

/// The products that have a file the query matches, in the index's order
std::vector<uint32_t> findProducts(const Index& index, const Query& query);
/// The files the query matches, in the index's order; with a `product`, only its own, in its order
std::vector<uint32_t> findFiles(const Index& index, const Query& query, uint32_t product = kNoProduct);

/// How many products and files of each kind a search's text matches; with a `product`, of its files
struct KindCounts {
  std::array<size_t, kKindCount> products{};
  std::array<size_t, kKindCount> files{};
  size_t                         allProducts = 0, allFiles = 0;
};
KindCounts countKinds(const Index& index, std::string_view text, uint32_t product = kNoProduct);

}  // namespace fv::library
