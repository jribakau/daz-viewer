#include "app/morph_list.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace fv::app {

namespace {
// Sections in the order they read best, by tab; a section not named here (a product's) follows, A to Z
const std::map<MorphTab, std::vector<std::string_view>>& sectionOrder() {
  static const std::map<MorphTab, std::vector<std::string_view>> order{
      {MorphTab::Shape, {"Overall", "Head & neck", "Chest", "Torso", "Arms", "Hands", "Legs", "Feet"}},
      {MorphTab::Character, {"Whole character", "Head only", "Body only", "Details"}},
      {MorphTab::Body, {"Overall", "Head & neck", "Chest", "Torso", "Arms", "Hands", "Legs", "Feet"}},
      {MorphTab::Face, {"Overall", "Eyes", "Eyelashes", "Brow", "Nose", "Mouth & lips", "Cheeks & jaw", "Ears"}},
      {MorphTab::Expression, {"Eyes", "Brow", "Nose", "Mouth & lips", "Cheeks & jaw", "Ears", "Visemes"}},
      {MorphTab::Pose, {"Neck", "Torso", "Hip", "Arms", "Hands", "Legs", "Feet"}},
  };
  return order;
}
// a section not in its tab's order comes after those that are
constexpr size_t kUnordered = 1000;

// DAZ's regions of the body, as a section of the Body tab
std::string_view bodyRegion(std::string_view region) {
  static const std::unordered_map<std::string_view, std::string_view> regions{
      {"Actor", "Overall"}, {"Head", "Head & neck"}, {"Neck", "Head & neck"}, {"Chest", "Chest"}, {"Waist", "Torso"},
      {"Hip", "Torso"},     {"Arms", "Arms"},        {"Hands", "Hands"},      {"Legs", "Legs"},   {"Feet", "Feet"}};
  const auto found = regions.find(region);
  return found == regions.end() ? std::string_view() : found->second;
}
constexpr std::string_view kFaceRegions[] = {"Face", "Eyes", "Ears", "Nose", "Mouth"};
constexpr std::string_view kPoseAreas[]   = {"Hip", "Neck", "Torso", "Arms", "Hands", "Legs", "Feet"};
// the words placeOf tells a dial's place by at a label's start, lower case: a pose control that shapes
// the chest, and a body's proportion; and "ears" with a count after it ("ears2")
constexpr std::string_view kBreast     = "breast";
constexpr std::string_view kBreasts    = "breasts";
constexpr std::string_view kProportion = "proportion";
constexpr std::string_view kEars       = "ears";

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

// a JavaScript regex's word character
bool wordChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}
// Whether `word` is in `text` with no word character either side of it (a regex's \bword\b)
bool hasWord(std::string_view text, std::string_view word) {
  for(size_t at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1))
    if((at == 0 || !wordChar(text[at - 1])) && (at + word.size() == text.size() || !wordChar(text[at + word.size()])))
      return true;
  return false;
}
// Whether `text` ends with `word`, a word of its own (\bword$)
bool endsWithWord(std::string_view text, std::string_view word) {
  return text.ends_with(word) && (text.size() == word.size() || !wordChar(text[text.size() - word.size() - 1]));
}
// Whether `text` starts with `word`, a word of its own (^word\b)
bool startsWithWord(std::string_view text, std::string_view word) {
  return text.starts_with(word) && (text.size() == word.size() || !wordChar(text[word.size()]));
}
bool contains(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

// A feature of the face from words in a dial's label or group; empty for none
std::string_view faceFeature(std::string_view text) {
  if(contains(text, "lash"))
    return "Eyelashes";
  if(contains(text, "brow"))
    return "Brow";
  if(contains(text, "eye") || contains(text, "iris") || contains(text, "pupil") || contains(text, "lid"))
    return "Eyes";
  if(contains(text, "nose") || contains(text, "nasal") || contains(text, "nostril"))
    return "Nose";
  bool ears = hasWord(text, "ear") || hasWord(text, kEars);
  for(size_t at = text.find(kEars); !ears && at != std::string_view::npos; at = text.find(kEars, at + 1))
    ears = at + kEars.size() < text.size() && std::isdigit(static_cast<unsigned char>(text[at + kEars.size()]));
  if(ears)
    return "Ears";
  if(contains(text, "cheek") || contains(text, "jaw") || contains(text, "chin"))
    return "Cheeks & jaw";
  if(contains(text, "mouth") || hasWord(text, "lip") || hasWord(text, "lips") || contains(text, "teeth")
     || contains(text, "tongue") || contains(text, "smile"))
    return "Mouth & lips";
  return {};
}

// A group's part past the given start, without what says only that it is a set of expressions
// ("Lucy Expressions 2": "Lucy")
std::string productName(std::string_view part) {
  const auto trimmed = [](std::string text, bool digits) {
    while(!text.empty()
          && (std::isspace(static_cast<unsigned char>(text.back()))
              || (digits && std::isdigit(static_cast<unsigned char>(text.back())))))
      text.pop_back();
    return text;
  };
  // the word, then perhaps a count after it: both go; a count with no word before it stays
  std::string       out   = trimmed(std::string(part), true);
  const std::string lower = lowered(out);
  bool              named = false;
  for(const std::string_view word : {"expressions", "expression"})
    if(lower.ends_with(word)) {
      out.resize(out.size() - word.size());
      named = true;
      break;
    }
  out = named ? trimmed(out, false) : trimmed(std::string(part), false);
  out.erase(0, out.find_first_not_of(' '));
  return out.empty() ? std::string(part) : out;
}

std::vector<std::string_view> partsOf(std::string_view path) {
  std::vector<std::string_view> parts;
  for(size_t start = 0; start <= path.size();) {
    const size_t slash = path.find('/', start);
    const size_t end   = slash == std::string_view::npos ? path.size() : slash;
    if(end > start)
      parts.push_back(path.substr(start, end - start));
    if(slash == std::string_view::npos)
      break;
    start = slash + 1;
  }
  return parts;
}

size_t sectionRank(MorphTab tab, std::string_view section) {
  const auto order = sectionOrder().find(tab);
  if(order == sectionOrder().end())
    return kUnordered;
  const auto at = std::ranges::find(order->second, section);
  return at == order->second.end() ? kUnordered : size_t(at - order->second.begin());
}
bool sectionBefore(MorphTab tab, const std::string& a, const std::string& b) {
  const size_t ra = sectionRank(tab, a), rb = sectionRank(tab, b);
  return ra != rb ? ra < rb : lowered(a) < lowered(b);
}

std::string_view tabLabel(MorphTab tab) {
  return morphTabNames()[size_t(tab)].label;
}

// Whether browsing a tab lists a dial without Show all: a weak one goes, but one changed or moved here stays
bool listedInBrowse(const MorphDial& dial, uint32_t d, const IsChanged& changed, const std::set<std::string, std::less<>>& held) {
  return !dialIsWeak(dial) || changed(d) || held.contains(dial.name);
}

bool kept(const MorphDial& dial, uint32_t d, const IsChanged& changed, bool onlyChanged, const std::string& filter) {
  if(onlyChanged && !changed(d))
    return false;
  return filter.empty() || contains(lowered(dial.label), filter) || contains(lowered(dial.name), filter);
}
}  // namespace

