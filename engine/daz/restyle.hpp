#pragma once

#include "engine/daz/library.hpp"
#include "engine/daz/material.hpp"
#include "engine/daz/preset.hpp"
#include "engine/daz/recolour.hpp"
#include "engine/scene/material_edits.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace fv::daz {

/// How many texels a hair's root-to-tip colour is drawn in, root to tip: its blend's curve, smooth
inline constexpr uint32_t kHairGradientTexels = 64;

/// A texture a material reads: an image, or a base colour image with a cut-out's grey as its alpha
struct ImageKey {
  std::string path;     ///< a library path; empty: a white image under `opacity`
  std::string opacity;  ///< empty: none
  bool        srgb = true;
  /// A tint baked into it (recolourImage): its colour, linear, then its strength; a strength of 0: none
  std::array<float, 4> tint{};
  auto                 operator<=>(const ImageKey&) const = default;
};

/// Reads the images a DAZ asset's materials read from the content library, each at most `maxSize`
/// pixels wide. Any thread may use it.
class ImageReader {
public:
  /// @param store the content library's files, which the images are read from
  /// @param maxSize the widest a level kept is, pixels: larger levels are left out
  ImageReader(AssetStore& store, uint32_t maxSize)
      : m_store(store)
      , m_maxSize(maxSize) {}

  /// An image file from the library, decoded, its levels from `maxSize` down (a layered image's layers
  /// are read whole: its compositing scales them)
  std::expected<scene::Image, std::string> readFile(const std::string& path, bool srgb, uint32_t maxSize) const;
  /// The image a channel reads, its levels from the largest kept down: a file, or a layered image
  /// (libraryImage()'s "layered:<file>#<id>") composited
  std::expected<scene::Image, std::string> read(const std::string& path, bool srgb) const;
  /// The texture `key` names: its image, a cut-out's grey taken as its alpha
  std::expected<scene::Image, std::string> decode(const ImageKey& key) const;

private:
  AssetStore& m_store;
  uint32_t    m_maxSize;
};

/// A surface's material as the renderer draws it (lower()), and what is left to make of it: the textures
/// it reads, yet to be decoded, a light given as a flux, a strand hair's colours
struct LoweredSurface {
  /// Which of the material's textures an image is (textureOf)
  enum class Slot : uint8_t { BaseColor, Normal, Emissive };
  scene::Material                        material;  ///< as drawn, its textures' images not yet given
  std::vector<std::pair<Slot, ImageKey>> textures;  ///< the images its textures read, yet to be decoded
  std::optional<EmittedFlux>             flux;      ///< its light given as a flux, which its area spreads (emissiveOf)
  /// A strand hair's colours, which its ribbons read along them (hairImage) in place of its maps,
  /// which weren't made for the ribbons' UVs
  std::optional<HairBlend>           hairGradient;
  Recolour                           tint;  ///< the tint its strand hair's colours take (tintSurface); none: their own
  scene::SurfaceMaps                 maps;  ///< the maps its channels name, by the slots the Material tab swaps them in
  std::vector<scene::SurfaceTexture> listed;  ///< every map its channels read, as the Material tab lists them
};
/// A surface's channels as the material the renderer draws, and what is left to make of it
LoweredSurface lowerSurface(const Surface& surface);
/// What `lowered` tells of its surface's maps, into `facts`: the slots the Material tab swaps, and every map
void describeMaps(scene::SurfaceFacts& facts, const LoweredSurface& lowered);

