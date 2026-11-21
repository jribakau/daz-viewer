#include "engine/daz/preset.hpp"
#include "engine/daz/script_preset.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using fv::daz::AssetStore;
using fv::daz::Library;
using fv::daz::Surface;

namespace {
// A script material preset as DAZ Studio's saver wrote them: two surfaces sharing a case, a property
// set through a name (left out), an option by its text, a number with no map (its map taken off)
constexpr char kScript[] = R"(// DAZ Studio version 4.9.4.122 filetype Materials Preset
var g_oPresetHelper = new DzPresetHelper();
function DzMaterialPreset() {}
DzMaterialPreset.prototype.setMaterialProperties = function( oMaterial, oShape ){
	var sName = oMaterial.name;
	switch( sName ){
		/* the dials */
		case "Gauges":
		case "Glass":
			g_oPresetHelper.setColorProperty( "Diffuse Color", [ 255, 0, 0 ], "/Runtime/Textures/My Shop/gauge.jpg" );
			g_oPresetHelper.setNumericPropertyWithAttributes( "Glossy Roughness", true, 0, 1, [ 0.3 ] );
			g_oPresetHelper.setNumericProperty( "Luminance Units", [ "lm" ] );
			g_oPresetHelper.setNumericProperty( "Bump Strength", [ 0.5 ] );
			break;
		case "Body":
			g_oPresetHelper.setColorProperty( "Diffuse Color", [ 0, 0, 255 ], sSomeMap );
			g_oPresetHelper.setNumericProperty( "Glossy Weight", [ 1 ] );
			break;
	}
};
)";

std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_script_preset";
  std::filesystem::create_directories(path / "Materials");
  return path;
}

// A surface as a scene's material leaves it: its diffuse white, with a map, and a bump map
Surface surface(std::string group) {
  static const std::string text = R"({"material": {"diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color",
      "value": [1, 1, 1], "image_file": "/Runtime/Textures/old.jpg"}}, "extra": [{"type": "studio_material_channels", "channels": [
      {"channel": {"id": "Bump Strength", "value": 1, "image_file": "/Runtime/Textures/bump.jpg"}},
      {"channel": {"id": "Glossy Weight", "value": 0, "image_file": "/Runtime/Textures/gloss.jpg"}}]}]}})";
  static const auto        material =
      *fv::daz::DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/scene.duf");
  Surface out{.node = "Car", .group = std::move(group), .shader = "studio/material/uber_iray"};
  out.channels.take(material->root().at_key("material").value_unsafe(), *material);
  return out;
}
}  // namespace

TEST(DazScriptPreset, AScriptMaterialPresetIsReadAsTheDufItStandsFor) {
  EXPECT_TRUE(fv::daz::isScriptMaterialsPreset(kScript));
  EXPECT_FALSE(fv::daz::isScriptMaterialsPreset("// DAZ Studio version 4.9 filetype Pose Preset\n"));
  EXPECT_FALSE(fv::daz::scriptMaterialsPreset(R"({"asset_info": {}})"));

  // read from the library as any preset is
  std::ofstream(library() / "Materials" / "Car Red.dsa", std::ios::binary) << kScript;
  AssetStore store(Library({library()}));
  const auto preset = store.file("Materials/Car Red.dsa");
  ASSERT_TRUE(preset) << preset.error();

  std::vector<Surface>        surfaces = {surface("Gauges"), surface("Glass"), surface("Body"), surface("Seat")};
  const fv::daz::PresetResult result   = fv::daz::applyPreset(store, **preset, surfaces, 0);
  EXPECT_EQ(result.surfaces, (std::vector<size_t>{0, 1, 2}));
  for(const size_t i : {0u, 1u}) {
    const auto& channels = surfaces[i].channels;
    EXPECT_EQ(channels.color("Diffuse Color"), glm::vec3(1, 0, 0));  // 0-255
    EXPECT_EQ(channels.image("Diffuse Color"), "Runtime/Textures/My Shop/gauge.jpg");
    EXPECT_NEAR(*channels.number("Glossy Roughness"), 0.3, 1e-6);
    EXPECT_EQ(channels.number("Luminance Units"), 4.0);  // "lm", by its place among the options
    EXPECT_EQ(channels.number("Bump Strength"), 0.5);
    EXPECT_FALSE(channels.image("Bump Strength"));  // set without a map: DAZ's Replace takes it off
  }
  // a colour whose map is a name, not a literal, is left out; the rest of the case goes on
  EXPECT_EQ(surfaces[2].channels.color("Diffuse Color"), glm::vec3(1));
  EXPECT_EQ(surfaces[2].channels.number("Glossy Weight"), 1.0);
  EXPECT_FALSE(surfaces[2].channels.image("Glossy Weight"));
  EXPECT_EQ(surfaces[3].channels.color("Diffuse Color"), glm::vec3(1));  // none of its cases

  // one that sets nothing says so
  std::ofstream(library() / "Materials" / "Empty.dsa", std::ios::binary) << "// DAZ Studio version 4.9 filetype Materials Preset\n";
  EXPECT_FALSE(store.file("Materials/Empty.dsa"));
}

// With FV_DAZ_LIBRARY naming a content folder: a product's script material presets read as the presets
// they stand for, and how long one takes
TEST(DazScriptPreset, ARealLibrarysScriptPresetsAreRead) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(variable)));
  std::free(variable);
  const std::string folder = "Props/SamGrey/Jeep CJ5 Renegade 1983/Materials";
  if(!std::filesystem::is_directory(root / folder))
    GTEST_SKIP() << folder << " isn't in the library";
  AssetStore store(Library({root}));
  size_t     read = 0;
  for(const auto& entry : std::filesystem::directory_iterator(root / folder)) {
    if(entry.path().extension() != ".dsa")
      continue;
    const std::u8string name    = entry.path().filename().u8string();
    const auto          started = std::chrono::steady_clock::now();
    const auto          preset  = store.file(folder + "/" + std::string(name.begin(), name.end()));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    ASSERT_TRUE(preset) << preset.error();
    const auto animations = (*preset)->root().at_pointer("/scene/animations").get_array();
    ASSERT_FALSE(animations.error());
    EXPECT_GT(animations.value_unsafe().size(), 0u);
    std::printf("%s: %zu settings, read in %.1f ms\n", entry.path().filename().string().c_str(),
                animations.value_unsafe().size(), ms);
    ++read;
  }
  EXPECT_GT(read, 0u);
}
