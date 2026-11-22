#pragma once

#include "engine/doc/animation.hpp"
#include "engine/doc/materials.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/model.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scene/stage.hpp"
#include "engine/scene/transform.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::daz {
class EditableFigure;
struct ShapeValues;
struct Shape;
}  // namespace fv::daz

namespace fv::doc {

/// A DAZ figure's dials, by the name a scene file gives each (daz::DialValues)
using DialValues = std::map<std::string, float, std::less<>>;

/// A prop's parent when it stands in the world (ids start at 1)
inline constexpr uint32_t kNoParent = 0;

/// A scene file's worn item a DAZ figure couldn't put on (a product not installed here): kept for a save
/// to write back as it was, its key and number not given to what is put on since
struct Unworn {
  std::string identity;                             ///< what tells its entry from the file's others (io::wornIdentity)
  std::string key;                                  ///< its key ("w2"); empty in a file from before keys
  int64_t     id                              = 0;  ///< its number; 0 in a file from before numbers
  bool        operator==(const Unworn&) const = default;
};

/// A camera prop's: its lens, how far ahead of it down its -Z the point the view orbits is, and whether
/// looking through it holds it still (a scene file's `camera`)
struct PropCamera {
  /// The nearest its target may be, metres (the old renderer's): nearer, the orbit has no room to turn in
  static constexpr float kNearestTarget = 1e-3f;

  scene::Lens lens;  ///< what it looks through: the view's while it is looked through
  /// How far ahead of it, down its -Z, the point the view through it orbits is, metres
  float targetDistance                      = scene::kDefaultTargetDistance;
  bool  locked                              = false;  ///< the view through it moves, but doesn't move it
  bool  operator==(const PropCamera&) const = default;
};

/// A light prop's (a scene file's `light`): its light, down its -Z, and its group in the light mix
/// (scene::LightMix's lamps: 0 to 2)
struct PropLight {
  scene::Light light;      ///< what it gives, shining down its -Z (its model's one light)
  uint8_t      group = 0;  ///< its lamp group in the light mix, 0 to 2 (scene::LightMix::lamp)
  bool         operator==(const PropLight&) const = default;
};

/// A thing in the scene, as a scene file lists it: a model read from a file or a DAZ asset, a light,
/// a camera, or a group that others stand in. It stands where its placement puts it in its parent,
/// its nodes as its pose has them.
struct Prop {
  /// What it is (a scene file's kinds, in io::SceneProp::Kind's order): a glTF model; a DAZ asset (a
  /// figure, a character, a set, a vehicle); or what has no geometry of its own
  enum class Kind { Model, Daz, Camera, Light, Group };

