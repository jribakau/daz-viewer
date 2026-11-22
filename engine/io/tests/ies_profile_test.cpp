#include "engine/io/ies_profile.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>

using fv::io::parseIesProfile;
using fv::scene::LightProfile;

namespace {
std::span<const std::byte> bytesOf(const std::string& text) {
  return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

// An LM-63 file: a downlight's two planes, 0 to 90 degrees, its multiplier 2
const std::string kDownlight = R"(IESNA:LM-63-2002
[TEST] a test downlight
[MANUFAC] nobody
TILT=NONE
1 1000 2 4 2 1 2 0.1 0.1 0
1 1 50
0 30 60 90
0 90
100 80 40 0
100 60 20 0
)";

// The content folder FV_DAZ_LIBRARY names, for the tests that read a real library; none without it
std::optional<std::filesystem::path> realLibrary() {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    return std::nullopt;
  const std::u8string root(reinterpret_cast<const char8_t*>(variable));
  std::free(variable);
  return std::filesystem::path(root);
}
}  // namespace

TEST(IesProfile, ItsPlanesAreAveragedIntoOneCurveAPeakOfOneAndNoneBeyondItsAngles) {
  const auto profile = parseIesProfile(bytesOf(kDownlight), "downlight.ies");
  ASSERT_TRUE(profile) << profile.error();
  ASSERT_EQ(profile->samples.size(), size_t(LightProfile::kSamples));
  EXPECT_EQ(profile->name, "downlight.ies");
  EXPECT_EQ(profile->file.size(), kDownlight.size());  // kept for an export
  // the two planes' mean, over its peak (200 candela at the nadir, times the multiplier)
  EXPECT_FLOAT_EQ(profile->samples[0], 1.0f);
  EXPECT_NEAR(profile->samples[30], (80.0f + 60.0f) / 200.0f, 1e-6f);
  EXPECT_NEAR(profile->samples[45], (60.0f + 40.0f) / 200.0f, 1e-6f);  // halfway between 30 and 60
  EXPECT_FLOAT_EQ(profile->samples[90], 0.0f);
  // a downlight's file stops at 90 degrees: nothing goes up (the old renderer carried 90's on)
  EXPECT_FLOAT_EQ(profile->samples[120], 0.0f);
  EXPECT_FLOAT_EQ(profile->samples[180], 0.0f);
  // read between its samples, by the cosine of the angle
  EXPECT_NEAR(profile->at(1.0f), 1.0f, 1e-6f);
  EXPECT_NEAR(profile->at(std::cos(45.0f * std::numbers::pi_v<float> / 180.0f)), 0.5f, 1e-3f);
  EXPECT_FLOAT_EQ(profile->at(-1.0f), 0.0f);
  // less than a hemisphere's solid angle, less than the whole sphere's
  EXPECT_GT(profile->solidAngle(), 0.0f);
  EXPECT_LT(profile->solidAngle(), 2.0f * std::numbers::pi_v<float>);
}

TEST(IesProfile, AnEvenWebHasTheWholeSpheresSolidAngle) {
  const LightProfile even;
  EXPECT_NEAR(even.solidAngle(), 4.0 * std::numbers::pi, 1e-3);
  EXPECT_FLOAT_EQ(even.at(0.3f), 1.0f);
}

TEST(IesProfile, NumbersMayBeApartByCommasAndStartWithAPointOrAPlus) {
  // as Lithonia's files have them
  const std::string commas = "IESNA91\nTILT=NONE\n1\n68\n1\n3\n1\n1\n1\n.33\n.33\n.00\n1\n1\n5.4\n0,45,90\n0\n+10,5,.5\n";
  const auto profile = parseIesProfile(bytesOf(commas), "commas.ies");
  ASSERT_TRUE(profile) << profile.error();
  EXPECT_NEAR(profile->samples[45], 0.5f, 1e-6f);
  EXPECT_NEAR(profile->samples[90], 0.05f, 1e-6f);
}

TEST(IesProfile, ATiltTableIsReadPast) {
  const std::string tilted  = R"(IESNA91
TILT=INCLUDE
1
3
0 45 90
1 0.9 0.8
1 -1 1 3 1 1 2 0 0 0
1 1 10
0 90 180
0
10 5 2.5
)";
  const auto        profile = parseIesProfile(bytesOf(tilted), "tilted.ies");
  ASSERT_TRUE(profile) << profile.error();
  EXPECT_FLOAT_EQ(profile->samples[0], 1.0f);
  EXPECT_NEAR(profile->samples[90], 0.5f, 1e-6f);
  EXPECT_NEAR(profile->samples[180], 0.25f, 1e-6f);
}

TEST(IesProfile, WhatIsntAWebSaysWhy) {
  EXPECT_FALSE(parseIesProfile(bytesOf("not an IES file"), "a"));
  EXPECT_FALSE(parseIesProfile(bytesOf("IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 4 2"), "b"));  // cut short
  const std::string dark = "TILT=NONE\n1 1000 1 2 1 1 2 0 0 0\n1 1 0\n0 90\n0\n0 0\n";
  const auto        none = parseIesProfile(bytesOf(dark), "dark.ies");
  ASSERT_FALSE(none);
  EXPECT_EQ(none.error(), fv::io::kIesGivesNoLight);
}

TEST(IesProfile, AnglesOutOfOrderArePutInOrderWithTheirCandela) {
  // kDownlight's web, its vertical angles from 90 down and its planes from 90 down
  const std::string backwards = R"(IESNA:LM-63-2002
TILT=NONE
1 1000 2 4 2 1 2 0.1 0.1 0
1 1 50
90 60 30 0
90 0
0 20 60 100
0 40 80 100
)";
  const auto        sorted    = parseIesProfile(bytesOf(backwards), "backwards.ies");
  const auto        expected  = parseIesProfile(bytesOf(kDownlight), "downlight.ies");
  ASSERT_TRUE(sorted) << sorted.error();
  ASSERT_TRUE(expected) << expected.error();
  for(size_t i = 0; i < expected->samples.size(); ++i)
    EXPECT_NEAR(sorted->samples[i], expected->samples[i], 1e-6f) << i;
}

// With FV_DAZ_LIBRARY naming a content folder: every photometric web a store's lights read parses
TEST(IesProfile, TheLibrarysWebsParse) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path folder = *root / "Runtime/Textures/Pawngame/Japanese Adult Store/all";
  if(!std::filesystem::is_directory(folder))
    GTEST_SKIP() << "the library has no Japanese Adult Store";
  size_t read = 0;
  for(const auto& entry : std::filesystem::directory_iterator(folder)) {
    if(entry.path().extension() != ".ies")
      continue;
    const auto profile = fv::io::readIesProfile(entry.path());
    ASSERT_TRUE(profile) << entry.path().string() << ": " << profile.error();
    EXPECT_FLOAT_EQ(*std::ranges::max_element(profile->samples), 1.0f);
    EXPECT_GT(profile->solidAngle(), 0.0f);
    ++read;
  }
  std::printf("  %zu photometric webs read\n", read);
  EXPECT_GT(read, 10u);
}
