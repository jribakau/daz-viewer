#include "engine/daz/library.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/daz/script_preset.hpp"

#include <cctype>
#include <format>
#include <span>

namespace fv::daz {

namespace {
// a percent-escape: '%' and two hex digits
constexpr size_t kEscapeLength = 3;
constexpr int    kHexBase      = 16;
// what every DAZ content folder holds its figures' and morphs' files in, which tells one apart
constexpr std::string_view kDataFolder = "data";

int hexValue(char c) {
  if(c >= '0' && c <= '9')
    return c - '0';
  if(c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if(c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

std::string lowered(std::string_view text) {
  std::string out(text);
  for(char& c : out)
    c = char(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// A UTF-8 library path as a path
std::filesystem::path pathOf(std::string_view utf8) {
  return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}
}  // namespace

std::string decodeUri(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for(size_t i = 0; i < text.size(); ++i) {
    if(text[i] != '%') {
      out += text[i];
      continue;
    }
    if(i + kEscapeLength > text.size())
      return std::string(text);
    const int high = hexValue(text[i + 1]), low = hexValue(text[i + 2]);
    if(high < 0 || low < 0)
      return std::string(text);
    out += char(high * kHexBase + low);
    i += kEscapeLength - 1;
  }
  return out;
}

std::optional<AssetRef> parseRef(std::string_view uri, std::string_view currentFile) {
  if(uri.empty())
    return std::nullopt;
  // "name://", "file://" and the like are the scene's own
  if(uri.front() != '/' && uri.front() != '#') {
    size_t letters = 0;
    while(letters < uri.size() && std::isalpha(static_cast<unsigned char>(uri[letters])))
      ++letters;
    if(letters > 0 && letters < uri.size() && uri[letters] == ':')
      return std::nullopt;
  }
  const size_t           hash = uri.find('#');
  const std::string_view file = hash == std::string_view::npos ? uri : uri.substr(0, hash);
  AssetRef               ref;
  if(file.empty())
    ref.file = std::string(currentFile);
  else {
    ref.file = decodeUri(file);
    ref.file.erase(0, ref.file.find_first_not_of('/'));
  }
  if(hash != std::string_view::npos) {
    ref.id = decodeUri(uri.substr(hash + 1));
    ref.id = ref.id.substr(0, ref.id.find('?'));  // a property path after it
  }
  return ref;
}

std::optional<std::filesystem::path> Library::find(std::string_view file) const {
  const std::filesystem::path relative = pathOf(file);
  // a library path is content: joined to a folder, an absolute one would replace it, and ".." climbs out
  if(relative.empty() || relative.has_root_name() || relative.has_root_directory())
    return std::nullopt;
  if(const std::filesystem::path normal = relative.lexically_normal(); !normal.empty() && *normal.begin() == "..")
    return std::nullopt;
  std::error_code unreadable;  // a folder that can't be looked in is passed over
  for(const std::filesystem::path& root : m_roots)
    if(const std::filesystem::path path = root / relative; std::filesystem::is_regular_file(path, unreadable))
      return path;
  return std::nullopt;
}

std::optional<LibraryPlace> Library::placeOf(const std::filesystem::path& file) const {
  // its library path under `root`, where it is under it
  const auto under = [](const std::filesystem::path& file, const std::filesystem::path& root) -> std::optional<std::string> {
    const std::filesystem::path relative = file.lexically_relative(root);
    if(relative.empty() || *relative.begin() == ".." || relative == ".")
      return std::nullopt;
    const std::u8string text = relative.generic_u8string();
    return std::string(text.begin(), text.end());
  };
  std::error_code             error;  // a path that can't be resolved is taken as it is written
  const std::filesystem::path at = std::filesystem::weakly_canonical(file, error).lexically_normal();
  for(const std::filesystem::path& root : m_roots) {
    std::error_code             unresolved;
    const std::filesystem::path folder = std::filesystem::weakly_canonical(root, unresolved).lexically_normal();
    if(const auto path = under(at, folder))
      return LibraryPlace{.root = root, .path = *path, .ours = true};
  }
  std::filesystem::path folder = at.parent_path();
  for(int up = 0; up < kMostFoldersUp && !folder.empty(); ++up) {
    std::error_code unreadable;
    if(std::filesystem::is_directory(folder / kDataFolder, unreadable))
      if(const auto path = under(at, folder))
        return LibraryPlace{.root = folder, .path = *path};
    if(folder == folder.root_path())
      break;
    folder = folder.parent_path();
  }
  return std::nullopt;
}

AssetStore::InUse::InUse(AssetStore& store)
    : m_store(store) {
  std::lock_guard lock(m_store.m_mutex);
  ++m_store.m_inUse;
}

AssetStore::InUse::~InUse() {
  std::map<std::string, std::shared_future<Parsed>> files;  // let go outside the lock: freeing a set's takes a while
  std::lock_guard                                   lock(m_store.m_mutex);
  if(--m_store.m_inUse == 0)
    files = std::move(m_store.m_files);
}

std::expected<std::shared_ptr<const DsonFile>, std::string> AssetStore::file(const std::string& file) {
  std::optional<std::promise<Parsed>> mine;  // this thread reads it: none had asked
  std::shared_future<Parsed>          parsed;
  {
    std::lock_guard lock(m_mutex);
    if(const auto found = m_files.find(lowered(file)); found != m_files.end())
      parsed = found->second;
    else {
      mine.emplace();
      parsed = mine->get_future().share();
      m_files.emplace(lowered(file), parsed);
    }
  }
  if(mine)
    mine->set_value(read(file));
  return parsed.get();
}

AssetStore::Parsed AssetStore::read(const std::string& file, std::string_view skipped) const {
  const auto path = m_library.find(file);
  if(!path)
    return std::unexpected(std::format("{} isn't in the content library", file));
  const core::MappedFile mapped = core::MappedFile::open(*path);
  if(!mapped.ok())
    return std::unexpected(mapped.error());
  // a script material preset (.dsa) is read as the .duf preset it stands for
  const std::string_view text(reinterpret_cast<const char*>(mapped.bytes().data()), mapped.bytes().size());
  if(isScriptMaterialsPreset(text)) {
    const std::optional<std::string> dson = scriptMaterialsPreset(text);
    if(!dson)
      return std::unexpected(std::format("{} is a script material preset that sets nothing this app reads", file));
    return DsonFile::parse(std::as_bytes(std::span(*dson)), file, skipped);
  }
  return DsonFile::parse(mapped.bytes(), file, skipped);
}

std::expected<AssetStore::Found, std::string> AssetStore::resolve(const AssetRef& ref, std::string_view library) {
  auto file = this->file(ref.file);
  if(!file)
    return std::unexpected(file.error());
  if(ref.id.empty())
    return Found{.file = *file, .entry = (*file)->root()};
  if(const auto entry = (*file)->entry(ref.id, library))
    return Found{.file = *file, .entry = *entry};
  return std::unexpected(std::format("{} has no {}", ref.file, ref.id));
}

}  // namespace fv::daz
