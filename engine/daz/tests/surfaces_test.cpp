#include "engine/daz/surfaces.hpp"

#include <gtest/gtest.h>

using fv::daz::classify;
using fv::daz::Surface;
using fv::daz::SurfaceContext;
using Kind = fv::scene::SurfaceKind;

TEST(DazSurfaces, ANamesWholeWordsSayWhatItIs) {
  EXPECT_EQ(classify("Face"), Kind::Skin);
  EXPECT_EQ(classify("EyeMoisture_L"), Kind::Cornea);
  EXPECT_EQ(classify("Eye Left"), Kind::Eye);
  EXPECT_EQ(classify("Eye Socket"), Kind::Other);  // not an eye
  EXPECT_EQ(classify("Eyelashes Upper"), Kind::Lashes);
  EXPECT_EQ(classify("3_Fingernail"), Kind::Nails);
  EXPECT_EQ(classify("Teeth"), Kind::Teeth);
  EXPECT_EQ(classify("Pearl"), Kind::Other);          // no ear
  EXPECT_EQ(classify("Brown Leather"), Kind::Other);  // no brow
  EXPECT_EQ(classify("Armor"), Kind::Other);          // no arm
  // on an item, flesh is only what says it is skin; a cap is a hair's only on a hair
  EXPECT_EQ(classify("Body", SurfaceContext::Item), Kind::Other);
  EXPECT_EQ(classify("Skin_Mat", SurfaceContext::Item), Kind::Skin);
  EXPECT_EQ(classify("Cap", SurfaceContext::Hair), Kind::Hair);
  EXPECT_EQ(classify("Cap", SurfaceContext::Item), Kind::Other);
  EXPECT_EQ(classify("Chair", SurfaceContext::Hair), Kind::Other);
}

TEST(DazSurfaces, WhatAFigureWearsIsntItsBodyButItsEyesAndBrowsAre) {
  const std::vector<Surface> surfaces = {
      {.item = 0, .node = "Genesis 9", .group = "Body"},
      {.item = 0, .node = "Genesis 9", .group = "Lips"},
      {.item = 1, .node = "Genesis 9 Eyes", .group = "Eye Left"},
      {.item = 1, .node = "Genesis 9 Eyes", .group = "Eye Moisture Left"},
      {.item = 1, .node = "Genesis 9 Eyes", .group = "Tear Left"},
      {.item = 2, .node = "Shirt", .group = "Body"},
      {.item = 2, .node = "Shirt", .group = "Collar"},
      {.item = 3, .node = "Brows", .group = "Eyebrows"},
      {.item = 4, .node = "Bob", .group = "Hair"},
      {.item = 4, .node = "Bob", .group = "Cap"},
  };
  const auto facts = fv::daz::factsOf(surfaces);
  ASSERT_EQ(facts.size(), surfaces.size());
  EXPECT_TRUE(facts[0].body);
  EXPECT_EQ(facts[0].kind, Kind::Skin);
  EXPECT_EQ(facts[0].group, "Genesis 9");
  EXPECT_TRUE(facts[2].body);
  EXPECT_TRUE(facts[2].iris && facts[2].sclera);  // Genesis 9's eye holds both
  EXPECT_FALSE(facts[5].body);
  EXPECT_EQ(facts[5].kind, Kind::Other);  // the shirt's body
  EXPECT_TRUE(facts[7].body);             // a hair's brows are the character's
  EXPECT_FALSE(facts[8].body);
  EXPECT_EQ(facts[9].kind, Kind::Hair);  // a hair's cap
  // the eyes a choice of eyes changes, not the tear; the skin, the body's but its eyes
  EXPECT_EQ(fv::daz::eyeSurfaces(facts, surfaces), (std::vector<size_t>{2, 3}));
  EXPECT_EQ(fv::daz::skinSurfaces(facts, surfaces), (std::vector<size_t>{0, 1, 4, 7}));
}

TEST(DazSurfaces, AShadersNameIsTheOneTheMaterialTabShows) {
  EXPECT_EQ(fv::daz::shaderLabel("studio/material/uber_iray"), "Iray Uber");
  EXPECT_EQ(fv::daz::shaderLabel("PBRSkin"), "PBRSkin");
  EXPECT_EQ(fv::daz::shaderLabel(""), "DAZ Default (3Delight)");
}
