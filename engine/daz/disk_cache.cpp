#include "engine/daz/disk_cache.hpp"

#include "engine/core/mapped_file.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <regex>

namespace fv::daz {

namespace {
// What every cache file begins with ("FVDC")
constexpr uint32_t kMagic = 0x43445646;
// FNV-1a's 64-bit offset basis and prime: a key's hash, which names its file
constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull;
constexpr uint64_t kFnvPrime = 0x100000001b3ull;
// The longest string a cache file holds: a key, a path, a dial's name (a damaged length is refused)
constexpr uint64_t kLongestText = 1 << 16;

uint64_t hashOf(std::string_view text) {
  uint64_t hash = kFnvBasis;
  for(const char c : text)
    hash = (hash ^ uint8_t(c)) * kFnvPrime;
  return hash;
}
}  // namespace

std::optional<FileStamp> stampOf(const std::filesystem::path& file) {
  std::error_code unreadable;
  const uintmax_t size = std::filesystem::file_size(file, unreadable);
  const auto written = unreadable ? std::filesystem::file_time_type() : std::filesystem::last_write_time(file, unreadable);
  if(unreadable)
    return std::nullopt;
  return FileStamp{.size = uint64_t(size), .written = int64_t(written.time_since_epoch().count())};
}

std::optional<FileStamp> stampOf(const std::filesystem::directory_entry& entry) {
  std::error_code unreadable;
  const uintmax_t size    = entry.file_size(unreadable);
  const auto      written = unreadable ? std::filesystem::file_time_type() : entry.last_write_time(unreadable);
  if(unreadable)
    return std::nullopt;
  return FileStamp{.size = uint64_t(size), .written = int64_t(written.time_since_epoch().count())};
}

CacheWriter::CacheWriter(uint32_t version, std::string_view key) {
  put(kMagic);
  put(version);
  put(key);
}

void CacheWriter::put(std::string_view text) {
  put(uint64_t(text.size()));
  const auto* bytes = reinterpret_cast<const std::byte*>(text.data());
  m_bytes.insert(m_bytes.end(), bytes, bytes + text.size());
}

CacheReader::CacheReader(std::span<const std::byte> bytes, uint32_t version, std::string_view key)
    : m_bytes(bytes) {
  uint32_t    magic = 0, read = 0;
  std::string held;
  m_ok = get(magic) && magic == kMagic && get(read) && read == version && get(held) && held == key;
}

bool CacheReader::take(size_t size) {
  if(!m_ok || size > m_bytes.size() - m_at)
    return m_ok = false;
  m_at += size;
  return true;
}

bool CacheReader::get(std::string& text) {
  uint64_t size = 0;
  if(!get(size) || size > kLongestText || !take(size_t(size)))
    return m_ok = false;
  text.assign(reinterpret_cast<const char*>(m_bytes.data() + m_at - size), size_t(size));
  return true;
}

std::filesystem::path cacheFile(const std::filesystem::path& folder, std::string_view kind, std::string_view key) {
  return folder / std::format("{}-{:016x}.bin", kind, hashOf(key));
}

bool isCacheFile(const std::filesystem::path& file) {
  // cacheFile's "<kind>-<16 hex digits>.bin", and writeCache's "<that>.<process>-<count>.tmp"
  static const std::regex kNamed(R"(^[a-z]+-[0-9a-f]{16}\.bin(\.[0-9]+-[0-9]+\.tmp)?$)");
  const std::u8string     name = file.filename().u8string();
  return std::regex_match(std::string(name.begin(), name.end()), kNamed);
}

std::optional<std::vector<std::byte>> readCache(const std::filesystem::path& file) {
  const core::MappedFile mapped = core::MappedFile::open(file);
  if(!mapped.ok())
    return std::nullopt;
  return std::vector<std::byte>(mapped.bytes().begin(), mapped.bytes().end());
}

bool writeCache(const std::filesystem::path& file, std::span<const std::byte> bytes) {
  static std::atomic<uint32_t> written{0};  // this process's, for its own temporary names
  std::error_code              failed;
  std::filesystem::create_directories(file.parent_path(), failed);
  const std::filesystem::path temporary =
      file.parent_path() / std::format("{}.{}-{}.tmp", file.filename().string(), GetCurrentProcessId(), written++);
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    if(!out.good()) {
      out.close();
      std::filesystem::remove(temporary, failed);
      return false;
    }
  }
  std::error_code unrenamed;  // another process holding the file open, say: this one keeps its own
  std::filesystem::rename(temporary, file, unrenamed);
  if(unrenamed)
    std::filesystem::remove(temporary, failed);
  return !unrenamed;
}

}  // namespace fv::daz
