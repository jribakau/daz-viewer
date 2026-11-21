#include "engine/daz/dson.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace fv::daz {

namespace {
// gzip's magic (RFC 1952), its trailer (the stream's CRC and its inflated size, mod 4 GiB, little
// endian), and the zlib window bits that read a gzip stream (15) with its header (+16)
constexpr std::array<std::byte, 2> kGzipMagic     = {std::byte{0x1f}, std::byte{0x8b}};
constexpr size_t                   kGzipTrailer   = 8;
constexpr size_t                   kGzipSizeBytes = 4;
constexpr int                      kGzipWindow    = 15 + 16;
// deflate's most compression, about 1032:1 (zlib's FAQ): a trailer saying more is damaged, and isn't
// taken as the room to make
constexpr size_t kMostInflation = 1032;
// how much an inflate's room grows when a stream outgrows it (a file over 4 GiB, a damaged trailer)
constexpr size_t kGrowth = 2;
// what a library array's key ends with
constexpr std::string_view kLibrarySuffix = "_library";

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Past the end of the JSON string whose opening quote is at `open` in `text`: past its closing quote,
// one no odd run of backslashes escapes; `text`'s end for one cut short
size_t stringEnd(std::string_view text, size_t open) {
  for(size_t at = text.find('"', open + 1); at != std::string_view::npos; at = text.find('"', at + 1)) {
    size_t backslashes = 0;
    while(text[at - 1 - backslashes] == '\\')
      ++backslashes;
    if(backslashes % 2 == 0)
      return at + 1;
  }
  return text.size();
}

// Past the end of the object or array that opens at `open` in `text`: where its brackets close (the
// strings in it followed, so a bracket in one doesn't count); `text`'s end for one cut short
size_t bracketsEnd(std::string_view text, size_t open) {
  size_t depth = 0;
  for(size_t at = open; at < text.size(); ++at) {
    const char c = text[at];
    if(c == '"')
      at = stringEnd(text, at) - 1;
    else if(c == '{' || c == '[')
      ++depth;
    else if((c == '}' || c == ']') && --depth == 0)
      return at + 1;
  }
  return text.size();
}

// `text`'s members named `key` whose value is an object or an array, that value made empty ("{}",
// "[]"), in place: its strings followed from quote to quote, the rest copied down over what's cut
// @return the text's new length
size_t emptied(std::span<char> text, std::string_view key) {
  const std::string_view all(text.data(), text.size());
  size_t                 read = 0, written = 0;
  const auto             keep = [&](size_t end) {
    if(written != read)
      std::memmove(text.data() + written, text.data() + read, end - read);
    written += end - read;
    read = end;
  };
  for(size_t open = all.find('"'); open != std::string_view::npos; open = all.find('"', read)) {
    const size_t end   = stringEnd(all, open);
    const bool   named = end - open == key.size() + 2 && all.substr(open + 1, key.size()) == key;
    size_t       value = end;
    while(value < all.size() && isSpace(all[value]))
      ++value;
    if(named && value < all.size() && all[value] == ':') {
      for(++value; value < all.size() && isSpace(all[value]);)
        ++value;
      if(value < all.size() && (all[value] == '{' || all[value] == '[')) {
        const char   closing = all[value] == '{' ? '}' : ']';
        const size_t past    = bracketsEnd(all, value);
        keep(value + 1);  // its opening bracket kept, and a closing one, nothing between
        text[written++] = closing;
        read            = past;
        continue;
      }
    }
    keep(end);
  }
  keep(all.size());
  return written;
}

bool isGzip(std::span<const std::byte> bytes) {
  return bytes.size() >= kGzipMagic.size() && std::equal(kGzipMagic.begin(), kGzipMagic.end(), bytes.begin());
}

// What a gzip stream's trailer says it inflates to, within what it could
size_t gzipSize(std::span<const std::byte> bytes) {
  if(bytes.size() < kGzipTrailer)
    return bytes.size();
  size_t size = 0;
  for(size_t i = 0; i < kGzipSizeBytes; ++i)
    size |= size_t(std::to_integer<uint8_t>(bytes[bytes.size() - kGzipSizeBytes + i])) << (8 * i);
  return std::min(size, bytes.size() * kMostInflation);
}
}  // namespace

