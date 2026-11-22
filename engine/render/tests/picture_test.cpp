#include "engine/render/bloom_pass.hpp"
#include "engine/render/hdr_pass.hpp"
#include "engine/render/picture.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/still_denoiser.hpp"

#include <gtest/gtest.h>

#include <cstdint>

using fv::render::bandCount;
using fv::render::bandRows;
using fv::render::fitInside;
using fv::render::kBandRowStep;
using fv::render::kLeastPictureSide;
using fv::render::kMostDispatchPixels;
using fv::render::kMostPictureSide;
using fv::render::MemoryBudget;
using fv::render::pictureWithin;
using fv::render::roomForPicture;

namespace {
constexpr uint64_t kGb = uint64_t(1) << 30;
}  // namespace

TEST(Picture, ASizeWithinTheLimitsIsKept) {
  const VkExtent2D kept = pictureWithin(1920, 1080);
  EXPECT_EQ(kept.width, 1920u);
  EXPECT_EQ(kept.height, 1080u);
}

TEST(Picture, ASizePastTheLargestSideIsMadeSmallerWholeKeepingItsShape) {
  // the old app's exportSize: 16384 x 8192 at most 8192 a side is 8192 x 4096
  const VkExtent2D made = pictureWithin(16384, 8192);
  EXPECT_EQ(made.width, kMostPictureSide);
  EXPECT_EQ(made.height, kMostPictureSide / 2);
  // a poster's 2:3 taller than the limit
  const VkExtent2D poster = pictureWithin(6000, 9000);
  EXPECT_EQ(poster.height, kMostPictureSide);
  EXPECT_NEAR(double(poster.width) / double(poster.height), 2.0 / 3.0, 1e-3);
}

TEST(Picture, NoSideIsBelowTheSmallest) {
  const VkExtent2D made = pictureWithin(4, 2000);
  EXPECT_EQ(made.width, kLeastPictureSide);
  EXPECT_EQ(made.height, 2000u);
  const VkExtent2D none = pictureWithin(0, 0);
  EXPECT_EQ(none.width, kLeastPictureSide);
  EXPECT_EQ(none.height, kLeastPictureSide);
}

TEST(Picture, APictureNoLargerThanADispatchIsTracedWhole) {
  EXPECT_EQ(bandRows({3840, 2160}), 2160u);
  EXPECT_EQ(bandCount({3840, 2160}), 1u);
  EXPECT_EQ(bandCount({1920, 1080}), 1u);
}

TEST(Picture, ALargerPictureIsTracedInBandsOfRowsCoveringItWhole) {
  const VkExtent2D poster{8192, 8192};
  const uint32_t   rows  = bandRows(poster);
  const uint32_t   bands = bandCount(poster);
  EXPECT_LE(uint64_t(rows) * poster.width, kMostDispatchPixels);
  EXPECT_GE(uint64_t(rows) * bands, poster.height);        // every row
  EXPECT_LT(uint64_t(rows) * (bands - 1), poster.height);  // and no band past the last row
  EXPECT_EQ(bands, 9u);                                    // 67 MP in bands of up to 8.3
  // a picture so wide a step of rows is more than a dispatch: a step a band
  EXPECT_EQ(bandRows({100, 100}, 50), kBandRowStep);
  EXPECT_EQ(bandCount({100, 100}, 50), 7u);
  EXPECT_EQ(bandRows({100, 10}, 50), 10u);  // fewer rows than a step: every one
}

TEST(Picture, ABandsRowsAreWholeGroupsSoNoRowIsTracedTwiceASample) {
  // the dispatch rounds a band up to whole groups of kBandRowStep rows: a band of any other number would
  // trace the next band's first rows too (8192 x 4608's 1012 rows a band, 12 of them twice)
  for(const VkExtent2D extent : {VkExtent2D{8192, 4608}, VkExtent2D{3000, 4500}, VkExtent2D{5120, 2880}, VkExtent2D{7777, 5000}}) {
    const uint32_t rows  = bandRows(extent);
    const uint32_t bands = bandCount(extent);
    EXPECT_EQ(rows % kBandRowStep, 0u) << extent.width << " x " << extent.height;
    EXPECT_LE(uint64_t(rows) * extent.width, kMostDispatchPixels);
    EXPECT_GE(uint64_t(rows) * bands, extent.height);
    EXPECT_LT(uint64_t(rows) * (bands - 1), extent.height);
  }
  EXPECT_EQ(bandRows({8192, 4608}), 1008u);
  EXPECT_EQ(bandCount({8192, 4608}), 5u);
}

