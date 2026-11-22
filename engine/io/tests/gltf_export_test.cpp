#include "engine/io/gltf_export.hpp"

#include "engine/core/cancel.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/ies_profile.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <numbers>
#include <vector>

using fv::io::exportGlb;
using fv::io::ExportProp;
using fv::io::importGltf;
using fv::scene::Material;
using fv::scene::Model;

namespace {

std::filesystem::path testFolder(const std::string& name) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / ("fv_gltf_export_" + name);
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  return folder;
}

glm::mat4 moved(const glm::vec3& by) {
  return glm::translate(glm::mat4(1.0f), by);
}

// A 2 x 2 RGBA8 image, sRGB, see-through at one pixel, with a level below it
std::shared_ptr<const fv::scene::Image> checker() {
  fv::scene::Image image{.format = VK_FORMAT_R8G8B8A8_SRGB, .width = 2, .height = 2};
  const uint8_t    pixels[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 128, 255, 255, 255, 255};
  image.levels.emplace_back(reinterpret_cast<const std::byte*>(pixels), reinterpret_cast<const std::byte*>(pixels) + sizeof(pixels));
  image.levels.emplace_back(4, std::byte{100});
  image.source = "Runtime/Textures/checker.png";
  return std::make_shared<const fv::scene::Image>(std::move(image));
}

// A model of two parts: a textured quad at a child node, and a strip skinned to two joints, the second
// bent at its pose; three lights, one with a photometric web
struct Scene {
  std::shared_ptr<Model> model = std::make_shared<Model>();
  fv::scene::NodePose    pose;
};

