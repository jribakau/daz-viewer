// The built-in fabrics' tiles, as the old app's fabrics.rs made them: seamless as they repeat, their height's
// full range used, their roughness about the middle, a preview of relief; a twill's diagonal, a satin's floats
#include "engine/scene/fabric.hpp"
#include "engine/scene/material_edits.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>

using fv::scene::kFabricPreviewSize;
using fv::scene::kFabricSize;

namespace {
// Mean absolute step between neighbouring columns (`cols`) or rows: index k is the step from k to k + 1,
// the last the step across the wrap, from the last back to the first
std::vector<double> steps(const std::vector<uint8_t>& image, size_t side, bool cols) {
  std::vector<double> out;
  for(size_t k = 0; k < side; ++k) {
    const size_t next = (k + 1) % side;
    double       sum  = 0.0;
    for(size_t t = 0; t < side; ++t)
      sum += cols ? std::abs(double(image[t * side + k]) - double(image[t * side + next])) :
                    std::abs(double(image[k * side + t]) - double(image[next * side + t]));
    out.push_back(sum / double(side));
  }
  return out;
}

// The step across the wrap is like the steps inside the tile: a seam would stand out above all of them
void expectSeamless(const std::string& name, const std::vector<uint8_t>& image, size_t side) {
  for(const bool cols : {true, false}) {
    const std::vector<double> s      = steps(image, side, cols);
    const double              across = s.back();
    const double              most   = *std::ranges::max_element(s.begin(), s.end() - 1);
    EXPECT_LE(across, most * 1.1 + 1.0) << name << (cols ? " columns" : " rows");
  }
}
}  // namespace

TEST(Fabric, EveryFabricTilesSeamlesslyWithItsReliefAndRoughness) {
  ASSERT_EQ(fv::scene::fabricInfos().size(), fv::scene::fabrics().size());
  for(size_t f = 0; f < fv::scene::fabrics().size(); ++f) {
    const std::string_view key = fv::scene::fabrics()[f];
    EXPECT_EQ(fv::scene::fabricInfos()[f].key, key);  // the Material tab's order
    const auto at   = std::chrono::steady_clock::now();
    const auto tile = fv::scene::makeFabric(key);
    std::printf("[ measure ] %s made in %.0f ms\n", std::string(key).c_str(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count());
    ASSERT_TRUE(tile) << key;
    const std::string name(key);
    ASSERT_EQ(tile->height.size(), size_t(kFabricSize) * kFabricSize);
    ASSERT_EQ(tile->rough.size(), size_t(kFabricSize) * kFabricSize);
    ASSERT_EQ(tile->preview.size(), size_t(kFabricPreviewSize) * kFabricPreviewSize);
    expectSeamless(name + " height", tile->height, kFabricSize);
    expectSeamless(name + " rough", tile->rough, kFabricSize);
    expectSeamless(name + " preview", tile->preview, kFabricPreviewSize);
    // its height's full range; its roughness about the middle, and varying
    const auto [lo, hi] = std::ranges::minmax(tile->height);
    EXPECT_EQ(lo, 0) << name;
    EXPECT_EQ(hi, 255) << name;
    const double mean = std::accumulate(tile->rough.begin(), tile->rough.end(), 0.0) / double(tile->rough.size());
    EXPECT_NEAR(mean, 127.5, 8.0) << name;
    double spread = 0.0;
    for(const uint8_t r : tile->rough)
      spread += std::abs(double(r) - mean);
    EXPECT_GT(spread / double(tile->rough.size()), 3.0) << name;
    // a picture of relief, not a flat grey
    const double shade = std::accumulate(tile->preview.begin(), tile->preview.end(), 0.0) / double(tile->preview.size());
    EXPECT_GT(shade, 40.0) << name;
    EXPECT_LT(shade, 220.0) << name;
    EXPECT_TRUE(std::ranges::any_of(tile->preview, [&](uint8_t v) { return std::abs(double(v) - shade) > 30.0; })) << name;
    // made the same every time
    EXPECT_EQ(fv::scene::makeFabric(key)->height, tile->height) << name;
  }
  EXPECT_FALSE(fv::scene::makeFabric("velvet"));
  EXPECT_FALSE(fv::scene::findFabric("velvet"));
  EXPECT_EQ(fv::scene::findFabric("denim")->label, "Denim");
  EXPECT_FLOAT_EQ(fv::scene::findFabric("satin")->tileMetres, 0.012f);
}

TEST(Fabric, TheTwillRunsDiagonally) {
  // denim: a warp column's ups shift by one weft per warp, so warp i's heights are warp i + 1's moved by
  // one weft
  const auto tile = fv::scene::makeFabric("denim");
  ASSERT_TRUE(tile);
  constexpr uint32_t kWarps = 64, kWefts = 48;
  const float        cw = float(kFabricSize) / float(kWarps), ch = float(kFabricSize) / float(kWefts);
  const auto         column = [&](uint32_t i) {
    std::vector<float> out;
    for(uint32_t j = 0; j < kWefts; ++j)
      out.push_back(float(tile->height[size_t(float(j) * ch) * kFabricSize + size_t(float(i) * cw + cw / 2.0f)]));
    return out;
  };
  const auto corr = [](const std::vector<float>& a, const std::vector<float>& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), 0.0f);
  };
  const std::vector<float> c0 = column(8), c1 = column(9);
  std::vector<float>       shifted(kWefts), other(kWefts);
  for(uint32_t j = 0; j < kWefts; ++j) {
    shifted[j] = c1[(j + kWefts - 1) % kWefts];
    other[j]   = c1[(j + 1) % kWefts];
  }
  EXPECT_GT(corr(c0, shifted), corr(c0, other));
}
