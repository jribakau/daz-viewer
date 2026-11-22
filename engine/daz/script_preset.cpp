#include "engine/daz/script_preset.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <map>
#include <utility>
#include <vector>

namespace fv::daz {

namespace {
// what the saver's first line says, after "// DAZ Studio version 4.x"
constexpr std::string_view kStudio = "DAZ Studio";
constexpr std::string_view kMarker = "filetype Materials Preset";
// where the surfaces' properties are set, and what sets each
constexpr std::string_view kSetter = "prototype.setMaterialProperties";
constexpr std::string_view kHelper = "g_oPresetHelper.";
// the setters, and where setNumericPropertyWithAttributes(name, clamped, min, max, [value], map) has its value
constexpr std::string_view kSetColor          = "setColorProperty";
constexpr std::string_view kSetNumber         = "setNumericProperty";
constexpr std::string_view kSetNumberWithin   = "setNumericPropertyWithAttributes";
constexpr std::string_view kSetText           = "setPropertyWithString";
constexpr size_t           kWithinValueAt     = 4;
constexpr size_t           kRgbChannels       = 3;
constexpr double           kColorScale        = 255.0;           // a script's colour is 0-255
constexpr std::string_view kDiffuseProperty   = "diffusecolor";  // normalised: the .duf files' "diffuse"
constexpr std::string_view kDiffuseChannelId  = "diffuse";
constexpr std::string_view kSelectionMaterial = "name://@selection#materials/";
// a \u escape's hex digits; UTF-8's one-, two- and three-byte ranges, its lead bytes and continuation
constexpr int      kEscapeDigits = 4;
constexpr int      kHexBase      = 16;
constexpr unsigned kOneByteEnd   = 0x80;
constexpr unsigned kTwoByteEnd   = 0x800;
constexpr unsigned kTwoByteLead  = 0xC0;
constexpr unsigned kThreeLead    = 0xE0;
constexpr unsigned kFollowByte   = 0x80;
constexpr unsigned kFollowBits   = 0x3F;
constexpr unsigned kFollowShift  = 6;
// what a JSON string escapes as \u00xx: the control characters below a space
constexpr unsigned char kFirstPrintable = 0x20;
// room for a double's shortest decimal: its digits, a sign, a point and an exponent
constexpr size_t kNumberChars = 32;

// A property name as the scripts and the .duf files are compared: lower case, letters and digits alone
std::string normalised(std::string_view name) {
  std::string out;
  for(const char c : name)
    if(std::isalnum(static_cast<unsigned char>(c)))
      out += char(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// The options of Iray Uber's enumerated properties, in order: what the .duf files list as each
// channel's enum_values (the old renderer's table)
const std::map<std::string, std::vector<std::string_view>>& enumValues() {
  static const std::map<std::string, std::vector<std::string_view>> values = [] {
    const std::vector<std::string_view> effect = {"Scatter Only", "Scatter & Transmit", "Scatter & Transmit Intensity"};
    std::map<std::string, std::vector<std::string_view>> v;
    v[normalised("Base Mixing")]            = {"PBR Metallicity/Roughness", "PBR Specular/Glossiness", "Weighted"};
    v[normalised("Luminance Units")]        = {"cd/m^2", "kcd/m^2", "cd/ft^2", "cd/cm^2", "lm", "W"};
    v[normalised("Top Coat Layering Mode")] = {"Reflectivity", "Weighted", "Fresnel", "Custom Curve"};
    v[normalised("Top Coat Bump Mode")]     = {"Height Map", "Normal Map"};
    v[normalised("SSS Mode")]               = {"Mono", "Chromatic"};
    v[normalised("BSDF Type")]              = {"Standard Glossy",    "Beckmann Smith", "GGX Smith",
                                               "Beckmann VCavities", "GGX VCavities",  "Ward Geisler Moroder"};
    v[normalised("Render Priority")] = {"Lowest", "Low", "Below Normal", "Normal", "Above Normal", "High", "Highest"};
    for(const char* name : {"Base Color Effect", "Diffuse Overlay Color Effect", "Glossy Color Effect",
                            "Metallic Flakes Color Effect", "Top Coat Color Effect"})
      v[normalised(name)] = effect;
    return v;
  }();
  return values;
}

// ---- the script's literals

// A literal of the script: a string, a number, true or false, or an array of them
struct Literal {
  enum class Kind : uint8_t { Text, Number, Flag, List };
  Kind                 kind = Kind::Number;
  std::string          text;
  double               number = 0.0;
  bool                 flag   = false;
  std::vector<Literal> list;
};

void skipSpace(std::string_view s, size_t& i) {
  while(i < s.size()) {
    if(std::isspace(static_cast<unsigned char>(s[i])))
      ++i;
    else if(s.substr(i).starts_with("//"))
      i = std::min(s.find('\n', i), s.size());
    else if(s.substr(i).starts_with("/*")) {
      const size_t end = s.find("*/", i + 2);
      i                = end == std::string_view::npos ? s.size() : end + 2;
    } else
      return;
  }
}

int hexDigit(char c) {
  int value = 0;
  return std::from_chars(&c, &c + 1, value, kHexBase).ec == std::errc() ? value : -1;
}

void appendUtf8(std::string& out, unsigned cp) {
  if(cp < kOneByteEnd)
    out += char(cp);
  else if(cp < kTwoByteEnd) {
    out += char(kTwoByteLead | (cp >> kFollowShift));
    out += char(kFollowByte | (cp & kFollowBits));
  } else {
    out += char(kThreeLead | (cp >> (2 * kFollowShift)));
    out += char(kFollowByte | ((cp >> kFollowShift) & kFollowBits));
    out += char(kFollowByte | (cp & kFollowBits));
  }
}

// A string literal whose quote is at `i`; `i` after it. None when it doesn't close on its line.
std::optional<std::string> stringLiteral(std::string_view s, size_t& i) {
  const char  quote = s[i];
  std::string out;
  for(size_t k = i + 1; k < s.size(); ++k) {
    const char c = s[k];
    if(c == quote) {
      i = k + 1;
      return out;
    }
    if(c == '\n')
      return std::nullopt;
    if(c != '\\' || k + 1 >= s.size()) {
      out += c;
      continue;
    }
    const char e = s[++k];
    if(e == 'n')
      out += '\n';
    else if(e == 't')
      out += '\t';
    else if(e == 'r')
      out += '\r';
    else if(e == 'u') {
      unsigned cp = 0;
      for(int d = 0; d < kEscapeDigits; ++d) {
        const int h = k + 1 < s.size() ? hexDigit(s[k + 1]) : -1;
        if(h < 0)
          return std::nullopt;
        cp = cp * kHexBase + unsigned(h);
        ++k;
      }
      appendUtf8(out, cp);
    } else
      out += e;  // \" \' \\ \/
  }
  return std::nullopt;
}

bool wordAt(std::string_view s, size_t i, std::string_view word) {
  const size_t end = i + word.size();
  return s.substr(i).starts_with(word)
         && (end >= s.size() || !(std::isalnum(static_cast<unsigned char>(s[end])) || s[end] == '_'));
}

// A literal at `i`; `i` after it. None for anything else (a name, an expression), `i` left where it was.
std::optional<Literal> literal(std::string_view s, size_t& i) {
  skipSpace(s, i);
  if(i >= s.size())
    return std::nullopt;
  const char c = s[i];
  if(c == '"' || c == '\'') {
    size_t k    = i;
    auto   text = stringLiteral(s, k);
    if(!text)
      return std::nullopt;
    i = k;
    return Literal{.kind = Literal::Kind::Text, .text = std::move(*text)};
  }
  if(c == '[') {
    size_t  k = i + 1;
    Literal list{.kind = Literal::Kind::List};
    skipSpace(s, k);
    if(k < s.size() && s[k] == ']') {
      i = k + 1;
      return list;
    }
    for(;;) {
      auto item = literal(s, k);
      if(!item)
        return std::nullopt;
      list.list.push_back(std::move(*item));
      skipSpace(s, k);
      if(k < s.size() && s[k] == ',')
        ++k;
      else if(k < s.size() && s[k] == ']') {
        i = k + 1;
        return list;
      } else
        return std::nullopt;
    }
  }
  for(const bool flag : {true, false})
    if(const std::string_view word = flag ? "true" : "false"; wordAt(s, i, word)) {
      i += word.size();
      return Literal{.kind = Literal::Kind::Flag, .flag = flag};
    }
  if(c == '-' || c == '+' || c == '.' || std::isdigit(static_cast<unsigned char>(c))) {
    size_t k = i;
    while(k < s.size() && (std::isdigit(static_cast<unsigned char>(s[k])) || std::string_view("+-.eE").contains(s[k])))
      ++k;
    const std::string token(s.substr(i, k - i));
    char*             end    = nullptr;
    const double      number = std::strtod(token.c_str(), &end);
    if(end != token.c_str() + token.size() || !std::isfinite(number))
      return std::nullopt;
    i = k;
    return Literal{.kind = Literal::Kind::Number, .number = number};
  }
  return std::nullopt;
}

// The arguments of a call whose '(' is at `i`, when every one is a literal; `i` after the ')'
std::optional<std::vector<Literal>> arguments(std::string_view s, size_t& i) {
  size_t               k = i + 1;
  std::vector<Literal> out;
  skipSpace(s, k);
  if(k < s.size() && s[k] == ')') {
    i = k + 1;
    return out;
  }
  for(;;) {
    auto argument = literal(s, k);
    if(!argument)
      return std::nullopt;
    out.push_back(std::move(*argument));
    skipSpace(s, k);
    if(k < s.size() && s[k] == ',')
      ++k;
    else if(k < s.size() && s[k] == ')') {
      i = k + 1;
      return out;
    } else
      return std::nullopt;
  }
}

// ---- what the calls set, as DSON

// A property a call sets: its value as JSON, and its map (a library path, "" for none)
struct Property {
  std::string                name;
  std::optional<std::string> value;
  std::optional<std::string> map;
};

// A part of a URL as the .duf files write it
std::string encoded(std::string_view text, bool path) {
  constexpr std::string_view kPlain = "-._~()&',;=+!$*";
  std::string                out;
  for(const char c : text)
    if(std::isalnum(static_cast<unsigned char>(c)) || kPlain.contains(c) || (path && c == '/'))
      out += c;
    else
      out += std::format("%{:02X}", unsigned(static_cast<unsigned char>(c)));
  return out;
}

std::string jsonString(std::string_view text) {
  std::string out = "\"";
  for(const char c : text) {
    if(c == '"' || c == '\\')
      out += '\\';
    if(static_cast<unsigned char>(c) < kFirstPrintable)
      out += std::format("\\u{:04x}", unsigned(static_cast<unsigned char>(c)));
    else
      out += c;
  }
  return out + '"';
}

std::string jsonNumber(double number) {
  char       text[kNumberChars];
  const auto written = std::to_chars(text, text + sizeof(text), number);
  return std::string(text, written.ptr);
}

// The value of a setNumericProperty-style call's value array: a number, a switch, numbers, or an
// option's index by its text; none for an option the scene names (a UV set)
std::optional<std::string> numericValue(const std::string& property, const Literal& values) {
  if(values.kind != Literal::Kind::List || values.list.empty())
    return std::nullopt;
  if(values.list.size() > 1) {
    std::string out = "[";
    for(const Literal& v : values.list) {
      if(v.kind != Literal::Kind::Number)
        return std::nullopt;
      out += (out.size() > 1 ? "," : "") + jsonNumber(v.number);
    }
    return out + "]";
  }
  const Literal& v = values.list.front();
  if(v.kind == Literal::Kind::Number)
    return jsonNumber(v.number);
  if(v.kind == Literal::Kind::Flag)
    return v.flag ? "true" : "false";
  if(v.kind != Literal::Kind::Text)
    return std::nullopt;
  const auto options = enumValues().find(normalised(property));
  if(options == enumValues().end())
    return std::nullopt;
  const auto at = std::ranges::find(options->second, v.text);
  return at == options->second.end() ? std::nullopt : std::optional(std::to_string(at - options->second.begin()));
}

// The property a DzPresetHelper call sets, from its literal arguments; none for a call that sets none
// (the map setting, the target element)
std::optional<Property> propertyOf(std::string_view method, const std::vector<Literal>& args) {
  if(args.empty() || args[0].kind != Literal::Kind::Text)
    return std::nullopt;
  Property p{.name = args[0].text};
  // the map follows the value; none given, the map goes (DAZ's Replace)
  const auto mapAt = [&](size_t k) {
    return k < args.size() && args[k].kind == Literal::Kind::Text ? args[k].text : std::string();
  };
  if(method == kSetColor) {
    if(args.size() < 2 || args[1].kind != Literal::Kind::List || args[1].list.size() < kRgbChannels)
      return std::nullopt;
    std::string rgb = "[";
    for(size_t c = 0; c < kRgbChannels; ++c) {
      if(args[1].list[c].kind != Literal::Kind::Number)
        return std::nullopt;
      rgb += (c ? "," : "") + jsonNumber(args[1].list[c].number / kColorScale);
    }
    p.value = rgb + "]";
    p.map   = mapAt(2);
  } else if(method == kSetNumber || method == kSetNumberWithin) {
    const size_t at = method == kSetNumber ? 1 : kWithinValueAt;
    if(args.size() <= at)
      return std::nullopt;
    p.value = numericValue(p.name, args[at]);
    // an option written as its text is no map's
    if(args[at].kind == Literal::Kind::List && !args[at].list.empty() && args[at].list.front().kind == Literal::Kind::Number)
      p.map = mapAt(at + 1);
  } else if(method == kSetText) {
    if(args.size() < 2 || args[1].kind != Literal::Kind::Text)
      return std::nullopt;
    p.value = jsonString(args[1].text);
  } else
    return std::nullopt;
  if(!p.value && !p.map)
    return std::nullopt;
  return p;
}

bool identStart(char c) {
  return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}
bool identChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$' || c == '.';
}
}  // namespace

bool isScriptMaterialsPreset(std::string_view text) {
  const std::string_view first = text.substr(0, text.find('\n'));
  return first.contains(kStudio) && first.contains(kMarker);
}

std::optional<std::string> scriptMaterialsPreset(std::string_view s) {
  if(!isScriptMaterialsPreset(s))
    return std::nullopt;
  size_t i = s.find(kSetter);
  if(i == std::string_view::npos || (i = s.find("switch", i)) == std::string_view::npos || (i = s.find('{', i)) == std::string_view::npos)
    return std::nullopt;
  ++i;
  // each surface's properties, in the order the script names them
  std::vector<std::pair<std::string, std::vector<Property>>> surfaces;
  const auto surface = [&](const std::string& name) -> std::vector<Property>& {
    const auto found = std::ranges::find(surfaces, name, [](const auto& s) { return s.first; });
    return found != surfaces.end() ? found->second : surfaces.emplace_back(name, std::vector<Property>{}).second;
  };
  // the case labels the statements run under: as JavaScript falls through, every label since the last break
  std::vector<std::string> labels;
  int                      depth = 1;
  while(i < s.size() && depth > 0) {
    const char c = s[i];
    if(c == '"' || c == '\'') {
      if(!stringLiteral(s, i))
        ++i;
      continue;
    }
    if(s.substr(i).starts_with("//") || s.substr(i).starts_with("/*")) {
      skipSpace(s, i);
      continue;
    }
    if(c == '{' || c == '}') {
      depth += c == '{' ? 1 : -1;
      ++i;
      continue;
    }
    if(!identStart(c) || (i > 0 && identChar(s[i - 1]))) {
      ++i;
      continue;
    }
    size_t k = i;
    while(k < s.size() && identChar(s[k]))
      ++k;
    const std::string_view word = s.substr(i, k - i);
    i                           = k;
    if(word == "case") {
      skipSpace(s, i);
      if(i < s.size() && (s[i] == '"' || s[i] == '\''))
        if(auto label = stringLiteral(s, i))
          labels.push_back(std::move(*label));
    } else if(word == "break")
      labels.clear();
    else if(word.starts_with(kHelper)) {
      skipSpace(s, i);
      if(i >= s.size() || s[i] != '(')
        continue;
      const size_t open = i;
      const auto   args = arguments(s, i);
      if(!args) {
        i = open + 1;
        continue;
      }
      if(auto p = propertyOf(word.substr(kHelper.size()), *args))
        for(const std::string& label : labels) {
          std::vector<Property>& props = surface(label);
          // a property set twice keeps the later
          std::erase_if(props, [&](const Property& q) { return normalised(q.name) == normalised(p->name); });
          props.push_back(*p);
        }
    }
  }
  std::string animations;
  const auto  add = [&](const std::string& url, const std::string& value) {
    animations += std::format("{}{{\"url\":{},\"keys\":[[0,{}]]}}", animations.empty() ? "" : ",", jsonString(url), value);
  };
  for(const auto& [name, props] : surfaces)
    for(const Property& p : props) {
      const std::string id   = normalised(p.name) == kDiffuseProperty ? std::string(kDiffuseChannelId) : p.name;
      const std::string base = std::format("{}{}:?{}/", kSelectionMaterial, encoded(name, false), encoded(id, false));
      if(p.value)
        add(base + "value", *p.value);
      if(p.map)
        add(base + "image_file", jsonString(encoded(*p.map, true)));
    }
  if(animations.empty())
    return std::nullopt;
  return std::format(R"({{"asset_info":{{"type":"preset_material"}},"scene":{{"animations":[{}]}}}})", animations);
}

}  // namespace fv::daz
