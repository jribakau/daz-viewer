#include "engine/library/facts.hpp"

#include "engine/core/mapped_file.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>

namespace fv::library {

namespace {
// gzip's magic (RFC 1952), and the zlib window bits that read a gzip stream (15) with its header (+16)
constexpr std::array<std::byte, 2> kGzipMagic  = {std::byte{0x1f}, std::byte{0x8b}};
constexpr int                      kGzipWindow = 15 + 16;
// what a numeric character reference starts with ("&#38;", "&#x26;"), and their bases
constexpr std::string_view kDecimalReference = "&#";
constexpr std::string_view kHexReference     = "&#x";
constexpr int              kDecimal = 10, kHex = 16;
// UTF-8 (RFC 3629): the largest code point it encodes, and where its 2, 3 and 4 byte forms begin; the
// lead byte of a form of 1 to 4 bytes; a continuation byte's mark, and the code point's bits it holds
constexpr uint32_t kMostCodePoint = 0x10ffff, kTwoBytes = 0x80, kThreeBytes = 0x800, kFourBytes = 0x10000;
constexpr uint32_t kLeads[]      = {0x00, 0xc0, 0xe0, 0xf0};
constexpr uint32_t kContinuation = 0x80, kContinuationMask = 0x3f, kContinuationBits = 6;
// how much of a script's first line says what it is
constexpr size_t kScriptHeadLine = 512;

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool sameText(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

std::string_view trimmed(std::string_view text) {
  while(!text.empty() && isSpace(text.front()))
    text.remove_prefix(1);
  while(!text.empty() && isSpace(text.back()))
    text.remove_suffix(1);
  return text;
}

// A code point's UTF-8 (RFC 3629): a lead byte, then its bits 6 to a continuation byte
void appendUtf8(std::string& out, uint32_t code) {
  const size_t continuations = code < kTwoBytes ? 0 : code < kThreeBytes ? 1 : code < kFourBytes ? 2 : 3;
  out += char(kLeads[continuations] | (code >> (kContinuationBits * continuations)));
  for(size_t c = continuations; c-- > 0;)
    out += char(kContinuation | ((code >> (kContinuationBits * c)) & kContinuationMask));
}

// A digit's value in `base` (up to 16), any case; -1 for a character that isn't one
int digitValue(char c, int base) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  const size_t               at      = kDigits.find(char(std::tolower(static_cast<unsigned char>(c))));
  return at < size_t(base) ? int(at) : -1;
}

// An XML attribute's value with its character and entity references decoded; one that isn't
// understood is kept as written
std::string decodedXml(std::string_view text) {
  static constexpr std::pair<std::string_view, char> kEntities[] = {
      {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
  std::string out;
  out.reserve(text.size());
  for(size_t i = 0; i < text.size(); ++i) {
    if(text[i] != '&') {
      out += text[i];
      continue;
    }
    const size_t semicolon = text.find(';', i);
    if(semicolon == std::string_view::npos) {
      out += text.substr(i);
      break;
    }
    const std::string_view reference = text.substr(i, semicolon - i + 1);
    bool                   decoded   = false;
    for(const auto& [entity, c] : kEntities)
      if(reference == entity) {
        out += c;
        decoded = true;
      }
    if(!decoded && reference.starts_with(kDecimalReference)) {
      const bool             hex    = reference.starts_with(kHexReference);
      const std::string_view digits = reference.substr(hex ? kHexReference.size() : kDecimalReference.size());
      uint32_t               code   = 0;
      bool                   valid  = digits.size() > 1;  // a digit at least, and the semicolon
      for(const char c : digits.substr(0, digits.size() - 1)) {
        const int digit = digitValue(c, hex ? kHex : kDecimal);
        valid           = valid && digit >= 0 && code <= kMostCodePoint;
        code            = code * uint32_t(hex ? kHex : kDecimal) + uint32_t(std::max(digit, 0));
      }
      if(valid && code <= kMostCodePoint) {
        appendUtf8(out, code);
        decoded = true;
      }
    }
    if(decoded)
      i = semicolon;
    else
      out += '&';
  }
  return out;
}

// A tag's name: what follows its '<' (and a closing tag's '/') up to a space, '/' or its end
std::string_view tagName(std::string_view tag) {
  size_t end = 0;
  while(end < tag.size() && !isSpace(tag[end]) && tag[end] != '/')
    ++end;
  return tag.substr(0, end);
}

// The value of a tag's attribute `name` (in any case), decoded and trimmed; empty when it has none
std::string attribute(std::string_view tag, std::string_view name) {
  size_t at = tagName(tag).size();
  while(at < tag.size()) {
    while(at < tag.size() && (isSpace(tag[at]) || tag[at] == '/'))
      ++at;
    const size_t start = at;
    while(at < tag.size() && !isSpace(tag[at]) && tag[at] != '=' && tag[at] != '/')
      ++at;
    const std::string_view key = tag.substr(start, at - start);
    while(at < tag.size() && isSpace(tag[at]))
      ++at;
    if(at >= tag.size() || tag[at] != '=') {
      if(key.empty())
        ++at;  // a stray character: past it
      continue;
    }
    ++at;
    while(at < tag.size() && isSpace(tag[at]))
      ++at;
    if(at >= tag.size())
      break;
    const char   quote  = tag[at];
    const bool   quoted = quote == '"' || quote == '\'';
    const size_t begin  = quoted ? at + 1 : at;
    size_t       end    = quoted ? tag.find(quote, begin) : begin;
    if(!quoted)
      while(end < tag.size() && !isSpace(tag[end]))
        ++end;
    if(end == std::string_view::npos)
      end = tag.size();
    if(sameText(key, name))
      return std::string(trimmed(decodedXml(tag.substr(begin, end - begin))));
    at = end + (quoted ? 1 : 0);
  }
  return {};
}

// Past the '>' that ends the tag opening at `open`: a quoted value's '>' is the value's
size_t tagEnd(std::string_view xml, size_t open) {
  char quote = 0;
  for(size_t at = open + 1; at < xml.size(); ++at) {
    const char c = xml[at];
    if(quote) {
      if(c == quote)
        quote = 0;
    } else if(c == '"' || c == '\'')
      quote = c;
    else if(c == '>')
      return at + 1;
  }
  return std::string_view::npos;
}

// A library path as a manifest writes it ("/People/Genesis 9/x.duf"), as the library's are written
std::string libraryPath(std::string_view text) {
  std::string out(text);
  std::ranges::replace(out, '\\', '/');
  out.erase(0, out.find_first_not_of('/'));
  return out;
}

size_t skipSpace(std::string_view text, size_t at) {
  while(at < text.size() && isSpace(text[at]))
    ++at;
  return at;
}

// Past the JSON string whose opening quote is at `open`, and its text with escaped quotes undone; the
// text's end and none for one cut short
std::pair<size_t, std::optional<std::string>> jsonString(std::string_view text, size_t open) {
  std::string out;
  for(size_t at = open + 1; at < text.size(); ++at) {
    if(text[at] == '\\' && at + 1 < text.size()) {
      out += text[++at];
      continue;
    }
    if(text[at] == '"')
      return {at + 1, std::move(out)};
    out += text[at];
  }
  return {text.size(), std::nullopt};
}

// The members of the JSON object whose '{' is at `open`: each one's name and where its value starts.
// Up to the object's end, or the text's for one cut short.
std::vector<std::pair<std::string, size_t>> members(std::string_view text, size_t open) {
  std::vector<std::pair<std::string, size_t>> out;
  int                                         depth = 0;
  for(size_t at = open; at < text.size();) {
    const char c = text[at];
    if(c == '"') {
      auto [past, name] = jsonString(text, at);
      if(!name)
        break;
      const size_t after = skipSpace(text, past);
      if(depth == 1 && after < text.size() && text[after] == ':') {
        out.emplace_back(std::move(*name), skipSpace(text, after + 1));
        at = after + 1;
      } else
        at = past;
    } else if(c == '{' || c == '[') {
      ++depth;
      ++at;
    } else if(c == '}' || c == ']') {
      if(--depth == 0)
        break;
      ++at;
    } else
      ++at;
  }
  return out;
}
}  // namespace

std::vector<ManifestProduct> parseManifest(std::string_view xml) {
  constexpr size_t             kNone    = SIZE_MAX;
  constexpr std::string_view   kComment = "<!--", kCommentEnd = "-->";
  std::vector<ManifestProduct> out;
  size_t                       product = kNone;  // the product being read, by index
  bool                         inAsset = false;  // an asset's tags are being read, until it closes
  for(size_t at = xml.find('<'); at != std::string_view::npos; at = xml.find('<', at)) {
    if(xml.substr(at).starts_with(kComment)) {
      const size_t end = xml.find(kCommentEnd, at);
      if(end == std::string_view::npos)
        break;
      at = end + kCommentEnd.size();
      continue;
    }
    const size_t end = tagEnd(xml, at);
    if(end == std::string_view::npos)
      break;  // cut short
    std::string_view tag = xml.substr(at + 1, end - at - 2);
    at                   = end;
    if(tag.empty() || tag.front() == '?' || tag.front() == '!')
      continue;
    if(tag.front() == '/') {
      const std::string_view name = tagName(tag.substr(1));
      if(sameText(name, "Asset"))
        inAsset = false;
      else if(sameText(name, "Product")) {
        product = kNone;
        inAsset = false;
      }
      continue;
    }
    const bool             closed = tag.back() == '/';
    const std::string_view name   = tagName(tag);
    if(sameText(name, "Product")) {
      out.push_back({.name = attribute(tag, "VALUE")});
      product = out.size() - 1;
      inAsset = false;
      continue;
    }
    if(product == kNone)
      continue;
    ManifestProduct& owner = out[product];
    if(sameText(name, "Asset")) {
      inAsset = false;
      if(std::string path = libraryPath(attribute(tag, "VALUE")); !path.empty()) {
        owner.assets.push_back({.path = std::move(path)});
        inAsset = !closed;
      }
      continue;
    }
    if(inAsset) {
      ManifestAsset& asset = owner.assets.back();
      std::string    value = attribute(tag, "VALUE");
      if(value.empty())
        continue;
      if(sameText(name, "ContentType"))
        asset.contentType = std::move(value);
      else if(sameText(name, "Category"))
        asset.categories.push_back(std::move(value));
      else if(sameText(name, "Compatibility"))
        asset.compatibilities.push_back(std::move(value));
      continue;
    }
    if(sameText(name, "Artist") && owner.artist.empty())
      owner.artist = attribute(tag, "VALUE");
    else if(sameText(name, "StoreID"))
      owner.store = attribute(tag, "VALUE");
    else if(sameText(name, "ProductToken"))
      owner.token = attribute(tag, "VALUE");
  }
  return out;
}

std::string declaredType(std::string_view text) {
  constexpr std::string_view kAssetInfo = "\"asset_info\"";
  const size_t               named      = text.find(kAssetInfo);
  if(named == std::string_view::npos)
    return {};
  const size_t colon = skipSpace(text, named + kAssetInfo.size());
  if(colon >= text.size() || text[colon] != ':')
    return {};
  const size_t open = skipSpace(text, colon + 1);
  if(open >= text.size() || text[open] != '{')
    return {};
  for(const auto& [name, value] : members(text, open))
    if(name == "type" && value < text.size() && text[value] == '"')
      return jsonString(text, value).second.value_or(std::string());
  return {};
}

bool isScriptMaterialPreset(std::string_view text) {
  const std::string_view first = text.substr(0, std::min(text.find('\n'), kScriptHeadLine));
  return first.find("DAZ Studio") != std::string_view::npos && first.find("filetype Materials Preset") != std::string_view::npos;
}

std::optional<std::string> readHead(const std::filesystem::path& file, size_t most) {
  const core::MappedFile mapped = core::MappedFile::open(file);
  if(!mapped.ok())
    return std::nullopt;
  const std::span<const std::byte> bytes = mapped.bytes();
  if(bytes.size() < kGzipMagic.size() || !std::equal(kGzipMagic.begin(), kGzipMagic.end(), bytes.begin()))
    return std::string(reinterpret_cast<const char*>(bytes.data()), std::min(bytes.size(), most));
  z_stream stream{};
  if(inflateInit2(&stream, kGzipWindow) != Z_OK)
    return std::nullopt;
  std::string out(most, '\0');
  // inflate takes in only what the room out needs: the rest of a large file's pages are never read
  stream.next_in   = reinterpret_cast<Bytef*>(const_cast<std::byte*>(bytes.data()));
  stream.avail_in  = uInt(std::min<size_t>(bytes.size(), UINT_MAX));
  stream.next_out  = reinterpret_cast<Bytef*>(out.data());
  stream.avail_out = uInt(std::min<size_t>(most, UINT_MAX));
  int result       = Z_OK;
  while(result == Z_OK && stream.avail_out > 0)
    result = inflate(&stream, Z_NO_FLUSH);
  out.resize(size_t(stream.total_out));  // a damaged stream: what came before the damage
  inflateEnd(&stream);
  return out;
}

}  // namespace fv::library
