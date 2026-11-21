#include "engine/library/index.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/disk_cache.hpp"
#include "engine/library/facts.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <iterator>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace fv::library {

namespace {
// The index's cache file (daz/disk_cache): the kind its file is named by, and the version of what is
// read from the library's files into it (a manifest's products, a file's declared type). Bump it
// whenever the same files would be read otherwise (parseManifest, declaredType, isScriptMaterialPreset,
// kHeadBytes). How files are sorted into kinds and products is made anew each run, and needs none.
constexpr std::string_view kCacheKind    = "library";
constexpr uint32_t         kCacheVersion = 1;
// The most a cache file holds, past which it is taken as damaged: entries (manifests, heads), a
// manifest's products, a product's assets, an asset's categories or compatibilities
constexpr uint64_t kMostCachedEntries = 1 << 22, kMostCachedProducts = 1 << 16, kMostCachedAssets = 1 << 20,
                   kMostCachedNames = 1 << 12;
// How deep a content folder's folders are listed: far past a DAZ library's own (People/Genesis 9/
// Clothing/Vendor/Product/Materials/Iray is 7), so a junction that loops back on itself ends
constexpr size_t kMostDepth = 32;
// The library's top folders that hold nothing a user loads (lowercase): the assets' data, and the
// textures and metadata
constexpr std::string_view kDataFolder = "data", kRuntimeFolder = "runtime";
// Where a content folder's install metadata is
constexpr std::string_view kSupportFolder = "Runtime/Support";
// the extensions the index looks at, lowercase: what a user loads, thumbnails, manifests, products' pictures
constexpr std::string_view kDuf = ".duf", kDsa = ".dsa", kPng = ".png", kDsx = ".dsx";
constexpr std::string_view kProductPictures[] = {".jpg", ".jpeg", ".png"};
// a file's larger thumbnail, beside it as "x.tip.png"
constexpr std::string_view kTipPicture = ".tip.png";
// DAZ sorts a file first with a leading "!" ("!Genesis 9"), which the Library leaves off its name
constexpr char kSortFirst = '!';
// Folders that sort a product's files by renderer (lowercase), whose names say nothing of the product
constexpr std::string_view kRendererFolders[] = {"iray", "3delight", "filament", "mdl", "nvidia iray", "pbr", "octane"};
// The folders of a library's layout a file no manifest lists is sorted by before its product's own:
// People/<figure>/<category>/..., or a top folder's <category>/...
constexpr std::string_view kPeople       = "people";
constexpr size_t           kPeopleLayout = 3, kTopLayout = 1;
// How many of the folders below them name a product: Vendor/Product
constexpr size_t kProductFolders = 2;
// The kinds a product's picture is best taken from when its store's is missing: things, not presets
constexpr KindSet kPictureKinds =
    kindBit(Kind::Figure) | kindBit(Kind::Wardrobe) | kindBit(Kind::Hair) | kindBit(Kind::Prop) | kindBit(Kind::Set);

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

std::string utf8Of(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}

std::filesystem::path pathOf(std::string_view utf8) {
  return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

double msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// A file's or a product's name as the Library shows it: DAZ's sorting "!" left off
std::string displayName(std::string_view name) {
  while(!name.empty() && (name.front() == kSortFirst || name.front() == ' '))
    name.remove_prefix(1);
  return std::string(name);
}

std::string_view fileName(std::string_view path) {
  return path.substr(path.rfind('/') + 1);  // the whole path when it has no folder
}

std::string_view stemOf(std::string_view name) {
  return name.substr(0, name.rfind('.'));
}

// A file found by the listing
struct Listed {
  std::string                   path;            // its library path
  std::string                   thumbnail;       // the library path of its picture; empty
  std::optional<daz::FileStamp> stamp;           // as its folder's listing has it; none when it couldn't say
  bool                          script = false;  // a .dsa
};

// A folder to list, and its library path
struct Folder {
  std::filesystem::path path;
  std::string           relative;
  size_t                depth = 0;
};

// Lists one folder: its files a user loads, each with its thumbnail among the pictures beside it, and
// the folders below it to list next
void listFolder(const Folder& folder, std::vector<Listed>& files, std::vector<Folder>& below) {
  std::vector<Listed>                          found;
  std::unordered_map<std::string, std::string> pictures;    // the .png files here, by lowercase name
  std::error_code                              unreadable;  // a folder that can't be read is passed over
  for(auto entry = std::filesystem::directory_iterator(folder.path, unreadable);
      !unreadable && entry != std::filesystem::directory_iterator(); entry.increment(unreadable)) {
    std::string name = utf8Of(entry->path().filename());
    if(name.empty() || name.front() == '.')
      continue;  // hidden, and a Mac's "._x.duf" beside each file
    const std::string lower    = lowered(name);
    std::string       relative = folder.relative.empty() ? name : folder.relative + '/' + name;
    std::error_code   unknown;
    if(entry->is_directory(unknown)) {
      if(folder.relative.empty() && (lower == kDataFolder || lower == kRuntimeFolder))
        continue;
      if(folder.depth + 1 < kMostDepth)
        below.push_back({entry->path(), std::move(relative), folder.depth + 1});
    } else if(lower.ends_with(kPng))
      pictures.emplace(lower, std::move(name));
    else if(lower.ends_with(kDuf) || lower.ends_with(kDsa))
      found.push_back({.path = std::move(relative), .stamp = daz::stampOf(*entry), .script = lower.ends_with(kDsa)});
  }
  for(Listed& file : found) {
    const std::string name = lowered(fileName(file.path));
    const std::string stem(stemOf(name));
    for(const std::string& picture : {name + std::string(kPng), stem + std::string(kPng), stem + std::string(kTipPicture)})
      if(const auto at = pictures.find(picture); at != pictures.end()) {
        file.thumbnail = folder.relative.empty() ? at->second : folder.relative + '/' + at->second;
        break;
      }
  }
  std::ranges::move(found, std::back_inserter(files));
}

// Every file a user loads in a content folder: its folders listed a level at a time, each level's
// side by side
std::vector<Listed> listRoot(const std::filesystem::path& root, const std::stop_token& stop, size_t& folders) {
  std::vector<Listed> files;
  std::vector<Folder> level = {{.path = root}};
  while(!level.empty() && !stop.stop_requested()) {
    folders += level.size();
    std::vector<std::vector<Listed>> found(level.size());
    std::vector<std::vector<Folder>> below(level.size());
    core::parallelFor(level.size(), core::backgroundThreads(), [&](size_t i) {
      if(!stop.stop_requested())
        listFolder(level[i], found[i], below[i]);
    });
    std::vector<Folder> next;
    for(size_t i = 0; i < level.size(); ++i) {
      std::ranges::move(found[i], std::back_inserter(files));
      std::ranges::move(below[i], std::back_inserter(next));
    }
    level = std::move(next);
  }
  return files;
}

// A content folder's install metadata: its products' manifests, and their pictures by lowercase stem
struct Support {
  std::vector<Listed>                          manifests;
  std::unordered_map<std::string, std::string> pictures;
};

Support listSupport(const std::filesystem::path& root) {
  Support         out;
  std::error_code unreadable;
  for(auto entry = std::filesystem::directory_iterator(root / pathOf(kSupportFolder), unreadable);
      !unreadable && entry != std::filesystem::directory_iterator(); entry.increment(unreadable)) {
    const std::string name     = utf8Of(entry->path().filename());
    const std::string lower    = lowered(name);
    std::string       relative = std::string(kSupportFolder) + '/' + name;
    if(lower.ends_with(kDsx))
      out.manifests.push_back({.path = std::move(relative), .stamp = daz::stampOf(*entry)});
    else if(std::ranges::any_of(kProductPictures, [&](std::string_view extension) { return lower.ends_with(extension); }))
      out.pictures.try_emplace(std::string(stemOf(lower)), std::move(relative));
  }
  // the order two manifests describing one file are taken in doesn't hang on the folder's
  std::ranges::sort(out.manifests, {}, [](const Listed& manifest) { return lowered(manifest.path); });
  return out;
}

// What the cache keeps of a manifest and of a file's head, and the stamp of the file it was read from
struct CachedManifest {
  daz::FileStamp               stamp;
  std::vector<ManifestProduct> products;
};
struct CachedHead {
  daz::FileStamp stamp;
  std::string    type;
};
struct Cache {
  std::unordered_map<std::string, CachedManifest> manifests;  // by entryKey()
  std::unordered_map<std::string, CachedHead>     heads;
};

// What a file is kept in the cache, and looked up, by: its content folder and its library path
std::string entryKey(uint32_t root, std::string_view path) {
  return std::format("{}|{}", root, path);
}

void putNames(daz::CacheWriter& out, const std::vector<std::string>& names) {
  out.put(uint64_t(names.size()));
  for(const std::string& name : names)
    out.put(name);
}

bool getNames(daz::CacheReader& in, std::vector<std::string>& names) {
  uint64_t count = 0;
  if(!in.get(count) || count > kMostCachedNames)
    return false;
  names.resize(size_t(count));
  return std::ranges::all_of(names, [&](std::string& name) { return in.get(name); });
}

bool getProduct(daz::CacheReader& in, ManifestProduct& product) {
  uint64_t assets = 0;
  if(!in.get(product.name) || !in.get(product.token) || !in.get(product.store) || !in.get(product.artist)
     || !in.get(assets) || assets > kMostCachedAssets)
    return false;
  product.assets.resize(size_t(assets));
  return std::ranges::all_of(product.assets, [&](ManifestAsset& asset) {
    return in.get(asset.path) && in.get(asset.contentType) && getNames(in, asset.categories) && getNames(in, asset.compatibilities);
  });
}

// The cache's entries; none for a cache that is missing, another version's or damaged
Cache readIndexCache(const std::filesystem::path& file, std::string_view key) {
  const auto bytes = daz::readCache(file);
  if(!bytes)
    return {};
  daz::CacheReader in(*bytes, kCacheVersion, key);
  Cache            out;
  uint64_t         manifests = 0, heads = 0;
  if(!in.get(manifests) || manifests > kMostCachedEntries)
    return {};
  for(uint64_t m = 0; m < manifests; ++m) {
    std::string    entry;
    CachedManifest cached;
    uint64_t       products = 0;
    if(!in.get(entry) || !in.get(cached.stamp) || !in.get(products) || products > kMostCachedProducts)
      return {};
    cached.products.resize(size_t(products));
    if(!std::ranges::all_of(cached.products, [&](ManifestProduct& product) { return getProduct(in, product); }))
      return {};
    out.manifests.emplace(std::move(entry), std::move(cached));
  }
  if(!in.get(heads) || heads > kMostCachedEntries)
    return {};
  for(uint64_t h = 0; h < heads; ++h) {
    std::string entry;
    CachedHead  cached;
    if(!in.get(entry) || !in.get(cached.stamp) || !in.get(cached.type))
      return {};
    out.heads.emplace(std::move(entry), std::move(cached));
  }
  return in.done() ? std::move(out) : Cache();
}

// A manifest found, and what was read of it
struct ManifestAt {
  uint32_t                     root   = 0;
  const Listed*                listed = nullptr;
  std::string                  key;  // entryKey()
  std::vector<ManifestProduct> products;
  bool                         read = false, failed = false;  // read anew; and couldn't be
};

// A file the index lists, and what was read of it
struct FileAt {
  uint32_t             root    = 0;
  const Listed*        listed  = nullptr;
  uint32_t             product = kNoProduct;  // the manifest's product that lists it
  const ManifestAsset* asset   = nullptr;     // and what it says of it
  std::string          lower;                 // its library path, lowercase: what the index is sorted by
  std::string          type;                  // the type its head declares, when it was read
  bool                 headed = false, read = false, failed = false;  // its head is wanted; read anew; and couldn't be
};

void writeIndexCache(const std::filesystem::path&   file,
                     std::string_view               key,
                     const std::vector<ManifestAt>& manifests,
                     const std::vector<FileAt>&     files) {
  const auto       keeps = [](const auto& entry) { return !entry.failed && entry.listed->stamp; };
  daz::CacheWriter out(kCacheVersion, key);
  out.put(uint64_t(std::ranges::count_if(manifests, keeps)));
  for(const ManifestAt& manifest : manifests) {
    if(!keeps(manifest))
      continue;
    out.put(manifest.key);
    out.put(*manifest.listed->stamp);
    out.put(uint64_t(manifest.products.size()));
    for(const ManifestProduct& product : manifest.products) {
      out.put(product.name);
      out.put(product.token);
      out.put(product.store);
      out.put(product.artist);
      out.put(uint64_t(product.assets.size()));
      for(const ManifestAsset& asset : product.assets) {
        out.put(asset.path);
        out.put(asset.contentType);
        putNames(out, asset.categories);
        putNames(out, asset.compatibilities);
      }
    }
  }
  const auto headKept = [&](const FileAt& entry) { return entry.headed && keeps(entry); };
  out.put(uint64_t(std::ranges::count_if(files, headKept)));
  for(const FileAt& entry : files)
    if(headKept(entry)) {
      out.put(entryKey(entry.root, entry.listed->path));
      out.put(*entry.listed->stamp);
      out.put(entry.type);
    }
  daz::writeCache(file, out.bytes());
}

// The folder a file no manifest lists shares with the rest of its product's: Vendor/Product below the
// library's layout, cut at a material folder, a renderer's left out, so its Genesis 8 and 9 copies and
// its presets meet; its key (lowercase) and its name. A file outside any such is its folder's.
std::pair<std::string, std::string> looseFolder(std::string_view path) {
  std::vector<std::string_view> folders;
  for(size_t start = 0, slash = path.find('/'); slash != std::string_view::npos; start = slash + 1, slash = path.find('/', start))
    folders.push_back(path.substr(start, slash - start));
  const bool                    people = folders.size() >= kPeopleLayout && lowered(folders[0]) == kPeople;
  std::vector<std::string_view> product;
  for(size_t f = std::min(people ? kPeopleLayout : kTopLayout, folders.size()); f < folders.size(); ++f) {
    const std::string lower = lowered(folders[f]);
    if(isMaterialFolder(lower))
      break;
    if(!std::ranges::contains(kRendererFolders, lower) && product.size() < kProductFolders)
      product.push_back(folders[f]);
  }
  if(product.empty())
    product = folders;
  std::string key;
  for(const std::string_view folder : product)
    key += (key.empty() ? "" : "/") + lowered(folder);
  return {key, product.empty() ? std::string() : std::string(product.back())};
}
}  // namespace

std::filesystem::path Index::onDisk(uint32_t root, std::string_view path) const {
  return roots.at(root) / pathOf(path);
}

Index buildIndex(std::vector<std::filesystem::path> roots, const std::filesystem::path& cacheFolder, std::stop_token stop) {
  const auto started = std::chrono::steady_clock::now();
  Index      out;
  out.roots             = std::move(roots);
  Index::Stats& stats   = out.stats;
  const auto    stopped = [&] {
    Index none;
    none.roots           = std::move(out.roots);
    none.stats.cancelled = true;
    return none;
  };

  // every folder listed: each content folder's files and its install metadata
  std::vector<std::vector<Listed>> listed(out.roots.size());
  std::vector<Support>             support(out.roots.size());
  for(size_t r = 0; r < out.roots.size(); ++r) {
    listed[r]  = listRoot(out.roots[r], stop, stats.folders);
    support[r] = listSupport(out.roots[r]);
  }
  stats.listMs = msSince(started);
  if(stop.stop_requested())
    return stopped();
  const auto reading = std::chrono::steady_clock::now();

  // what the cache kept, for the same content folders
  std::string key(kCacheKind);
  for(const std::filesystem::path& root : out.roots)
    key += '|' + utf8Of(root);
  const std::filesystem::path cacheAt =
      cacheFolder.empty() ? std::filesystem::path() : daz::cacheFile(cacheFolder, kCacheKind, key);
  Cache cache = cacheAt.empty() ? Cache() : readIndexCache(cacheAt, key);

  // the manifests: the cache's where it has one as the file is, else read anew, side by side
  std::vector<ManifestAt> manifests;
  for(uint32_t r = 0; r < out.roots.size(); ++r)
    for(const Listed& manifest : support[r].manifests)
      manifests.push_back({.root = r, .listed = &manifest, .key = entryKey(r, manifest.path)});
  stats.manifests = manifests.size();
  core::parallelFor(manifests.size(), core::backgroundThreads(), [&](size_t i) {
    ManifestAt& manifest = manifests[i];
    if(stop.stop_requested())
      return;
    // (each thread takes from its own entry: the map itself isn't changed)
    if(const auto found = cache.manifests.find(manifest.key);
       found != cache.manifests.end() && manifest.listed->stamp && found->second.stamp == *manifest.listed->stamp) {
      manifest.products = std::move(found->second.products);
      return;
    }
    manifest.read                 = true;
    const core::MappedFile mapped = core::MappedFile::open(out.onDisk(manifest.root, manifest.listed->path));
    if(!mapped.ok()) {
      manifest.failed = true;
      return;
    }
    manifest.products =
        parseManifest(std::string_view(reinterpret_cast<const char*>(mapped.bytes().data()), mapped.bytes().size()));
  });
  stats.manifestsRead = size_t(std::ranges::count_if(manifests, &ManifestAt::read));
  if(stop.stop_requested())
    return stopped();

  // the products, one for each name (and id) however many manifests describe it, and what each says of
  // its files: the first manifest's word on a file stands
  std::vector<Product>                      products;
  std::unordered_map<std::string, uint32_t> productByName;                               // content folder, name and id
  std::unordered_map<std::string, std::pair<uint32_t, const ManifestAsset*>> described;  // by entryKey(), lowercase
  for(const ManifestAt& manifest : manifests)
    for(const ManifestProduct& product : manifest.products) {
      const auto [named, made] =
          productByName.try_emplace(std::format("{}|{}|{}", manifest.root, lowered(product.name), product.token),
                                    uint32_t(products.size()));
      if(made) {
        const auto picture = support[manifest.root].pictures.find(lowered(stemOf(fileName(manifest.listed->path))));
        products.push_back({.name     = displayName(product.name),
                            .artist   = product.artist,
                            .store    = product.store,
                            .token    = product.token,
                            .manifest = manifest.listed->path,
                            .image = picture == support[manifest.root].pictures.end() ? std::string() : picture->second,
                            .root  = manifest.root});
      }
      for(const ManifestAsset& asset : product.assets)
        described.try_emplace(entryKey(manifest.root, lowered(asset.path)), named->second, &asset);
    }

  // the files, a path the first content folder's that has it, as daz::Library finds it; a file no
  // manifest types says what it is in its head: the cache's where it has it as the file is, else read
  std::vector<FileAt>             files;
  std::unordered_set<std::string> seen;
  for(uint32_t r = 0; r < out.roots.size(); ++r)
    for(const Listed& file : listed[r]) {
      std::string lower = lowered(file.path);
      if(!seen.insert(lower).second)
        continue;
      FileAt entry{.root = r, .listed = &file, .lower = std::move(lower)};
      if(const auto found = described.find(entryKey(r, entry.lower)); found != described.end())
        std::tie(entry.product, entry.asset) = found->second;
      entry.headed = !entry.asset || entry.asset->contentType.empty();
      files.push_back(std::move(entry));
    }
  std::ranges::sort(files, {}, &FileAt::lower);
  stats.heads = size_t(std::ranges::count_if(files, &FileAt::headed));
  core::parallelFor(files.size(), core::backgroundThreads(), [&](size_t i) {
    FileAt& file = files[i];
    if(!file.headed || stop.stop_requested())
      return;
    if(const auto found = cache.heads.find(entryKey(file.root, file.listed->path));
       found != cache.heads.end() && file.listed->stamp && found->second.stamp == *file.listed->stamp) {
      file.type = found->second.type;
      return;
    }
    file.read       = true;
    const auto head = readHead(out.onDisk(file.root, file.listed->path));
    if(!head) {
      file.failed = true;
      return;
    }
    if(file.listed->script)
      file.type = isScriptMaterialPreset(*head) ? std::string(kPresetMaterial) : std::string();
    else
      file.type = declaredType(*head);
  });
  stats.headsRead = size_t(std::ranges::count_if(files, &FileAt::read));
  if(stop.stop_requested())
    return stopped();

  // the cache written again when it lacks something read anew (that could be: a file that failed isn't
  // kept, so it is tried again next run, but doesn't write the cache), or holds what is gone
  const auto kept = [](const auto& entry) { return !entry.failed && entry.listed->stamp; };
  const bool anew = std::ranges::any_of(manifests, [&](const ManifestAt& m) { return m.read && kept(m); })
                    || std::ranges::any_of(files, [&](const FileAt& f) { return f.read && kept(f); });
  const bool gone =
      cache.manifests.size() != size_t(std::ranges::count_if(manifests, kept))
      || cache.heads.size() != size_t(std::ranges::count_if(files, [&](const FileAt& f) { return f.headed && kept(f); }));
  if(!cacheAt.empty() && (anew || gone))
    writeIndexCache(cacheAt, key, manifests, files);
  stats.readMs = msSince(reading);

  // each file sorted by its kind into its product: its manifest's, else its folder's
  std::unordered_map<std::string, uint32_t> folderProducts;  // by content folder and looseFolder()'s key
  for(const FileAt& entry : files) {
    // of the scripts, a product's, and DAZ's script material presets, which are read as data
    if(entry.listed->script && !entry.asset && entry.type != kPresetMaterial)
      continue;
    File file{.path = entry.listed->path, .thumbnail = entry.listed->thumbnail, .root = entry.root};
    file.name                          = displayName(stemOf(fileName(file.path)));
    file.search                        = lowered(file.name);
    const std::string_view contentType = entry.asset ? std::string_view(entry.asset->contentType) : std::string_view();
    file.kind = classify({.path        = file.path,
                          .contentType = contentType,
                          .categories = entry.asset ? std::span(entry.asset->categories) : std::span<const std::string>(),
                          .declaredType = entry.type});
    file.type = contentType.empty() ? entry.type : std::string(contentType);
    if(entry.product != kNoProduct)
      file.product = entry.product;
    else {
      auto [folder, name]   = looseFolder(file.path);
      const auto [at, made] = folderProducts.try_emplace(entryKey(entry.root, folder), uint32_t(products.size()));
      if(made)
        products.push_back(
            {.name = name.empty() ? utf8Of(out.roots[entry.root].filename()) : std::move(name), .root = entry.root});
      file.product = at->second;
    }
    Product& product = products[file.product];
    product.kinds |= kindBit(file.kind);
    product.files.push_back(uint32_t(out.files.size()));
    out.files.push_back(std::move(file));
  }

  // the products that have files, by name; each one's files by kind, then name, and its picture
  std::vector<uint32_t> order;
  for(uint32_t p = 0; p < products.size(); ++p)
    if(!products[p].files.empty())
      order.push_back(p);
  std::vector<std::string> names(products.size());
  for(const uint32_t p : order)
    names[p] = lowered(products[p].name);
  std::ranges::sort(order, [&](uint32_t a, uint32_t b) {
    return std::tie(names[a], products[a].token, products[a].manifest)
           < std::tie(names[b], products[b].token, products[b].manifest);
  });
  std::vector<uint32_t> renumbered(products.size(), kNoProduct);
  out.products.reserve(order.size());
  for(const uint32_t p : order) {
    renumbered[p]    = uint32_t(out.products.size());
    Product& product = out.products.emplace_back(std::move(products[p]));
    std::ranges::sort(product.files, [&](uint32_t a, uint32_t b) {
      return std::tie(out.files[a].kind, out.files[a].search) < std::tie(out.files[b].kind, out.files[b].search);
    });
    product.search = lowered(std::format("{}\n{}\n{}\n{}", product.name, product.artist, product.token, product.store));
    if(product.image.empty()) {
      const auto pictured = [&](KindSet kinds) {
        return std::ranges::find_if(product.files, [&](uint32_t f) {
          return !out.files[f].thumbnail.empty() && (kindBit(out.files[f].kind) & kinds) != 0;
        });
      };
      auto found = pictured(kPictureKinds);
      if(found == product.files.end())
        found = pictured(kAllKinds);
      if(found != product.files.end())
        product.image = out.files[*found].thumbnail;
    }
  }
  for(File& file : out.files)
    file.product = renumbered[file.product];
  stats.totalMs = msSince(started);
  return out;
}

namespace {
// A search's words, lowercase
std::vector<std::string> termsOf(std::string_view text) {
  std::vector<std::string> out;
  for(size_t at = 0; at < text.size();) {
    while(at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
      ++at;
    const size_t start = at;
    while(at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])))
      ++at;
    if(at > start)
      out.push_back(lowered(text.substr(start, at - start)));
  }
  return out;
}

