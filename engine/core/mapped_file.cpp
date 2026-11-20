#include "engine/core/mapped_file.hpp"

#include <windows.h>

#include <format>
#include <system_error>
#include <utility>
#include <vector>

namespace fv::core {

namespace {

std::string lastError()
{
  return std::system_category().message(int(GetLastError()));
}

}  // namespace

MappedFile MappedFile::open(const std::filesystem::path& path)
{
  MappedFile mapped;
  auto       fail = [&](std::string_view what) {
    mapped.close();
    mapped.m_error = std::format("{}: {}", path.filename().string(), what);
    return std::move(mapped);
  };

  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if(file == INVALID_HANDLE_VALUE)
    return fail(lastError());
  mapped.m_file = file;

  LARGE_INTEGER size{};
  if(!GetFileSizeEx(file, &size))
    return fail(lastError());
  if(size.QuadPart == 0)
    return mapped;  // nothing to map, and CreateFileMapping refuses empty files

  HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if(mapping == nullptr)
    return fail(lastError());
  mapped.m_mapping = mapping;

  const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
  if(view == nullptr)
    return fail(lastError());
  mapped.m_view = static_cast<const std::byte*>(view);
  mapped.m_size = size_t(size.QuadPart);
  return mapped;
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : m_file(std::exchange(other.m_file, nullptr))
    , m_mapping(std::exchange(other.m_mapping, nullptr))
    , m_view(std::exchange(other.m_view, nullptr))
    , m_size(std::exchange(other.m_size, 0))
    , m_error(std::move(other.m_error))
{
}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept
{
  if(this != &other)
  {
    close();
    m_file    = std::exchange(other.m_file, nullptr);
    m_mapping = std::exchange(other.m_mapping, nullptr);
    m_view    = std::exchange(other.m_view, nullptr);
    m_size    = std::exchange(other.m_size, 0);
    m_error   = std::move(other.m_error);
  }
  return *this;
}

MappedFile::~MappedFile()
{
  close();
}

void MappedFile::close()
{
  if(m_view)
    UnmapViewOfFile(m_view);
  if(m_mapping)
    CloseHandle(m_mapping);
  if(m_file)
    CloseHandle(m_file);
  m_view    = nullptr;
  m_mapping = nullptr;
  m_file    = nullptr;
  m_size    = 0;
}

void prefetch(std::span<const std::span<const std::byte>> ranges)
{
  std::vector<WIN32_MEMORY_RANGE_ENTRY> entries;
  entries.reserve(ranges.size());
  for(const auto& range : ranges)
    if(!range.empty())
      entries.push_back({.VirtualAddress = const_cast<std::byte*>(range.data()), .NumberOfBytes = range.size()});
  if(!entries.empty())
    PrefetchVirtualMemory(GetCurrentProcess(), entries.size(), entries.data(), 0);
}

}  // namespace fv::core
