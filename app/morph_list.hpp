#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace fv::app {

/// A dial of a figure as the Morphs tab sorts it (daz::DialInfo's, what the old app's morphs topic sent)
struct MorphDial {
  std::string              name;          ///< as a scene file names it
  std::string              label;         ///< its channel's label
  std::string              folder;        ///< the product's folder it came from ("Base Pose Head")
  std::string              group;         ///< DAZ's parameter group ("/Full Body/People/Feminine"); empty for none
  std::string              region;        ///< DAZ's region ("Legs")
  std::string              presentation;  ///< DAZ's ("Modifier/Shape"), or kBodySliderPresentation
  float                    min   = 0.0f;
  float                    max   = 1.0f;
  float                    rest  = 0.0f;   ///< where its file stands it untouched: a double-click takes it there
  bool                     inert = false;  ///< its file holds nothing to move or drive: it moves only an item's copy
  std::vector<std::string> items;          ///< the worn items with a copy of their own of it
};

/// What a general body slider says it is (daz::kBodySlider)
constexpr std::string_view kBodySliderPresentation = "Modifier/FvShape";

/// The Morphs tab's tabs, the old app's: a character editor's
enum class MorphTab : uint8_t { Shape, Character, Body, Face, Expression, Pose, Fit, Other };
constexpr size_t kMorphTabCount = 8;

/// A tab's name and what it holds
struct MorphTabName {
  MorphTab         tab;
  std::string_view label;
  std::string_view title;
};
const std::array<MorphTabName, kMorphTabCount>& morphTabNames();

/// Where a dial sits in the tab: its tab, its section, and whether it is of a product's set of
/// expressions (a pack: long, and folded until asked for)
struct MorphPlace {
  MorphTab    tab = MorphTab::Other;
  std::string section;
  bool        pack                                = false;
  bool        operator==(const MorphPlace&) const = default;
};

/// The tab and section a dial belongs in, from what its file says of it (the old app's placeOf)
MorphPlace placeOf(const MorphDial& dial);
/// A dial's label as a row shows it: "Proportion" says nothing on the Body tab, a maker's underscores
/// nothing anywhere
std::string dialLabel(const MorphDial& dial);
/// The row is dimmed and left out of browsing until Show all: it moves nothing on this figure by itself
bool dialIsWeak(const MorphDial& dial);
/// What a dial does, for its tooltip; empty when nothing is known
std::string dialReason(const MorphDial& dial);

/// Which dials the list shows: a tab's, the starred ones, or the ones changed last
enum class MorphShow : uint8_t { All, Favourites, Recent };

/// What the list is asked for
struct MorphListOptions {
  std::string                        filter;
  bool                               onlyChanged = false;
  MorphShow                          show        = MorphShow::All;
  std::vector<std::string>           favourites;       ///< starred dials' names, kept across figures
  std::vector<std::string>           recent;           ///< dials changed from the tab, newest first
  std::optional<MorphTab>            tab;              ///< the tab listed, when nothing asks for every tab
  std::string                        section;          ///< one section of the tab; empty for all of them
  std::set<std::string, std::less<>> expanded;         ///< the packs unfolded in the Expression tab's All view
  bool                               showAll = false;  ///< list the weak dials a tab leaves out
  std::set<std::string, std::less<>> held;             ///< dials moved in this view: they stay where they are
};

/// A row of the list: a section's heading, or a dial
struct MorphRow {
  enum class Kind : uint8_t { Heading, Dial };
  Kind                kind = Kind::Dial;
  std::string         heading;    ///< a heading's
  size_t              count = 0;  ///< a heading's dials
  std::optional<bool> open;       ///< a pack's heading: whether it is unfolded; none for any other row
  uint32_t            dial = 0;   ///< a dial's, into the dials
};

/// Whether dial `d` is changed: off its rest, or applied away from it through what drives it
using IsChanged = std::function<bool(uint32_t d)>;

/// The rows to list: a tab's (or one section's), or across every tab when a search, Changed or
/// Favourites asks, the tab in each heading. Sections in their order and dials by label, so a slider
/// doesn't move as it is dragged; the recent view one group in the order they were changed. Only a tab
/// is thinned: it leaves out weak dials until Show all, and in the Expression tab's All view a pack
/// folds to its heading and its changed dials (the old app's morphRows).
std::vector<MorphRow> morphRows(const std::vector<MorphDial>&  dials,
                                const std::vector<MorphPlace>& places,
                                const IsChanged&               changed,
                                const MorphListOptions&        options);

/// A section's dials: listed, changed, and left out until Show all
struct MorphSectionCount {
  std::string section;
  size_t      count = 0, changed = 0, hidden = 0;
};
/// A tab's, and its sections' in order
struct MorphTabCount {
  MorphTab                       tab   = MorphTab::Other;
  size_t                         count = 0, changed = 0, hidden = 0;
  std::vector<MorphSectionCount> sections;
};
/// The tabs with dials to list, their sections in order (the old app's morphTabs)
std::vector<MorphTabCount> morphTabs(const std::vector<MorphDial>&             dials,
                                     const std::vector<MorphPlace>&            places,
                                     const IsChanged&                          changed,
                                     bool                                      showAll,
                                     const std::set<std::string, std::less<>>& held);

/// How many dials the recent list keeps
constexpr size_t kRecentMorphs = 24;
/// `names` just changed to the front of `list`, a repeat moving there, kept to kRecentMorphs
std::vector<std::string> pushRecentMorphs(const std::vector<std::string>& list, const std::vector<std::string>& names);
/// `list` with `name` starred, or unstarred if it was
std::vector<std::string> toggleFavourite(const std::vector<std::string>& list, const std::string& name);

}  // namespace fv::app