// Whether a file's name, or its product's, holds every term
bool matches(const Index& index, const File& file, const std::vector<std::string>& terms) {
  const std::string* product = file.product == kNoProduct ? nullptr : &index.products[file.product].search;
  return std::ranges::all_of(terms, [&](const std::string& term) {
    return file.search.find(term) != std::string::npos || (product && product->find(term) != std::string::npos);
  });
}
}  // namespace

std::vector<uint32_t> findProducts(const Index& index, const Query& query) {
  const std::vector<std::string> terms = termsOf(query.text);
  std::vector<uint32_t>          out;
  for(uint32_t p = 0; p < index.products.size(); ++p) {
    const Product& product = index.products[p];
    if((product.kinds & query.kinds) == 0)
      continue;
    if(std::ranges::any_of(product.files, [&](uint32_t f) {
         const File& file = index.files[f];
         return (kindBit(file.kind) & query.kinds) != 0 && matches(index, file, terms);
       }))
      out.push_back(p);
  }
  return out;
}

std::vector<uint32_t> findFiles(const Index& index, const Query& query, uint32_t product) {
  const std::vector<std::string> terms = termsOf(query.text);
  std::vector<uint32_t>          out;
  const auto                     consider = [&](uint32_t f) {
    const File& file = index.files[f];
    if((kindBit(file.kind) & query.kinds) != 0 && matches(index, file, terms))
      out.push_back(f);
  };
  if(product != kNoProduct)
    std::ranges::for_each(index.products.at(product).files, consider);
  else
    for(uint32_t f = 0; f < index.files.size(); ++f)
      consider(f);
  return out;
}

KindCounts countKinds(const Index& index, std::string_view text, uint32_t only) {
  const std::vector<std::string> terms = termsOf(text);
  KindCounts                     out;
  for(const Product& product : index.products) {
    if(only != kNoProduct && &product != &index.products.at(only))
      continue;
    KindSet found = 0;
    for(const uint32_t f : product.files)
      if(const File& file = index.files[f]; matches(index, file, terms)) {
        found |= kindBit(file.kind);
        ++out.files[size_t(file.kind)];
        ++out.allFiles;
      }
    if(found == 0)
      continue;
    ++out.allProducts;
    for(size_t k = 0; k < kKindCount; ++k)
      if(found & kindBit(Kind(k)))
        ++out.products[k];
  }
  return out;
}

}  // namespace fv::library
