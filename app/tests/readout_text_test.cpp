#include "app/readout_text.hpp"

#include "engine/scene/photometry.hpp"

#include <gtest/gtest.h>

#include <vector>

using namespace fv::app;

TEST(FrameGraph, ItsTopIsTheFirstStepAtOrAboveTheSlowestFrame) {
  EXPECT_DOUBLE_EQ(graphScale(std::vector<double>{}), 8.33);
  EXPECT_DOUBLE_EQ(graphScale(std::vector<double>{4.0, 8.0}), 8.33);
  EXPECT_DOUBLE_EQ(graphScale(std::vector<double>{4.0, 17.0}), 33.33);
  EXPECT_DOUBLE_EQ(graphScale(std::vector<double>{60000.0}), 5000.0);  // past every step: the last
}

TEST(FrameGraph, AppendedFramesKeepTheLastOnes) {
  std::vector<double> kept = {1, 2, 3};
  appendFrames(kept, std::vector<double>{4, 5}, 4);
  EXPECT_EQ(kept, (std::vector<double>{2, 3, 4, 5}));
  EXPECT_EQ(formatMs(4.567), "4.57");
  EXPECT_EQ(formatMs(16.667), "16.7");
}

TEST(PixelReadout, FiguresHaveThreeSignificantDigitsAndThousandsApart) {
  EXPECT_EQ(figures(0.0), "0");
  EXPECT_EQ(figures(0.012345), "0.0123");
  EXPECT_EQ(figures(1.2345), "1.23");
  EXPECT_EQ(figures(123.45), "123");
  EXPECT_EQ(figures(12345.0), "12,345");
  EXPECT_EQ(figures(-0.5), "-0.500");
}

TEST(PixelReadout, ABrightnessIsInCandelasAndStopsFromMidGrey) {
  // mid grey's light at Iray's exposure: 0.18 of the scene's light is its luminance's
  const double     grey = fv::scene::kMidGrey;
  const glm::vec3  white{static_cast<float>(grey)};
  const Brightness reading = brightness(white, grey * 2.0, 1234, false);
  EXPECT_EQ(reading.candelas, figures(grey / fv::scene::kScenePerNit) + " cd/m²");
  EXPECT_EQ(reading.stops, "+1.0 stops");
  EXPECT_EQ(reading.note, "at 1,234 samples");
  EXPECT_EQ(brightness(white, grey / 4.0, 1, false).stops, "−2.0 stops");
  EXPECT_EQ(brightness(glm::vec3(0.0f), 0.0, 1, true).stops, "black");
  EXPECT_EQ(brightness(white, grey, 1, true).note, "moving view: one sample, noisy");
}

TEST(PixelReadout, AMaterialListsWhatItHas) {
  fv::render::SurfaceSample plain;
  plain.baseColor = glm::vec3(0.5f, 0.25f, 0.125f);
  plain.roughness = 0.4f;
  const auto rows = materialRows(plain);
  ASSERT_EQ(rows.size(), 4u);  // colour, roughness, metal, and the IOR it reflects by
  EXPECT_EQ(rows[0].label, "Colour");
  EXPECT_EQ(rows[0].value, "0.500 0.250 0.125");
  ASSERT_TRUE(rows[0].swatch);
  EXPECT_EQ(rows[3].label, "IOR");

  fv::render::SurfaceSample lit = plain;
  lit.emission                  = glm::vec3(2.0f, 1.0f, 0.0f);
  lit.opacity                   = 0.5f;
  lit.front                     = false;
  lit.specular2                 = 0.3f;
  std::vector<std::string> labels;
  for(const auto& row : materialRows(lit))
    labels.push_back(row.label);
  EXPECT_EQ(labels, (std::vector<std::string>{"Colour", "Roughness", "Metal", "IOR", "Second specular", "Emission", "Opacity", "Face"}));
  EXPECT_EQ(*materialRows(lit)[5].swatch, glm::vec3(1.0f, 0.5f, 0.0f));  // its colour, at its brightest 1
}

TEST(PixelReadout, TheGroundReadsItsColourAndRoughnessAndNoMetal) {
  const auto rows = materialRows(groundSurface(glm::vec3(0.2f), 0.9f));
  ASSERT_GE(rows.size(), 3u);
  EXPECT_EQ(rows[0].value, "0.200 0.200 0.200");
  EXPECT_EQ(rows[1].value, "0.900");
  EXPECT_EQ(rows[2].value, "0");
}

TEST(PixelReadout, AnEmittersNitsReadBackAsSo) {
  // what DAZ's photometric light puts in the scene (kScenePerNit) reads back as itself
  constexpr double nits = 1000.0;
  EXPECT_NEAR(candelasOf(glm::vec3(float(nits * fv::scene::kScenePerNit))), nits, nits * 1e-6);
}
