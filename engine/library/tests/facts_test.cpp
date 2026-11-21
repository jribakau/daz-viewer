#include "engine/library/facts.hpp"

#include <gtest/gtest.h>
#include <zlib.h>

#include <fstream>
#include <string>
#include <vector>

using fv::library::declaredType;
using fv::library::isScriptMaterialPreset;
using fv::library::ManifestAsset;
using fv::library::ManifestProduct;
using fv::library::parseManifest;
using fv::library::readHead;

namespace {
// A manifest as DAZ's installers write one: a product, its artist and id, and three of its files
constexpr std::string_view kManifest = R"(<?xml version="1.0" encoding="UTF-8"?>
<ContentDBInstall VERSION="1.0">
 <Products>
  <Product VALUE="Bow Suit &amp; Co">
   <StoreID VALUE="DAZ 3D"/>
   <GlobalID VALUE="8f9fea43-544a-44b3-82a6-b6f26f88118c"/>
   <ProductToken VALUE="100017"/>
   <Artists><Artist VALUE="sjdlkad"/><Artist VALUE="second"/></Artists>
   <!-- <Asset VALUE="commented/out.duf"/> -->
   <Assets>
    <Asset VALUE="People/Genesis 9/Clothing/Bow/CBSO Coat.duf">
     <ContentType VALUE="Follower/Wardrobe/Outerwear/Top"/>
     <Categories><Category VALUE="/Default/Wardrobe/Outerwear/Tops"/></Categories>
     <Tags><Tag VALUE=""/></Tags>
     <Compatibilities><Compatibility VALUE="/Genesis 9/Base"/></Compatibilities>
    </Asset>
    <Asset VALUE="/People/Genesis 9/Clothing/Bow/Materials/CBSO Coat &#38; Black&#x2122;.duf">
     <ContentType VALUE = 'Preset/Materials/MDL' />
    </Asset>
    <Asset VALUE="People\Genesis 9\Clothing\Bow\Readme.duf"/>
   </Assets>
  </Product>
 </Products>
</ContentDBInstall>)";

std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_library_facts";
  std::filesystem::create_directories(path);
  return path;
}

std::filesystem::path write(const std::string& name, const std::string& bytes) {
  std::ofstream(folder() / name, std::ios::binary) << bytes;
  return folder() / name;
}

// `text` gzipped, as DAZ Studio saves a compressed file
std::string gzipped(const std::string& text) {
  constexpr int kGzipWindow = 15 + 16;
  constexpr int kMemLevel   = 8;
  z_stream      stream{};
  EXPECT_EQ(deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, kGzipWindow, kMemLevel, Z_DEFAULT_STRATEGY), Z_OK);
  std::string out(deflateBound(&stream, uLong(text.size())), '\0');
  stream.next_in   = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
  stream.avail_in  = uInt(text.size());
  stream.next_out  = reinterpret_cast<Bytef*>(out.data());
  stream.avail_out = uInt(out.size());
  EXPECT_EQ(deflate(&stream, Z_FINISH), Z_STREAM_END);
  out.resize(stream.total_out);
  deflateEnd(&stream);
  return out;
}
}  // namespace

TEST(LibraryFacts, AManifestSaysItsProductAndWhatEachOfItsFilesIs) {
  const std::vector<ManifestProduct> products = parseManifest(kManifest);
  ASSERT_EQ(products.size(), 1u);
  const ManifestProduct& product = products[0];
  EXPECT_EQ(product.name, "Bow Suit & Co");
  EXPECT_EQ(product.token, "100017");
  EXPECT_EQ(product.store, "DAZ 3D");
  EXPECT_EQ(product.artist, "sjdlkad");  // the first artist
  ASSERT_EQ(product.assets.size(), 3u);  // not the one commented out
  const ManifestAsset& coat = product.assets[0];
  EXPECT_EQ(coat.path, "People/Genesis 9/Clothing/Bow/CBSO Coat.duf");
  EXPECT_EQ(coat.contentType, "Follower/Wardrobe/Outerwear/Top");
  EXPECT_EQ(coat.categories, std::vector<std::string>{"/Default/Wardrobe/Outerwear/Tops"});
  EXPECT_EQ(coat.compatibilities, std::vector<std::string>{"/Genesis 9/Base"});
  // a leading slash, a backslash, character references and single quotes read as the rest
  EXPECT_EQ(product.assets[1].path, "People/Genesis 9/Clothing/Bow/Materials/CBSO Coat & Black\xE2\x84\xA2.duf");
  EXPECT_EQ(product.assets[1].contentType, "Preset/Materials/MDL");
  EXPECT_TRUE(product.assets[1].categories.empty());
  EXPECT_EQ(product.assets[2].path, "People/Genesis 9/Clothing/Bow/Readme.duf");
  EXPECT_TRUE(product.assets[2].contentType.empty());

  // a manifest cut short keeps what came before the cut
  const std::string_view cut  = kManifest.substr(0, kManifest.find("<ContentType VALUE = "));
  const auto             kept = parseManifest(cut);
  ASSERT_EQ(kept.size(), 1u);
  ASSERT_EQ(kept[0].assets.size(), 2u);
  EXPECT_EQ(kept[0].assets[0], coat);
  EXPECT_TRUE(parseManifest("").empty());
  EXPECT_TRUE(parseManifest("not xml at all < >").empty());
}