const std::array<MorphTabName, kMorphTabCount>& morphTabNames() {
  static const std::array<MorphTabName, kMorphTabCount> names{{
      {MorphTab::Shape, "Shape", "General body sliders, -1 to +1 from the character as loaded"},
      {MorphTab::Character, "Character", "Whole characters to blend, and their heads and bodies on their own"},
      {MorphTab::Body, "Body", "Size and proportions, by body part"},
      {MorphTab::Face, "Face", "The shape of the face, by feature"},
      {MorphTab::Expression, "Expression", "Expressions, and what the face can do"},
      {MorphTab::Pose, "Pose", "Hands, feet, flexing and other body movement"},
      {MorphTab::Fit, "Fit", "What worn items offer, and the marks clothing leaves on skin"},
      {MorphTab::Other, "Other", "Everything else"},
  }};
  return names;
}

MorphPlace placeOf(const MorphDial& dial) {
  const std::string_view              path      = dial.group;
  const std::vector<std::string_view> parts     = partsOf(path);
  const std::string                   lowerPath = lowered(path);
  std::string                         label     = lowered(dial.label);
  std::ranges::replace(label, '_', ' ');
  const std::string_view region = dial.region;
  const auto             part   = [&](size_t i) { return i < parts.size() ? parts[i] : std::string_view(); };

  if(dial.presentation == kBodySliderPresentation) {
    const std::string_view section = bodyRegion(region);
    return {MorphTab::Shape, std::string(section.empty() ? "Overall" : section)};
  }
  // a dial its file hasn't described
  if(path.empty() && region.empty() && dial.presentation.empty())
    return {MorphTab::Other, dial.folder};
  if(dial.presentation == "Modifier/Utility")
    return {MorphTab::Other, "Utilities"};
  if(dial.presentation == "Modifier/Clone")
    return {MorphTab::Other, "Clones"};

  // what clothing does to skin
  const bool clothing = lowerPath.starts_with("/clothing");
  if(clothing || contains(label, "pressure") || contains(label, "dig into the skin"))
    return {MorphTab::Fit, clothing && parts.size() > 1 ? std::string(parts.back()) : "Skin under clothing"};

  if(lowerPath.starts_with("/pose controls")) {
    const std::string_view area = part(1);
    if(area == "Head") {
      const std::string_view what = part(2);
      if(lowered(what).starts_with("expressions"))
        return parts.size() > 3 ? MorphPlace{MorphTab::Expression, productName(part(3)), true} :
                                  MorphPlace{MorphTab::Expression, "Expressions"};
      if(what == "Visemes")
        return {MorphTab::Expression, "Visemes"};
      const std::string_view feature = faceFeature(lowered(what));
      return {MorphTab::Expression, std::string(feature.empty() ? what : feature)};
    }
    // these move a body's shape about, rather than posing it
    if(startsWithWord(label, kBreast) || startsWithWord(label, kBreasts))
      return {MorphTab::Body, "Chest"};
    return {MorphTab::Pose, std::string(std::ranges::contains(kPoseAreas, area) || !area.empty() ? area : "Other")};
  }

  // a character, its head or its body, whichever folder its maker chose; a proportion is not one
  const bool proportion = startsWithWord(label, kProportion);
  const bool asymmetry  = contains(label, "asymmetry");
  const bool under      = lowerPath.starts_with("/people") || lowerPath.starts_with("/full body");
  if(!proportion && !asymmetry && (under || endsWithWord(label, "head") || endsWithWord(label, "body"))
     && !lowerPath.starts_with("/full body/base")) {
    for(const std::string_view word : {"hd", "details", "nails", "navel", "lashes", "eyelashes", "mouth", "eyes", "feet",
                                       "breasts", "nipples", "proportions", "shape", "adjustment", "ribs", "cranium", "jcm"})
      if(hasWord(label, word))
        return {MorphTab::Character, "Details"};
    if(endsWithWord(label, "head"))
      return {MorphTab::Character, "Head only"};
    if(hasWord(label, "body"))
      return {MorphTab::Character, "Body only"};
    return {MorphTab::Character, "Whole character"};
  }
  if(proportion || lowerPath.starts_with("/full body/base")) {
    const std::string_view section = bodyRegion(region);
    return {MorphTab::Body, std::string(section.empty() ? "Overall" : section)};
  }

  // the face: by what the dial says it moves, then by its file's region
  const bool faceWords = asymmetry || lowerPath.starts_with("/eyelashes") || lowerPath.starts_with("/brow")
                         || lowerPath.starts_with("/lips") || lowerPath.starts_with("/cheeks");
  if(faceWords || std::ranges::contains(kFaceRegions, region)) {
    std::string_view feature = faceFeature(label + " " + lowerPath);
    if(feature.empty())
      feature = faceFeature(lowered(region));
    return {MorphTab::Face, std::string(feature.empty() ? "Overall" : feature)};
  }
  if(region == "Head") {
    const std::string_view feature = faceFeature(label);
    return {MorphTab::Face, std::string(feature.empty() ? "Overall" : feature)};
  }
  if(lowerPath.starts_with("/neck"))
    return {MorphTab::Body, "Head & neck"};
  if(const std::string_view section = bodyRegion(region); !section.empty() && region != "Actor")
    return {MorphTab::Body, std::string(section)};
  // a shape its maker gave no region, that says what it shapes
  if(dial.presentation == "Modifier/Shape")
    if(const std::string_view feature = faceFeature(label); !feature.empty())
      return {MorphTab::Face, std::string(feature)};
  return {MorphTab::Other, std::string(!parts.empty()       ? parts.back() :
                                       !dial.folder.empty() ? std::string_view(dial.folder) :
                                                              "Other")};
}