std::expected<std::vector<std::byte>, std::string> inflated(std::span<const std::byte> bytes, size_t padding) {
  if(!isGzip(bytes)) {
    std::vector<std::byte> out(bytes.size() + padding);
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
  }
  z_stream stream{};
  if(inflateInit2(&stream, kGzipWindow) != Z_OK)
    return std::unexpected(std::string("zlib could not be started"));
  std::vector<std::byte> out(gzipSize(bytes) + padding);
  stream.next_in  = reinterpret_cast<Bytef*>(const_cast<std::byte*>(bytes.data()));
  stream.avail_in = uInt(bytes.size());
  int result      = Z_OK;
  while(result == Z_OK) {
    if(stream.total_out + padding >= out.size())
      out.resize(std::max(out.size() * kGrowth, padding + 1));
    stream.next_out  = reinterpret_cast<Bytef*>(out.data() + stream.total_out);
    stream.avail_out = uInt(out.size() - padding - stream.total_out);
    result           = inflate(&stream, Z_NO_FLUSH);
  }
  const size_t      size = stream.total_out;
  const std::string why  = stream.msg ? stream.msg : "zlib";
  inflateEnd(&stream);
  if(result != Z_STREAM_END)
    return std::unexpected(std::format("its gzip stream is damaged or cut short ({})", why));
  out.resize(size + padding);
  std::fill(out.begin() + std::ptrdiff_t(size), out.end(), std::byte{0});
  return out;
}

std::expected<std::shared_ptr<const DsonFile>, std::string> DsonFile::parse(std::span<const std::byte> bytes,
                                                                            std::string                name,
                                                                            std::string_view           skipped) {
  auto text = inflated(bytes, simdjson::SIMDJSON_PADDING);
  if(!text)
    return std::unexpected(std::format("{}: {}", name, text.error()));
  if(!skipped.empty()) {
    const size_t length = emptied({reinterpret_cast<char*>(text->data()), text->size() - simdjson::SIMDJSON_PADDING}, skipped);
    text->resize(length + simdjson::SIMDJSON_PADDING);
    std::fill(text->begin() + std::ptrdiff_t(length), text->end(), std::byte{0});
  }
  std::shared_ptr<DsonFile> file(new DsonFile);
  file->m_name = std::move(name);
  simdjson::dom::parser parser;
  const size_t          size = text->size() - simdjson::SIMDJSON_PADDING;
  // padded already: the parser reads it where it is
  if(const auto error =
         parser.parse_into_document(file->m_document, reinterpret_cast<const uint8_t*>(text->data()), size, false).get(file->m_root))
    return std::unexpected(std::format("{} isn't JSON ({})", file->m_name, simdjson::error_message(error)));

  // the libraries' entries by id, the first of an id kept
  simdjson::dom::object root;
  if(file->m_root.get_object().get(root) == simdjson::SUCCESS)
    for(const auto field : root) {
      simdjson::dom::array entries;
      if(!field.key.ends_with(kLibrarySuffix) || field.value.get_array().get(entries) != simdjson::SUCCESS)
        continue;
      auto& byId = file->m_libraries.emplace_back(std::string(field.key), std::unordered_map<std::string, Element>{}).second;
      for(const Element entry : entries)
        if(const std::string_view id = textOf(entry, "id"); !id.empty())
          byId.emplace(std::string(id), entry);
    }
  return file;
}

std::optional<Element> DsonFile::entry(std::string_view id, std::string_view library) const {
  for(const auto& [key, byId] : m_libraries) {
    if(!library.empty() && key != library)
      continue;
    if(const auto found = byId.find(std::string(id)); found != byId.end())
      return found->second;
  }
  return std::nullopt;
}

std::optional<Element> member(Element e, std::string_view key) {
  Element value;
  if(e.is_object() && e.at_key(key).get(value) == simdjson::SUCCESS)
    return value;
  return std::nullopt;
}

std::string_view textOf(Element e, std::string_view key, std::string_view fallback) {
  std::string_view text;
  if(const auto value = member(e, key); value && value->get_string().get(text) == simdjson::SUCCESS)
    return text;
  return fallback;
}

double numberOf(Element e, std::string_view key, double fallback) {
  double number = 0.0;
  if(const auto value = member(e, key); value && value->get_double().get(number) == simdjson::SUCCESS)
    return number;
  return fallback;
}

bool eachRow(Element table, const std::function<void(std::span<const double>)>& row, size_t mostCells) {
  simdjson::dom::array rows;
  if(table.get_array().get(rows) != simdjson::SUCCESS)
    return false;
  std::vector<double> cells(mostCells);
  for(const Element line : rows) {
    simdjson::dom::array numbers;
    if(line.get_array().get(numbers) != simdjson::SUCCESS)
      return false;
    size_t count = 0;
    for(const Element cell : numbers) {
      if(count == cells.size() || cell.get_double().get(cells[count]) != simdjson::SUCCESS)
        return false;
      ++count;
    }
    row(std::span<const double>(cells.data(), count));
  }
  return true;
}

}  // namespace fv::daz
