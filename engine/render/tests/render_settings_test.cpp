#include "engine/render/render_settings.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using fv::render::RenderSettings;

TEST(RenderSettings, TheDefaultsAreTheRenderersBefore) {
  const RenderSettings s;
  EXPECT_EQ(s.maxBounces, 32u);
  EXPECT_EQ(s.stillSamples, 500u);
  EXPECT_FLOAT_EQ(s.keepDetailNoise(), 0.02f);  // the old kKeepDetailNoise
  EXPECT_FLOAT_EQ(s.bounceClampLevel(), 64.0f);
  EXPECT_EQ(s.dlssMode, RenderSettings::DlssMode::Quality);
  EXPECT_EQ(s.sanitized(), s);
}

TEST(RenderSettings, WhatIsOutOfRangeIsBroughtIntoIt) {
  RenderSettings s;
  s.maxBounces            = 0;
  s.movingBounces         = 1000;
  s.stillSamples          = 0;
  s.keepDetail            = -1.0f;
  s.dlssMode              = RenderSettings::DlssMode(200);
  s.dlssPreset            = RenderSettings::DlssPreset(200);
  s.bounceClamp           = RenderSettings::BounceClamp(200);
  const RenderSettings in = s.sanitized();
  EXPECT_EQ(in.maxBounces, 1u);
  EXPECT_EQ(in.movingBounces, RenderSettings::kMostBounces);
  EXPECT_EQ(in.stillSamples, 1u);
  EXPECT_EQ(in.keepDetail, 0.0f);
  EXPECT_EQ(in.dlssMode, RenderSettings::DlssMode::Quality);
  EXPECT_EQ(in.dlssPreset, RenderSettings::DlssPreset::Default);
  EXPECT_EQ(in.bounceClamp, RenderSettings::BounceClamp::Normal);

  s.maxBounces   = 1000;
  s.stillSamples = 1u << 30;
  s.keepDetail   = 2.0f;
  EXPECT_EQ(s.sanitized().maxBounces, RenderSettings::kMostBounces);
  EXPECT_EQ(s.sanitized().stillSamples, RenderSettings::kMostStillSamples);
  EXPECT_EQ(s.sanitized().keepDetail, 1.0f);
  s.keepDetail = std::numeric_limits<float>::quiet_NaN();
  EXPECT_EQ(s.sanitized().keepDetail, 0.0f);

  s.frameLimit = 1;  // the pacer's range, or none
  EXPECT_EQ(s.sanitized().frameLimit, fv::core::FramePacer::kMinLimit);
  s.frameLimit = 0;
  EXPECT_EQ(s.sanitized().frameLimit, 0u);
}

TEST(RenderSettings, TheMovingViewBouncesNoMoreThanTheStill) {
  RenderSettings s;
  s.maxBounces    = 32;
  s.movingBounces = 8;
  EXPECT_EQ(s.movingBounceLimit(), 8u);
  s.movingBounces = 0;  // the same as the still's
  EXPECT_EQ(s.movingBounceLimit(), 32u);
  s.maxBounces    = 4;
  s.movingBounces = 8;
  EXPECT_EQ(s.movingBounceLimit(), 4u);
}

TEST(RenderSettings, TheBounceClampsLevels) {
  RenderSettings s;
  s.bounceClamp = RenderSettings::BounceClamp::Tight;
  EXPECT_FLOAT_EQ(s.bounceClampLevel(), 16.0f);
  s.bounceClamp = RenderSettings::BounceClamp::Loose;
  EXPECT_FLOAT_EQ(s.bounceClampLevel(), 256.0f);
  s.bounceClamp = RenderSettings::BounceClamp::Off;
  EXPECT_TRUE(std::isinf(s.bounceClampLevel()));  // nothing is brighter
}

TEST(RenderSettings, OnlyWhatTheSamplesHoldStartsTheStillOver) {
  const RenderSettings from;
  RenderSettings       to = from;
  to.stillSamples         = 2000;  // goes on from the samples it has
  to.keepDetail           = 0.8f;  // denoised again
  to.stillDenoiser        = false;
  to.movingBounces        = 3;
  to.dlssMode             = RenderSettings::DlssMode::Performance;
  to.vsync                = false;
  EXPECT_FALSE(RenderSettings::restartsStill(from, to));
  for(auto change : {+[](RenderSettings& s) { s.maxBounces = 8; },
                     +[](RenderSettings& s) { s.bounceClamp = RenderSettings::BounceClamp::Off; },
                     +[](RenderSettings& s) { s.shadowRoulette = false; }}) {
    RenderSettings changed = from;
    change(changed);
    EXPECT_TRUE(RenderSettings::restartsStill(from, changed));
  }
}

TEST(RenderSettings, TheMovingNetworkIsMadeAgainForItsModeAndModel) {
  const RenderSettings from;
  RenderSettings       to = from;
  to.movingBounces        = 3;
  to.steadyFarLeaves      = false;
  EXPECT_FALSE(RenderSettings::remakesMovingNetwork(from, to));
  to.dlssMode = RenderSettings::DlssMode::Dlaa;
  EXPECT_TRUE(RenderSettings::remakesMovingNetwork(from, to));
  to            = from;
  to.dlssPreset = RenderSettings::DlssPreset::E;
  EXPECT_TRUE(RenderSettings::remakesMovingNetwork(from, to));
}
