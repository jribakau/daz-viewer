#include "engine/library/index.hpp"

#include <gtest/gtest.h>
#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <map>
#include <optional>

using fv::library::buildIndex;
using fv::library::File;
using fv::library::findFiles;
using fv::library::findProducts;
using fv::library::Index;
using fv::library::Kind;
using fv::library::kindBit;
using fv::library::Product;

namespace {
// A content folder a test writes its files into, empty to start with
std::filesystem::path library(const std::string& name) {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_library_index" / name;
  std::filesystem::remove_all(path);
  std::filesystem::create_directories(path);
  return path;
}

void write(const std::filesystem::path& root, const std::string& file, const std::string& bytes) {
  const std::filesystem::path path = root / std::filesystem::path(std::u8string(file.begin(), file.end()));
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << bytes;
}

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

// A product's manifest: its coat, a colour of it, and a readme, and a file it lists that isn't there
std::string manifest(std::string_view coatType = "Follower/Wardrobe/Outerwear/Top") {
  return std::format(R"(<?xml version="1.0" encoding="UTF-8"?>
<ContentDBInstall VERSION="1.0"><Products><Product VALUE="Bow Suit"><ProductToken VALUE="1"/>
 <Artists><Artist VALUE="sjdlkad"/></Artists><Assets>
  <Asset VALUE="People/Genesis 9/Clothing/Bow/CBSO Coat.duf"><ContentType VALUE="{}"/></Asset>
  <Asset VALUE="People/Genesis 9/Clothing/Bow/Materials/Black.duf"><ContentType VALUE="Preset/Materials/MDL"/></Asset>
  <Asset VALUE="People/Genesis 9/Clothing/Bow/Readme.duf"/>
  <Asset VALUE="People/Genesis 9/Clothing/Bow/Missing.duf"><ContentType VALUE="Prop"/></Asset>
</Assets></Product></Products></ContentDBInstall>)",
                     coatType);
}

// A content folder laid out as DAZ's are: a product its manifest lists, files no manifest lists, and
// what isn't listed (data/, Runtime/, hidden files, a script that isn't a material preset)
std::filesystem::path writeLibrary(const std::string& name) {
  const std::filesystem::path root = library(name);
  write(root, "Runtime/Support/DAZ_3D_1_Bow_Suit.dsx", manifest());
  write(root, "Runtime/Support/DAZ_3D_1_Bow_Suit.dsa", "// the manifest's loader script");
  write(root, "Runtime/Support/DAZ_3D_1_Bow_Suit.jpg", "a picture");
  write(root, "Runtime/Textures/Bow/Coat.duf", "{}");
  write(root, "data/DAZ 3D/Bow/Coat.duf", "{}");
  write(root, "People/Genesis 9/Clothing/Bow/CBSO Coat.duf", "{}");
  write(root, "People/Genesis 9/Clothing/Bow/CBSO Coat.duf.png", "a thumbnail");
  write(root, "People/Genesis 9/Clothing/Bow/CBSO Coat.png", "the other thumbnail");
  write(root, "People/Genesis 9/Clothing/Bow/Materials/Black.duf", "{}");
  write(root, "People/Genesis 9/Clothing/Bow/Materials/BLACK.PNG", "a thumbnail");
  write(root, "People/Genesis 9/Clothing/Bow/Readme.duf", R"({"asset_info":{"type":"preset_pose"}})");
  write(root, "Props/Loose/Chair.duf", R"({"asset_info":{"id":"/Props/Loose/Chair.duf","type":"prop"}})");
  write(root, "Props/Loose/Chair.tip.png", "a tip");
  write(root, "Props/Loose/!Pose.duf", gzipped(R"({"asset_info":{"type":"preset_pose"}})"));
  write(root, "Props/Loose/.hidden.duf", "{}");
  write(root, "Props/.Hidden Folder/Box.duf", "{}");
  write(root, "Props/Car/Lights/Gauges On.dsa", "// DAZ Studio version 4.12.0.86 filetype Materials Preset\n");
  write(root, "Props/Car/Lights/Gauges On.dsa.png", "a thumbnail");
  write(root, "Props/Car/Lights/Tool.dsa", "// DAZ Studio version 4.12 filetype DAZ Script\nprint(1);\n");
  return root;
}

const File* fileAt(const Index& index, std::string_view path) {
  const auto found = std::ranges::find(index.files, path, &File::path);
  return found == index.files.end() ? nullptr : &*found;
}

const Product* productNamed(const Index& index, std::string_view name) {
  const auto found = std::ranges::find(index.products, name, &Product::name);
  return found == index.products.end() ? nullptr : &*found;
}