Scene testScene() {
  Scene  out;
  Model& m = *out.model;
  m.name   = "test";
  m.nodes  = {{.name = "root", .local = moved({0, 1, 0})},
              {.name = "child", .parent = 0, .local = glm::rotate(moved({1, 0, 0}), 0.3f, glm::vec3(0, 1, 0))},
              {.name = "hip", .parent = 0, .local = glm::mat4(1.0f)},
              {.name = "knee", .parent = 2, .local = moved({0, 1, 0})}};
  // the joints' inverse binds: the strip's vertices are in the model's space, the joints at rest at
  // (0, 1, 0) and (0, 2, 0)
  m.skins = {{.joints = {2, 3}, .inverseBinds = {glm::inverse(moved({0, 1, 0})), glm::inverse(moved({0, 2, 0}))}}};
  fv::scene::ModelVertices quad;
  quad.vertices.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
  quad.vertices.normals   = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
  quad.vertices.texCoords = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  quad.vertices.tangents  = {{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}};
  fv::scene::ModelVertices strip;
  strip.vertices.positions = {{0, 1, 0}, {0.2f, 1, 0}, {0, 2.5f, 0}, {0.2f, 2.5f, 0}};
  strip.vertices.normals   = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
  strip.skin               = 0;
  // two sets: the second vertex half the hip's, half the knee's
  strip.influences = {{.joints  = {{0, 0, 0, 0}, {0, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}},
                       .weights = {{1, 0, 0, 0}, {0.5f, 0, 0, 0}, {2, 0, 0, 0}, {1, 0, 0, 0}}},
                      {.joints  = {{0, 0, 0, 0}, {1, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
                       .weights = {{0, 0, 0, 0}, {0.5f, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}}};
  m.vertices       = {quad, strip};
  m.parts          = {{.vertices = 0, .indices = {0, 1, 2, 0, 2, 3}, .material = 0},
                      {.vertices = 1, .indices = {0, 1, 2, 1, 3, 2}, .material = 1}};
  m.placements     = {{.part = 0, .node = 1}, {.part = 1, .node = 0}};
  m.images         = {checker()};
  Material cloth{.name        = "Cloth",
                 .alpha       = Material::Alpha::Mask,
                 .alphaCutoff = 0.3f,
                 .film        = true,
                 .woven       = true,
                 .baseColor   = glm::vec4(0.8f, 0.7f, 0.6f, 1.0f),
                 .metallic    = 0.0f,
                 .roughness   = 0.6f};
  cloth.baseColorTexture = {.image = 0, .offset = glm::vec2(0.25f, 0.5f), .scale = glm::vec2(2.0f, 3.0f), .rotation = 0.5f};
  cloth.normalTexture      = {.image = 0};
  cloth.normalScale        = 0.7f;
  cloth.specular           = 0.4f;
  cloth.specularColor      = glm::vec3(1.0f, 0.9f, 0.8f);
  cloth.ior                = 1.4f;
  cloth.specular2          = 0.3f;
  cloth.specular2Roughness = 0.2f;
  cloth.specular2Texture   = {.image = 0};
  Material skin{.name = "Skin", .baseColor = glm::vec4(0.9f, 0.6f, 0.5f, 1.0f), .metallic = 0.0f, .roughness = 0.5f};
  skin.emissive         = glm::vec3(2.0f, 1.0f, 0.5f);  // its colour (1, 0.5, 0.25) at a strength of 2
  skin.emissiveStrength = 2.0f;
  skin.emitsFrontOnly   = true;
  m.materials           = {cloth, skin};
  const std::string web = "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 3 1 1 2 0 0 0\n1 1 10\n0 90 180\n0\n100 50 0\n";
  auto profile = fv::io::parseIesProfile({reinterpret_cast<const std::byte*>(web.data()), web.size()}, "down.ies");
  EXPECT_TRUE(profile) << profile.error();
  using Type = fv::scene::Light::Type;
  m.lights = {{.light = {.type = Type::Point, .color = glm::vec3(1, 0.5f, 0.25f), .intensity = 20, .size = 0.1f}, .node = 1},
              {.light = {.type = Type::Spot, .intensity = 50, .innerCone = 0.2f, .outerCone = 0.5f}, .node = 0},
              {.light = {.type = Type::Point, .intensity = 300, .profile = std::make_shared<const fv::scene::LightProfile>(*profile)},
               .node = 1}};
  // the knee bent a quarter turn
  for(const fv::scene::Node& node : m.nodes)
    out.pose.push_back(node.local);
  out.pose[3] = glm::rotate(moved({0, 1, 0}), std::numbers::pi_v<float> / 2.0f, glm::vec3(0, 0, 1));
  EXPECT_EQ(m.firstProblem(), "");
  return out;
}

// Each material's triangles' corners in the world, by its name, as `scene` draws them
std::map<std::string, std::vector<glm::vec3>> cornersByMaterial(const fv::scene::RenderScene& scene) {
  std::map<std::string, std::vector<glm::vec3>> out;
  for(const auto& placement : scene.placements) {
    const auto& part = scene.parts[placement.part];
    auto&       into = out[scene.materials[part.material].name];
    for(const uint32_t i : part.indices)
      into.push_back(glm::vec3(placement.toWorld * glm::vec4(scene.vertices[part.vertices].positions[i], 1.0f)));
  }
  return out;
}

const Material* named(const Model& model, std::string_view name) {
  const auto found = std::ranges::find(model.materials, name, &Material::name);
  return found == model.materials.end() ? nullptr : &*found;
}

nlohmann::json jsonOf(const std::filesystem::path& glb) {
  std::ifstream     in(glb, std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  uint32_t          length = 0;
  std::memcpy(&length, bytes.data() + 12, sizeof(length));
  return nlohmann::json::parse(bytes.begin() + 20, bytes.begin() + 20 + length);
}

}  // namespace

TEST(GltfExport, ARoundTripDrawsTheSameTrianglesWithTheSameMaterialsLightsAndImages) {
  const auto       folder = testFolder("round_trip");
  const Scene      scene  = testScene();
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose, .toWorld = moved({2, 0, 0})};
  const auto written = exportGlb(std::span(&prop, 1), folder / "out.glb",
                                 fv::io::ExportCamera{.view = {.eye = {0, 1, 5}, .target = {0, 1, 0}}, .aspect = 1.5f});
  ASSERT_TRUE(written.ok()) << written.error;
  for(const std::string& note : written.notes)
    ADD_FAILURE() << "note: " << note;
  EXPECT_GT(written.bytes, 0u);
  EXPECT_EQ(written.stats.triangles, 4u);
  EXPECT_EQ(written.stats.materials, 2u);
  EXPECT_EQ(written.stats.images, 1u);
  EXPECT_EQ(written.stats.joints, 2u);
  EXPECT_EQ(written.stats.lights, 3u);

  const auto read = importGltf(folder / "out.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  for(const std::string& note : read.notes)
    ADD_FAILURE() << "import note: " << note;

  // drawn as the scene drew it: the same corners in the world, the bent knee's too
  fv::scene::RenderScene before, after;
  fv::scene::flatten(*scene.model, scene.pose, prop.toWorld, before);
  fv::scene::flatten(read.model, {}, glm::mat4(1.0f), after);
  const auto expected = cornersByMaterial(before), actual = cornersByMaterial(after);
  ASSERT_EQ(expected.size(), actual.size());
  for(const auto& [name, corners] : expected) {
    ASSERT_TRUE(actual.contains(name)) << name;
    ASSERT_EQ(actual.at(name).size(), corners.size()) << name;
    for(size_t i = 0; i < corners.size(); ++i)
      EXPECT_LT(glm::distance(actual.at(name)[i], corners[i]), 1e-5f) << name << " corner " << i;
  }

  // its skin goes with it: bending the knee back straightens the strip
  ASSERT_EQ(read.model.skins.size(), 1u);
  ASSERT_EQ(read.model.skins[0].joints.size(), 2u);
  const auto knee = std::ranges::find(read.model.nodes, "knee", &fv::scene::Node::name);
  ASSERT_NE(knee, read.model.nodes.end());
  fv::scene::NodePose straight;
  for(const auto& node : read.model.nodes)
    straight.push_back(node.local);
  straight[size_t(knee - read.model.nodes.begin())] = moved({0, 1, 0});
  fv::scene::RenderScene unbent;
  fv::scene::flatten(read.model, straight, glm::mat4(1.0f), unbent);
  const auto skin = cornersByMaterial(unbent).at("Skin");
  EXPECT_NEAR(skin[2].y, 2.5f, 1e-4f);  // the strip's top, straight up again, the prop 2 m along X
  EXPECT_NEAR(skin[2].x, 2.0f, 1e-4f);
  // the second vertex's two sets came in as one, its weights adding up to one
  const auto strip = std::ranges::find_if(read.model.vertices, [](const auto& v) { return v.skin.has_value(); });
  ASSERT_NE(strip, read.model.vertices.end());
  ASSERT_EQ(strip->influences.size(), 1u);
  EXPECT_FLOAT_EQ(strip->influences[0].weights[1][0] + strip->influences[0].weights[1][1], 1.0f);

  // the materials, as the importer reads them back
  const Material* cloth        = named(read.model, "Cloth");
  const Material* skinMaterial = named(read.model, "Skin");
  ASSERT_TRUE(cloth && skinMaterial);
  EXPECT_EQ(cloth->alpha, Material::Alpha::Mask);
  EXPECT_FLOAT_EQ(cloth->alphaCutoff, 0.3f);
  EXPECT_TRUE(cloth->film);
  EXPECT_TRUE(cloth->woven);
  EXPECT_EQ(cloth->baseColor, glm::vec4(0.8f, 0.7f, 0.6f, 1.0f));
  EXPECT_FLOAT_EQ(cloth->roughness, 0.6f);
  EXPECT_FLOAT_EQ(cloth->metallic, 0.0f);
  EXPECT_FLOAT_EQ(cloth->specular, 0.4f);
  EXPECT_EQ(cloth->specularColor, glm::vec3(1.0f, 0.9f, 0.8f));
  EXPECT_FLOAT_EQ(cloth->ior, 1.4f);
  EXPECT_FLOAT_EQ(cloth->specular2, 0.3f);
  EXPECT_FLOAT_EQ(cloth->specular2Roughness, 0.2f);
  EXPECT_FLOAT_EQ(cloth->normalScale, 0.7f);
  EXPECT_EQ(cloth->baseColorTexture.offset, glm::vec2(0.25f, 0.5f));
  EXPECT_EQ(cloth->baseColorTexture.scale, glm::vec2(2.0f, 3.0f));
  EXPECT_FLOAT_EQ(cloth->baseColorTexture.rotation, 0.5f);
  ASSERT_TRUE(cloth->baseColorTexture.image && cloth->normalTexture.image && cloth->specular2Texture.image);
  EXPECT_EQ(skinMaterial->emissive, glm::vec3(2.0f, 1.0f, 0.5f));
  EXPECT_FLOAT_EQ(skinMaterial->emissiveStrength, 2.0f);
  EXPECT_TRUE(skinMaterial->emitsFrontOnly);
  // its image's pixels, sRGB as they were
  const auto& image = *read.model.images[*cloth->baseColorTexture.image];
  ASSERT_EQ(image.width, 2u);
  ASSERT_EQ(image.height, 2u);
  const auto* pixel = reinterpret_cast<const uint8_t*>(image.levels[0].data());
  EXPECT_EQ(pixel[0], 255);
  EXPECT_EQ(pixel[1], 0);
  EXPECT_EQ(pixel[11], 128);  // the see-through pixel's alpha
  EXPECT_EQ(image.source, "checker.png");

  // the lights, each where it stood (the file lists them by its nodes' order), its size and its web
  using Type = fv::scene::Light::Type;
  ASSERT_EQ(after.lights.size(), before.lights.size());
  for(const auto& was : before.lights) {
    const auto is =
        std::ranges::find_if(after.lights, [&](const auto& l) { return l.light.intensity == was.light.intensity; });
    ASSERT_NE(is, after.lights.end()) << was.light.intensity;
    EXPECT_EQ(is->light.type, was.light.type);
    EXPECT_FLOAT_EQ(is->light.size, was.light.size);
    EXPECT_EQ(is->light.color, was.light.color);
    EXPECT_FLOAT_EQ(is->light.outerCone, was.light.outerCone);
    EXPECT_LT(glm::distance(is->position, was.position), 1e-5f) << was.light.intensity;
    EXPECT_LT(glm::distance(is->direction, was.direction), 1e-5f) << was.light.intensity;
    EXPECT_EQ(is->light.profile != nullptr, was.light.profile != nullptr);
    if(was.light.profile && is->light.profile)
      EXPECT_EQ(is->light.profile->samples, was.light.profile->samples);
  }
  EXPECT_TRUE(std::ranges::any_of(after.lights, [](const auto& l) { return l.light.type == Type::Spot; }));

  // what the importer doesn't read: the camera, and the extensions named
  const auto json = jsonOf(folder / "out.glb");
  ASSERT_EQ(json["cameras"].size(), 1u);
  EXPECT_NEAR(json["cameras"][0]["perspective"]["aspectRatio"].get<float>(), 1.5f, 1e-6f);
  const auto used = json["extensionsUsed"].get<std::vector<std::string>>();
  for(const char* extension : {"KHR_lights_punctual", "EXT_lights_ies", "KHR_materials_specular", "KHR_materials_ior",
                               "KHR_materials_emissive_strength", "KHR_texture_transform", "FV_materials_specular2"})
    EXPECT_NE(std::ranges::find(used, extension), used.end()) << extension;
}

TEST(GltfExport, ItsStatsCountWhatItWouldWrite) {
  const Scene      scene = testScene();
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose};
  const auto       stats = fv::io::exportStats(std::span(&prop, 1));
  EXPECT_EQ(stats.props, 1u);
  EXPECT_EQ(stats.meshes, 2u);
  EXPECT_EQ(stats.triangles, 4u);
  EXPECT_EQ(stats.materials, 2u);
  EXPECT_EQ(stats.images, 1u);
  EXPECT_EQ(stats.joints, 2u);
  EXPECT_EQ(stats.lights, 3u);
}

TEST(GltfExport, ASubdivisionSurfaceIsWrittenRefinedItsVerticesWeightedAsItsCages) {
  const auto folder = testFolder("subdivision");
  Scene      scene  = testScene();
  Model&     m      = *scene.model;
  // the strip refined once: its four corners as they are, and a fifth halfway up its left edge, which
  // the hip and the knee move half each
  auto subdivision       = std::make_shared<fv::scene::Subdivision>();
  subdivision->cageCount = 4;
  subdivision->levels = {{.rowStart = {0, 1, 2, 3, 4, 6}, .column = {0, 1, 2, 3, 0, 2}, .weight = {1, 1, 1, 1, 0.5f, 0.5f}}};
  subdivision->quads        = {{0, 1, 3, 2}};
  subdivision->vertexOf     = {0, 1, 2, 3, 4};
  m.vertices[1].subdivision = subdivision;
  m.vertices[1].influences  = {{.joints  = {{0, 0, 0, 0}, {0, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}},
                                .weights = {{1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}}}};
  m.parts[1].indices        = {0, 1, 4, 1, 3, 4, 4, 3, 2};
  ASSERT_EQ(m.firstProblem(), "");
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose};
  const auto       written = exportGlb(std::span(&prop, 1), folder / "out.glb");
  ASSERT_TRUE(written.ok()) << written.error;
  const auto read = importGltf(folder / "out.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  const auto set = std::ranges::find_if(read.model.vertices, [](const auto& v) { return v.skin.has_value(); });
  ASSERT_NE(set, read.model.vertices.end());
  ASSERT_EQ(set->vertices.positions.size(), 5u);
  // the fifth vertex: half the hip's, half the knee's
  ASSERT_FALSE(set->influences.empty());
  const auto& w = set->influences[0];
  EXPECT_FLOAT_EQ(w.weights[4][0], 0.5f);
  EXPECT_FLOAT_EQ(w.weights[4][1], 0.5f);
  EXPECT_NE(w.joints[4][0], w.joints[4][1]);
  // refined at rest: halfway up its left edge, unbent
  EXPECT_LT(glm::distance(set->vertices.positions[4], glm::vec3(0.0f, 1.75f, 0.0f)), 1e-5f);
  // posed by its skin, its cage's corners stand where the scene drew them (the refined vertex between
  // two bones bends with both, where the scene refines the bent cage: near it, not on it)
  fv::scene::RenderScene before, after;
  fv::scene::flatten(m, scene.pose, glm::mat4(1.0f), before);
  fv::scene::flatten(read.model, {}, glm::mat4(1.0f), after);
  const auto drawn = cornersByMaterial(before).at("Skin"), actual = cornersByMaterial(after).at("Skin");
  ASSERT_EQ(drawn.size(), actual.size());
  for(size_t i = 0; i < drawn.size(); ++i)
    if(m.parts[1].indices[i] != 4)
      EXPECT_LT(glm::distance(actual[i], drawn[i]), 1e-5f) << i;
}

TEST(GltfExport, ASkinsBindPoseIsItsModelsRestItsJointsPosedAsDrawn) {
  const auto       folder = testFolder("rest_bind");
  const Scene      scene  = testScene();
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose, .toWorld = moved({2, 0, 0})};
  const auto       written = exportGlb(std::span(&prop, 1), folder / "out.glb");
  ASSERT_TRUE(written.ok()) << written.error;
  const auto read = importGltf(folder / "out.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  ASSERT_EQ(read.model.skins.size(), 1u);
  // each joint's inverse bind undoes where it stands at rest: the hip at (2, 1, 0), the knee a metre up
  const auto& binds = read.model.skins[0].inverseBinds;
  ASSERT_EQ(binds.size(), 2u);
  EXPECT_LT(glm::distance(glm::vec3(glm::inverse(binds[0])[3]), glm::vec3(2, 1, 0)), 1e-5f);
  EXPECT_LT(glm::distance(glm::vec3(glm::inverse(binds[1])[3]), glm::vec3(2, 2, 0)), 1e-5f);
  // the skinned vertices are the strip at rest: straight up
  const auto strip = std::ranges::find_if(read.model.vertices, [](const auto& v) { return v.skin.has_value(); });
  ASSERT_NE(strip, read.model.vertices.end());
  EXPECT_LT(glm::distance(strip->vertices.positions[2], glm::vec3(2, 2.5f, 0)), 1e-5f);
  // and the knee's node is bent as drawn
  const auto knee = std::ranges::find(read.model.nodes, "knee", &fv::scene::Node::name);
  ASSERT_NE(knee, read.model.nodes.end());
  EXPECT_LT(glm::distance(glm::vec3(knee->local[0]), glm::vec3(scene.pose[3][0])), 1e-5f);
}

TEST(GltfExport, AHiddenPropGoesInHiddenAndOneNeverReadIsSaid) {
  const auto                    folder  = testFolder("hidden");
  const Scene                   scene   = testScene();
  const std::vector<ExportProp> props   = {{.name = "Shown", .model = scene.model, .pose = scene.pose},
                                           {.name = "Hidden", .model = scene.model, .pose = scene.pose, .hidden = true},
                                           {.name = "Unread", .hidden = true}};
  const auto                    written = exportGlb(props, folder / "out.glb");
  ASSERT_TRUE(written.ok()) << written.error;
  ASSERT_EQ(written.notes.size(), 1u);
  EXPECT_NE(written.notes[0].find("Unread"), std::string::npos);
  const auto json = jsonOf(folder / "out.glb");
  const auto used = json["extensionsUsed"].get<std::vector<std::string>>();
  EXPECT_NE(std::ranges::find(used, "KHR_node_visibility"), used.end());
  // the hidden prop's node and its skinned mesh's, hidden; the shown one's not
  std::vector<std::string> hidden;
  for(const auto& node : json["nodes"])
    if(node.contains("extensions") && node["extensions"].contains("KHR_node_visibility"))
      hidden.push_back(node["name"].get<std::string>());
  EXPECT_EQ(hidden, (std::vector<std::string>{"Hidden", "Hidden (skinned)"}));
  // read back, the hidden one isn't drawn
  const auto read = importGltf(folder / "out.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  fv::scene::RenderScene drawn;
  fv::scene::flatten(read.model, {}, glm::mat4(1.0f), drawn);
  EXPECT_EQ(cornersByMaterial(drawn).at("Skin").size(), 6u);  // one strip's two triangles
}

TEST(GltfExport, AnImageOfBlocksIsDecodedIntoItsPng) {
  const auto folder = testFolder("blocks");
  Scene      scene  = testScene();
  // one BC1 block, its first colour pure red (5:6:5's 0xF800) over its second, blue: every texel the first
  const uint8_t    red[] = {0x00, 0xF8, 0x1F, 0x00, 0, 0, 0, 0};
  fv::scene::Image block{.format = VK_FORMAT_BC1_RGB_SRGB_BLOCK, .width = 4, .height = 4};
  block.levels.emplace_back(reinterpret_cast<const std::byte*>(red), reinterpret_cast<const std::byte*>(red) + sizeof(red));
  block.source        = "packed.ktx2";
  scene.model->images = {std::make_shared<const fv::scene::Image>(std::move(block))};
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose};
  const auto       written = exportGlb(std::span(&prop, 1), folder / "out.glb");
  ASSERT_TRUE(written.ok()) << written.error;
  EXPECT_TRUE(written.notes.empty());
  const auto read = importGltf(folder / "out.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  const Material* cloth = named(read.model, "Cloth");
  ASSERT_TRUE(cloth && cloth->baseColorTexture.image);
  const auto& image = *read.model.images[*cloth->baseColorTexture.image];
  ASSERT_EQ(image.width, 4u);
  const auto* pixel = reinterpret_cast<const uint8_t*>(image.levels[0].data());
  EXPECT_EQ(pixel[0], 255);
  EXPECT_EQ(pixel[1], 0);
  EXPECT_EQ(pixel[2], 0);
}

TEST(GltfExport, AnImageOfFloatsIsLeftOutAndSaid) {
  const auto       folder = testFolder("floats");
  Scene            scene  = testScene();
  fv::scene::Image floats{.format = VK_FORMAT_R16G16B16A16_SFLOAT, .width = 1, .height = 1};
  floats.levels.emplace_back(8, std::byte{0});
  floats.source       = "light.exr";
  scene.model->images = {std::make_shared<const fv::scene::Image>(std::move(floats))};
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose};
  const auto       written = exportGlb(std::span(&prop, 1), folder / "out.glb");
  ASSERT_TRUE(written.ok()) << written.error;
  ASSERT_EQ(written.notes.size(), 1u);
  EXPECT_NE(written.notes[0].find("light.exr"), std::string::npos);
  const auto read = importGltf(folder / "out.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  EXPECT_FALSE(named(read.model, "Cloth")->baseColorTexture.image);
}

TEST(GltfExport, ItTakesTheOldFilesPlaceOnlyOnceWrittenWhole) {
  const auto       folder = testFolder("in_place");
  const Scene      scene  = testScene();
  const ExportProp prop{.name = "Prop", .model = scene.model, .pose = scene.pose};
  std::ofstream(folder / "out.glb") << "the file before";
  ASSERT_TRUE(exportGlb(std::span(&prop, 1), folder / "out.glb").ok());
  EXPECT_GT(std::filesystem::file_size(folder / "out.glb"), 100u);
  EXPECT_FALSE(std::filesystem::exists(folder / "out.glb.partial"));
  // where it can't take the place (a folder stands there), what stands there stays, and nothing is left
  std::filesystem::create_directories(folder / "taken.glb");
  const auto failed = exportGlb(std::span(&prop, 1), folder / "taken.glb");
  EXPECT_FALSE(failed.ok());
  EXPECT_TRUE(std::filesystem::is_directory(folder / "taken.glb"));
  EXPECT_FALSE(std::filesystem::exists(folder / "taken.glb.partial"));
}

TEST(GltfExport, AStoppedExportThrowsAndWritesNothing) {
  const auto       folder = testFolder("stopped");
  const Scene      scene  = testScene();
  const ExportProp prop{.name = "Prop", .model = scene.model};
  std::stop_source stop;
  stop.request_stop();
  EXPECT_THROW((void)exportGlb(std::span(&prop, 1), folder / "out.glb", std::nullopt, stop.get_token()), fv::core::Cancelled);
  EXPECT_FALSE(std::filesystem::exists(folder / "out.glb"));
}