TEST(Picture, APictureIsShownAsLargeAsFitsTheWindowCentred) {
  // a 4K picture in a 1600 x 900 window: the window whole, its shape the same
  const VkRect2D same = fitInside({3840, 2160}, {1600, 900});
  EXPECT_EQ(same.offset.x, 0);
  EXPECT_EQ(same.offset.y, 0);
  EXPECT_EQ(same.extent.width, 1600u);
  EXPECT_EQ(same.extent.height, 900u);
  // a portrait poster: its full height, centred across
  const VkRect2D poster = fitInside({3000, 4500}, {1600, 900});
  EXPECT_EQ(poster.extent.height, 900u);
  EXPECT_EQ(poster.extent.width, 600u);
  EXPECT_EQ(poster.offset.x, 500);
  EXPECT_EQ(poster.offset.y, 0);
  // a small picture is shown larger, to fill the window as it can
  const VkRect2D small = fitInside({160, 90}, {1600, 1000});
  EXPECT_EQ(small.extent.width, 1600u);
  EXPECT_EQ(small.extent.height, 900u);
  EXPECT_EQ(small.offset.y, 50);
  // nothing to show, or nowhere
  EXPECT_EQ(fitInside({0, 0}, {100, 100}).extent.width, 0u);
  EXPECT_EQ(fitInside({100, 100}, {0, 0}).extent.width, 0u);
}

TEST(Picture, APictureFitsWhenWhatItTakesMoreIsWithinNineTenthsOfWhatIsLeft) {
  // 8 GB this process may use, 5 taken: 3 left
  const MemoryBudget budget{.heapSize = 16 * kGb, .budget = 8 * kGb, .usage = 5 * kGb, .fromOs = true};
  const auto         fits = roomForPicture(3 * kGb, kGb, budget);  // 2 more of 3: fits
  EXPECT_TRUE(fits.fits);
  EXPECT_EQ(fits.more, 2 * kGb);
  EXPECT_EQ(fits.available, 3 * kGb);
  EXPECT_FALSE(roomForPicture(4 * kGb, kGb, budget).fits);  // 3 more of 3: none to spare
  // smaller than now asks for nothing more
  const auto smaller = roomForPicture(kGb, 3 * kGb, budget);
  EXPECT_TRUE(smaller.fits);
  EXPECT_EQ(smaller.more, 0u);
  // with nothing left, only a picture no larger fits
  const MemoryBudget full{.heapSize = 16 * kGb, .budget = 8 * kGb, .usage = 9 * kGb, .fromOs = true};
  EXPECT_FALSE(roomForPicture(2 * kGb, kGb, full).fits);
  EXPECT_TRUE(roomForPicture(kGb, kGb, full).fits);
}

TEST(Picture, APicturesImagesAreTheLightThePictureBloomTheStillDenoisersAndHdrs) {
  using fv::render::Renderer;
  fv::render::RenderSettings settings;
  settings.stillDenoiser  = false;
  settings.hdrDisplay     = false;
  const VkExtent2D hd     = {1920, 1080};
  const uint64_t   pixels = uint64_t(hd.width) * hd.height;
  const uint64_t   plain  = Renderer::pictureBytes(hd, settings);
  // the light in floats, the picture in half floats, and bloom's levels beside them
  EXPECT_EQ(plain, pixels * 16 + pixels * 8 + fv::render::BloomPass::imageBytes(hd));
  EXPECT_GT(fv::render::BloomPass::imageBytes(hd), 0u);
  settings.stillDenoiser = true;
  EXPECT_EQ(Renderer::pictureBytes(hd, settings), plain + fv::render::StillDenoiser::imageBytes(hd));
  // four times the pixels, about four times the bytes
  const uint64_t uhd = Renderer::pictureBytes({3840, 2160}, settings);
  EXPECT_NEAR(double(uhd) / double(Renderer::pictureBytes(hd, settings)), 4.0, 0.05);
  // where frames may be sent in HDR, its pictures at the picture's size too
  const uint64_t sdr  = Renderer::pictureBytes(hd, settings);
  settings.hdrDisplay = true;
  EXPECT_EQ(Renderer::pictureBytes(hd, settings), sdr + pixels * fv::render::HdrPass::kBytesPerPixel);
  // a picture too small to bloom has none of bloom's
  EXPECT_EQ(fv::render::BloomPass::imageBytes({kLeastPictureSide, kLeastPictureSide}), 0u);
  // where it rains, the rain's at the picture's size: its overlay in half floats, the light with it over it in
  // floats, its depth, and its streaks
  const uint64_t dry = Renderer::pictureBytes(hd, settings);
  EXPECT_EQ(Renderer::pictureBytes(hd, settings, true), dry + fv::render::RainPass::imageBytes(hd));
  EXPECT_GE(fv::render::RainPass::imageBytes(hd), pixels * (8 + 16 + 4));
  // an 8K picture's: nearly 2 GB the memory check counts
  EXPECT_GT(fv::render::RainPass::imageBytes({8192, 8192}), uint64_t(1800) << 20);
}
