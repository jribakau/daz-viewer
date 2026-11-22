#include "engine/daz/restyle.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/layered.hpp"
#include "engine/daz/surfaces.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/scene/color.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <numeric>
#include <unordered_map>

namespace fv::daz {

namespace {
// an RGBA8 texel: its bytes, and where its alpha is
constexpr size_t kRgba  = 4;
constexpr size_t kAlpha = 3;
constexpr auto   kWhite = std::byte{0xFF};
// the channels whose images the Material tab's map slots swap (DAZ's names, Iray Uber's and PBRSkin's)
constexpr std::string_view kDiffuse        = "Diffuse Color";
constexpr std::string_view kCutout         = "Cutout Opacity";
constexpr std::string_view kNormal         = "Normal Map";
constexpr std::string_view kBump           = "Bump Strength";
constexpr std::string_view kGlossyRough    = "Glossy Roughness";
constexpr std::string_view kLobeRough      = "Specular Lobe 1 Roughness";
constexpr std::string_view kDualLobeWeight = "Dual Lobe Specular Weight";

// A path a scene file names, as a library path: forward slashes, no leading one
std::string libraryPathOf(std::string_view path) {
  std::string out(path);
  std::ranges::replace(out, '\\', '/');
  out.erase(0, out.find_first_not_of('/'));
  return out;
}

}  // namespace

std::vector<std::string> surfaceKeys(std::span<const Surface> surfaces) {
  std::vector<std::string> names;
  names.reserve(surfaces.size());
  for(const Surface& surface : surfaces)
    names.push_back(surface.group);  // a lowered material's name (lowerSurface)
  return scene::nameKeys(names);
}

namespace {

// The roughness map a surface's lowering reads: its dual lobe's first where it has one, else its glossy
// layer's
std::string_view roughnessChannel(const Channels& channels) {
  return channels.number(kDualLobeWeight).value_or(0.0) > 0.0 ? kLobeRough : kGlossyRough;
}

// The maps `edits` swap on `surface`: another image, or none ("")
void swapMaps(Surface& surface, const scene::MaterialEdits& edits) {
  const auto swap = [&](std::string_view key, std::string_view channel) {
    if(const auto rel = edits.text(key))
      surface.channels.setImage(channel, rel->empty() ? std::nullopt : std::optional(libraryPath(*rel)));
  };
  swap(scene::edit::kBaseMap, kDiffuse);
  swap(scene::edit::kOpacityMap, kCutout);
  swap(scene::edit::kNormalMap, kNormal);
  swap(scene::edit::kBumpMap, kBump);
  swap(scene::edit::kRoughnessMap, roughnessChannel(surface.channels));
}

// Takes `opacity`'s grey into `base`'s alpha, level by level, from its level of the same size (or its
// largest, scaled)
void takeAlpha(scene::Image& base, const scene::Image& opacity) {
  uint32_t width = base.width, height = base.height;
  for(std::vector<std::byte>& level : base.levels) {
    uint32_t                      fromWidth = opacity.width, fromHeight = opacity.height;
    const std::vector<std::byte>* from = &opacity.levels.front();
    for(uint32_t w = opacity.width, h = opacity.height; const auto& candidate : opacity.levels) {
      if(w == width && h == height) {
        from = &candidate, fromWidth = w, fromHeight = h;
        break;
      }
      w = std::max(w / 2, 1u), h = std::max(h / 2, 1u);
    }
    for(uint32_t y = 0; y < height; ++y)
      for(uint32_t x = 0; x < width; ++x) {
        const size_t sx = size_t(x) * fromWidth / width, sy = size_t(y) * fromHeight / height;
        level[(size_t(y) * width + x) * kRgba + kAlpha] = (*from)[(sy * fromWidth + sx) * kRgba];
      }
    width = std::max(width / 2, 1u), height = std::max(height / 2, 1u);
  }
}
}  // namespace

std::expected<scene::Image, std::string> ImageReader::readFile(const std::string& path, bool srgb, uint32_t maxSize) const {
  const auto file = m_store.library().find(path);
  if(!file)
    return std::unexpected(std::format("{} isn't in the content library", path));
  const core::MappedFile mapped = core::MappedFile::open(*file);
  if(!mapped.ok())
    return std::unexpected(mapped.error());
  io::DecodedImage decoded = io::decodeImage(mapped.bytes(), srgb, maxSize);
  if(!decoded.ok())
    return std::unexpected(std::format("{}: {}", path, decoded.error));
  decoded.image.source = path;
  return std::move(decoded.image);
}

std::expected<scene::Image, std::string> ImageReader::read(const std::string& path, bool srgb) const {
  if(!path.starts_with(kLayeredImage))
    return readFile(path, srgb, m_maxSize);
  const std::string_view where = std::string_view(path).substr(kLayeredImage.size());
  const size_t           hash  = where.rfind('#');
  const auto             file  = m_store.file(std::string(where.substr(0, hash)));
  if(!file)
    return std::unexpected(file.error());
  const auto entry = (*file)->entry(where.substr(hash + 1), "image_library");
  if(!entry)
    return std::unexpected(std::format("{} has no image {}", (*file)->name(), where.substr(hash + 1)));
  auto image = composite(layeredImage(*entry), m_maxSize, srgb,
                         [this](const std::string& layer, bool colour) { return readFile(layer, colour, io::kFullSize); });
  if(image)
    image->source = path;
  return image;
}

std::expected<scene::Image, std::string> ImageReader::decode(const ImageKey& key) const {
  std::optional<scene::Image> opacity;
  if(!key.opacity.empty()) {
    auto read = this->read(key.opacity, false);
    if(!read)
      return std::unexpected(read.error());
    opacity = std::move(*read);
  }
  if(key.path.empty()) {  // a cut-out alone: white, its grey the alpha
    scene::Image white = *opacity;
    for(std::vector<std::byte>& level : white.levels)
      for(size_t t = 0; t < level.size(); t += kRgba)
        std::fill_n(level.begin() + std::ptrdiff_t(t), kAlpha, kWhite);
    takeAlpha(white, *opacity);
    return white;
  }
  auto image = read(key.path, key.srgb);
  if(image && opacity)
    takeAlpha(*image, *opacity);
  return image;
}

LoweredSurface lowerSurface(const Surface& surface) {
  const Lowered         lowered = lower(surface.channels, surface.group);
  LoweredSurface        out{.material = lowered.material, .flux = lowered.flux};
  const MaterialImages& images = lowered.images;
  out.maps                     = {.base      = images.baseColor.value_or(""),
                                  .opacity   = images.opacity.value_or(""),
                                  .normal    = images.normal.value_or(""),
                                  .bump      = surface.channels.image(kBump).value_or(""),
                                  .roughness = surface.channels.image(roughnessChannel(surface.channels)).value_or("")};
  using Slot                   = LoweredSurface::Slot;
  // a strand hair's ribbons have UVs of their own (across, along), which its maps weren't made for: its
  // colours run root to tip along them instead
  if(surface.strands)
    out.hairGradient = lowered.hair;
  else {
    if(images.baseColor || images.opacity)
      out.textures.emplace_back(Slot::BaseColor,
                                ImageKey{.path = images.baseColor.value_or(""), .opacity = images.opacity.value_or("")});
    if(images.normal)
      out.textures.emplace_back(Slot::Normal, ImageKey{.path = *images.normal, .srgb = false});
  }
  if(images.emissive)
    out.textures.emplace_back(Slot::Emissive, ImageKey{.path = *images.emissive});
  for(auto& [channel, path] : surface.channels.images())
    out.listed.push_back({.channel = std::move(channel), .path = std::move(path)});
  return out;
}

void describeMaps(scene::SurfaceFacts& facts, const LoweredSurface& lowered) {
  facts.maps     = lowered.maps;
  facts.textures = lowered.listed;
}

scene::Image hairImage(const HairBlend& hair) {
  scene::Image            image{.format = io::rgba8Format(true), .width = 1, .height = kHairGradientTexels};
  std::vector<std::byte>& texels = image.levels.emplace_back(size_t(kHairGradientTexels) * kRgba);
  for(uint32_t i = 0; i < kHairGradientTexels; ++i) {
    const uint32_t rgb    = scene::srgbFromLinear(hair.at(float(i) / float(kHairGradientTexels - 1)));
    texels[i * kRgba]     = std::byte(rgb >> 16);
    texels[i * kRgba + 1] = std::byte(rgb >> 8);
    texels[i * kRgba + 2] = std::byte(rgb);
    texels[i * kRgba + 3] = kWhite;
  }
  io::makeLevels(image, true);
  return image;
}

scene::TextureRef hairTexture(uint32_t image) {
  return {.image  = image,
          .offset = glm::vec2(0.0f, 0.5f / float(kHairGradientTexels)),
          .scale  = glm::vec2(1.0f, float(kHairGradientTexels - 1) / float(kHairGradientTexels))};
}

scene::TextureRef& textureOf(scene::Material& material, LoweredSurface::Slot slot) {
  using Slot = LoweredSurface::Slot;
  return slot == Slot::Normal   ? material.normalTexture :
         slot == Slot::Emissive ? material.emissiveTexture :
                                  material.baseColorTexture;
}

std::shared_ptr<const scene::Image> MaterialSource::image(const ImageKey& key) const {
  std::lock_guard lock(m_mutex);
  const auto      found = m_images.find(key);
  return found == m_images.end() ? nullptr : found->second.lock();
}

void MaterialSource::keep(const ImageKey& key, const std::shared_ptr<const scene::Image>& image) {
  std::lock_guard lock(m_mutex);
  std::erase_if(m_images, [](const auto& kept) { return kept.second.expired(); });  // what no version reads now
  m_images.insert_or_assign(key, image);
}

std::vector<std::string> MaterialSource::unheard(std::span<const std::string> notes) {
  std::lock_guard          lock(m_mutex);
  std::vector<std::string> out;
  for(const std::string& note : notes)
    if(m_heard.insert(note).second)
      out.push_back(note);
  return out;
}

std::shared_ptr<MaterialSource> MaterialSource::with(std::vector<Surface> base, std::vector<double> areas, const MaterialSource* also) const {
  auto out = std::make_shared<MaterialSource>(std::move(base), std::move(areas), m_maxTextureSize);
  for(const MaterialSource* from : {this, also}) {
    if(!from)
      continue;
    std::lock_guard lock(from->m_mutex);
    for(const auto& [key, image] : from->m_images)
      if(!image.expired())
        out->m_images.insert_or_assign(key, image);
    out->m_heard.insert(from->m_heard.begin(), from->m_heard.end());
  }
  return out;
}

size_t MaterialSource::imageCount() const {
  std::lock_guard lock(m_mutex);
  return size_t(std::ranges::count_if(m_images, [](const auto& kept) { return !kept.second.expired(); }));
}

std::vector<std::string> applyChoices(AssetStore&                           store,
                                      std::span<Surface>                    surfaces,
                                      const scene::MaterialChoices&         choices,
                                      std::span<const scene::MaterialEdits> edits,
                                      std::vector<std::string>*             setBy) {
  std::vector<std::string> notes;
  if(setBy)
    setBy->assign(surfaces.size(), std::string());
  if(!choices.empty()) {
    const std::vector<Surface>             own(surfaces.begin(), surfaces.end());
    const std::vector<scene::SurfaceFacts> facts = factsOf(own);
    const std::vector<size_t>              skin  = skinSurfaces(facts, own);
    const std::vector<size_t>              eyes  = eyeSurfaces(facts, own);
    std::vector<size_t>                    all(surfaces.size());
    std::iota(all.begin(), all.end(), size_t(0));
    // a preset on the surfaces `on`, the figure selected; a shader's on one surface, its item selected
    const auto put = [&](const std::string& rel, std::span<const size_t> on, bool shader) {
      const auto preset = store.file(libraryPathOf(rel));
      if(!preset) {
        notes.push_back(preset.error());
        return;
      }
      PresetResult result;
      if(on.size() == surfaces.size()) {
        result = applyPreset(store, **preset, surfaces, 0, shader);
        if(setBy)
          for(const size_t i : result.surfaces)
            (*setBy)[i] = rel;
      } else {
        std::vector<Surface> some;
        for(const size_t i : on)
          some.push_back(surfaces[i]);
        const uint32_t selection = shader && !some.empty() ? some.front().item : 0;
        result                   = applyPreset(store, **preset, some, selection, shader);
        for(size_t k = 0; k < on.size(); ++k)
          surfaces[on[k]] = std::move(some[k]);
        if(setBy)
          for(const size_t k : result.surfaces)
            (*setBy)[on[k]] = rel;
      }
      if(result.changed == 0)
        notes.push_back(std::format("the material preset {} is for none of its surfaces", rel));
    };
    // a choice's surfaces back to their own first, so nothing of what was chosen before stays
    const auto backToOwn = [&](std::span<const size_t> on) {
      for(const size_t i : on) {
        surfaces[i] = own[i];
        if(setBy)
          (*setBy)[i].clear();
      }
    };
    // each worn item's colour on its surfaces as it came, the item selected, before the rest
    for(const auto& [key, rel] : choices.colors) {
      if(rel.empty())
        continue;  // its own
      std::vector<size_t> on;
      for(size_t i = 0; i < own.size(); ++i)
        if(own[i].worn == key)
          on.push_back(i);
      if(on.empty()) {
        notes.push_back(std::format("its worn item {} isn't there for its colour {}", key, rel));
        continue;
      }
      const auto preset = store.file(libraryPathOf(rel));
      if(!preset) {
        notes.push_back(preset.error());
        continue;
      }
      std::vector<Surface> some;
      for(const size_t i : on)
        some.push_back(surfaces[i]);
      const PresetResult result = applyPreset(store, **preset, some, some.front().item);
      for(size_t k = 0; k < on.size(); ++k)
        surfaces[on[k]] = std::move(some[k]);
      if(setBy)
        for(const size_t k : result.surfaces)
          (*setBy)[on[k]] = rel;
      if(result.changed == 0)
        notes.push_back(std::format("the colour {} is for none of its item's surfaces", rel));
    }
    for(const std::string& preset : choices.presets)
      put(preset, all, false);
    if(choices.skin) {
      backToOwn(skin);
      if(!choices.skin->empty())
        put(*choices.skin, skin, false);
    }
    if(choices.eyes) {
      backToOwn(eyes);
      if(!choices.eyes->empty())
        put(*choices.eyes, eyes, false);
    }
    if(choices.makeup && !choices.makeup->empty())
      put(*choices.makeup, skin, false);
    for(const std::string& preset : choices.presetsOver)
      put(preset, all, false);
    for(const scene::MaterialChoices::Tattoo& tattoo : choices.tattoos)
      if(tattoo.on)
        put(tattoo.rel, skin, false);
    if(!choices.shaders.empty()) {
      const std::vector<std::string> keys = surfaceKeys(own);
      for(const auto& [key, shader] : choices.shaders) {
        const auto at = std::ranges::find(keys, key);
        if(at == keys.end()) {
          notes.push_back(std::format("its surface {} isn't there for its shader", key));
          continue;
        }
        const size_t one[] = {size_t(at - keys.begin())};
        if(!shader.rel.empty())
          put(shader.rel, one, true);
        for(const std::string& option : shader.options)
          put(option, one, true);
      }
    }
  }
  for(size_t i = 0; i < surfaces.size() && i < edits.size(); ++i)
    swapMaps(surfaces[i], edits[i]);
  return notes;
}

std::expected<PresetReach, std::string> presetReach(AssetStore& store, const MaterialSource& source, const std::string& file) {
  const auto preset = store.file(libraryPathOf(file));
  if(!preset)
    return std::unexpected(preset.error());
  std::vector<Surface>                   surfaces = source.base();
  const std::vector<scene::SurfaceFacts> facts    = factsOf(surfaces);
  const std::vector<size_t>              eyes     = eyeSurfaces(facts, surfaces);
  const std::vector<size_t>              skin     = skinSurfaces(facts, surfaces);
  const PresetResult                     result   = applyPreset(store, **preset, surfaces, 0);
  const auto                             share    = [&](const std::vector<size_t>& part) {
    const auto on = std::ranges::count_if(part, [&](size_t i) { return std::ranges::contains(result.surfaces, i); });
    return part.empty() ? 0.0f : float(on) / float(part.size());
  };
  const bool lands = !result.surfaces.empty();
  return PresetReach{
      .lands = lands,
      .onlyEyes = lands && std::ranges::all_of(result.surfaces, [&](size_t i) { return std::ranges::contains(eyes, i); }),
      .onlyBody = lands && std::ranges::all_of(result.surfaces, [&](size_t i) { return facts[i].body; }),
      .eyes     = share(eyes),
      .skin     = share(skin),
      .whole    = result.mostValues >= kWholeMaterial,
      .shader   = shaderPresetOf(**preset)};
}

Restyled restyle(AssetStore&                           store,
                 MaterialSource&                       source,
                 const scene::MaterialChoices&         choices,
                 std::span<const scene::MaterialEdits> edits,
                 std::stop_token                       stop) {
  const auto               started = std::chrono::steady_clock::now();
  const AssetStore::InUse  inUse(store);
  Restyled                 out;
  std::vector<Surface>     surfaces = source.base();
  std::vector<std::string> setBy;
  out.notes = applyChoices(store, surfaces, choices, edits, &setBy);
  core::throwIfStopped(stop);
  out.materials.surfaces = factsOf(surfaces);
  std::vector<LoweredSurface> lowered;
  lowered.reserve(surfaces.size());
  for(size_t i = 0; i < surfaces.size(); ++i) {
    lowered.push_back(lowerSurface(surfaces[i]));
    describeMaps(out.materials.surfaces[i], lowered.back());
    out.materials.surfaces[i].preset = std::move(setBy[i]);
  }

  // the images they read: those the source still has (held here until the materials do), else decoded
  // now beside each other, as an import's are (Late: under the process's cap on decodes at once)
  std::map<ImageKey, std::shared_ptr<const scene::Image>> held;
  std::vector<ImageKey>                                   wanted;
  for(const LoweredSurface& surface : lowered)
    for(const auto& [slot, key] : surface.textures)
      if(!held.contains(key) && !std::ranges::contains(wanted, key)) {
        if(auto image = source.image(key))
          held.emplace(key, std::move(image));
        else
          wanted.push_back(key);
      }
  std::vector<std::expected<scene::Image, std::string>> decoded(wanted.size(), std::unexpected(std::string()));
  const ImageReader                                     reader(store, source.maxTextureSize());
  core::parallelFor(
      wanted.size(), core::backgroundThreads(),
      [&](size_t i) {
        core::throwIfStopped(stop);
        decoded[i] = reader.decode(wanted[i]);
      },
      core::Urgency::Late);
  core::throwIfStopped(stop);
  for(size_t i = 0; i < wanted.size(); ++i) {
    if(!decoded[i]) {
      out.notes.push_back(decoded[i].error());
      continue;
    }
    auto image = std::make_shared<const scene::Image>(std::move(*decoded[i]));
    source.keep(wanted[i], image);
    held.emplace(wanted[i], std::move(image));
    ++out.decoded;
  }

  // the materials, each image once
  std::map<ImageKey, uint32_t> slot;
  for(size_t i = 0; i < lowered.size(); ++i) {
    LoweredSurface&  surface  = lowered[i];
    scene::Material& material = out.materials.materials.emplace_back(std::move(surface.material));
    if(surface.hairGradient) {
      material.baseColor        = glm::vec4(1.0f, 1.0f, 1.0f, material.baseColor.w);
      material.baseColorTexture = hairTexture(uint32_t(out.materials.images.size()));
      out.materials.images.push_back(std::make_shared<const scene::Image>(hairImage(*surface.hairGradient)));
    }
    for(const auto& [which, key] : surface.textures) {
      const auto image = held.find(key);
      if(image == held.end())
        continue;  // noted where it couldn't be decoded
      const auto [at, added] = slot.try_emplace(key, uint32_t(out.materials.images.size()));
      if(added)
        out.materials.images.push_back(image->second);
      textureOf(material, which).image = at->second;
    }
    if(surface.flux) {
      if(source.area(i) > 0.0)
        spreadFlux(material, *surface.flux, source.area(i));
      else
        out.notes.push_back(std::format("{} gives off a flux its area wasn't measured for: it is dark", material.name));
    }
  }
  out.unheard = source.unheard(out.notes);
  out.ms      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  return out;
}

}  // namespace fv::daz
