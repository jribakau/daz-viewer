#include "engine/daz/light.hpp"
#include "engine/daz/material.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using fv::daz::blackbody;
using fv::daz::DsonFile;
using fv::daz::Element;
using fv::daz::kScenePerNit;
using fv::daz::readLight;
using Type = fv::scene::Light::Type;

namespace {
std::shared_ptr<const DsonFile> parsed(const std::string& text) {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/lights.duf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

// A light node as DAZ Studio saves one: its kind's field, then its Iray channels
std::string lightNode(const std::string& id, const std::string& kind, const std::string& channels, const std::string& on = "true") {
  return R"({"id": ")" + id + R"(", "type": "light", ")" + kind + R"(": {"intensity": 1}, "on": )" + on
         + R"(, "extra": [{"type": "studio_node_channels", "channels": [)" + channels + "]}]}";
}
std::string channel(const std::string& id, const std::string& value) {
  return R"({"channel": {"id": ")" + id + R"(", "value": 0, "current_value": )" + value + "}}";
}

fv::scene::Light lightOf(const DsonFile& file, std::string_view id) {
  const Element sources[] = {*file.entry(id, "node_library")};
  auto          light     = readLight(sources);
  EXPECT_TRUE(light) << light.error();
  return light.value_or(fv::scene::Light{});
}

float luminance(const glm::vec3& c) {
  return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}
}  // namespace

TEST(DazLight, IraysBlackbodyHasALuminanceOfOneAndWarmsAsItCools) {
  EXPECT_NEAR(luminance(blackbody(6500.0f)), 1.0f, 0.01f);
  EXPECT_NEAR(luminance(blackbody(2700.0f)), 1.0f, 0.01f);
  const glm::vec3 candle = blackbody(1900.0f), sky = blackbody(12000.0f);
  EXPECT_GT(candle.x, candle.z * 3.0f);
  EXPECT_GT(sky.z, sky.x);
  EXPECT_EQ(blackbody(0.0f), glm::vec3(1.0f));  // the colour alone
}

TEST(DazLight, APhotometricSpotLightsWithItsFluxSpreadAllRoundAndItsCone) {
  // the night club's: blue, 7500 lumens, a 75 degree spread, at 5500 K
  const auto file =
      parsed(R"({"node_library": [)"
             + lightNode("spot", "spot",
                         channel("Photometric Mode", "true") + "," + channel("Flux", "7500") + "," + channel("Intensity", "1")
                             + "," + channel("Spread Angle", "75") + "," + channel("Temperature", "5500") + ","
                             + channel("Light Geometry", "0") + "," + channel("Color", "[0.25, 0.5, 1]"))
             + "]}");
  const auto light = lightOf(*file, "spot");
  EXPECT_EQ(light.type, Type::Spot);
  EXPECT_NEAR(light.outerCone, 37.5 * std::numbers::pi / 180.0, 1e-6);
  EXPECT_FLOAT_EQ(light.innerCone, 0.0f);
  EXPECT_NEAR(light.intensity, 7500.0 / (4.0 * std::numbers::pi) * kScenePerNit, 1e-6);
  const glm::vec3 tint = glm::vec3(0.25f, 0.5f, 1.0f) * blackbody(5500.0f);
  EXPECT_NEAR(glm::distance(light.color, tint), 0.0f, 1e-6f);
  EXPECT_FLOAT_EQ(light.size, 0.0f);
}

TEST(DazLight, AnAreaLightIsASizedLightAsBrightAheadAsItIs) {
  const auto file = parsed(
      R"({"node_library": [)"
      + lightNode("panel", "point",
                  channel("Photometric Mode", "true") + "," + channel("Flux", "200000") + "," + channel("Light Geometry", "1")
                      + "," + channel("Width", "100") + "," + channel("Height", "100") + "," + channel("Two Sided", "false"))
      + ","
      + lightNode("both", "point",
                  channel("Photometric Mode", "true") + "," + channel("Flux", "200000") + "," + channel("Light Geometry", "2")
                      + "," + channel("Width", "100") + "," + channel("Height", "100") + "," + channel("Two Sided", "true"))
      + ","
      + lightNode("ball", "point",
                  channel("Photometric Mode", "true") + "," + channel("Flux", "150000") + ","
                      + channel("Intensity", "0.5") + "," + channel("Light Geometry", "3") + "," + channel("Width", "50"))
      + "]}");
  // a metre square, one-sided: a spot across a quarter turn, its peak the flux over pi
  const auto panel = lightOf(*file, "panel");
  EXPECT_EQ(panel.type, Type::Spot);
  EXPECT_NEAR(panel.outerCone, std::numbers::pi / 2.0, 1e-6);
  EXPECT_NEAR(panel.intensity, 200000.0 / std::numbers::pi * kScenePerNit, 1e-4);
  EXPECT_NEAR(panel.size, std::sqrt(1.0 / std::numbers::pi), 1e-6);
  // a disc lit both sides: a point as bright as each side
  const auto both = lightOf(*file, "both");
  EXPECT_EQ(both.type, Type::Point);
  EXPECT_NEAR(both.intensity, 200000.0 / (2.0 * std::numbers::pi) * kScenePerNit, 1e-4);
  EXPECT_NEAR(both.size, 0.5, 1e-6);  // a disc a metre across: a quarter of pi square metres
  // a sphere half a metre across, at half its flux
  const auto ball = lightOf(*file, "ball");
  EXPECT_EQ(ball.type, Type::Point);
  EXPECT_FLOAT_EQ(ball.size, 0.25f);
  EXPECT_NEAR(ball.intensity, 75000.0 / (4.0 * std::numbers::pi) * kScenePerNit, 1e-5);
}

TEST(DazLight, ADistantLightsFluxIsItsIlluminanceAndTheScenesNodeLiesOverItsDefinition) {
  const auto file = parsed(R"({"node_library": [)"
                           + lightNode("sun", "directional", channel("Photometric Mode", "true") + "," + channel("Flux", "10000"))
                           + R"(], "scene": {"nodes": [{"id": "sun", "extra": [{"type": "studio_node_channels", "channels": [)"
                           + channel("Flux", "20000") + "]}]}]}}");
  const Element definition = *file->entry("sun", "node_library");
  const Element node       = file->root().at_key("scene").at_key("nodes").at(0).value_unsafe();
  const Element sources[]  = {definition, node};
  const auto    light      = readLight(sources);
  ASSERT_TRUE(light) << light.error();
  EXPECT_EQ(light->type, Type::Directional);
  EXPECT_NEAR(light->intensity, 20000.0 * kScenePerNit, 1e-6);
}

TEST(DazLight, APointLightsProfileShapesItAndItsFluxSpreadsOverIt) {
  // the Japanese Adult Store's: a point with a Light Profile (a file channel), and one whose file is gone
  const std::string profiled = R"({"channel": {"id": "Light Profile", "type": "file", "value": "",
      "current_value": "/Runtime/Textures/Lights/Round%20Spot.ies"}})";
  const auto        file     = parsed(
      R"({"node_library": [)"
      + lightNode("downlight", "point", channel("Photometric Mode", "true") + "," + channel("Flux", "1000") + "," + profiled) + ","
      + lightNode("missing", "point", channel("Photometric Mode", "true") + "," + channel("Flux", "1000") + "," + profiled) + "]}");
  // a web lighting the lower hemisphere alone, evenly: half the sphere's solid angle
  auto web = std::make_shared<fv::scene::LightProfile>();
  for(size_t i = 0; i < web->samples.size(); ++i)
    web->samples[i] = i <= 90 ? 1.0f : 0.0f;
  std::vector<std::string> asked;
  const auto               reader = [&](std::string_view path) -> std::shared_ptr<const fv::scene::LightProfile> {
    asked.emplace_back(path);
    return asked.size() == 1 ? web : nullptr;
  };
  const Element downlight[] = {*file->entry("downlight", "node_library")};
  const auto    lit         = readLight(downlight, reader);
  ASSERT_TRUE(lit) << lit.error();
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_EQ(asked[0], "Runtime/Textures/Lights/Round Spot.ies");  // decoded, its leading slash gone
  EXPECT_EQ(lit->profile, web);
  EXPECT_NEAR(lit->intensity, 1000.0 / web->solidAngle() * kScenePerNit, 1e-6);
  EXPECT_NEAR(web->solidAngle(), 2.0 * std::numbers::pi, 0.06);  // the half sphere, and half a degree's band past it
  // a profile that can't be read leaves the light even all round
  const Element missing[] = {*file->entry("missing", "node_library")};
  const auto    even      = readLight(missing, reader);
  ASSERT_TRUE(even) << even.error();
  EXPECT_FALSE(even->profile);
  EXPECT_NEAR(even->intensity, 1000.0 / (4.0 * std::numbers::pi) * kScenePerNit, 1e-6);
}

