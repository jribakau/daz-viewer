#include "app/library_images.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/io/image_decode.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <fstream>
#include <process.h>

namespace fv::app {

namespace {
// FNV-1a, 64 bits: its offset basis and prime
constexpr uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr uint64_t kFnvPrime  = 0x100000001b3ULL;
// UTF-8: below this a byte is ASCII; a byte of this form (10xxxxxx) continues a character
constexpr unsigned char kFirstNonAscii    = 0x80;
constexpr unsigned char kContinuationMask = 0xC0;
constexpr unsigned char kContinuation     = 0x80;
// what a rel keeps percent-encoded, as the old app's REL_ENCODE: past the controls (below a space, and DEL)
constexpr std::string_view kEncoded   = " %|#?";
constexpr unsigned char    kFirstText = 0x20;
constexpr unsigned char    kDelete    = 0x7F;

uint64_t fnv1a(std::span<const std::byte> bytes) {
  uint64_t hash = kFnvOffset;
  for(const std::byte byte : bytes) {
    hash ^= uint64_t(byte);
    hash *= kFnvPrime;
  }
  return hash;
}

std::string utf8(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}

// Writes a file whose content is the same whoever writes it (a copy named by its hash): through a
// temporary of this process's own, renamed into place, so a reader never sees half a file and two app
// instances writing it at once don't mix their bytes; one already there is kept (the old app's write_new)
bool writeNew(const std::filesystem::path& path, std::span<const std::byte> bytes) {
  std::filesystem::path temporary = path;
  temporary += std::format(".tmp{}", _getpid());
  {
    std::ofstream out(temporary, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    if(!out) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      return false;
    }
  }
  std::error_code renamed;
  std::filesystem::rename(temporary, path, renamed);
  if(renamed) {
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return std::filesystem::is_regular_file(path, ignored);  // another instance put it there first
  }
  return true;
}
}  // namespace

std::string sanitisedName(std::string_view name) {
  std::string out;
  for(const char c : name) {
    const auto byte = static_cast<unsigned char>(c);
    if(byte >= kFirstNonAscii) {
      if((byte & kContinuationMask) != kContinuation)
        out += '_';  // a character's first byte: the character is one _
    } else
      out += std::isalnum(byte) || byte == '.' || byte == '_' || byte == '-' ? c : '_';
  }
  return out;
}

std::string encodedRel(std::string_view rel) {
  std::string out;
  for(const char c : rel) {
    const auto byte = static_cast<unsigned char>(c);
    if(byte < kFirstText || byte == kDelete || kEncoded.contains(c))
      out += std::format("%{:02X}", unsigned(byte));
    else
      out += c;
  }
  return out;
}

std::expected<std::string, std::string> libraryImage(const std::filesystem::path& file, std::span<const std::filesystem::path> roots) {
  std::error_code broken;
  const auto      whole = std::filesystem::weakly_canonical(file, broken);
  if(broken || !std::filesystem::is_regular_file(whole, broken))
    return std::unexpected(std::format("{} isn't a file", utf8(file)));
  const std::string shown     = utf8(whole.filename());
  std::string       extension = whole.extension().string();
  std::ranges::transform(extension, extension.begin(),
                         [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  if(extension.empty()
     || !std::ranges::contains(kImageExtensions, extension.substr(1), [](const char* e) { return std::string(e); }))
    return std::unexpected(std::format("{} isn't a picture a map can be made of (PNG, JPEG or TIFF)", shown));
  const core::MappedFile mapped = core::MappedFile::open(whole);
  if(!mapped.ok())
    return std::unexpected(mapped.error());
  if(!io::isDecodableImage(mapped.bytes()))
    return std::unexpected(std::format("{} isn't a readable picture: it doesn't begin as a PNG, a JPEG or a TIFF", shown));

  // in a content folder: named where it is, when the library finds it there and not in a folder before it
  for(size_t r = 0; r < roots.size(); ++r) {
    const auto base     = std::filesystem::weakly_canonical(roots[r], broken);
    const auto relative = whole.lexically_relative(base);
    if(broken || relative.empty() || *relative.begin() == "..")
      continue;
    const bool shadowed = std::ranges::any_of(roots.first(r), [&](const std::filesystem::path& before) {
      std::error_code missing;
      return std::filesystem::is_regular_file(before / relative, missing);
    });
    if(!shadowed)
      return "/" + encodedRel(utf8(relative));
    break;
  }
  if(roots.empty())
    return std::unexpected("there is no content library to keep it in");
  const std::string name = sanitisedName(utf8(whole.filename()));
  if(name.find_first_not_of('.') == std::string::npos)
    return std::unexpected(std::format("{}: no file name to keep", shown));
  const std::string           hash = std::format("{:016x}", fnv1a(mapped.bytes()));
  const std::filesystem::path into = roots.front() / kUserTextures / hash / name;
  if(!std::filesystem::is_regular_file(into, broken)) {
    std::filesystem::create_directories(into.parent_path(), broken);
    if(!writeNew(into, mapped.bytes()))
      return std::unexpected(std::format("{} couldn't be copied into the content library", shown));
  }
  return std::format("/{}/{}/{}", kUserTextures, hash, name);
}

}  // namespace fv::app
