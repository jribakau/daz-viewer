#include "engine/daz/figure.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/image_write.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>

using fv::daz::AssetRequest;
using fv::daz::AssetStore;
using fv::daz::Library;
using fv::daz::Surface;
using fv::scene::EditValue;
using fv::scene::MaterialChoices;
using fv::scene::MaterialEdits;
namespace edit = fv::scene::edit;

namespace {
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_restyle";
  std::filesystem::create_directories(path / "data");
  return path;
}
void write(const std::string& file, const std::string& text) {
  const std::filesystem::path path = library() / file;
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}
// A small PNG of one colour, `rgb`, at `file` in the library
void writePng(const std::string& file, uint32_t rgb) {
  constexpr uint32_t kSide = 4;
  fv::io::Rgb8Image  image{.width = kSide, .height = kSide};
  for(uint32_t i = 0; i < kSide * kSide; ++i)
    for(const int shift : {16, 8, 0})
      image.pixels.push_back(uint8_t(rgb >> shift));
  const auto encoded = fv::io::encodeImage(image, fv::io::ImageFileFormat::Png);
  ASSERT_TRUE(encoded.ok()) << encoded.error;
  std::filesystem::create_directories((library() / file).parent_path());
  ASSERT_TRUE(fv::io::writeImageFile(library() / file, encoded.bytes).empty());
}

// A preset setting the diffuse colour of each of `targets` ("Eyes#materials/Eye Left") to `rgb`
std::string colourPreset(std::initializer_list<std::string> targets, const std::string& rgb) {
  std::string animations;
  for(const std::string& target : targets)
    animations +=
        std::format(R"({}{{"url": "{}:?diffuse/value", "keys": [[0, {}]]}})", animations.empty() ? "" : ", ", target, rgb);
  return std::format(R"({{"scene": {{"animations": [{}]}}}})", animations);
}

// A surface as a scene's material leaves it: an Iray Uber one, its diffuse red
Surface surface(uint32_t item, std::string node, std::string group) {
  static const std::string text = R"({"material": {"diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color",
      "value": [1, 0, 0]}}, "extra": [{"type": "studio/material/uber_iray"}]}})";
  static const auto        material =
      *fv::daz::DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/scene.duf");
  Surface out{.item = item, .node = std::move(node), .group = std::move(group), .shader = "studio/material/uber_iray"};
  out.channels.take(material->root().at_key("material").value_unsafe(), *material);
  return out;
}

glm::vec3 diffuse(const Surface& surface) {
  return surface.channels.color("Diffuse Color").value_or(glm::vec3(-1));
}

// The content folder FV_DAZ_LIBRARY names; none without it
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

TEST(DazRestyle, TheChoicesGoOnInTheirOrderEachOnItsOwnSurfaces) {
  write("data/all blue.duf",
        colourPreset({"name://@selection#materials/Body", "name://@selection#materials/Lips", "Eyes#materials/Eye Left"}, "[0, 0, 1]"));
  write("data/hazel.duf", colourPreset({"Eyes#materials/Eye Left", "name://@selection#materials/Body"}, "[0, 1, 0]"));
  write("data/gloss.duf", colourPreset({"name://@selection#materials/Lips"}, "[1, 1, 1]"));
  write("data/gold.duf", R"({"scene": {"materials": [{"id": "x", "extra": [{"type": "studio/material/uber_iray"}]}],
    "animations": [{"url": "name://@selection#materials:?diffuse/value", "keys": [[0, [1, 0.8, 0.2]]]}]}})");
  AssetStore           store(Library({library()}));
  std::vector<Surface> own = {surface(0, "Genesis9", "Body"), surface(0, "Genesis9", "Lips"),
                              surface(1, "Eyes", "Eye Left"), surface(2, "Shirt", "Collar")};
  own[3].shader            = "PBRSkin";  // not the shader preset's: it goes on all the same

  MaterialChoices choices{.presets = {"data/all blue.duf"}, .eyes = "data/hazel.duf", .presetsOver = {"data/gloss.duf"}};
  choices.shaders.emplace_back("Collar", MaterialChoices::Shader{.rel = "data/gold.duf"});
  std::vector<MaterialEdits> edits(own.size());
  ASSERT_TRUE(edits[3].set(edit::kBaseMap, EditValue(std::string("/Runtime/Textures/My%20Print.png"))).empty());
  std::vector<Surface> surfaces = own;
  const auto           notes    = fv::daz::applyChoices(store, surfaces, choices, edits);
  EXPECT_TRUE(notes.empty()) << notes[0];
  EXPECT_EQ(diffuse(surfaces[0]), glm::vec3(0, 0, 1));  // the eyes chosen set the body too: not here
  EXPECT_EQ(diffuse(surfaces[1]), glm::vec3(1, 1, 1));  // laid over them
  EXPECT_EQ(diffuse(surfaces[2]), glm::vec3(0, 1, 0));
  EXPECT_EQ(diffuse(surfaces[3]), glm::vec3(1, 0.8f, 0.2f));
  EXPECT_EQ(surfaces[3].channels.image("Diffuse Color"), "Runtime/Textures/My Print.png");

  // the character's own eyes: as she came, not as the presets before them left them
  choices.eyes = "";
  surfaces     = own;
  fv::daz::applyChoices(store, surfaces, choices, {});
  EXPECT_EQ(diffuse(surfaces[2]), glm::vec3(1, 0, 0));
  EXPECT_FALSE(surfaces[3].channels.image("Diffuse Color"));

  // a preset that isn't there, or lands on none of them, is a note
  choices = {.presets = {"data/gone.duf", "data/gloss.duf"}};
  surfaces.erase(surfaces.begin() + 1);
  EXPECT_EQ(fv::daz::applyChoices(store, surfaces, choices, {}).size(), 2u);
}

