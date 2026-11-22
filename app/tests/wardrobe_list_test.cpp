// The Wardrobe tab's list, as the old app's wornShelves made it: hair, clothing, props and the body's,
// the pieces of one file a row
#include "app/wardrobe_list.hpp"

#include <gtest/gtest.h>

using fv::app::Shelf;
using fv::app::WornPiece;

TEST(WardrobeList, ShelvesAndRowsAreTheOldAppsWornShelves) {
  const std::vector<WornPiece> pieces = {
      {.key = "w1", .label = "Genesis 9 Eyes", .asset = "data/Eyes.duf", .body = true},
      {.key = "w2", .label = "G9 Eyebrows Card Style 06", .asset = "data/Card Eyebrows.duf"},
      {.key = "w3", .label = "Lena Hair Base", .asset = "People/Hair/Lena/Lena Curls.duf", .hair = true},
      {.key = "w4", .label = "NC Bodysuit", .asset = "People/Clothing/Outfit.duf"},
      {.key = "w3.1", .label = "Lena Haircap", .asset = "people/hair/lena/lena curls.duf", .hair = true},
      {.key = "w5", .label = "Brown Boots", .asset = "People/Clothing/Boots.duf"},  // brown isn't a brow
      {.key = "w6", .label = "Sword", .asset = "People/Props/Sword.duf", .prop = true},
      {.key = "Tail", .label = "Tail"},  // of the figure's own file
  };
  const auto shelves = fv::app::wornShelves(pieces);
  ASSERT_EQ(shelves.size(), 4u);
  EXPECT_EQ(shelves[0].shelf, Shelf::Hair);
  ASSERT_EQ(shelves[0].entries.size(), 1u);
  // a file's pieces one row, named for the file, however far apart they went on
  EXPECT_EQ(shelves[0].entries[0].label, "Lena Curls");
  EXPECT_EQ(shelves[0].entries[0].key, "w3");
  EXPECT_EQ(shelves[0].entries[0].pieces, (std::vector<size_t>{2, 4}));
  EXPECT_EQ(shelves[1].shelf, Shelf::Clothing);
  ASSERT_EQ(shelves[1].entries.size(), 3u);
  EXPECT_EQ(shelves[1].entries[0].label, "NC Bodysuit");
  EXPECT_EQ(shelves[1].entries[1].label, "Brown Boots");
  EXPECT_EQ(shelves[1].entries[2].label, "Tail");
  EXPECT_EQ(shelves[2].shelf, Shelf::Props);
  EXPECT_EQ(shelves[3].shelf, Shelf::Body);
  EXPECT_EQ(shelves[3].entries.size(), 2u);  // the eyes and the brows
  EXPECT_EQ(fv::app::wardrobeCount(shelves), 5u);
  EXPECT_EQ(fv::app::entryOf(shelves, pieces, "w3.1")->label, "Lena Curls");
  EXPECT_EQ(fv::app::entryOf(shelves, pieces, "w9"), nullptr);
  EXPECT_EQ(fv::app::shelfTitle(Shelf::Props), "Props");
}

TEST(WardrobeList, BrowsAndLashesAreTheFacesByAWholeWord) {
  EXPECT_TRUE(fv::app::saysBrowOrLash("Genesis 9 Eyelashes"));
  EXPECT_TRUE(fv::app::saysBrowOrLash("G9 Eyebrows Card Style 06"));
  EXPECT_TRUE(fv::app::saysBrowOrLash("Brows"));
  EXPECT_TRUE(fv::app::saysBrowOrLash("lash"));
  EXPECT_FALSE(fv::app::saysBrowOrLash("Brown Leather Boots"));
  EXPECT_FALSE(fv::app::saysBrowOrLash("Eyelashesque"));
  EXPECT_EQ(fv::app::fileTitle("People/Hair/Lena/Lena Curls.duf"), "Lena Curls");
  EXPECT_EQ(fv::app::fileTitle("Lena"), "Lena");
}
