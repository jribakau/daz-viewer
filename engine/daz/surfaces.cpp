#include "engine/daz/surfaces.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <utility>

namespace fv::daz {

namespace {
using Kind = scene::SurfaceKind;

// The channel a PBRSkin's makeup layer is weighed by: a surface with it has one
constexpr std::string_view kMakeupWeight = "Makeup Weight";

// "EyeMoisture_L" -> "eye moisture l": a name's words, lowercase, split at its capitals and at what isn't
// a letter
std::string wordsOf(std::string_view name) {
  std::string out;
  for(size_t i = 0; i < name.size(); ++i) {
    const auto c = static_cast<unsigned char>(name[i]);
    if(!std::isalpha(c)) {
      if(!out.empty() && out.back() != ' ')
        out += ' ';
      continue;
    }
    if(std::isupper(c) && i > 0 && std::islower(static_cast<unsigned char>(name[i - 1])))
      out += ' ';
    out += char(std::tolower(c));
  }
  return out;
}

constexpr auto kFlags = std::regex::ECMAScript | std::regex::optimize;

bool isFlesh(Kind kind) {
  return kind == Kind::Skin || kind == Kind::Mouth || kind == Kind::Nails || kind == Kind::Teeth;
}

bool saysBrow(std::string_view name) {
  static const std::regex brows("\\b(eye ?)?brows?\\b", kFlags);
  return std::regex_search(wordsOf(name), brows);
}

// How an eye's surface holds it: Genesis 9's "Eye Left" both its iris and its white, Genesis 8's
// "Irises" its iris and "Sclera" its white
std::pair<bool, bool> eyeParts(std::string_view name) {
  const auto              icase = std::regex::ECMAScript | std::regex::icase;
  static const std::regex shared("^eye (left|right)$", icase), iris("iris", icase), sclera("sclera", icase);
  const std::string       text(name);
  if(std::regex_search(text, shared))
    return {true, true};
  return {std::regex_search(text, iris), std::regex_search(text, sclera)};
}
}  // namespace

scene::SurfaceKind classify(std::string_view name, SurfaceContext context) {
  static const std::vector<std::pair<Kind, std::regex>> rules{
      {Kind::Cornea, std::regex("\\bcornea\\b|\\bmoisture\\b|\\btears?\\b|\\beye ?refract", kFlags)},
      {Kind::Lashes, std::regex("\\b(eye ?)?lash(es)?\\b", kFlags)},
      {Kind::Hair, std::regex("\\bhairs?\\b|\\bscalp\\b|\\b(eye ?)?brows?\\b|\\bbeard\\b|\\bmustache\\b|\\bfibermesh\\b|\\bstrands?\\b|"
                              "\\bbangs\\b|\\bponytail\\b",
                              kFlags)},
      {Kind::Eye, std::regex("\\bsclera\\b|\\biris(es)?\\b|\\bpupils?\\b|\\beyes?\\b(?! (socket|lid|reflection))|\\beyeball", kFlags)},
      {Kind::Nails, std::regex("\\b(finger ?|toe ?)?nails?\\b", kFlags)},
      {Kind::Teeth, std::regex("\\bteeth\\b|\\btooth\\b", kFlags)},
      {Kind::Mouth, std::regex("\\bmouth\\b|\\bgums?\\b|\\btongue\\b|\\boral\\b|\\binner ?mouth\\b", kFlags)},
      {Kind::Skin, std::regex("\\b(face|head|((up|low)er ?)?lips?|ears?|body|torso|(fore)?arms?|legs?|necks?|hips?|skin|shoulders?|"
                              "hands?|foot|feet|genital(ia|s)?|anatomy|nipples?|areolae?|chest|thighs?|shins?|toes?|fingers?)\\b|"
                              "\\bback$",
                              kFlags)},
  };
  // where hair is expected, what only hair is called there: a "Hairline", a "Skullcap", a "Cap"; on
  // anything else that is a bottle's cap. Never a "Chair".
  static const std::regex hairHere("(^|[^c])hair|\\bscalp\\b|\\b(eye ?)?brows?\\b|\\bbeard\\b|\\bmustache\\b|\\bfibermesh\\b|\\bstrands?\\b|cap\\b|\\bbangs\\b|\\bponytail\\b",
                                   kFlags);
  static const std::regex saysSkin("\\bskin\\b", kFlags);
  const std::string       words = wordsOf(name);
  Kind                    found = Kind::Other;
  for(const auto& [kind, rule] : rules)
    if(std::regex_search(words, kind == Kind::Hair && context != SurfaceContext::Item ? hairHere : rule)) {
      found = kind;
      break;
    }
  if(!isFlesh(found) || context == SurfaceContext::Body)
    return found;
  // an outfit made with the skin it shows says so
  return std::regex_search(words, saysSkin) ? found : Kind::Other;
}

std::string shaderLabel(std::string_view shader) {
  const auto has = [&](std::string_view part) {
    return std::ranges::search(shader, part,
                               [](char a, char b) {
                                 return std::tolower(static_cast<unsigned char>(a))
                                        == std::tolower(static_cast<unsigned char>(b));
                               })
               .begin()
           != shader.end();
  };
  if(has("uber_iray"))
    return "Iray Uber";
  if(has("pbrskin"))
    return "PBRSkin";
  if(has("ubersurface"))
    return "UberSurface (3Delight)";
  if(has("aoa"))
    return "AoA Subsurface (3Delight)";
  if(shader.empty() || has("daz_shader") || has("default"))
    return "DAZ Default (3Delight)";
  if(has("hair"))
    return "Hair (Iray)";
  if(has("daz_brick"))
    return "Iray brick";
  return std::string(shader.substr(shader.find_last_of("/#") == std::string_view::npos ? 0 : shader.find_last_of("/#") + 1));
}

std::vector<scene::SurfaceFacts> factsOf(std::span<const Surface> surfaces) {
  // what each item is, from what a body's names make of its surfaces
  std::map<uint32_t, std::pair<bool, bool>> bodyAndHair;  // every surface a body's; every surface hair
  for(const Surface& surface : surfaces) {
    const Kind kind   = classify(surface.group, SurfaceContext::Body);
    auto [at, added]  = bodyAndHair.try_emplace(surface.item, true, true);
    at->second.first  = at->second.first && kind != Kind::Other && kind != Kind::Hair;
    at->second.second = at->second.second && kind == Kind::Hair;
  }
  std::vector<scene::SurfaceFacts> out;
  out.reserve(surfaces.size());
  for(const Surface& surface : surfaces) {
    const auto [body, hair]      = bodyAndHair[surface.item];
    const SurfaceContext context = surface.item == 0 || body ? SurfaceContext::Body :
                                   hair                      ? SurfaceContext::Hair :
                                                               SurfaceContext::Item;
    scene::SurfaceFacts& facts   = out.emplace_back();
    facts.group                  = surface.node;
    facts.kind                   = classify(surface.group, context);
    facts.shader                 = shaderLabel(surface.shader);
    facts.body    = context == SurfaceContext::Body
                    || (context == SurfaceContext::Hair && (facts.kind == Kind::Lashes || saysBrow(surface.group)));
    facts.strands = surface.strands;
    facts.makeup  = surface.channels.number(kMakeupWeight).has_value();
    if(facts.kind == Kind::Eye)
      std::tie(facts.iris, facts.sclera) = eyeParts(surface.group);
  }
  return out;
}

bool isEyeSurface(const scene::SurfaceFacts& facts, std::string_view name) {
  if(facts.kind == Kind::Eye)
    return true;
  return facts.kind == Kind::Cornea && wordsOf(name).find("tear") == std::string::npos;
}

std::vector<size_t> eyeSurfaces(std::span<const scene::SurfaceFacts> facts, std::span<const Surface> surfaces) {
  std::vector<size_t> out;
  for(size_t i = 0; i < facts.size() && i < surfaces.size(); ++i)
    if(facts[i].body && isEyeSurface(facts[i], surfaces[i].group))
      out.push_back(i);
  return out;
}

std::vector<size_t> skinSurfaces(std::span<const scene::SurfaceFacts> facts, std::span<const Surface> surfaces) {
  std::vector<size_t> out;
  for(size_t i = 0; i < facts.size() && i < surfaces.size(); ++i)
    if(facts[i].body && !isEyeSurface(facts[i], surfaces[i].group))
      out.push_back(i);
  return out;
}

}  // namespace fv::daz