TEST(DazRestyle, AFiguresMaterialsAreMadeAgainAsItsLoadMadeThemItsImagesDecodedOnce) {
  write("data/figure.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Skin", "Nails"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]},
      "default_uv_set": "/data/figure.dsf#uvs"}],
    "uv_set_library": [{"id": "uvs", "uvs": {"count": 6, "values": [[0, 0], [0.5, 0], [1, 0], [0, 1], [0.5, 1], [1, 1]]},
      "polygon_vertex_indices": []}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/figure.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1], "image_file": "/Runtime/Textures/skin.png"}}}]}})");
  write("data/nails red.duf", colourPreset({"name://@selection#materials/Nails"}, "[1, 0, 0]"));
  writePng("Runtime/Textures/skin.png", 0x804020);
  writePng("Runtime/Textures/print.png", 0x2040ff);
  AssetStore            store(Library({library()}));
  const MaterialChoices choices{.presets = {"data/nails red.duf"}};
  const auto            loaded = fv::daz::loadAsset(store, {.asset = "data/figure.duf", .choices = choices});
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->materials);
  const fv::scene::Model& model = loaded->model;
  ASSERT_EQ(model.materials.size(), 2u);
  ASSERT_EQ(model.surfaces.size(), 2u);
  EXPECT_EQ(model.surfaces[0].maps.base, "Runtime/Textures/skin.png");
  EXPECT_EQ(glm::vec3(model.materials[1].baseColor), glm::vec3(1, 0, 0));
  ASSERT_TRUE(model.materials[0].baseColorTexture.image);
  EXPECT_EQ(model.images[*model.materials[0].baseColorTexture.image]->source, "Runtime/Textures/skin.png");

  // the same choices make the same materials, the load's image shared, nothing decoded
  fv::daz::Restyled again = fv::daz::restyle(store, *loaded->materials, choices, {});
  EXPECT_TRUE(again.notes.empty()) << again.notes[0];
  EXPECT_EQ(again.decoded, 0u);
  ASSERT_EQ(again.materials.materials.size(), 2u);
  EXPECT_EQ(again.materials.materials[1].baseColor, model.materials[1].baseColor);
  EXPECT_EQ(again.materials.images[*again.materials.materials[0].baseColorTexture.image],
            model.images[*model.materials[0].baseColorTexture.image]);
  EXPECT_EQ(again.materials.surfaces, model.surfaces);

  // without the preset, the nails as they came; a map swapped is decoded once, then kept
  std::vector<MaterialEdits> edits(2);
  ASSERT_TRUE(edits[0].set(edit::kBaseMap, EditValue(std::string("/Runtime/Textures/print.png"))).empty());
  const fv::daz::Restyled plain = fv::daz::restyle(store, *loaded->materials, {}, edits);
  EXPECT_EQ(glm::vec3(plain.materials.materials[1].baseColor), glm::vec3(1));
  EXPECT_EQ(plain.decoded, 1u);
  EXPECT_EQ(plain.materials.surfaces[0].maps.base, "Runtime/Textures/print.png");
  EXPECT_EQ(fv::daz::restyle(store, *loaded->materials, {}, edits).decoded, 0u);
}

