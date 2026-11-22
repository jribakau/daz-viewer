#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace fv::daz {

/// A file's size and when it was last written: what something cached from it is checked against
struct FileStamp {
  uint64_t size    = 0;
  int64_t  written = 0;  ///< its last write time, in the file clock's ticks

  bool operator==(const FileStamp&) const = default;
};

/// `file`'s stamp; none when it can't be looked at
std::optional<FileStamp> stampOf(const std::filesystem::path& file);
/// A directory listing's entry's stamp, as the listing found it
std::optional<FileStamp> stampOf(const std::filesystem::directory_entry& entry);

/// A cache file's bytes as they are written: a header (the cache's magic, the kind's version and the
/// key it is for), then values as they are in memory (the cache is this machine's, read by the build
/// that wrote it or a later one), strings and arrays their length first
class CacheWriter {
public:
  CacheWriter(uint32_t version, std::string_view key);

  template <typename T>
    requires std::is_trivially_copyable_v<T>
  void put(const T& value) {
    const auto* bytes = reinterpret_cast<const std::byte*>(&value);
    m_bytes.insert(m_bytes.end(), bytes, bytes + sizeof(T));
  }
  void put(std::string_view text);
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  void putAll(std::span<const T> values) {
    put(uint64_t(values.size()));
    const auto* bytes = reinterpret_cast<const std::byte*>(values.data());
    m_bytes.insert(m_bytes.end(), bytes, bytes + values.size_bytes());
  }

  std::span<const std::byte> bytes() const { return m_bytes; }

private:
  std::vector<std::byte> m_bytes;
};

/// A cache file's bytes read back as CacheWriter wrote them: refused (ok() false) when its header isn't
/// the kind's version for `key`, and from the first value that would read past its end
class CacheReader {
public:
  CacheReader(std::span<const std::byte> bytes, uint32_t version, std::string_view key);

  bool ok() const { return m_ok; }

  template <typename T>
    requires std::is_trivially_copyable_v<T>
  bool get(T& value) {
    if(!take(sizeof(T)))
      return false;
    std::memcpy(&value, m_bytes.data() + m_at - sizeof(T), sizeof(T));
    return true;
  }
  bool get(std::string& text);
  /// An array of at most `most` values
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  bool getAll(std::vector<T>& values, uint64_t most) {
    uint64_t count = 0;
    if(!get(count) || count > most || count > (m_bytes.size() - m_at) / std::max<size_t>(sizeof(T), 1) || !take(count * sizeof(T)))
      return m_ok = false;
    values.resize(count);
    std::memcpy(values.data(), m_bytes.data() + m_at - count * sizeof(T), count * sizeof(T));
    return true;
  }
  /// Whether every byte has been read: a file that holds more than it should is refused too
  bool done() const { return m_ok && m_at == m_bytes.size(); }

private:
  bool take(size_t size);

  std::span<const std::byte> m_bytes;
  size_t                     m_at = 0;
  bool                       m_ok = true;
};

/// The file in `folder` that caches `key`'s value of a `kind` ("morphs", "fit"): its name the kind
/// and a hash of the key, which the file's header holds whole
std::filesystem::path cacheFile(const std::filesystem::path& folder, std::string_view kind, std::string_view key);

/// Whether `file` is one of a cache's: a name cacheFile gives, or one writeCache writes it through on its
/// way. What clearing a cache folder deletes, and nothing else that folder holds.
bool isCacheFile(const std::filesystem::path& file);

/// A cache file read whole; none when it is missing or can't be read
std::optional<std::vector<std::byte>> readCache(const std::filesystem::path& file);

/// Writes a cache file whole: to a file of its own beside it, renamed over it, so another process
/// reading it meanwhile never sees half of one. Its folder is made when missing.
/// @return whether it was written; a cache that can't be is only slower next time
bool writeCache(const std::filesystem::path& file, std::span<const std::byte> bytes);

}  // namespace fv::daz