/// The tint `edits` set (recolor and recolorStrength, the Wardrobe's), on `lowered`: baked into its
/// base colour's image as it is decoded (ImageKey::tint), else its flat colour moved to it; a strand
/// hair's colours tinted as they are drawn (LoweredSurface::tint, hairImage)
void tintSurface(LoweredSurface& lowered, const scene::MaterialEdits& edits);
/// A hair's colours root to tip as an RGBA8 image a texel wide, the root's at the top, with its levels,
/// tinted by `tint` (none: their own)
scene::Image hairImage(const HairBlend& hair, const Recolour& tint = {});
/// How a strand's ribbons read `image`, a hairImage(), along them: the root's texel's middle to the tip's
scene::TextureRef hairTexture(uint32_t image);
/// The texture of `material` that `slot` is
scene::TextureRef& textureOf(scene::Material& material, LoweredSurface::Slot slot);

/// What a loaded DAZ asset's materials are made from, kept with it so they can be made again without
/// reading it again (restyle()): its surfaces as it and what it wears came with their own presets on (a
/// character's add-ons', an item's colour), before the scene's choices; and the images decoded for them,
/// which a restyle decodes only once while something holds them (a version of the document's materials,
/// the model's own). It doesn't hold them itself: an image no version reads any more (a skin tried, then
/// another chosen, or past History's steps) is let go. Any thread may use it.
class MaterialSource {
public:
  /// @param base the surfaces as the asset came, before the scene's choices
  /// @param areas each surface's area at rest, square metres, for an emitter whose light is a flux; 0
  ///   where it wasn't measured
  /// @param maxTextureSize the widest an image's level is kept, pixels (the load's)
  MaterialSource(std::vector<Surface> base, std::vector<double> areas, uint32_t maxTextureSize)
      : m_base(std::move(base))
      , m_areas(std::move(areas))
      , m_maxTextureSize(maxTextureSize) {}

  /// The surfaces as the asset came, before the scene's choices
  const std::vector<Surface>& base() const { return m_base; }
  /// Surface `surface`'s area at rest, square metres; 0 where it wasn't measured
  double area(size_t surface) const { return surface < m_areas.size() ? m_areas[surface] : 0.0; }
  /// The widest an image's level is kept, pixels
  uint32_t maxTextureSize() const { return m_maxTextureSize; }
  /// The image decoded for `key` while something still holds it; none when it hasn't been, or was let go
  std::shared_ptr<const scene::Image> image(const ImageKey& key) const;
  /// Remembers an image decoded for `key`, for as long as something else holds it
  void keep(const ImageKey& key, const std::shared_ptr<const scene::Image>& image);
  /// How many of the images it remembers are still held
  size_t imageCount() const;
  /// Of `notes` (what a load or a restyle couldn't make), those it hasn't been given before, each
  /// remembered now: what a change brought, not what was so before it
  std::vector<std::string> unheard(std::span<const std::string> notes);
  /// What a figure's materials are made from once it wears other things (`base` and `areas` its
  /// surfaces and theirs now): the images this one and `also` hold, and the notes they were given, kept
  std::shared_ptr<MaterialSource> with(std::vector<Surface> base, std::vector<double> areas, const MaterialSource* also = nullptr) const;

private:
  std::vector<Surface>                                  m_base;
  std::vector<double>                                   m_areas;
  uint32_t                                              m_maxTextureSize = 0;
  mutable std::mutex                                    m_mutex;
  std::map<ImageKey, std::weak_ptr<const scene::Image>> m_images;  // under m_mutex
  std::set<std::string>                                 m_heard;   // under m_mutex: unheard()'s
};

/// Each surface's key as its material's is: scene::nameKeys of their names
std::vector<std::string> surfaceKeys(std::span<const Surface> surfaces);

/// Lays a figure's choices over `surfaces`, which are as it came (MaterialSource::base), in the old app's
/// order: its presets in order, then the skin chosen on its skin and the eyes on its eyes (each first
/// back to `surfaces`' own, so nothing of what was chosen before stays; "" the character's own), the
/// makeup on its skin, the presets laid over them, the tattoos shown on its skin, each worn item's
/// colour on that item's surfaces (Surface::worn; first back to their own, the item selected), and each
/// surface's shader preset and its options, whatever shader it is; then the maps `edits` (one a
/// surface, or none) swap (isMapEdit).
/// @param setBy filled, when given, with each surface's preset that set it last ("" as it came:
///   scene::SurfaceFacts::preset)
/// @return what couldn't be: a preset that isn't there or lands on none of them, a line each
std::vector<std::string> applyChoices(AssetStore&                           store,
                                      std::span<Surface>                    surfaces,
                                      const scene::MaterialChoices&         choices,
                                      std::span<const scene::MaterialEdits> edits,
                                      std::vector<std::string>*             setBy = nullptr);

