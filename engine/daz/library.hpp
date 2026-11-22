#pragma once

#include "engine/daz/dson.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// What a DSON URI points at ("/data/DAZ%203D/Genesis%209/Base/Genesis9.dsf#Genesis9"): a file in the
/// content library, and an entry in it
struct AssetRef {
  std::string file;  ///< its path in the library, decoded, without a leading slash; UTF-8
  std::string id;    ///< the entry's id, decoded; empty for the whole file

  bool operator==(const AssetRef&) const = default;
};

/// A URI component with its percent-escapes decoded; as it is when one is broken
std::string decodeUri(std::string_view text);
/// The asset `uri` points at: "#id" alone means an entry of `currentFile`, a property path after the
/// id ("#Genesis9:?value") is left off. None for a scene's own names ("name://@selection") and other
/// schemes, which aren't library files.
std::optional<AssetRef> parseRef(std::string_view uri, std::string_view currentFile);

/// Where a file of a DAZ content library lies: the content folder it is in, and its library path there
struct LibraryPlace {
  std::filesystem::path root;  ///< the content folder
  std::string           path;  ///< its library path in it (UTF-8, forward slashes)
  bool                  ours                                  = false;  ///< `root` is one of the library's own folders
  bool                  operator==(const LibraryPlace&) const = default;
};

/// A DAZ content library: folders searched in order for a library path ("data/DAZ 3D/…"), as DAZ
/// Studio searches its content directories
class Library {
public:
  /// How many folders above a file not in the library placeOf looks for a content folder of its own
  /// (the old app's libraryFor): a preset lies a few deep (People/Genesis 9/Poses/<product>/x.duf)
  static constexpr int kMostFoldersUp = 8;

  explicit Library(std::vector<std::filesystem::path> roots)
      : m_roots(std::move(roots)) {}
  const std::vector<std::filesystem::path>& roots() const { return m_roots; }
  /// The file at library path `file` (UTF-8, forward slashes) in the first folder that has it; none
  /// when none does, and for a path that would leave the folders (absolute, or climbing with "..")
  std::optional<std::filesystem::path> find(std::string_view file) const;
  /// Where the file at `file` (a path on disk) lies: in the first of the library's folders that holds
  /// it, else in the nearest folder above it, up to kMostFoldersUp, that has a `data` folder (another
  /// content library, not set up as one of these: the old app's libraryFor); none for neither
  std::optional<LibraryPlace> placeOf(const std::filesystem::path& file) const;

private:
  std::vector<std::filesystem::path> m_roots;
};

/// The library's files as they are asked for: each read and parsed once, on whichever thread first
/// asks (others asking meanwhile wait for it), and kept while a load uses the store (InUse), so loads
/// side by side share them; and the entries references point at. Any thread may use it.
class AssetStore {
public:
  /// A load's use of the store: while one lives, the files read are kept for every load to share;
  /// once the last goes, they are let go (a set's parsed files hold about ten times their size, and
  /// what was made of them is the model's). What remember() keeps stays.
  class InUse {
  public:
    explicit InUse(AssetStore& store);
    InUse(const InUse&)            = delete;
    InUse& operator=(const InUse&) = delete;
    ~InUse();

  private:
    AssetStore& m_store;
  };

  /// The store of `library`'s files; with a `cacheFolder`, what is slow to make of them (a Morphs
  /// folder's index, what an item's vertices are fitted by) is kept there between runs too
  explicit AssetStore(Library library, std::filesystem::path cacheFolder = {})
      : m_library(std::move(library))
      , m_cacheFolder(std::move(cacheFolder)) {}

  const Library& library() const { return m_library; }
  /// Where what is made of the files is kept between runs; empty for nowhere
  const std::filesystem::path& cacheFolder() const { return m_cacheFolder; }
  /// The file at library path `file`, parsed
  /// @return the file, or why not: it isn't in the library, or can't be read
  std::expected<std::shared_ptr<const DsonFile>, std::string> file(const std::string& file);

  /// An entry a reference points at, and the file that holds it
  struct Found {
    std::shared_ptr<const DsonFile> file;
    Element                         entry;
  };
  /// The entry `ref` points at, in its file's `library` array ("node_library"), or in any of its
  /// *_library arrays with none given
  std::expected<Found, std::string> resolve(const AssetRef& ref, std::string_view library = {});

  using Parsed = std::expected<std::shared_ptr<const DsonFile>, std::string>;
  /// Reads and parses the file at library path `file`, not keeping it: for a pass over many files
  /// (a Morphs folder's) that keeps only what it takes from them, and skips what it doesn't read
  /// (DsonFile::parse's `skipped`)
  Parsed read(const std::string& file, std::string_view skipped = {}) const;

  /// What `make` builds for `key`, built once on the thread that asks first (others asking meanwhile
  /// wait for it) and kept for as long as the store: a folder's morph index
  template <class T>
  std::shared_ptr<const T> remember(const std::string& key, const std::function<std::shared_ptr<const T>()>& make) {
    std::optional<std::promise<std::shared_ptr<const void>>> mine;  // this thread builds it: none had asked
    std::shared_future<std::shared_ptr<const void>>          kept;
    {
      std::lock_guard lock(m_mutex);
      if(const auto found = m_kept.find(key); found != m_kept.end())
        kept = found->second;
      else {
        mine.emplace();
        kept = mine->get_future().share();
        m_kept.emplace(key, kept);
      }
    }
    if(mine)
      mine->set_value(make());
    return std::static_pointer_cast<const T>(kept.get());
  }

private:
  Library               m_library;
  std::filesystem::path m_cacheFolder;
  std::mutex            m_mutex;
  size_t                m_inUse = 0;                          // InUse's living, under m_mutex
  std::map<std::string, std::shared_future<Parsed>> m_files;  // by library path, lowercased (Windows' folders don't tell case apart)
  std::map<std::string, std::shared_future<std::shared_ptr<const void>>> m_kept;  // what remember() built, by key
};

}  // namespace fv::daz
