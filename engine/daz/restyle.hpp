#pragma once

#include "engine/daz/library.hpp"
#include "engine/daz/material.hpp"
#include "engine/daz/preset.hpp"
#include "engine/scene/material_edits.hpp"

#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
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
  bool        srgb                               = true;
  auto        operator<=>(const ImageKey&) const = default;
};

/// Reads the images a DAZ asset's materials read from the content library, each at most `maxSize`
/// pixels wide. Any thread may use it.
class ImageReader {
public:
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
  enum class Slot : uint8_t { BaseColor, Normal, Emissive };
  scene::Material                        material;
  std::vector<std::pair<Slot, ImageKey>> textures;
  std::optional<EmittedFlux>             flux;  ///< its light given as a flux, which its area spreads (emissiveOf)
  /// A strand hair's colours, which its ribbons read along them (hairImage) in place of its maps,
  /// which weren't made for the ribbons' UVs
  std::optional<HairBlend> hairGradient;
  scene::SurfaceMaps       maps;  ///< the maps its channels name, by the slots the Material tab swaps them in
};
LoweredSurface lowerSurface(const Surface& surface);

/// A hair's colours root to tip as an RGBA8 image a texel wide, the root's at the top, with its levels
scene::Image hairImage(const HairBlend& hair);
/// How a strand's ribbons read `image`, a hairImage(), along them: the root's texel's middle to the tip's
scene::TextureRef hairTexture(uint32_t image);
/// The texture of `material` that `slot` is
scene::TextureRef& textureOf(scene::Material& material, LoweredSurface::Slot slot);

/// What a loaded DAZ asset's materials are made from, kept with it so they can be made again without
/// reading it again (restyle()): its surfaces as it and what it wears came with their own presets on (a
/// character's add-ons', an item's colour), before the scene's choices; and the images decoded for them
/// so far, which a restyle decodes only once. Any thread may use it.
class MaterialSource {
public:
  /// @param areas each surface's area at rest, square metres, for an emitter whose light is a flux; 0
  ///   where it wasn't measured
  MaterialSource(std::vector<Surface> base, std::vector<double> areas, uint32_t maxTextureSize)
      : m_base(std::move(base))
      , m_areas(std::move(areas))
      , m_maxTextureSize(maxTextureSize) {}

  const std::vector<Surface>& base() const { return m_base; }
  double                      area(size_t surface) const { return surface < m_areas.size() ? m_areas[surface] : 0.0; }
  uint32_t                    maxTextureSize() const { return m_maxTextureSize; }
  /// The image decoded for `key`; none when it hasn't been
  std::shared_ptr<const scene::Image> image(const ImageKey& key) const;
  /// Keeps an image decoded for `key`
  void keep(const ImageKey& key, std::shared_ptr<const scene::Image> image);
  /// How many images it keeps
  size_t imageCount() const;

private:
  std::vector<Surface>                                    m_base;
  std::vector<double>                                     m_areas;
  uint32_t                                                m_maxTextureSize = 0;
  mutable std::mutex                                      m_mutex;
  std::map<ImageKey, std::shared_ptr<const scene::Image>> m_images;  // under m_mutex
};

/// Each surface's key as its material's is (scene::materialKeys): its name, then "#n" for the n-th of it
std::vector<std::string> surfaceKeys(std::span<const Surface> surfaces);

/// Lays a figure's choices over `surfaces`, which are as it came (MaterialSource::base): its presets in
/// order, then the skin chosen on its skin and the eyes on its eyes (each first back to `surfaces`' own,
/// so nothing of what was chosen before stays; "" the character's own), the makeup on its skin, the
/// presets laid over them, the tattoos shown on its skin, and each surface's shader preset and its
/// options, whatever shader it is; then the maps `edits` (one a surface, or none) swap (isMapEdit).
/// @return what couldn't be: a preset that isn't there or lands on none of them, a line each
std::vector<std::string> applyChoices(AssetStore&                           store,
                                      std::span<Surface>                    surfaces,
                                      const scene::MaterialChoices&         choices,
                                      std::span<const scene::MaterialEdits> edits);

/// Where a material preset lands on a figure as it came (MaterialSource::base), which says what it is
/// to it: its eyes, its skin, or something laid over them
struct PresetReach {
  bool  lands    = false;  ///< on any of its surfaces
  bool  onlyEyes = false;  ///< on its eyes and nothing else (eyeSurfaces)
  float eyes     = 0.0f;   ///< the share of its eyes it lands on
  float skin     = 0.0f;   ///< and of its skin (skinSurfaces)
  bool  whole    = false;  ///< it is a whole material of a surface (kWholeMaterial values), not an option over one
};
/// Where the preset at library path `file` lands on `source`'s figure
/// @return where, or why it can't be read
std::expected<PresetReach, std::string> presetReach(AssetStore& store, const MaterialSource& source, const std::string& file);

/// What restyle() made
struct Restyled {
  scene::MaterialSet       materials;
  std::vector<std::string> notes;        ///< what couldn't be made, a line each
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
