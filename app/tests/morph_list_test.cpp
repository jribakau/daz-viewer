#include "app/morph_list.hpp"

#include <gtest/gtest.h>

using fv::app::MorphDial;
using fv::app::MorphPlace;
using fv::app::MorphRow;
using fv::app::MorphTab;

namespace {
MorphPlace placed(std::string label, std::string group, std::string region = {}, std::string presentation = "Modifier/Shape") {
  return fv::app::placeOf(
      MorphDial{.name = label, .label = label, .folder = "Folder", .group = group, .region = region, .presentation = presentation});
}

// A figure's dials across the tabs, and whether each is changed
struct Figure {
  std::vector<MorphDial>  dials;
  std::vector<MorphPlace> places;
  std::vector<bool>       changed;

  void add(MorphDial dial, bool isChanged = false) {
    places.push_back(fv::app::placeOf(dial));
    dials.push_back(std::move(dial));
    changed.push_back(isChanged);
  }
  fv::app::IsChanged isChanged() const {
    return [this](uint32_t d) { return bool(changed[d]); };
  }
  std::vector<std::string> listed(const std::vector<MorphRow>& rows) const {
    std::vector<std::string> out;
    for(const MorphRow& row : rows)
      out.push_back(row.kind == MorphRow::Kind::Heading ? "# " + row.heading : dials[row.dial].name);
    return out;
  }
};

Figure someDials() {
  Figure f;
  f.add({.name = "Wide", .label = "Waist", .region = "Waist", .presentation = std::string(fv::app::kBodySliderPresentation)});
  f.add({.name = "Leyla", .label = "Leyla", .group = "/People/Real World", .presentation = "Modifier/Shape"});
  f.add({.name = "Arms", .label = "Proportion Arms Length", .region = "Arms", .presentation = "Modifier/Shape"});
  f.add({.name = "Chin", .label = "Chin Width", .region = "Head", .presentation = "Modifier/Shape"}, true);
  f.add({.name = "Brow", .label = "Brow Height", .group = "/Head/Brow", .region = "Face", .presentation = "Modifier/Shape"});
  f.add({.name = "Smile", .label = "Lucy Smile", .group = "/Pose Controls/Head/Expressions/Lucy Expressions 2"});
  f.add({.name = "Frown", .label = "Lucy Frown", .group = "/Pose Controls/Head/Expressions/Lucy Expressions 2"}, true);
  f.add({.name = "Lone", .label = "Lone", .folder = "Odd", .inert = true});
  return f;
}
}  // namespace

TEST(MorphList, ADialIsPlacedByWhatItsFileSaysOfItAsTheOldAppPlacedIt) {
  EXPECT_EQ(placed("Waist", "", "Waist", std::string(fv::app::kBodySliderPresentation)), (MorphPlace{MorphTab::Shape, "Torso"}));
  EXPECT_EQ(placed("Smile", "/Pose Controls/Head/Expressions/Lucy Expressions 2", "", ""),
            (MorphPlace{MorphTab::Expression, "Lucy", true}));
  EXPECT_EQ(placed("AA", "/Pose Controls/Head/Visemes", "", ""), (MorphPlace{MorphTab::Expression, "Visemes"}));
  EXPECT_EQ(placed("Mouth Open", "/Pose Controls/Head/Mouth", "", ""), (MorphPlace{MorphTab::Expression, "Mouth & lips"}));
  EXPECT_EQ(placed("Fist", "/Pose Controls/Hands", "", ""), (MorphPlace{MorphTab::Pose, "Hands"}));
  EXPECT_EQ(placed("Breasts Size", "/Pose Controls/Torso", "", ""), (MorphPlace{MorphTab::Body, "Chest"}));
  EXPECT_EQ(placed("Leyla Head", "/People/Real World"), (MorphPlace{MorphTab::Character, "Head only"}));
  EXPECT_EQ(placed("Leyla Body", "/Full Body/People"), (MorphPlace{MorphTab::Character, "Body only"}));
  EXPECT_EQ(placed("Leyla", "/People"), (MorphPlace{MorphTab::Character, "Whole character"}));
  EXPECT_EQ(placed("Leyla Navel HD", "/People"), (MorphPlace{MorphTab::Character, "Details"}));
  EXPECT_EQ(placed("Proportion Arms Length", "/Full Body/Base", "Arms"), (MorphPlace{MorphTab::Body, "Arms"}));
  EXPECT_EQ(placed("Nose Width", "", "Nose"), (MorphPlace{MorphTab::Face, "Nose"}));
  EXPECT_EQ(placed("Jaw Width", "", "Head"), (MorphPlace{MorphTab::Face, "Cheeks & jaw"}));
  EXPECT_EQ(placed("Ears Size", "", "Head"), (MorphPlace{MorphTab::Face, "Ears"}));
  EXPECT_EQ(placed("Neck Size", "/Neck"), (MorphPlace{MorphTab::Body, "Head & neck"}));
  EXPECT_EQ(placed("Thigh Size", "", "Legs"), (MorphPlace{MorphTab::Body, "Legs"}));
  EXPECT_EQ(placed("Bra Lines", "/Clothing/Pressure/Bra"), (MorphPlace{MorphTab::Fit, "Bra"}));
  EXPECT_EQ(placed("Strap Pressure", "/Actor"), (MorphPlace{MorphTab::Fit, "Skin under clothing"}));
  EXPECT_EQ(placed("Mix", "/Tools", "", "Modifier/Utility"), (MorphPlace{MorphTab::Other, "Utilities"}));
  EXPECT_EQ(fv::app::placeOf(MorphDial{.name = "x", .label = "x", .folder = "Base Pose"}),
            (MorphPlace{MorphTab::Other, "Base Pose"}));
  EXPECT_EQ(fv::app::dialLabel(MorphDial{.label = "Proportion Arms_Length"}), "Arms Length");
}

