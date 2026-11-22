#pragma once

#include "engine/doc/materials.hpp"
#include "engine/scene/model.hpp"
#include "engine/scene/stage.hpp"
#include "engine/scene/transform.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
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
};

/// What is in the scene: its props, a parent before or after its children. Never changed once made: an
/// edit makes a new version that shares what it leaves alone (a prop's model is shared, not copied),
/// so a version handed to another thread stays as it was, and comparing two versions' pointers says
/// whether anything changed.
struct Scene {
  std::vector<Prop> props;

  /// The prop of `id`; none when it has none
  const Prop* find(uint32_t id) const;
};

/// Where `prop` stands in the world: its placement through its parents' (a loop of parents is cut
/// where it closes)
glm::mat4 toWorld(const Scene& scene, const Prop& prop);
/// Whether `prop` is drawn: it and every prop it stands in are shown
bool drawn(const Scene& scene, const Prop& prop);
/// A new version of `scene` with `prop` in place of the one of its id, sharing the rest
std::shared_ptr<const Scene> withProp(const Scene& scene, const Prop& prop);

/// The scene being worked on, as Figure Viewer saves it: its stage (the view, the look, the light),
/// which isn't an undo step, and the version of what is in it.
struct Document {
  scene::Stage                 stage;
  std::shared_ptr<const Scene> scene = std::make_shared<const Scene>();
};

}  // namespace fv::doc
