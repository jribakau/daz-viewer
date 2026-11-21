// Bloom's kernels (shaders/bloom.h) as C++: each keeps the light it spreads, the star's spikes go
// across the aperture's edges, the pyramid's sizes, and the whole pyramid, run here on the CPU as
// bloom.slang and the develop pass run it on the GPU, moves light into the glow and the star without
// making or losing any.
#include "engine/render/shaders/bloom.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace fv::render::shaderio;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// An image of linear colours, sampled as the shaders' sampler does: bilinear, clamped to the edge
struct Image {
  int                    w = 0, h = 0;
  std::vector<glm::vec3> px;

  Image(int width, int height)
      : w(width)
      , h(height)
      , px(size_t(width) * size_t(height), glm::vec3(0.0f)) {}
  glm::vec3&       at(int x, int y) { return px[size_t(y) * size_t(w) + size_t(x)]; }
  const glm::vec3& at(int x, int y) const { return px[size_t(y) * size_t(w) + size_t(x)]; }
  glm::vec3        sample(glm::vec2 uv) const {
    const float fx = uv.x * float(w) - 0.5f, fy = uv.y * float(h) - 0.5f;
    const int   x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const float tx = fx - float(x0), ty = fy - float(y0);
    const auto  texel = [&](int x, int y) { return at(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1)); };
    return glm::mix(glm::mix(texel(x0, y0), texel(x0 + 1, y0), tx), glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), tx), ty);
  }
  double sum() const {
    double s = 0.0;
    for(const glm::vec3& c : px)
      s += double(c.x) + double(c.y) + double(c.z);
    return s;
  }
  glm::vec2 texel() const { return {1.0f / float(w), 1.0f / float(h)}; }
};

glm::vec2 centre(int x, int y, const Image& of) {
  return {(float(x) + 0.5f) / float(of.w), (float(y) + 0.5f) / float(of.h)};
}

// bloomDown: a level from the finer one
Image down(const Image& finer) {
  Image level(bloomLevelSide(finer.w, 1), bloomLevelSide(finer.h, 1));
  for(int y = 0; y < level.h; y++)
    for(int x = 0; x < level.w; x++) {
      glm::vec3 s(0.0f);
      for(int i = 0; i < kBloomDownTaps; i++)
        s += bloomDownWeight(i) * finer.sample(centre(x, y, level) + bloomDownOffset(i) * finer.texel());
      level.at(x, y) = s;
    }
  return level;
}

// bloomUp: a level's glow from the coarser glow
Image up(const Image& level, const Image& coarser) {
  Image glow(level.w, level.h);
  for(int y = 0; y < glow.h; y++)
    for(int x = 0; x < glow.w; x++) {
      glm::vec3 c(0.0f);
      for(int i = 0; i < kBloomTentTaps; i++)
        c += bloomTentWeight(i) * coarser.sample(centre(x, y, glow) + bloomTentOffset(i) * coarser.texel());
      glow.at(x, y) = level.at(x, y) * (1.0f - kBloomTail) + c * kBloomTail;
    }
  return glow;
}

// bloomStar on its level
Image star(const Image& level, int blades, float rotation) {
  Image       out(level.w, level.h);
  const int   lines = bloomStarLines(blades);
  const float step  = kBloomStarLength * float(level.h) / float(kBloomStarTaps);
  for(int y = 0; y < out.h; y++)
    for(int x = 0; x < out.w; x++) {
      glm::vec3 s(0.0f);
      for(int l = 0; l < lines; l++) {
        const float     a = bloomStarAngle(blades, rotation, l);
        const glm::vec2 d = glm::vec2(std::cos(a), -std::sin(a)) * step * level.texel();
        for(int k = 1; k <= kBloomStarTaps; k++)
          s += bloomStarWeight(k)
               * (level.sample(centre(x, y, out) + d * float(k)) + level.sample(centre(x, y, out) - d * float(k)));
      }
      out.at(x, y) = lines > 0 ? s / bloomStarNorm(lines) : glm::vec3(0.0f);
    }
  return out;
}

// The light with `share` of it in the glow and, of that, `starShare` in the star: bloom.slang's passes
// in the bloom pass's order, `levels` of them down, and the develop pass's glowAt and withGlow
// (exposure 1, no limit: the light stays where it was taken)
Image bloom(const Image& light, int levels, float share, float starShare, int blades, float rotation) {
  std::vector<Image> pyramid{down(light)};
  for(int k = 1; k < levels; k++)
    pyramid.push_back(down(pyramid.back()));
  const Image spikes = star(pyramid[kBloomStarLevel - 1], blades, rotation);
  Image       glow   = pyramid.back();
  for(int k = levels - 2; k >= 0; k--)
    glow = up(pyramid[size_t(k)], glow);
  Image out(light.w, light.h);
  for(int y = 0; y < out.h; y++)
    for(int x = 0; x < out.w; x++) {
      const glm::vec2 uv = centre(x, y, out);
      glm::vec3       g(0.0f);
      for(int i = 0; i < kBloomTentTaps; i++)
        g += bloomTentWeight(i) * glow.sample(uv + bloomTentOffset(i) * glow.texel());
      if(starShare > 0.0f)
        g = g * (1.0f - starShare) + spikes.sample(uv) * starShare;
      out.at(x, y) = light.at(x, y) * (1.0f - share) + g * share;
    }
  return out;
}

}  // namespace

