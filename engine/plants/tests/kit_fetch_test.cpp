#include "engine/plants/kit_fetch.hpp"
#include "engine/plants/tests/kit_fixture.hpp"

#include "engine/io/image_write.hpp"

#include <gtest/gtest.h>

#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <map>
#include <mutex>

namespace fv::plants {
namespace {

using Json = nlohmann::json;
using test::TempDir;

// ---- trim: the old app's tests

/// Three meshes of 1, 4 and 2 triangles, one view an accessor, each with a material of its own texture and
/// image; the third shares the first's material
Json three() {
  Json     accessors = Json::array(), views = Json::array(), meshes = Json::array();
  uint64_t offset = 0;
  int      i      = 0;
  for(const uint64_t triangles : {1u, 4u, 2u}) {
    const size_t first = accessors.size();
    for(const auto& [count, bytes] : {std::pair(triangles * 3, triangles * 36), std::pair(triangles * 3, triangles * 6)}) {
      accessors.push_back({{"bufferView", views.size()}, {"count", count}});
      views.push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}});
      offset += bytes;
    }
    meshes.push_back(
        {{"primitives", {{{"attributes", {{"POSITION", first}}}, {"indices", first + 1}, {"material", i == 2 ? 0 : i}}}}});
    i++;
  }
  return {{"scenes", {{{"nodes", {0, 1, 2}}}}},
          {"nodes", {{{"mesh", 0}, {"name", "a"}}, {{"mesh", 1}, {"name", "b"}}, {{"mesh", 2}, {"name", "c"}}}},
          {"meshes", meshes},
          {"accessors", accessors},
          {"bufferViews", views},
          {"buffers", {{{"uri", "plant.bin"}, {"byteLength", offset}}}},
          {"materials",
           {{{"name", "leaf"}, {"alphaMode", "BLEND"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}}}}}},
            {{"name", "bark"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 1}}}}}, {"normalTexture", {{"index", 2}}}}}},
          {"textures", {{{"source", 0}}, {{"source", 1}}, {{"source", 2}}}},
          {"images",
           {{{"uri", "textures/plant_leaf_diff_1k.jpg"}, {"mimeType", "image/jpeg"}},
            {{"uri", "textures/plant_bark_diff_1k.jpg"}},
            {{"uri", "textures/plant_bark_nor_gl_1k.jpg"}}}}};
}

TEST(PlantsKitFetch, AHeavyVariantIsLeftOutWithAllOnlyItUses) {
  std::string text = three().dump();
  // the second mesh (4 triangles) goes, with its material, two textures and two images
  const auto span = fetch::trim(text, 2, 0);
  ASSERT_TRUE(span);
  const Json gltf = Json::parse(text);
  EXPECT_EQ(gltf["meshes"].size(), 2u);
  EXPECT_EQ(gltf["scenes"][0]["nodes"], Json({0, 1}));
  EXPECT_EQ(gltf["nodes"][1]["name"], "c");
  EXPECT_EQ(gltf["nodes"][1]["mesh"], 1);
  EXPECT_EQ(gltf["materials"].size(), 1u);
  EXPECT_EQ(gltf["images"], Json({{{"uri", "textures/plant_leaf_diff_1k.jpg"}, {"mimeType", "image/jpeg"}}}));
  // the third mesh's accessors are now the third and fourth, and its views too
  EXPECT_EQ(gltf["meshes"][1]["primitives"][0], Json({{"attributes", {{"POSITION", 2}}}, {"indices", 3}, {"material", 0}}));
  EXPECT_EQ(gltf["accessors"][2]["bufferView"], 2);
  // the bytes from the first mesh's start to the third's end; the views start at them
  EXPECT_EQ(*span, (std::pair<uint64_t, uint64_t>(0, 42 + 168 + 84)));
  EXPECT_EQ(gltf["bufferViews"][2]["byteOffset"], 42 + 168);
  EXPECT_EQ(gltf["buffers"][0]["byteLength"], 42 + 168 + 84);
}