// With FV_DAZ_LIBRARY naming a content folder: Leyla 9's eyes swapped for a preset's, her materials made
// again without reading her again, and how long it takes
TEST(DazRestyle, HerEyesAreSwappedWithoutReadingHerAgain) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore store(Library({*root}));
  const AssetRequest request{.asset = "People/Genesis 9/Characters/Leyla 9.duf",
                             .worn = {{.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf"},
                                      {.asset = "data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf"}}};
  const auto loaded = fv::daz::loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  const fv::scene::Model& model = loaded->model;

  const MaterialChoices   eyes{.eyes = "People/Genesis 9/Materials/TwiztedMetal/Prism Eyes/Blue/PE Blue Baby.duf"};
  const fv::daz::Restyled first = fv::daz::restyle(store, *loaded->materials, eyes, {});
  const fv::daz::Restyled again = fv::daz::restyle(store, *loaded->materials, eyes, {});
  std::printf("Leyla 9's eyes swapped: %.0f ms, %zu images decoded; again %.0f ms; %zu materials\n", first.ms,
              first.decoded, again.ms, model.materials.size());
  for(const std::string& note : first.notes)
    std::printf("  note: %s\n", note.c_str());
  ASSERT_EQ(first.materials.materials.size(), model.materials.size());
  EXPECT_GT(first.decoded, 0u);
  EXPECT_EQ(again.decoded, 0u);
  // her eyes read other maps; her face reads the one she was read with
  size_t changedEyes = 0;
  for(size_t m = 0; m < model.materials.size(); ++m) {
    const auto& name   = model.materials[m].name;
    const auto  before = model.materials[m].baseColorTexture.image;
    const auto  after  = first.materials.materials[m].baseColorTexture.image;
    if(!before || !after)
      continue;
    const bool same = model.images[*before] == first.materials.images[*after];
    if(name == "Eye Left" || name == "Eye Right")
      changedEyes += same ? 0 : 1;
    if(name == "Head")
      EXPECT_TRUE(same) << name;
  }
  EXPECT_EQ(changedEyes, 2u);

  // what a value edited costs her on the CPU: her materials copied, each with its edits laid over (the
  // document's new version: her geometry and images are shared, not copied)
  constexpr int              kEdits = 1000;
  std::vector<MaterialEdits> edits(model.materials.size());
  for(MaterialEdits& e : edits)
    ASSERT_TRUE(e.set(edit::kRoughness, EditValue(0.3f)).empty());
  const auto started = std::chrono::steady_clock::now();
  float      sum     = 0.0f;
  for(int i = 0; i < kEdits; ++i) {
    std::vector<fv::scene::Material> materials = first.materials.materials;
    for(size_t m = 0; m < materials.size(); ++m)
      fv::scene::applyEdits(materials[m], edits[m]);
    sum += materials[0].roughness;
  }
  const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count() / kEdits;
  std::printf("an edit's new materials: %.1f us for her %zu\n", us, model.materials.size());
  EXPECT_NEAR(sum, 0.3f * kEdits, 0.01f);
}