// Each kernel's weights sum to one and are centred: a blur, no light made or lost, nothing moved
TEST(Bloom, TheKernelsKeepTheLight) {
  float     down = 0.0f, tent = 0.0f;
  glm::vec2 downCentre(0.0f), tentCentre(0.0f);
  for(int i = 0; i < kBloomDownTaps; i++) {
    down += bloomDownWeight(i);
    downCentre += bloomDownWeight(i) * bloomDownOffset(i);
  }
  for(int i = 0; i < kBloomTentTaps; i++) {
    tent += bloomTentWeight(i);
    tentCentre += bloomTentWeight(i) * bloomTentOffset(i);
  }
  EXPECT_FLOAT_EQ(down, 1.0f);
  EXPECT_FLOAT_EQ(tent, 1.0f);
  EXPECT_NEAR(glm::length(downCentre), 0.0f, 1e-7f);
  EXPECT_NEAR(glm::length(tentCentre), 0.0f, 1e-7f);
  for(int blades = kFewestBlades; blades <= 9; blades++) {
    const int lines = bloomStarLines(blades);
    float     sum   = 0.0f;
    for(int k = 1; k <= kBloomStarTaps; k++)
      sum += 2.0f * float(lines) * bloomStarWeight(k);
    EXPECT_NEAR(sum / bloomStarNorm(lines), 1.0f, 1e-6f) << blades << " blades";
  }
}

// A round aperture has no star; an even number of blades as many spikes, an odd one twice as many,
// each across an edge of the aperture the path tracer draws (sampleAperture's polygon)
TEST(Bloom, TheStarHasASpikeAcrossEachEdge) {
  EXPECT_EQ(bloomStarLines(0), 0);
  EXPECT_EQ(bloomStarLines(2), 0);
  EXPECT_EQ(bloomStarLines(6), 3);  // 6 spikes
  EXPECT_EQ(bloomStarLines(8), 4);  // 8 spikes
  EXPECT_EQ(bloomStarLines(5), 5);  // 10 spikes
  EXPECT_EQ(bloomStarLines(7), 7);  // 14 spikes
  const float rotation = 0.3f;
  for(int blades = kFewestBlades; blades <= 9; blades++)
    for(int l = 0; l < bloomStarLines(blades); l++) {
      // the edge between the corners at sampleAperture's u1 = l / blades and (l + 1) / blades
      const glm::vec2 corner = sampleAperture(float(l) / float(blades), 1.0f - 1e-7f, blades, rotation);
      const glm::vec2 next   = sampleAperture(float(l + 1) / float(blades), 1.0f - 1e-7f, blades, rotation);
      const float     a      = bloomStarAngle(blades, rotation, l);
      EXPECT_NEAR(glm::dot(glm::normalize(next - corner), glm::vec2(std::cos(a), std::sin(a))), 0.0f, 1e-3f)
          << blades << " blades, line " << l;
      for(int m = 0; m < l; m++)  // and no two lines the same
        EXPECT_GT(std::abs(std::sin(a - bloomStarAngle(blades, rotation, m))), 1e-3f)
            << blades << " blades, lines " << l << ", " << m;
    }
}

// The pyramid halves down to an 8-pixel side, at most eight levels; a picture with fewer than the
// star's level doesn't bloom
TEST(Bloom, ThePyramidStopsAtEightPixels) {
  EXPECT_EQ(bloomLevels(2160, 1395), 7);
  EXPECT_EQ(bloomLevels(3840, 2160), 8);
  EXPECT_EQ(bloomLevels(7680, 4320), kBloomMostLevels);
  EXPECT_EQ(bloomLevels(16, 16), 1);
  EXPECT_EQ(bloomLevels(15, 400), 0);
  EXPECT_LT(bloomLevels(31, 900), kBloomStarLevel);
  EXPECT_EQ(bloomLevelSide(1395, 1), 698);
  EXPECT_EQ(bloomLevelSide(1395, 3), 175);
  EXPECT_EQ(bloomLevelSide(3, 4), 1);
}

// A bright point in the middle of the frame: the pyramid moves `share` of it into a glow and a star,
// and the frame holds the same light; the glow reaches far, and the star's spikes outshine the glow
// between them
TEST(Bloom, ThePyramidMovesLightWithoutMakingAny) {
  Image light(512, 512);
  for(int y = 254; y < 258; y++)
    for(int x = 254; x < 258; x++)
      light.at(x, y) = glm::vec3(1000.0f, 800.0f, 600.0f);
  const Image glow = bloom(light, 5, 0.05f, 0.0f, 0, 0.0f);
  EXPECT_NEAR(glow.sum() / light.sum(), 1.0, 1e-4);
  EXPECT_NEAR(glow.at(255, 255).x, 1000.0f * 0.95f, 1000.0f * 0.02f);  // most of the point stays
  EXPECT_GT(glow.at(255 + 40, 255).x, 0.0f);                           // a long tail
  EXPECT_GT(glow.at(255 + 10, 255).x, glow.at(255 + 40, 255).x);

  const Image withStar = bloom(light, 5, 0.05f, 0.5f, 6, 0.0f);
  EXPECT_NEAR(withStar.sum() / light.sum(), 1.0, 1e-4);
  // six blades with a corner at 0: spikes across the edges at 30, 90 and 150 degrees; 0 lies between two
  const int r = 24;
  EXPECT_GT(withStar.at(255, 255 - r).x, 1.5f * withStar.at(255 + r, 255).x);  // straight up: a spike
}
