// The command palette's search: every word typed, then letters in order, best first
#include "app/command_search.hpp"

#include <gtest/gtest.h>

#include <vector>

using namespace fv::app;

namespace {
// The menus as the palette gathers them, in their order
const std::vector<Searchable> kCommands = {
    {.label = QStringLiteral("Open"), .group = QStringLiteral("File")},
    {.label = QStringLiteral("Save Image"), .group = QStringLiteral("File"), .keywords = QStringLiteral("screenshot png")},
    {.label = QStringLiteral("Render Image"), .group = QStringLiteral("File"), .keywords = QStringLiteral("export resolution")},
    {.label = QStringLiteral("Save Turntable"), .group = QStringLiteral("File")},
    {.label = QStringLiteral("Preferences"), .group = QStringLiteral("File"), .keywords = QStringLiteral("settings cache")},
    {.label = QStringLiteral("Frame the scene"), .group = QStringLiteral("View")},
    {.label = QStringLiteral("16:9"), .group = QStringLiteral("View › Frame guide")},
    {.label = QStringLiteral("Pose tab"), .group = QStringLiteral("Panels"), .keywords = QStringLiteral("go to panel bones")},
};

std::vector<QString> found(const QString& query) {
  std::vector<QString> labels;
  for(const size_t i : searchCommands(kCommands, query))
    labels.push_back(kCommands[i].label);
  return labels;
}
}  // namespace

TEST(CommandSearch, NothingTypedListsEveryCommandInItsMenusOrder) {
  const std::vector<QString> all = found(QStringLiteral("  "));
  ASSERT_EQ(all.size(), kCommands.size());
  for(size_t i = 0; i < all.size(); ++i)
    EXPECT_EQ(all[i], kCommands[i].label);
}

TEST(CommandSearch, ALabelBeginningWithWhatWasTypedComesFirstThenAWordOfItThenTheRest) {
  // "save" begins two labels; they keep the menu's order
  EXPECT_EQ(found(QStringLiteral("Save")), (std::vector<QString>{QStringLiteral("Save Image"), QStringLiteral("Save Turntable")}));
  // "image": a word of Save Image and of Render Image, before what only a keyword holds
  const std::vector<QString> image = found(QStringLiteral("image"));
  ASSERT_GE(image.size(), 2u);
  EXPECT_EQ(image[0], QStringLiteral("Save Image"));
  EXPECT_EQ(image[1], QStringLiteral("Render Image"));
  // a keyword finds it, a group too
  EXPECT_EQ(found(QStringLiteral("resolution")), std::vector<QString>{QStringLiteral("Render Image")});
  EXPECT_EQ(found(QStringLiteral("settings")), std::vector<QString>{QStringLiteral("Preferences")});
  EXPECT_EQ(found(QStringLiteral("frame guide")), std::vector<QString>{QStringLiteral("16:9")});
  // every word typed must be somewhere
  EXPECT_EQ(found(QStringLiteral("save png")), std::vector<QString>{QStringLiteral("Save Image")});
  EXPECT_TRUE(found(QStringLiteral("save bones")).empty());
}

TEST(CommandSearch, LettersInOrderFindALabelFuzzilyItsWordsInitialsFirst) {
  // the words' first letters: Render Image, Save Image
  const std::vector<QString> ri = found(QStringLiteral("ri"));
  ASSERT_FALSE(ri.empty());
  EXPECT_EQ(ri[0], QStringLiteral("Render Image"));
  // a word's first letters run on: "rendim"
  EXPECT_EQ(found(QStringLiteral("rendim")).front(), QStringLiteral("Render Image"));
  // letters anywhere in order, below those that hold the words
  EXPECT_EQ(found(QStringLiteral("prfrnc")), std::vector<QString>{QStringLiteral("Preferences")});
  EXPECT_EQ(found(QStringLiteral("frm scn")), std::vector<QString>{QStringLiteral("Frame the scene")});
  // a word held beats letters scattered: "pose" is Pose tab's, not Preferences' p-o-s-e (none) or Open's
  EXPECT_EQ(found(QStringLiteral("pose")).front(), QStringLiteral("Pose tab"));
  EXPECT_TRUE(found(QStringLiteral("zzz")).empty());
}

TEST(CommandSearch, ScoresRankAsTheOldAppsThenTheFuzzyOnes) {
  const Searchable render{.label = QStringLiteral("Render Image"), .group = QStringLiteral("File"), .keywords = QStringLiteral("export")};
  const int starts   = scoreCommand(render, QStringLiteral("rend"));
  const int word     = scoreCommand(render, QStringLiteral("ima"));
  const int holds    = scoreCommand(render, QStringLiteral("der ima"));
  const int anywhere = scoreCommand(render, QStringLiteral("export"));
  const int initials = scoreCommand(render, QStringLiteral("ri"));
  const int letters  = scoreCommand(render, QStringLiteral("rndr"));
  EXPECT_GT(starts, word);
  EXPECT_GT(word, anywhere);
  EXPECT_GT(anywhere, initials);
  EXPECT_GT(initials, letters);
  EXPECT_GT(letters, 0);
  EXPECT_GT(holds, 0);
  EXPECT_EQ(scoreCommand(render, QStringLiteral("q")), 0);
  EXPECT_EQ(scoreCommand(render, QStringLiteral("RENDER")), starts);  // case is ignored
}

TEST(CommandSearch, AMenusTextLosesItsMnemonicAndItsDots) {
  EXPECT_EQ(plainLabel(QStringLiteral("Save &As...")), QStringLiteral("Save As"));
  EXPECT_EQ(plainLabel(QStringLiteral("&Render Image…")), QStringLiteral("Render Image"));
  EXPECT_EQ(plainLabel(QStringLiteral("Salt && Pepper")), QStringLiteral("Salt & Pepper"));
  EXPECT_EQ(plainLabel(QStringLiteral("Trailing&")), QStringLiteral("Trailing"));
  EXPECT_EQ(plainLabel(QStringLiteral("16:9")), QStringLiteral("16:9"));
}