TEST(PlantsKitFetch, TheLightestVariantStaysUnderAnyLimitAndATooLightOneGoes) {
  Json gltf                     = three();
  gltf["accessors"][1]["count"] = 300;  // 100, 4 and 2 triangles under a limit of 1: never left with nothing
  std::string text              = gltf.dump();
  const auto  span              = fetch::trim(text, 1, 0);
  ASSERT_TRUE(span);
  EXPECT_EQ(Json::parse(text)["nodes"], Json({{{"mesh", 0}, {"name", "c"}}}));
  EXPECT_EQ(*span, (std::pair<uint64_t, uint64_t>(42 + 168, 42 + 168 + 84)));
  // between 2 and 4 the last two stay (a grown fir without its bare pole)
  text = three().dump();
  ASSERT_TRUE(fetch::trim(text, 4, 2));
  EXPECT_EQ(Json::parse(text)["nodes"][0]["name"], "b");
  // nothing too heavy, or a layout this doesn't follow: fetched whole, untouched
  text = three().dump();
  EXPECT_FALSE(fetch::trim(text, 0, 0));
  EXPECT_FALSE(fetch::trim(text, 100, 0));
  EXPECT_EQ(Json::parse(text), three());
  Json skinned     = three();
  skinned["skins"] = Json::array({Json::object()});
  text             = skinned.dump();
  EXPECT_FALSE(fetch::trim(text, 2, 0));
}

TEST(PlantsKitFetch, AnAlphaMapIsNamedAfterItsBaseColourAndAPathStaysUnderTheKit) {
  EXPECT_EQ(fetch::alphaMap("textures/dandelion_01_diff_1k.jpg", "dandelion_01", "1k"), "alpha");
  EXPECT_EQ(fetch::alphaMap("textures/fir_sapling_twigs_diff_1k.jpg", "fir_sapling", "1k"), "twigs_alpha");
  EXPECT_FALSE(fetch::alphaMap("textures/fir_sapling_twigs_nor_gl_1k.jpg", "fir_sapling", "1k"));
  EXPECT_FALSE(fetch::alphaMap("textures/other_diff_1k.jpg", "fir_sapling", "1k"));
  EXPECT_TRUE(fetch::safeRelative("textures/a.jpg"));
  for(const char* bad : {"../a.jpg", "textures/../../a", "/etc/passwd", "C:/a", "a\\..\\b", ""})
    EXPECT_FALSE(fetch::safeRelative(bad)) << bad;
}

TEST(PlantsKitFetch, ItsProgressIsSaidInMegabytesOrByItsStep) {
  EXPECT_EQ(progressText({}), "Starting");
  EXPECT_EQ(progressText({.step = "Asking Poly Haven"}), "Asking Poly Haven");
  EXPECT_EQ(progressText({.done = 34u << 20, .total = 127u << 20}), "34 of 127 MB");
  EXPECT_EQ(progressText({.done = 5, .total = 5, .step = "Preparing the plants"}), "Preparing the plants");
}

// ---- the whole fetch, from a Poly Haven served here

/// What Poly Haven would serve for every asset: a list with a 1K glTF of two variants (its buffer and its
/// leaf's colour map, with an alpha map beside it) and 2K ground maps, each file made here. Counts what it
/// was asked.
class LocalHaven final : public KitTransport {
public:
  static constexpr char kFiles[] = "https://dl.polyhaven.org/file/";
  std::string           refuseAsset;  ///< an asset whose list links elsewhere