TEST(DazLight, ALightThatIsOffOrIsntPhotometricSaysSo) {
  const auto file =
      parsed(R"({"node_library": [)" + lightNode("old", "point", channel("Intensity", "0.65")) + ","
             + lightNode("off", "point", channel("Photometric Mode", "true") + "," + channel("Flux", "100"), "false") + "]}");
  const Element old[] = {*file->entry("old", "node_library")};
  ASSERT_FALSE(readLight(old));
  EXPECT_NE(readLight(old).error().find("photometric"), std::string::npos);
  const Element off[] = {*file->entry("off", "node_library")};
  ASSERT_FALSE(readLight(off));
  EXPECT_NE(readLight(off).error().find("off"), std::string::npos);
}

TEST(DazEmission, AnIrayEmittersLuminanceIsTheScenesLightAndAFluxWaitsForItsArea) {
  const auto file    = parsed(R"({"material_library": [
    {"id": "Bulb", "extra": [{"type": "studio_material_channels", "channels": [
      {"channel": {"id": "Emission Color", "value": [0, 0, 0], "current_value": [1, 1, 1]}},
      {"channel": {"id": "Luminance", "value": 1500, "current_value": 25}},
      {"channel": {"id": "Luminance Units", "value": 1}}]}]},
    {"id": "Panel", "extra": [{"type": "studio_material_channels", "channels": [
      {"channel": {"id": "Emission Color", "value": [1, 0.5, 0], "image_file": "/Runtime/Textures/Sign.jpg"}},
      {"channel": {"id": "Emission Temperature", "value": 0}},
      {"channel": {"id": "Luminance", "value": 3000}},
      {"channel": {"id": "Luminance Units", "value": 4}},
      {"channel": {"id": "Two Sided Light", "value": false}}]}]},
    {"id": "Glow", "extra": [{"type": "studio_material_channels", "channels": [
      {"channel": {"id": "Emission Color", "value": [0, 1, 0]}}]}]},
    {"id": "Off", "extra": [{"type": "studio_material_channels", "channels": [
      {"channel": {"id": "Emission Color", "value": [1, 1, 1], "image_file": "/Runtime/Textures/Sign.jpg"}},
      {"channel": {"id": "Luminance", "value": 1500, "current_value": 0}}]}]}]})");
  const auto lowered = [&](std::string_view id) {
    fv::daz::Channels channels;
    channels.take(*file->entry(id, "material_library"), *file);
    return fv::daz::lower(channels, std::string(id));
  };
  // 25 kcd/m2 at Iray's 6500 K, from both sides
  const auto bulb = lowered("Bulb");
  EXPECT_NEAR(glm::distance(bulb.material.emissive, blackbody(6500.0f) * float(25000.0 * kScenePerNit)), 0.0f, 1e-5f);
  EXPECT_FALSE(bulb.material.emitsFrontOnly);
  EXPECT_FALSE(bulb.flux);
  // 3000 lumens off its front, its colour alone (0 K), through its map: its emissive waits for its area
  const auto panel = lowered("Panel");
  ASSERT_TRUE(panel.flux);
  EXPECT_DOUBLE_EQ(panel.flux->lumens, 3000.0);
  EXPECT_EQ(panel.flux->color, glm::vec3(1, 0.5f, 0));
  EXPECT_TRUE(panel.material.emitsFrontOnly);
  EXPECT_EQ(panel.images.emissive, std::optional<std::string>("Runtime/Textures/Sign.jpg"));
  const glm::vec3 spread = fv::daz::emissiveOf(*panel.flux, 2.0, true);
  EXPECT_NEAR(spread.x, 3000.0 / (std::numbers::pi * 2.0) * kScenePerNit, 1e-6);
  EXPECT_EQ(fv::daz::emissiveOf(*panel.flux, 0.0, true), glm::vec3(0.0f));
  // no luminance: a plain glow of its colour
  EXPECT_NEAR(glm::distance(lowered("Glow").material.emissive, glm::vec3(0, 1, 0) * blackbody(6500.0f)), 0.0f, 1e-6f);
  // a luminance of 0: switched off, as Iray has it, not a plain glow
  const auto off = lowered("Off");
  EXPECT_EQ(off.material.emissive, glm::vec3(0.0f));
  EXPECT_FALSE(off.flux);
  EXPECT_FALSE(off.images.emissive);
}