std::vector<std::string> pathsOf(const Index& index, const std::vector<uint32_t>& files) {
  std::vector<std::string> out;
  for(const uint32_t f : files)
    out.push_back(index.files[f].path);
  return out;
}

// What an index lists, to tell two apart: each file's path, kind, product and thumbnail
std::vector<std::string> listing(const Index& index) {
  std::vector<std::string> out;
  for(const File& file : index.files)
    out.push_back(std::format("{} {} {} {}", file.path, int(file.kind), index.products[file.product].name, file.thumbnail));
  return out;
}

// The content folder FV_DAZ_LIBRARY names, for the tests that read a real library; none without it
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

TEST(LibraryIndex, AProductsFilesAreItsManifestsAndTheRestAreTheirFoldersProducts) {
  const std::filesystem::path root  = writeLibrary("layout");
  const Index                 index = buildIndex({root}, {});
  ASSERT_FALSE(index.stats.cancelled);
  EXPECT_EQ(pathsOf(index, findFiles(index, {})),
            (std::vector<std::string>{"People/Genesis 9/Clothing/Bow/CBSO Coat.duf", "People/Genesis 9/Clothing/Bow/Materials/Black.duf",
                                      "People/Genesis 9/Clothing/Bow/Readme.duf", "Props/Car/Lights/Gauges On.dsa",
                                      "Props/Loose/!Pose.duf", "Props/Loose/Chair.duf"}));

  const Product* bow = productNamed(index, "Bow Suit");
  ASSERT_TRUE(bow);
  EXPECT_EQ(bow->token, "1");
  EXPECT_EQ(bow->artist, "sjdlkad");
  EXPECT_EQ(bow->manifest, "Runtime/Support/DAZ_3D_1_Bow_Suit.dsx");
  EXPECT_EQ(bow->image, "Runtime/Support/DAZ_3D_1_Bow_Suit.jpg");
  EXPECT_EQ(bow->kinds, kindBit(Kind::Wardrobe) | kindBit(Kind::Material) | kindBit(Kind::Utility));
  // its files by kind, then name; the one it lists that isn't there is left out
  ASSERT_EQ(bow->files.size(), 3u);
  EXPECT_EQ(index.files[bow->files[0]].name, "CBSO Coat");
  EXPECT_EQ(index.files[bow->files[0]].kind, Kind::Wardrobe);
  EXPECT_EQ(index.files[bow->files[0]].type, "Follower/Wardrobe/Outerwear/Top");
  EXPECT_EQ(index.files[bow->files[0]].thumbnail, "People/Genesis 9/Clothing/Bow/CBSO Coat.duf.png");  // before x.png
  EXPECT_EQ(index.files[bow->files[1]].kind, Kind::Material);
  EXPECT_EQ(index.files[bow->files[1]].thumbnail, "People/Genesis 9/Clothing/Bow/Materials/BLACK.PNG");  // in any case
  EXPECT_EQ(index.files[bow->files[2]].kind, Kind::Utility);  // a readme, whatever it declares

  // the files no manifest lists: what they declare, their folder's product
  const Product* loose = productNamed(index, "Loose");
  ASSERT_TRUE(loose);
  EXPECT_TRUE(loose->manifest.empty());
  EXPECT_EQ(loose->image, "Props/Loose/Chair.tip.png");  // the prop's thumbnail
  const File* chair = fileAt(index, "Props/Loose/Chair.duf");
  ASSERT_TRUE(chair);
  EXPECT_EQ(chair->kind, Kind::Prop);
  EXPECT_EQ(chair->type, "prop");
  const File* pose = fileAt(index, "Props/Loose/!Pose.duf");
  ASSERT_TRUE(pose);
  EXPECT_EQ(pose->kind, Kind::Pose);  // gzipped
  EXPECT_EQ(pose->name, "Pose");      // DAZ's sorting "!" left off
  EXPECT_TRUE(pose->thumbnail.empty());
  const File* gauges = fileAt(index, "Props/Car/Lights/Gauges On.dsa");
  ASSERT_TRUE(gauges);
  EXPECT_EQ(gauges->kind, Kind::Material);
  EXPECT_EQ(gauges->thumbnail, "Props/Car/Lights/Gauges On.dsa.png");
  EXPECT_EQ(index.products[gauges->product].name, "Lights");  // Car/Lights
  EXPECT_EQ(index.onDisk(chair->root, chair->path), root / "Props/Loose/Chair.duf");
  EXPECT_EQ(index.stats.manifests, 1u);
  EXPECT_EQ(index.stats.heads, 5u);  // all but the two the manifest types
}