  std::expected<int, std::string> get(const std::string&                                url,
                                      std::optional<std::pair<uint64_t, uint64_t>>      range,
                                      const std::function<bool(std::span<const char>)>& piece) override {
    std::lock_guard lock(m_mutex);
    asked++;
    const std::string body = serve(url);
    if(body.empty())
      return 404;
    if(range) {
      const std::string part = body.substr(size_t(range->first), size_t(range->second - range->first));
      piece(std::span<const char>(part.data(), part.size()));
      return 206;
    }
    // in two pieces, as a network gives it
    const size_t half = body.size() / 2;
    if(piece(std::span<const char>(body.data(), half)))
      piece(std::span<const char>(body.data() + half, body.size() - half));
    return 200;
  }
  int asked = 0;

private:
  static std::string png(uint32_t size, uint32_t channels, uint8_t value) {
    std::vector<uint8_t> pixels(size_t(size) * size * channels);
    for(size_t i = 0; i < pixels.size(); i++)
      pixels[i] = uint8_t(value + (i % 7) * 3);
    const io::EncodedImage encoded = io::encodePng(size, size, channels, pixels);
    return std::string(reinterpret_cast<const char*>(encoded.bytes.data()), encoded.bytes.size());
  }
  static std::string buffer() {
    // two meshes: a triangle and a quad, positions then indices each
    std::vector<float>    a = {0, 0, 0, 1, 0, 0, 0, 1, 0}, b = {0, 0, 0, 2, 0, 0, 2, 2, 0, 0, 2, 0};
    std::vector<uint32_t> ai = {0, 1, 2}, bi = {0, 1, 2, 0, 2, 3};
    std::string           out;
    const auto put = [&](const void* data, size_t bytes) { out.append(static_cast<const char*>(data), bytes); };
    put(a.data(), a.size() * 4);
    put(ai.data(), ai.size() * 4);
    put(b.data(), b.size() * 4);
    put(bi.data(), bi.size() * 4);
    return out;
  }
  static Json gltf(const std::string& asset) {
    return {{"asset", {{"version", "2.0"}}},
            {"scene", 0},
            {"scenes", {{{"nodes", {0, 1}}}}},
            {"nodes", {{{"mesh", 0}}, {{"mesh", 1}, {"translation", {3, 0, 0}}}}},
            {"meshes",
             {{{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"indices", 1}, {"material", 0}}}}},
              {{"primitives", {{{"attributes", {{"POSITION", 2}}}, {"indices", 3}, {"material", 0}}}}}}},
            {"accessors",
             {{{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
              {{"bufferView", 1}, {"componentType", 5125}, {"count", 3}, {"type", "SCALAR"}},
              {{"bufferView", 2}, {"componentType", 5126}, {"count", 4}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {2, 2, 0}}},
              {{"bufferView", 3}, {"componentType", 5125}, {"count", 6}, {"type", "SCALAR"}}}},
            {"bufferViews",
             {{{"buffer", 0}, {"byteOffset", 0}, {"byteLength", 36}},
              {{"buffer", 0}, {"byteOffset", 36}, {"byteLength", 12}},
              {{"buffer", 0}, {"byteOffset", 48}, {"byteLength", 48}},
              {{"buffer", 0}, {"byteOffset", 96}, {"byteLength", 24}}}},
            {"buffers", {{{"uri", asset + ".bin"}, {"byteLength", 120}}}},
            {"materials",
             {{{"name", "leaf"}, {"alphaMode", "BLEND"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}}}}}}}},
            {"textures", {{{"source", 0}}}},
            {"images", {{{"uri", "textures/" + asset + "_diff_1k.jpg"}, {"mimeType", "image/jpeg"}}}}};
  }
  std::string file(const std::string& asset, const std::string& name) const {
    if(name.ends_with("_1k.gltf"))
      return gltf(asset).dump();
    if(name.ends_with(".bin"))
      return buffer();
    if(name.ends_with("_alpha_1k.png"))
      return png(8, 1, 200);
    if(name.ends_with(".jpg"))
      return png(8, 3, 60);
    return {};
  }
  Json link(const std::string& asset, const std::string& name) const {
    const std::string bytes = file(asset, name);
    const std::string at = asset == refuseAsset ? "https://example.com/" + name : std::string(kFiles) + asset + "/" + name;
    return {{"url", at}, {"size", bytes.size()}};
  }
  std::string serve(const std::string& url) const {
    if(url.starts_with(kPolyHavenApi)) {
      const std::string asset = url.substr(std::string(kPolyHavenApi).size());
      Json list = {{"gltf",
                    {{"1k",
                      {{"gltf",
                        {{"url", std::string(kFiles) + asset + "/" + asset + "_1k.gltf"},
                         {"size", file(asset, asset + "_1k.gltf").size()},
                         {"include",
                          {{asset + ".bin", link(asset, asset + ".bin")},
                           {"textures/" + asset + "_diff_1k.jpg", link(asset, asset + "_diff_1k.jpg")}}}}}}}}},
                   {"Alpha", {{"1k", {{"png", link(asset, asset + "_alpha_1k.png")}}}}},
                   {"Diffuse", {{"2k", {{"jpg", link(asset, asset + "_diff_2k.jpg")}}}}},
                   {"nor_gl", {{"2k", {{"jpg", link(asset, asset + "_nor_gl_2k.jpg")}}}}},
                   {"arm", {{"2k", {{"jpg", link(asset, asset + "_arm_2k.jpg")}}}}}};
      return list.dump();
    }
    if(!url.starts_with(kFiles))
      return {};
    const std::string rest  = url.substr(std::string(kFiles).size());
    const size_t      slash = rest.find('/');
    return slash == std::string::npos ? std::string() : file(rest.substr(0, slash), rest.substr(slash + 1));
  }
  std::mutex m_mutex;
};

