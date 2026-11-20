#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>

namespace fv::core {

/// A file mapped read-only into memory. Only the pages that are read come in from disk, so reading a
/// few parts of a large file costs those parts, not the file.
class MappedFile {
public:
  /// Maps the whole file; on failure the result is empty and error() says why, naming the file
  [[nodiscard]] static MappedFile open(const std::filesystem::path& path);

  MappedFile() = default;
  MappedFile(MappedFile&& other) noexcept;
  MappedFile& operator=(MappedFile&& other) noexcept;
  MappedFile(const MappedFile&)            = delete;
  MappedFile& operator=(const MappedFile&) = delete;
  ~MappedFile();

  /// Valid while this object lives. An empty file maps to an empty span and is not an error.
  std::span<const std::byte> bytes() const { return {m_view, m_size}; }
  bool                       ok() const { return m_error.empty(); }
  const std::string&         error() const { return m_error; }

private:
  void close();

  void*            m_file    = nullptr;  // HANDLE, null when there is none
  void*            m_mapping = nullptr;  // HANDLE
  const std::byte* m_view    = nullptr;
  size_t           m_size    = 0;
  std::string      m_error;
};

/// Asks the OS to bring these ranges of mapped files in from disk now, all at once, instead of a page
/// fault at a time as they are read. Only a hint: memory already resident costs nothing, and failure
/// just means the reads fault the pages in as usual.
void prefetch(std::span<const std::span<const std::byte>> ranges);

}  // namespace fv::core