TEST(DazRestyle, AnImageNoMaterialsHoldAnyMoreIsLetGoAndEachSurfaceSaysWhatSetIt) {
  write("data/plain.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Skin", "Nails"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]},
      "default_uv_set": "/data/plain.dsf#uvs"}],
    "uv_set_library": [{"id": "uvs", "uvs": {"count": 6, "values": [[0, 0], [0.5, 0], [1, 0], [0, 1], [0.5, 1], [1, 1]]},
      "polygon_vertex_indices": []}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/plain.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/plain.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/plain.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1]}},
      "extra": [{"type": "studio_material_channels", "channels": [{"channel": {"id": "Translucency Color", "type": "color",
        "value": [1, 1, 1], "image_file": "/Runtime/Textures/sss.png"}}]}]}]}})");
  write("data/nails blue.duf", colourPreset({"name://@selection#materials/Nails"}, "[0, 0, 1]"));
  writePng("Runtime/Textures/sss.png", 0xff8080);
  writePng("Runtime/Textures/tried.png", 0x20ff20);
  AssetStore store(Library({library()}));
  const auto loaded = fv::daz::loadAsset(store, {.asset = "data/plain.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  // every map its channels read is listed, not only those the tab swaps
  ASSERT_EQ(loaded->model.surfaces[0].textures.size(), 1u);
  EXPECT_EQ(loaded->model.surfaces[0].textures[0].path, "Runtime/Textures/sss.png");

  // a map tried, then taken off: once no materials hold it, the source doesn't either
  std::vector<MaterialEdits> edits(2);
  ASSERT_TRUE(edits[0].set(edit::kBaseMap, EditValue(std::string("/Runtime/Textures/tried.png"))).empty());
  {
    const fv::daz::Restyled tried = fv::daz::restyle(store, *loaded->materials, {}, edits);
    EXPECT_EQ(tried.decoded, 1u);
    EXPECT_EQ(loaded->materials->imageCount(), 1u);
    EXPECT_EQ(fv::daz::restyle(store, *loaded->materials, {}, edits).decoded, 0u);  // held by `tried`
  }
  EXPECT_EQ(loaded->materials->imageCount(), 0u);
  EXPECT_EQ(fv::daz::restyle(store, *loaded->materials, {}, edits).decoded, 1u);  // decoded again

  // what set each surface last: the preset on the nails; the skin as it came
  const fv::daz::Restyled blue = fv::daz::restyle(store, *loaded->materials, {.presets = {"data/nails blue.duf"}}, {});
  EXPECT_EQ(blue.materials.surfaces[1].preset, "data/nails blue.duf");
  EXPECT_TRUE(blue.materials.surfaces[0].preset.empty());

  // what it couldn't make is told once: a preset that isn't there, the first time it is chosen
  const MaterialChoices gone{.presets = {"data/gone.duf"}};
  EXPECT_EQ(fv::daz::restyle(store, *loaded->materials, gone, {}).unheard.size(), 1u);
  const fv::daz::Restyled again = fv::daz::restyle(store, *loaded->materials, gone, {});
  EXPECT_EQ(again.notes.size(), 1u);
  EXPECT_TRUE(again.unheard.empty());
}

TEST(DazRestyle, AShaderPresetThisRendererCantShowIsToldApart) {
  const auto kindOf = [](const std::string& text) {
    const auto file = fv::daz::DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/shader.duf");
    return file ? fv::daz::shaderPresetOf(**file) : fv::daz::ShaderPreset::None;
  };
  using fv::daz::ShaderPreset;
  // a product's bare shader: its material alone, nothing set
  EXPECT_EQ(kindOf(R"({"scene": {"materials": [{"url": "#Default", "extra": [{"type": "studio/material/uber_iray"}]}]}})"),
            ShaderPreset::NoValues);
  // a 3Delight brick's, with values: a shader of its own
  EXPECT_EQ(kindOf(R"({"scene": {"materials": [{"url": "/data/AoA/AoA_Subsurface.dsf#AoA_Subsurface",
      "extra": [{"type": "studio/material/daz_brick"}]}],
      "animations": [{"url": "name://@selection#materials:?diffuse/value", "keys": [[0, [1, 0, 0]]]}]}})"),
            ShaderPreset::OtherShader);
  // Iray Uber's, a value or two: an option; PBRSkin's brick is drawn
  EXPECT_EQ(kindOf(R"({"scene": {"materials": [{"extra": [{"type": "studio/material/uber_iray"}]}],
      "animations": [{"url": "name://@selection#materials:?diffuse/value", "keys": [[0, [1, 0, 0]]]}]}})"),
            ShaderPreset::Option);
  EXPECT_EQ(kindOf(R"({"scene": {"materials": [{"url": "/data/Daz 3D/PBRSkin.dsf#PBRSkin", "extra": [{"type": "studio/material/daz_brick"}]}],
      "animations": [{"url": "name://@selection#materials:?diffuse/value", "keys": [[0, [1, 0, 0]]]}]}})"),
            ShaderPreset::Option);
  // one that names its surfaces isn't a shader preset
  EXPECT_EQ(kindOf(colourPreset({"name://@selection#materials/Body"}, "[0, 0, 1]")), ShaderPreset::None);
  // a whole one: kWholeMaterial values or more
  std::string animations;
  for(size_t i = 0; i < fv::daz::kWholeMaterial; ++i)
    animations +=
        std::format(R"({}{{"url": "name://@selection#materials:?Channel {}/value", "keys": [[0, 1]]}})", i ? ", " : "", i);
  EXPECT_EQ(kindOf(std::format(R"({{"scene": {{"materials": [{{"extra": [{{"type": "studio/material/uber_iray"}}]}}], "animations": [{}]}}}})",
                               animations)),
            ShaderPreset::Whole);
}

