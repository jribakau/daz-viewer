#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/figure.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/scene/model.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// A DAZ figure as a document has it, to put things on or take them off (wearItems, takeOffItems)
struct Wearer {
  std::shared_ptr<const EditableFigure> figure;
  std::shared_ptr<const scene::Model>   model;      ///< its model as it stands: shaped, posed, dressed
  std::shared_ptr<const Shape>          shape;      ///< what `model` was made at; none: made anew
  std::shared_ptr<MaterialSource>       materials;  ///< what its materials are made from
  ShapeValues                           values;     ///< what it is shaped and posed at now
  std::string asset;  ///< the library path of its own .duf: the presets its post-load script puts on its add-ons
  /// Keys it doesn't wear that what is put on isn't given: its scene file's items it couldn't put on
  std::vector<std::string> takenKeys;
  int64_t                  lastId = 0;  ///< the highest number of those; what is put on is numbered past it
};

/// A change of a figure's feet that putting something on or taking it off makes (a heel's pose, set as
/// it goes on and put back as it comes off): for the caller to make in its values (putFeet)
struct FootChange {
  std::string          dial;  ///< a dial's name, as a scene file names it; empty: bone `bone`'s turn about `axis`
  std::string          bone;  ///< the bone's id
  int                  axis = 0;
  std::optional<float> value;   ///< what it goes to; none: as the figure's files stand it
  std::optional<float> onlyAt;  ///< made only where it stands at this (what the heel set); none: wherever it stands
};
/// Makes `changes` in `values`
void putFeet(ShapeValues& values, std::span<const FootChange> changes);

/// A figure that has put something on or taken something off: a figure of the same body that wears
/// other things, its model as it is now, and what its materials are made from
struct Redressed {
  std::shared_ptr<const EditableFigure> figure;
  scene::Model                          model;
  std::optional<scene::NodePose>        pose;   ///< its nodes as they stand now; none: as they stood
  std::shared_ptr<const Shape>          shape;  ///< what `model` was made at
  std::shared_ptr<MaterialSource>       materials;
  /// Each of `model`'s materials' place among those of the model before; none for one put on
  std::vector<std::optional<uint32_t>> materialWas;
  std::vector<std::string>             put;  ///< the keys of the items put on
  std::vector<std::string> takenOff;         ///< the keys of those taken off (the same garment worn before, replaced)
  std::vector<std::string> notes;            ///< what couldn't be read or made, a line each
  /// The ids (and names) of the bones only what was taken off was skinned to (a skirt's own): their pose
  /// goes with it, out of `shape` and for the caller out of its values
  std::vector<std::string> bonesGone;
  /// What it did to the figure's feet (a heel's pose set, or put back), for the caller's values: `model`
  /// put on is fitted with them made, one taken off is as it stood (a reshape puts the feet back)
  std::vector<FootChange> feet;
  double                  ms = 0.0;

  /// How long a wear's steps took, milliseconds: what a slow one's log says it went on
  struct Steps {
    double read = 0.0;  ///< its files read, its nodes placed, its presets put on
    double drawn = 0.0;  ///< its SubD meshes subdivided, its strand hairs drawn as ribbons, its images decoded beside them
    double merged = 0.0;  ///< what it took off taken out, it merged into the figure, the figure made again of it
    double fitted = 0.0;  ///< the figure reshaped with it: it fitted to its shape and pose
  };
  Steps steps;
};

/// Puts the DAZ files `items` (each a library path; a key and a colour are left to the caller) on
/// `wearer`'s figure without reading it again, as a load puts what a figure wears on (loadAsset): each
/// file's nodes that hang from none of its others are items of their own, each a key "w<n>" past the
/// figure's (".<k>" after it for the k-th past the first); their meshes skinned to its bones (the bones
/// they bring of their own added to its rig), their materials as they came with the presets the
/// figure's script puts on them (a brow's, a character's add-on's), their images decoded beside the
/// rest but for those the figure holds already (at the size the figure's were read at, its
/// MaterialSource's, whatever `options` says), a SubD garment subdivided as the figure's body is, a
/// strand hair drawn as ribbons; then fitted to its shape and pose (`wearer.values`) as a reshape fits
/// what it wears, by their own copies of its dials where they have them. What the figure wore of the
/// same garment (an item of the same node definitions) is taken off first, as the old app took it off.
/// @return the figure wearing them too, or why none of them could be put on (a file that isn't
///   there, holds no scene, or brings nothing to wear)
[[nodiscard]] std::expected<Redressed, std::string> wearItems(AssetStore&                  store,
                                                              const Wearer&                wearer,
                                                              std::span<const std::string> items,
                                                              const LoadOptions&           options = {});

/// Takes the items of `keys` off `wearer`'s figure: their meshes, parts, materials, images and lights out
/// of its model (the bones and skins they brought stay, unused, their bones' pose for the caller to drop:
/// Redressed::bonesGone), the figure made again of what is left with nothing read or reshaped (what
/// remains is as it stood)
/// @return the figure without them, or why: it wears none of them
[[nodiscard]] std::expected<Redressed, std::string> takeOffItems(const Wearer& wearer, std::span<const std::string> keys, AssetStore& store);

/// What a figure is without some of its items (takeOut): its parts and model without them, its
/// materials' surfaces and areas without theirs, and where each of what is left was before
struct TakenOut {
  EditableFigure::Parts                parts;
  scene::Model                         model;
  std::vector<Surface>                 base;
  std::vector<double>                  areas;
  std::vector<std::optional<uint32_t>> materialWas;  ///< each material left's place before
  std::vector<std::optional<uint32_t>> wornWas;      ///< each worn mesh left's place before
  std::vector<std::string> bonesGone;  ///< the ids and names of the items' own bones only what went was skinned to
};
/// `figure` (its model `model`, its materials made from `source`) without its items `items` (by their
/// place in its items): their vertex sets, parts and their placements, materials and lights out, every
/// index to what is left moved on; the skins and bones they brought stay
TakenOut takeOut(const EditableFigure& figure, const scene::Model& model, const MaterialSource& source, std::span<const uint32_t> items);

/// The shape `shape` with its worn meshes' own dials where `wornWas` (TakenOut's) puts them: none for a
/// mesh put on since, which a reshape then fits whatever moved
std::shared_ptr<Shape> reshelved(const Shape& shape, std::span<const std::optional<uint32_t>> wornWas);

/// The items of `figure` the same garment as those of `sources` (a node definition of theirs, "file#id"):
/// what putting them on takes off
std::vector<uint32_t> sameGarment(const EditableFigure& figure, std::span<const std::string> sources);

/// An item's key's place among its file's pieces: "w3.2" is the third, "w3" the first
int pieceOfKey(std::string_view key);

}  // namespace fv::daz