std::string dialLabel(const MorphDial& dial) {
  std::string label = dial.label;
  if(label.starts_with("Proportion ")) {
    label.erase(0, label.find_first_not_of(' ', std::string_view("Proportion").size()));
  }
  std::ranges::replace(label, '_', ' ');
  while(label.find("  ") != std::string::npos)
    label.erase(label.find("  "), 1);
  label.erase(0, label.find_first_not_of(' '));
  label.erase(label.find_last_not_of(' ') + 1);
  return label.empty() ? dial.label : label;
}

bool dialIsWeak(const MorphDial& dial) {
  return dial.inert && dial.items.empty() && dial.presentation != kBodySliderPresentation;
}

std::string dialReason(const MorphDial& dial) {
  if(dial.presentation == kBodySliderPresentation)
    return {};
  if(!dial.items.empty()) {
    std::string items;
    for(const std::string& item : dial.items)
      items += (items.empty() ? "" : ", ") + item;
    return std::format("Moves {}", items);
  }
  return dial.inert ? "Moves nothing on this figure" : std::string();
}

std::vector<MorphRow> morphRows(const std::vector<MorphDial>&  dials,
                                const std::vector<MorphPlace>& places,
                                const IsChanged&               changed,
                                const MorphListOptions&        options) {
  std::string filter = lowered(options.filter);
  filter.erase(0, filter.find_first_not_of(' '));
  filter.erase(filter.find_last_not_of(' ') + 1);
  std::vector<MorphRow> rows;
  if(options.show == MorphShow::Recent) {
    std::unordered_map<std::string_view, uint32_t> byName;
    for(uint32_t d = 0; d < dials.size(); ++d)
      byName.emplace(dials[d].name, d);
    std::vector<uint32_t> listed;
    for(const std::string& name : options.recent)
      if(const auto found = byName.find(name);
         found != byName.end() && kept(dials[found->second], found->second, changed, options.onlyChanged, filter))
        listed.push_back(found->second);
    if(listed.empty())
      return rows;
    rows.push_back({.kind = MorphRow::Kind::Heading, .heading = "Recent", .count = listed.size()});
    for(const uint32_t d : listed)
      rows.push_back({.dial = d});
    return rows;
  }
  const bool                                 favourites = options.show == MorphShow::Favourites;
  const std::unordered_set<std::string_view> starred(options.favourites.begin(), options.favourites.end());
  const bool acrossTabs = !options.tab || !filter.empty() || options.onlyChanged || favourites;
  const bool folding    = !acrossTabs && options.tab == MorphTab::Expression && options.section.empty();
  struct Group {
    MorphTab              tab;
    std::string           section;
    bool                  pack = false;
    std::vector<uint32_t> dials;
  };
  std::map<std::pair<MorphTab, std::string>, Group> groups;
  for(uint32_t d = 0; d < dials.size(); ++d) {
    const MorphDial& dial = dials[d];
    if(favourites && !starred.contains(dial.name))
      continue;
    if(!kept(dial, d, changed, options.onlyChanged, filter))
      continue;
    const MorphPlace& place = places[d];
    if(!acrossTabs && (place.tab != *options.tab || (!options.section.empty() && place.section != options.section)))
      continue;
    if(!acrossTabs && !options.showAll && !listedInBrowse(dial, d, changed, options.held))
      continue;
    Group& group =
        groups.try_emplace({place.tab, place.section}, Group{.tab = place.tab, .section = place.section}).first->second;
    group.pack = group.pack || place.pack;
    group.dials.push_back(d);
  }
  std::vector<Group*> ordered;
  for(auto& [key, group] : groups)
    ordered.push_back(&group);
  std::ranges::stable_sort(ordered, [](const Group* a, const Group* b) {
    return a->tab != b->tab ? a->tab < b->tab : sectionBefore(a->tab, a->section, b->section);
  });
  for(Group* group : ordered) {
    const bool foldable = folding && group->pack;
    const bool open     = !foldable || options.expanded.contains(group->section);
    // one section picked says it already
    if(acrossTabs || options.section.empty()) {
      MorphRow heading{.kind = MorphRow::Kind::Heading,
                       .heading = acrossTabs ? std::format("{} · {}", tabLabel(group->tab), group->section) : group->section,
                       .count = group->dials.size()};
      if(foldable)
        heading.open = open;
      rows.push_back(std::move(heading));
    }
    // by label, whatever its case: each lowered once, not at every comparison
    std::vector<std::pair<std::string, uint32_t>> byLabel;
    byLabel.reserve(group->dials.size());
    for(const uint32_t d : group->dials)
      byLabel.emplace_back(lowered(dials[d].label), d);
    std::ranges::stable_sort(byLabel, {}, &std::pair<std::string, uint32_t>::first);
    for(size_t i = 0; i < byLabel.size(); ++i)
      group->dials[i] = byLabel[i].second;
    for(const uint32_t d : group->dials)
      if(open || !places[d].pack || changed(d) || options.held.contains(dials[d].name))
        rows.push_back({.dial = d});
  }
  return rows;
}