// The old app's tint (texcache.rs's recolour): an image's mean moved to the colour, its detail kept, by
// the strength; its alpha as it was
TEST(DazRestyle, ATintMovesAnImagesMeanToItsColourKeepingItsDetail) {
  // a dark and a light grey texel, half opaque and opaque
  fv::scene::Image image{.format = fv::io::rgba8Format(true), .width = 2, .height = 1};
  image.levels.push_back({std::byte{60}, std::byte{60}, std::byte{60}, std::byte{128}, std::byte{180}, std::byte{180},
                          std::byte{180}, std::byte{255}});
  const fv::scene::Image  grey = image;
  const fv::daz::Recolour red{.color = {0.6f, 0.05f, 0.05f}, .strength = 1.0f};
  fv::daz::recolourImage(image, red, true);
  const auto& texels = image.levels[0];
  // each red now, the light one still lighter than the dark one, the alpha as it was
  for(const size_t t : {size_t(0), size_t(4)})
    EXPECT_GT(uint8_t(texels[t]), uint8_t(texels[t + 1]) + 40) << t;
  EXPECT_GT(uint8_t(texels[4]), uint8_t(texels[0]));
  EXPECT_EQ(texels[3], std::byte{128});
  EXPECT_EQ(texels[7], std::byte{255});
  // none of it: as it was
  fv::scene::Image none = grey;
  fv::daz::recolourImage(none, {.color = red.color, .strength = 0.0f}, true);
  EXPECT_EQ(none.levels, grey.levels);
  // a hair's colours root to tip: their mean moved to it, the root still darker than the tip
  fv::scene::Image gradient = fv::daz::hairImage({.root = glm::vec3(0.05f), .tip = glm::vec3(0.4f)}, red);
  const auto&      strand   = gradient.levels[0];
  const size_t     tip      = strand.size() - 4;  // its last texel's red
  EXPECT_GT(uint8_t(strand[tip]), uint8_t(strand[0]));
  EXPECT_GT(uint8_t(strand[tip]), uint8_t(strand[tip + 1]));
  // a flat colour goes to it
  EXPECT_EQ(fv::daz::recolourFlat(glm::vec3(1.0f), {.color = glm::vec3(0.0f), .strength = 0.25f}), glm::vec3(0.75f));
}

TEST(DazRestyle, ATintIsBakedIntoItsSurfacesMapAsItsMaterialsAreMade) {
  write("data/tinted.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Skin", "Nails"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]},
      "default_uv_set": "/data/tinted.dsf#uvs"}],
    "uv_set_library": [{"id": "uvs", "uvs": {"count": 6, "values": [[0, 0], [0.5, 0], [1, 0], [0, 1], [0.5, 1], [1, 1]]},
      "polygon_vertex_indices": []}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/tinted.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/tinted.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/tinted.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1], "image_file": "/Runtime/Textures/grey.png"}}}]}})");
  writePng("Runtime/Textures/grey.png", 0x808080);
  AssetStore store(Library({library()}));
  const auto loaded = fv::daz::loadAsset(store, {.asset = "data/tinted.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  std::vector<MaterialEdits> edits(2);
  for(MaterialEdits& e : edits)
    ASSERT_TRUE(e.set(edit::kRecolor, EditValue(glm::vec3(0.5f, 0.0f, 0.0f))).empty());
  ASSERT_TRUE(edits[1].set(edit::kRecolorStrength, EditValue(0.5f)).empty());
  // the skin's map baked red, decoded for it; the nails (no map) half way to red
  const fv::daz::Restyled tinted = fv::daz::restyle(store, *loaded->materials, {}, edits);
  EXPECT_TRUE(tinted.notes.empty()) << tinted.notes[0];
  EXPECT_EQ(tinted.decoded, 1u);
  const auto& skin = tinted.materials.materials[0];
  ASSERT_TRUE(skin.baseColorTexture.image);
  const auto& texel = tinted.materials.images[*skin.baseColorTexture.image]->levels[0];
  EXPECT_GT(uint8_t(texel[0]), uint8_t(texel[1]) + 40);
  EXPECT_NEAR(tinted.materials.materials[1].baseColor.x, 0.75f, 1e-5f);
  EXPECT_NEAR(tinted.materials.materials[1].baseColor.y, 0.5f, 1e-5f);
  // made again with the same tint: the baked image kept, nothing decoded
  EXPECT_EQ(fv::daz::restyle(store, *loaded->materials, {}, edits).decoded, 0u);
  // a scene file's tint is baked as the figure loads
  const auto file = fv::daz::loadAsset(store, {.asset = "data/tinted.duf", .edits = {{"Skin", edits[0]}}});
  ASSERT_TRUE(file) << file.error();
  const auto& loadedSkin = file->model.materials[0];
  ASSERT_TRUE(loadedSkin.baseColorTexture.image);
  const auto& loadedTexel = file->model.images[*loadedSkin.baseColorTexture.image]->levels[0];
  EXPECT_GT(uint8_t(loadedTexel[0]), uint8_t(loadedTexel[1]) + 40);
}