TEST(MorphList, ATabListsItsSectionsInOrderItsDialsByLabelAndFoldsItsPacks) {
  const Figure              f = someDials();
  fv::app::MorphListOptions options{.tab = MorphTab::Face};
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), options)),
            (std::vector<std::string>{"# Brow", "Brow", "# Cheeks & jaw", "Chin"}));
  // one section picked: no heading
  options.section = "Brow";
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), options)), (std::vector<std::string>{"Brow"}));
  // a pack folded to its heading and what is changed in it; unfolded, all of it by label
  options   = {.tab = MorphTab::Expression};
  auto rows = fv::app::morphRows(f.dials, f.places, f.isChanged(), options);
  EXPECT_EQ(f.listed(rows), (std::vector<std::string>{"# Lucy", "Frown"}));
  ASSERT_TRUE(rows[0].open);
  EXPECT_FALSE(*rows[0].open);
  options.expanded = {"Lucy"};
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), options)),
            (std::vector<std::string>{"# Lucy", "Frown", "Smile"}));
  // a dial that moves nothing is left out until Show all, or while it is held
  options = {.tab = MorphTab::Other};
  EXPECT_TRUE(fv::app::morphRows(f.dials, f.places, f.isChanged(), options).empty());
  options.held = {"Lone"};
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), options)), (std::vector<std::string>{"# Odd", "Lone"}));
  options = {.tab = MorphTab::Other, .showAll = true};
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), options)), (std::vector<std::string>{"# Odd", "Lone"}));
}

TEST(MorphList, ASearchChangedFavouritesAndRecentLookAcrossTheTabs) {
  const Figure f = someDials();
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), {.filter = " WIDTH ", .tab = MorphTab::Shape})),
            (std::vector<std::string>{"# Face · Cheeks & jaw", "Chin"}));
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(), {.onlyChanged = true})),
            (std::vector<std::string>{"# Face · Cheeks & jaw", "Chin", "# Expression · Lucy", "Frown"}));
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(),
                                        {.show = fv::app::MorphShow::Favourites, .favourites = {"Leyla", "Missing"}})),
            (std::vector<std::string>{"# Character · Whole character", "Leyla"}));
  EXPECT_EQ(f.listed(fv::app::morphRows(f.dials, f.places, f.isChanged(),
                                        {.show = fv::app::MorphShow::Recent, .recent = {"Brow", "Wide"}})),
            (std::vector<std::string>{"# Recent", "Brow", "Wide"}));
}

TEST(MorphList, TheTabsCountTheirDialsTheChangedAndTheLeftOut) {
  const Figure          f    = someDials();
  const auto            tabs = fv::app::morphTabs(f.dials, f.places, f.isChanged(), false, {});
  std::vector<MorphTab> order;
  for(const auto& tab : tabs)
    order.push_back(tab.tab);
  EXPECT_EQ(order, (std::vector<MorphTab>{MorphTab::Shape, MorphTab::Character, MorphTab::Body, MorphTab::Face, MorphTab::Expression}));
  const auto& face = tabs[3];
  EXPECT_EQ(face.count, 2u);
  EXPECT_EQ(face.changed, 1u);
  ASSERT_EQ(face.sections.size(), 2u);
  EXPECT_EQ(face.sections[0].section, "Brow");  // the order a face reads in
  // the Other tab's only dial moves nothing: a tab of none listed, one left out
  const auto withAll = fv::app::morphTabs(f.dials, f.places, f.isChanged(), true, {});
  EXPECT_EQ(withAll.back().tab, MorphTab::Other);
}

TEST(MorphList, TheTabEditsTheFigureSelectedElseTheLastElseTheOnlyOne) {
  using fv::app::FigureCandidate;
  const std::vector<FigureCandidate> two{{.id = 3, .character = true}, {.id = 5, .character = false}};
  EXPECT_EQ(fv::app::morphTarget(two, 5, 3), 5u);  // the one selected
  EXPECT_EQ(fv::app::morphTarget(two, 9, 5), 5u);  // a light selected: the one last selected
  EXPECT_EQ(fv::app::morphTarget(two, 0, 7), 3u);  // that one gone: the only character
  const std::vector<FigureCandidate> props{{.id = 3}, {.id = 5}};
  EXPECT_EQ(fv::app::morphTarget(props, 0, 0), 0u);  // two and no character: none is the one
  EXPECT_EQ(fv::app::morphTarget({{.id = 4}}, 0, 0), 4u);
  EXPECT_EQ(fv::app::morphTarget({}, 2, 2), 0u);
}

TEST(MorphList, RecentKeepsTheNewestFirstAndFavouritesToggle) {
  EXPECT_EQ(fv::app::pushRecentMorphs({"a", "b", "c"}, {"c", "d"}), (std::vector<std::string>{"d", "c", "a", "b"}));
  std::vector<std::string> many;
  for(size_t i = 0; i < fv::app::kRecentMorphs + 5; ++i)
    many.push_back(std::to_string(i));
  EXPECT_EQ(fv::app::pushRecentMorphs({}, many).size(), fv::app::kRecentMorphs);
  EXPECT_EQ(fv::app::toggleFavourite({"a"}, "b"), (std::vector<std::string>{"a", "b"}));
  EXPECT_EQ(fv::app::toggleFavourite({"a", "b"}, "a"), (std::vector<std::string>{"b"}));
}
