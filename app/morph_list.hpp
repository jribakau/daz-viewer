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
  std::string              name;           ///< as a scene file names it
  std::string              label;          ///< its channel's label
  std::string              folder;         ///< the product's folder it came from ("Base Pose Head")
  std::string              group;          ///< DAZ's parameter group ("/Full Body/People/Feminine"); empty for none
  std::string              region;         ///< DAZ's region ("Legs")
  std::string              presentation;   ///< DAZ's ("Modifier/Shape"), or kBodySliderPresentation
  float                    min   = 0.0f;   ///< its slider's start
  float                    max   = 1.0f;   ///< its slider's end
  float                    rest  = 0.0f;   ///< where its file stands it untouched: a double-click takes it there
  bool                     inert = false;  ///< its file holds nothing to move or drive: it moves only an item's copy
  std::vector<std::string> items;          ///< the worn items with a copy of their own of it, by label
};

/// What a general body slider says it is (daz::kBodySlider)
constexpr std::string_view kBodySliderPresentation = "Modifier/FvShape";

/// The Morphs tab's tabs, the old app's: a character editor's
enum class MorphTab : uint8_t { Shape, Character, Body, Face, Expression, Pose, Fit, Other };
/// How many tabs MorphTab has: morphTabNames() names each
constexpr size_t kMorphTabCount = 8;

/// A tab's name and what it holds
struct MorphTabName {
  MorphTab         tab;    ///< which it is
  std::string_view label;  ///< on its tab ("Face")
  std::string_view title;  ///< what it holds, its tab's tooltip
};
/// Each tab's name and what it holds, in MorphTab's order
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
  std::string                        filter;               ///< what a search typed: a part of a label or a name
  bool                               onlyChanged = false;  ///< Changed: only the dials off their rest
  MorphShow                          show        = MorphShow::All;  ///< a tab's dials, the starred, or the recent
  std::vector<std::string>           favourites;                    ///< starred dials' names, kept across figures
  std::vector<std::string>           recent;                        ///< dials changed from the tab, newest first
  std::optional<MorphTab>            tab;                           ///< the tab listed, when nothing asks for every tab
  std::string                        section;                       ///< one section of the tab; empty for all of them
  std::set<std::string, std::less<>> expanded;         ///< the packs unfolded in the Expression tab's All view
  bool                               showAll = false;  ///< list the weak dials a tab leaves out
  std::set<std::string, std::less<>> held;             ///< dials moved in this view: they stay where they are
  bool                               operator==(const MorphListOptions&) const = default;
};

/// A row of the list: a section's heading, or a dial
struct MorphRow {
  /// What the row is
  enum class Kind : uint8_t {
    Heading,  ///< a section's (or a pack's) name
    Dial,     ///< a dial's slider
  };
  Kind                kind = Kind::Dial;  ///< what it is
  std::string         heading;            ///< a heading's
  size_t              count = 0;          ///< a heading's dials
  std::optional<bool> open;               ///< a pack's heading: whether it is unfolded; none for any other row
  uint32_t            dial = 0;           ///< a dial's, into the dials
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
  std::string section;      ///< its name
  size_t      count   = 0;  ///< its dials listed
  size_t      changed = 0;  ///< of them, those changed
  size_t      hidden  = 0;  ///< its dials left out until Show all
};
/// A tab's, and its sections' in order
struct MorphTabCount {
  MorphTab                       tab     = MorphTab::Other;  ///< which it is
  size_t                         count   = 0;                ///< its dials listed
  size_t                         changed = 0;                ///< of them, those changed
  size_t                         hidden  = 0;                ///< its dials left out until Show all
  std::vector<MorphSectionCount> sections;                   ///< its sections with dials listed, in order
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

/// What a scene file calls a body (a prop's kindName), not a DAZ prop with dials: the figure a tab goes to by
/// itself among others (FigureCandidate::character)
inline constexpr std::string_view kCharacterKind = "character";
/// morphTarget's none: no prop has this id
inline constexpr uint32_t kNoFigure = 0;

/// A prop the Morphs tab could edit: a DAZ figure with dials
struct FigureCandidate {
  uint32_t id        = 0;      ///< the prop's (doc::Prop::id)
  bool     character = false;  ///< a body (a scene file's "character"), not a DAZ prop with dials
};
/// The figure the Morphs tab edits (the old app's figure target): the one selected; else the one last
/// selected, while it is there (a light or a camera picked, or nothing, keeps the tab); else the only
/// character; else the only figure; 0 for none
/// @param figures the document's, in its order
uint32_t morphTarget(const std::vector<FigureCandidate>& figures, uint32_t selected, uint32_t last);

}  // namespace fv::app