TEST(PlantsKitFetch, AFetchFillsAKitThePlantsAreReadFrom) {
  TempDir                    dir("fv-kit-fetch");
  LocalHaven                 haven;
  std::atomic<bool>          stop{false};
  std::vector<FetchProgress> said;
  const auto status = fetchKit(dir.path, false, haven, stop, [&](FetchProgress p) { said.push_back(std::move(p)); });
  ASSERT_TRUE(status) << status.error();
  EXPECT_TRUE(status->ready);
  EXPECT_FALSE(status->mature) << "the grown firs only for Mature woods";
  ASSERT_FALSE(said.empty());
  EXPECT_EQ(said.front().step, "Asking Poly Haven");
  // its list: every role a meadow, a forest and a planet's biomes plant, and every ground
  const auto kit = readKitList(dir.path);
  ASSERT_TRUE(kit) << kit.error().what;
  EXPECT_EQ(kit->recipe, kKitRecipe);
  EXPECT_EQ(kit->plants.size(), 30u);
  for(const char* role : {"grass", "flower", "fern", "sapling", "tree", "shrub", "rock", "stump", "log", "broadleaf",
                          "pine", "drytree", "drybush", "boulder"})
    EXPECT_FALSE(kit->of(role).empty()) << role;
  EXPECT_TRUE(kit->of(kGrownRole).empty());
  for(const char* ground : {"meadow", "forest", "rock", "sand", "snow", "dry", "stony", "pebbles", "concrete"}) {
    ASSERT_TRUE(kit->ground.contains(ground)) << ground;
    const KitGround& g = kit->ground.at(ground);
    EXPECT_TRUE(std::filesystem::exists(g.diffuse)) << ground;
    EXPECT_EQ(g.diffuse.extension(), ".ktx2");
    EXPECT_GT(g.mean.x, 0.0f) << "its map's mean, for a planet to divide by";
  }
  EXPECT_NEAR(kit->ground.at("meadow").tint.y, 0.565f, 1e-6f);
  // the grass's leaves: their alpha map merged in, alpha-tested, passing light on at twice their colour
  const Json grass = Json::parse(std::ifstream(kit->of("grass").front()->file));
  const Json leaf  = grass["materials"][0];
  EXPECT_EQ(leaf["alphaMode"], "MASK");
  EXPECT_NEAR(leaf["pbrMetallicRoughness"]["baseColorFactor"][1].get<double>(), 4.0, 1e-9);
  EXPECT_EQ(leaf["extensions"]["KHR_materials_diffuse_transmission"]["diffuseTransmissionFactor"], 0.5);
  EXPECT_TRUE(grass["images"][0]["uri"].get<std::string>().ends_with(".rgba.png.ktx2"));
  EXPECT_EQ(grass["images"][0]["mimeType"], "image/ktx2");
  // a flower's colour map has no leaf of its own: a blend with nothing to blend made solid... but its alpha
  // map was found, so alpha-tested; the rock's the same
  const Json rock = Json::parse(std::ifstream(kit->of("rock").front()->file));
  EXPECT_EQ(rock["materials"][0]["alphaMode"], "MASK");
  // and a plant read from it, its compressed images decoded
  const auto plant = readPlant(*kit->of("grass").front());
  ASSERT_TRUE(plant) << plant.error();
  EXPECT_EQ(plant->variants.size(), 2u);
  ASSERT_EQ(plant->images.size(), 1u);
  EXPECT_EQ(plant->images[0]->width, 8u);
  // fetched again, nothing is fetched but the lists: what is there is kept
  const int asked = haven.asked;
  haven.asked     = 0;
  ASSERT_TRUE(fetchKit(dir.path, false, haven, stop, [](FetchProgress) {}));
  EXPECT_LT(haven.asked, asked / 2);
}

TEST(PlantsKitFetch, AFetchStopsWhenAskedAndRefusesALinkElsewhere) {
  TempDir           dir("fv-kit-stop");
  LocalHaven        haven;
  std::atomic<bool> stop{true};
  const auto        stopped = fetchKit(dir.path, false, haven, stop, [](FetchProgress) {});
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error(), kCancelled);
  EXPECT_FALSE(kitStatus(dir.path).ready);
  stop               = false;
  haven.refuseAsset  = "fern_02";
  const auto refused = fetchKit(dir.path, false, haven, stop, [](FetchProgress) {});
  ASSERT_FALSE(refused);
  EXPECT_NE(refused.error().find("Poly Haven lists no"), std::string::npos) << refused.error();
  EXPECT_FALSE(std::filesystem::exists(dir.path / kKitFile)) << "no list until it is whole";
}

}  // namespace
}  // namespace fv::plants