TEST(LibraryIndex, ASecondIndexReadsOnlyWhatChanged) {
  const std::filesystem::path root  = writeLibrary("cached");
  const std::filesystem::path cache = library("cached cache");
  const Index                 fresh = buildIndex({root}, cache);
  EXPECT_EQ(fresh.stats.manifestsRead, 1u);
  EXPECT_EQ(fresh.stats.headsRead, 5u);
  ASSERT_EQ(std::distance(std::filesystem::directory_iterator(cache), {}), 1);
  const std::filesystem::path cacheFile = std::filesystem::directory_iterator(cache)->path();
  const auto                  written   = std::filesystem::last_write_time(cacheFile);

  // nothing changed: all of it from the cache, which isn't written again
  const Index cached = buildIndex({root}, cache);
  EXPECT_EQ(cached.stats.manifestsRead, 0u);
  EXPECT_EQ(cached.stats.headsRead, 0u);
  EXPECT_EQ(listing(cached), listing(fresh));
  EXPECT_EQ(std::filesystem::last_write_time(cacheFile), written);

  // a changed file is read again, and only it
  write(root, "Props/Loose/Chair.duf", R"({"asset_info":{"type":"scene_subset"}}   )");
  const Index changed = buildIndex({root}, cache);
  EXPECT_EQ(changed.stats.manifestsRead, 0u);
  EXPECT_EQ(changed.stats.headsRead, 1u);
  EXPECT_EQ(fileAt(changed, "Props/Loose/Chair.duf")->kind, Kind::Set);

  // a changed manifest too: the coat it no longer types says what it is itself
  write(root, "Runtime/Support/DAZ_3D_1_Bow_Suit.dsx", manifest(""));
  const Index retyped = buildIndex({root}, cache);
  EXPECT_EQ(retyped.stats.manifestsRead, 1u);
  EXPECT_EQ(retyped.stats.headsRead, 1u);                                                           // the coat's head
  EXPECT_EQ(fileAt(retyped, "People/Genesis 9/Clothing/Bow/CBSO Coat.duf")->kind, Kind::Wardrobe);  // its folder
  EXPECT_EQ(buildIndex({root}, cache).stats.headsRead, 0u);

  // a file gone is gone from the index; the cache keeps what is left
  std::filesystem::remove(root / "Props/Loose/!Pose.duf");
  const Index fewer = buildIndex({root}, cache);
  EXPECT_FALSE(fileAt(fewer, "Props/Loose/!Pose.duf"));
  EXPECT_EQ(fewer.stats.headsRead, 0u);
  EXPECT_EQ(buildIndex({root}, cache).stats.headsRead, 0u);

  // another version's cache, or a damaged one, is read past
  std::ofstream(cacheFile, std::ios::binary) << "damaged";
  const Index again = buildIndex({root}, cache);
  EXPECT_EQ(again.stats.manifestsRead, 1u);
  EXPECT_EQ(listing(again), listing(buildIndex({root}, {})));
}

TEST(LibraryIndex, AFileInTwoContentFoldersIsTheFirstOnes) {
  const std::filesystem::path first  = writeLibrary("first");
  const std::filesystem::path second = library("second");
  write(second, "Props/Loose/Chair.duf", R"({"asset_info":{"type":"scene"}})");
  write(second, "Props/Loose/Table.duf", R"({"asset_info":{"type":"prop"}})");
  const Index index = buildIndex({first, second}, {});
  const File* chair = fileAt(index, "Props/Loose/Chair.duf");
  ASSERT_TRUE(chair);
  EXPECT_EQ(chair->root, 0u);
  EXPECT_EQ(chair->kind, Kind::Prop);
  const File* table = fileAt(index, "Props/Loose/Table.duf");
  ASSERT_TRUE(table);
  EXPECT_EQ(table->root, 1u);
  EXPECT_EQ(index.onDisk(table->root, table->path), second / "Props/Loose/Table.duf");
  EXPECT_EQ(std::ranges::count(index.files, std::string("Props/Loose/Chair.duf"), &File::path), 1);
}