/// Where a material preset lands on a figure as it came (MaterialSource::base), which says what it is
/// to it: its eyes, its skin, or something laid over them
struct PresetReach {
  bool         lands    = false;               ///< on any of its surfaces
  bool         onlyEyes = false;               ///< on its eyes and nothing else (eyeSurfaces)
  bool         onlyBody = false;               ///< on the figure's own surfaces, nothing it wears (SurfaceFacts::body)
  float        eyes     = 0.0f;                ///< the share of its eyes it lands on
  float        skin     = 0.0f;                ///< and of its skin (skinSurfaces)
  bool         whole    = false;               ///< a whole material of a surface (kWholeMaterial values), not an option
  ShaderPreset shader   = ShaderPreset::None;  ///< what it is as a shader preset on the surfaces picked
};
/// Which of the material presets at library paths `files` land on the surfaces of the worn items `keys`
/// (Surface::worn) of `source`'s figure, put on them as their colour is (applyChoices: the item
/// selected): one a file, 1 for one that does. A shader preset this renderer can't show
/// (ShaderPreset::NoValues, OtherShader) doesn't; one that can't be read doesn't.
std::vector<uint8_t> presetsOnItems(AssetStore&                  store,
                                    const MaterialSource&        source,
                                    std::span<const std::string> keys,
                                    std::span<const std::string> files);

/// Which of the material presets `candidates` (library paths: an item's product's colours) a 3Delight-era
/// item `keys` of `source`'s figure takes as it goes on, so it looks as its Iray version does (the old
/// app's chooseIrayPreset): one that keeps its look, put on it as its colour is (the item selected): an
/// Iray material on each surface it reaches, a whole one (kWholeMaterial values), on at least half its
/// 3Delight surfaces, and any base colour or normal map it sets the one the surface has (the same colour
/// of a garment in Iray, not another). Of those, the one that keeps most maps, then sets most values,
/// then comes first.
/// @return its library path; none for an item none fits, or one that is Iray's already
std::optional<std::string> chooseIrayPreset(AssetStore&                  store,
                                            const MaterialSource&        source,
                                            std::span<const std::string> keys,
                                            std::span<const std::string> candidates);

/// Where the preset at library path `file` lands on `source`'s figure
/// @return where, or why it can't be read
std::expected<PresetReach, std::string> presetReach(AssetStore& store, const MaterialSource& source, const std::string& file);

/// What restyle() made
struct Restyled {
  scene::MaterialSet       materials;    ///< in place of the model's, one a surface
  std::vector<std::string> notes;        ///< what couldn't be made, a line each
  std::vector<std::string> unheard;      ///< of them, those the source's load or a restyle before hadn't given
  size_t                   decoded = 0;  ///< images decoded for it: the rest were the source's
  double                   ms      = 0.0;
};

/// A DAZ asset's materials made again from `source` with `choices` and the maps `edits` swap (applyChoices),
/// lowered as a load lowers them, the images they read that the source hasn't decoded beside each other
/// (and kept by it), its emitters' fluxes spread over their areas. Its geometry isn't read again, nor
/// any of its files but the presets'.
Restyled restyle(AssetStore&                           store,
                 MaterialSource&                       source,
                 const scene::MaterialChoices&         choices,
                 std::span<const scene::MaterialEdits> edits,
                 std::stop_token                       stop = {});

}  // namespace fv::daz