std::vector<MorphTabCount> morphTabs(const std::vector<MorphDial>&             dials,
                                     const std::vector<MorphPlace>&            places,
                                     const IsChanged&                          changed,
                                     bool                                      showAll,
                                     const std::set<std::string, std::less<>>& held) {
  std::array<std::map<std::string, MorphSectionCount>, kMorphTabCount> tabs;
  for(uint32_t d = 0; d < dials.size(); ++d) {
    const MorphPlace&  place = places[d];
    MorphSectionCount& section =
        tabs[size_t(place.tab)].try_emplace(place.section, MorphSectionCount{.section = place.section}).first->second;
    if(showAll || listedInBrowse(dials[d], d, changed, held))
      ++section.count;
    else
      ++section.hidden;
    if(changed(d))
      ++section.changed;
  }
  std::vector<MorphTabCount> out;
  for(const MorphTabName& name : morphTabNames()) {
    MorphTabCount tab{.tab = name.tab};
    for(auto& [key, section] : tabs[size_t(name.tab)]) {
      tab.hidden += section.hidden;
      if(section.count == 0)
        continue;
      tab.count += section.count;
      tab.changed += section.changed;
      tab.sections.push_back(section);
    }
    if(tab.sections.empty())
      continue;
    std::ranges::stable_sort(tab.sections, [&](const MorphSectionCount& a, const MorphSectionCount& b) {
      return sectionBefore(name.tab, a.section, b.section);
    });
    out.push_back(std::move(tab));
  }
  return out;
}

