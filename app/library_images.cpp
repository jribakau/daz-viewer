#include "app/library_images.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <vector>

namespace fv::app {

namespace {
// FNV-1a, 64 bits: its offset basis and prime
constexpr uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr uint64_t kFnvPrime  = 0x100000001b3ULL;

uint64_t fnv1a(const std::vector<char>& bytes) {
  uint64_t hash = kFnvOffset;
  for(const char byte : bytes) {
    hash ^= uint64_t(static_cast<unsigned char>(byte));
    hash *= kFnvPrime;
  }
  return hash;
}

// A file's name with every character outside A-Z a-z 0-9 . _ - made _
std::string sanitised(const std::filesystem::path& name) {
  const std::u8string text = name.u8string();
  std::string         out;
  for(const char8_t c : text) {
    const auto byte = static_cast<unsigned char>(c);
    out += byte < 0x80 && (std::isalnum(byte) || byte == '.' || byte == '_' || byte == '-') ? char(byte) : '_';
  }
  return out;
}

std::string utf8(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}
}  // namespace

std::expected<std::string, std::string> libraryImage(const std::filesystem::path& file, std::span<const std::filesystem::path> roots) {
  std::error_code broken;
  const auto      whole = std::filesystem::weakly_canonical(file, broken);
  if(broken || !std::filesystem::is_regular_file(whole, broken))
    return std::unexpected(std::format("{} isn't a file", utf8(file)));
  std::string extension = whole.extension().string();
  std::ranges::transform(extension, extension.begin(),
                         [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  if(extension.empty()
     || !std::ranges::contains(kImageExtensions, extension.substr(1), [](const char* e) { return std::string(e); }))
    return std::unexpected(std::format("{} isn't an image a map can be made of", utf8(whole.filename())));
  // in a content folder: named where it is
  for(const std::filesystem::path& root : roots) {
    const auto base     = std::filesystem::weakly_canonical(root, broken);
    const auto relative = whole.lexically_relative(base);
    if(!broken && !relative.empty() && *relative.begin() != "..")
      return "/" + utf8(relative);
  }
  if(roots.empty())
    return std::unexpected("there is no content library to keep it in");
  std::ifstream     in(whole, std::ios::binary);
  std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  if(!in.good() && !in.eof())
    return std::unexpected(std::format("{} couldn't be read", utf8(whole)));
  const std::string           name = sanitised(whole.filename());
  const std::string           hash = std::format("{:016x}", fnv1a(bytes));
  const std::filesystem::path into = roots.front() / kUserTextures / hash / name;
  if(!std::filesystem::is_regular_file(into, broken)) {
    std::filesystem::create_directories(into.parent_path(), broken);
    std::ofstream out(into, std::ios::binary);
    out.write(bytes.data(), std::streamsize(bytes.size()));
    if(!out)
      return std::unexpected(std::format("{} couldn't be copied into the content library", name));
  }
  return std::format("/{}/{}/{}", kUserTextures, hash, name);
}

}  // namespace fv::app