TEST(LibraryIndex, AQueryFindsFilesOfItsKindsByTheirNamesOrTheirProducts) {
  const Index index = buildIndex({writeLibrary("query")}, {});
  using fv::library::Query;
  EXPECT_EQ(findProducts(index, {.kinds = kindBit(Kind::Wardrobe)}).size(), 1u);
  EXPECT_EQ(findProducts(index, {.kinds = kindBit(Kind::Prop) | kindBit(Kind::Pose)}).size(), 1u);  // Loose
  EXPECT_TRUE(findProducts(index, {.kinds = kindBit(Kind::Light)}).empty());
  // a word of the product's name finds its files; words of a file's own name, it; in any case
  EXPECT_EQ(findFiles(index, {.text = "bow"}).size(), 3u);
  EXPECT_EQ(pathsOf(index, findFiles(index, {.text = "  BLACK  bow "})),
            std::vector<std::string>{"People/Genesis 9/Clothing/Bow/Materials/Black.duf"});
  EXPECT_EQ(pathsOf(index, findFiles(index, {.kinds = kindBit(Kind::Material), .text = "suit"})),
            std::vector<std::string>{"People/Genesis 9/Clothing/Bow/Materials/Black.duf"});
  EXPECT_TRUE(findFiles(index, {.text = "black chair"}).empty());
  EXPECT_EQ(findProducts(index, {.text = "chair"}).size(), 1u);
  EXPECT_EQ(findProducts(index, {.text = "sjdlkad"}).size(), 1u);  // its artist
  // a product's own files, in its order
  const auto     bow   = findProducts(index, {.text = "bow"});
  const uint32_t first = bow.at(0);
  EXPECT_EQ(findFiles(index, {.kinds = kindBit(Kind::Material)}, first).size(), 1u);
  EXPECT_EQ(findFiles(index, {}, first), index.products[first].files);

  const fv::library::KindCounts all = fv::library::countKinds(index, "");
  EXPECT_EQ(all.allFiles, index.files.size());
  EXPECT_EQ(all.allProducts, index.products.size());
  EXPECT_EQ(all.files[size_t(Kind::Material)], 2u);  // the colour and the car's script
  EXPECT_EQ(all.products[size_t(Kind::Material)], 2u);
  const fv::library::KindCounts bows = fv::library::countKinds(index, "bow");
  EXPECT_EQ(bows.allProducts, 1u);
  EXPECT_EQ(bows.files[size_t(Kind::Material)], 1u);
  const fv::library::KindCounts own = fv::library::countKinds(index, "", first);
  EXPECT_EQ(own.allProducts, 1u);
  EXPECT_EQ(own.allFiles, 3u);
  EXPECT_EQ(own.files[size_t(Kind::Material)], 1u);
}

TEST(LibraryIndex, AStoppedIndexIsEmptyAndWritesNoCache) {
  const std::filesystem::path root  = writeLibrary("stopped");
  const std::filesystem::path cache = library("stopped cache");
  std::stop_source            stop;
  stop.request_stop();
  const Index index = buildIndex({root}, cache, stop.get_token());
  EXPECT_TRUE(index.stats.cancelled);
  EXPECT_TRUE(index.files.empty());
  EXPECT_TRUE(index.products.empty());
  EXPECT_EQ(std::distance(std::filesystem::directory_iterator(cache), {}), 0);
}

// The cold and the warm index of a real library: how long each takes, and that the warm one reads nothing
TEST(LibraryIndex, ARealLibraryIsIndexedAndASecondIndexComesFromTheCache) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY doesn't name a DAZ content library";
  const std::filesystem::path cache = library("real cache");
  const Index                 cold  = buildIndex({*root}, cache);
  const Index                 warm  = buildIndex({*root}, cache);
  for(const Index* index : {&cold, &warm}) {
    const Index::Stats& stats = index->stats;
    std::printf(
        "%s: %zu files in %zu products; %zu folders listed in %.0f ms; %zu manifests (%zu read), %zu heads (%zu read) in "
        "%.0f ms; %.0f ms in all\n",
        index == &cold ? "cold" : "warm", index->files.size(), index->products.size(), stats.folders, stats.listMs,
        stats.manifests, stats.manifestsRead, stats.heads, stats.headsRead, stats.readMs, stats.totalMs);
  }
  const fv::library::KindCounts counts = fv::library::countKinds(warm, "");
  for(size_t k = 0; k < fv::library::kKindCount; ++k)
    std::printf("  %s: %zu files in %zu products\n", std::string(fv::library::kindLabel(Kind(k))).c_str(),
                counts.files[k], counts.products[k]);
  EXPECT_GT(cold.files.size(), 0u);
  EXPECT_GT(cold.products.size(), 0u);
  EXPECT_EQ(warm.stats.manifestsRead, 0u);
  EXPECT_EQ(warm.stats.headsRead, 0u);
  // nothing read again is what shows the cache was used: the times are printed, not compared, as a
  // loaded machine (tests run side by side) can make the warm index the slower of the two
  EXPECT_EQ(listing(warm), listing(cold));
}