TEST(LibraryFacts, AManifestMayDescribeSeveralProducts) {
  const auto products = parseManifest(R"(<ContentDBInstall><Products>
    <Product VALUE="One"><Assets><Asset VALUE="a.duf"><ContentType VALUE="Prop"/></Asset></Assets></Product>
    <Product VALUE="Two"><Artist VALUE="B"/><Assets><Asset VALUE="b.duf"/></Assets></Product>
    </Products></ContentDBInstall>)");
  ASSERT_EQ(products.size(), 2u);
  EXPECT_EQ(products[0].assets[0].contentType, "Prop");
  EXPECT_EQ(products[1].name, "Two");
  EXPECT_EQ(products[1].artist, "B");
  ASSERT_EQ(products[1].assets.size(), 1u);
  EXPECT_EQ(products[1].assets[0].path, "b.duf");
}

TEST(LibraryFacts, AFileDeclaresItsTypeInItsAssetInfo) {
  EXPECT_EQ(declaredType(R"({"file_version":"0.6.0.0","asset_info":{"id":"/a.duf","type":"wearable"}})"), "wearable");
  // a "type" before asset_info, or in an object nested in it, is not its own
  EXPECT_EQ(declaredType(R"({"type":"x","asset_info":{"contributor":{"type":"nope","author":"a \"q\""},"type":"preset_pose"}})"),
            "preset_pose");
  EXPECT_EQ(declaredType(R"({"asset_info":{"id":"/a.duf"},"type":"x"})"), "");
  EXPECT_EQ(declaredType(R"({"scene":{}})"), "");
  EXPECT_EQ(declaredType(R"({"asset_info":{"id":"/a.duf", "ty)"), "");  // cut short
}

TEST(LibraryFacts, OnlyDazsScriptMaterialPresetsAreListedOfItsScripts) {
  EXPECT_TRUE(isScriptMaterialPreset("// DAZ Studio version 4.12.0.86 filetype Materials Preset\nvar x;"));
  EXPECT_FALSE(isScriptMaterialPreset("// DAZ Studio version 4.12 filetype DAZ Script\n// filetype Materials Preset"));
  EXPECT_FALSE(isScriptMaterialPreset(""));
}

TEST(LibraryFacts, AHeadIsTheStartOfAFilesTextGzippedOrNot) {
  std::string text = R"({"asset_info":{"type":"preset_pose"},"scene":{"animations":[)";
  while(text.size() < 3 * fv::library::kHeadBytes)
    text += R"({"url":"name://@selection/hip:?rotation/x/value","keys":[[0,12.5]]},)";
  text += "]}}";
  const auto plain = readHead(write("plain.duf", text));
  ASSERT_TRUE(plain);
  EXPECT_EQ(*plain, text.substr(0, fv::library::kHeadBytes));
  const auto zipped = readHead(write("zipped.duf", gzipped(text)));
  ASSERT_TRUE(zipped);
  EXPECT_EQ(*zipped, text.substr(0, fv::library::kHeadBytes));
  EXPECT_EQ(declaredType(*zipped), "preset_pose");
  EXPECT_EQ(*readHead(write("short.duf", gzipped("{}"))), "{}");  // a shorter file, whole
  EXPECT_EQ(*readHead(write("empty.duf", "")), "");
  EXPECT_FALSE(readHead(folder() / "missing.duf"));
}