  uint32_t              id     = 0;          ///< the scene's own, never reused
  uint32_t              parent = kNoParent;  ///< the prop it stands in, by id
  Kind                  kind   = Kind::Model;
  std::string           kindName;  ///< as a scene file names it ("model", "character", "set", "light", ...)
  std::string           name;
  std::filesystem::path source;  ///< the file it was read from
  /// As read, shared by every version that has it. None: nothing to draw (a camera, a group), not
  /// read yet (it was hidden when the scene was opened: the session reads it once it is shown), or
  /// not readable (the session said why)
  std::shared_ptr<const scene::Model> model;
  scene::Transform                    placement;     ///< in its parent
  bool                                shown = true;  ///< its own: drawn when it and every prop it stands in are shown
  scene::NodePose                     pose;  ///< each node's transform in its parent; none: as the file has them
  bool settleHair = false;  ///< its dForce strand hair settles under gravity as it is drawn (a scene file's dForce on)
  std::string fileId;  ///< its record's id in the scene file ("p:3"), which a save writes over; empty for one no file has
  /// For one no file has yet, copied from one that has: that record's id, which a save starts its own
  /// record from, so what of it isn't read (yet) is kept; empty for none
  std::string copyOf;
  /// A DAZ figure's (none for anything else), shared by every version that has them: what shapes and
  /// poses it again; what it is shaped and posed at (its dials, its bones' channels, over its own:
  /// what a save writes and undo goes back to); and what its model and pose were made at, behind
  /// `shaping` while the session reshapes it (Session::setDials)
  std::shared_ptr<const daz::EditableFigure> figure;
  std::shared_ptr<const daz::ShapeValues>    shaping;
  std::shared_ptr<const daz::Shape>          shape;
  /// What the user made of its materials (the Material tab's edits, a DAZ figure's presets chosen),
  /// shared by every version that has it; none: its model's own
  std::shared_ptr<const PropMaterials> materials;
  /// The keys of what a DAZ figure wears that it keeps on but doesn't draw (daz::EditableFigure::Item::key)
  std::vector<std::string> hiddenItems;
  /// A scene file's worn items a DAZ figure couldn't put on (a product not installed here): kept for a
  /// save to write back as they were, in their place among the others
  std::vector<Unworn> unworn;
  /// A camera's lens and orbit (Kind::Camera); none for anything else
  std::optional<PropCamera> camera;
  /// A light's light (Kind::Light, its model made of it); none for anything else, or a file's light
  /// that said nothing of it
  std::optional<PropLight> light;
  /// What of it moves over time (doc/animation.hpp): the clip of its model that plays, a DAZ animation on a
  /// figure, the user's keys; shared by every version that has it. None: its model's first clip plays,
  /// if it has any
  std::shared_ptr<const Animation> animation;
  /// A DAZ figure's rain on its skin (the old app's Physics › Rain); none: its skin is dry, and a save
  /// writes nothing of it
  std::optional<scene::SkinRain> rain;
};

/// What is in the scene: its props, a parent before or after its children. Never changed once made: an
/// edit makes a new version that shares what it leaves alone (a prop's model is shared, not copied),
/// so a version handed to another thread stays as it was, and comparing two versions' pointers says
/// whether anything changed.
struct Scene {
  std::vector<Prop> props;
  /// The camera prop the view looks through (a scene file's `view.active`), by id; 0 for the free view
  uint32_t viewCamera = 0;
  /// The light round the scene as this version has it (the stage's surroundings asked for), so an undo
  /// puts back what a lighting edit changed (the old app's journaled lighting.set); none in a version of
  /// before the document's first lighting edit, whose light is the stage's
  std::shared_ptr<const scene::Surroundings> surroundings;
  /// What stands round the scene as this version has it (the stage's backdrop), so an undo puts back what a
  /// World tab edit changed (the old app's journaled backdrop.set); none in a version of before the
  /// document's first backdrop edit, whose backdrop is the stage's
  std::shared_ptr<const scene::Backdrop> backdrop;

  /// The prop of `id`; none when it has none
  const Prop* find(uint32_t id) const;
};

/// Where `prop` stands in the world: its placement through its parents' (a loop of parents is cut
/// where it closes)
glm::mat4 toWorld(const Scene& scene, const Prop& prop);
/// Whether `prop` is drawn: it and every prop it stands in are shown
bool drawn(const Scene& scene, const Prop& prop);
/// Whether prop `id` is `ancestor` or stands in it, through its parents (a loop of parents ends the walk)
bool standsIn(const Scene& scene, uint32_t id, uint32_t ancestor);
/// A new version of `scene` with `prop` in place of the one of its id, sharing the rest
std::shared_ptr<const Scene> withProp(const Scene& scene, const Prop& prop);

/// The scene being worked on, as Figure Viewer saves it: its stage (the view, the look, the light, the
/// backdrop), and the version of what is in it. The view and the look aren't undo steps; the light and the
/// backdrop are, through the version's copies of them (Scene::surroundings, Scene::backdrop).
struct Document {
  scene::Stage                 stage;
  std::shared_ptr<const Scene> scene = std::make_shared<const Scene>();
};

}  // namespace fv::doc