std::vector<std::string> pushRecentMorphs(const std::vector<std::string>& list, const std::vector<std::string>& names) {
  std::vector<std::string> out;
  for(auto name = names.rbegin(); name != names.rend(); ++name)
    if(!std::ranges::contains(out, *name))
      out.push_back(*name);
  for(const std::string& name : list)
    if(!std::ranges::contains(out, name))
      out.push_back(name);
  if(out.size() > kRecentMorphs)
    out.resize(kRecentMorphs);
  return out;
}

std::vector<std::string> toggleFavourite(const std::vector<std::string>& list, const std::string& name) {
  std::vector<std::string> out = list;
  if(const auto found = std::ranges::find(out, name); found != out.end())
    out.erase(found);
  else
    out.push_back(name);
  return out;
}

uint32_t morphTarget(const std::vector<FigureCandidate>& figures, uint32_t selected, uint32_t last) {
  for(const uint32_t chosen : {selected, last})
    if(chosen != 0 && std::ranges::contains(figures, chosen, &FigureCandidate::id))
      return chosen;
  const auto only = [&](bool characters) -> uint32_t {
    uint32_t found = 0;
    for(const FigureCandidate& figure : figures)
      if(!characters || figure.character) {
        if(found != 0)
          return 0;  // more than one: none is the one
        found = figure.id;
      }
    return found;
  };
  const uint32_t character = only(true);
  return character != 0 ? character : only(false);
}

}  // namespace fv::app
