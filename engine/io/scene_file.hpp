#pragma once

#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>
#include "engine/scene/surroundings.hpp"
#include "engine/scene/look.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fv::io {

/// What a scene file changes of a `T` (the look, the surroundings): each value it gives, in the order
/// read, so what it doesn't give stays as it was (the app's setLighting and setRaster patch the same
/// way).
template <class T>
class Changes {
public:
  using Change = std::function<void(T&)>;

  void add(Change change) { m_changes.push_back(std::move(change)); }
  bool empty() const { return m_changes.empty(); }
  /// Makes the changes to `to`
  void applyTo(T& to) const {
    for(const Change& change : m_changes)
      change(to);
  }

private:
  std::vector<Change> m_changes;
};

/// A prop a scene file lists (the app's sceneFile.ts ScenePropRecord): what it is, where it stands, and
/// where it comes from
struct SceneProp {
  /// What it is: a model read from a glTF file; a DAZ asset (a figure, a character, a set, a vehicle);
  /// or what has no geometry of its own (a camera, a light, a group, and a kind this app doesn't know)
  enum class Kind { Model, Daz, Camera, Light, Group };

  std::string           id;      ///< the file's own ("p:1"), which a child's parent names
  std::string           parent;  ///< its parent's id; empty at the scene's root
  Kind                  kind = Kind::Group;
  std::string           kindName;                   ///< as the file names it ("figure", "set")
  std::string           name;                       ///< its percent-escapes decoded
  bool                  shown   = true;             ///< it and every prop it stands in are visible
  glm::mat4             toWorld = glm::mat4(1.0f);  ///< its transform through its parents'
  std::filesystem::path file;                       ///< a model's file, where it was found; empty when it wasn't
  std::string           asset;  ///< a DAZ asset's path in the content library, UTF-8 ("People/Genesis 9/…/Leyla 9.duf")

  /// An item a DAZ figure wears: its library path, and the material preset chosen for it (empty for its own)
  struct Worn {
    std::string asset;
    std::string color;
    bool        operator==(const Worn&) const = default;
  };
  std::vector<Worn> worn;  ///< what a DAZ figure wears and shows, in the file's order
  /// The material presets over a DAZ figure, library paths in the order they go on: the file's
  /// `materialPresets`, its `skin`, `eyes` and `makeup`, then `materialPresetsOver`
  std::vector<std::string> presets;
};

/// What the native app takes from a Figure Viewer scene file (.fvscene) so far: its free view, what it
/// changes of the look and the lighting, and its props. What else the file asks for that isn't drawn
/// yet is listed in `notes`.
struct SceneFile {
  std::vector<SceneProp>           props;         ///< in the file's order
  std::optional<scene::CameraView> view;          ///< the free view; none when the file has none
  Changes<scene::Look>             look;          ///< the exposure, the tone map and the grade
  Changes<scene::Surroundings>     surroundings;  ///< the environment, the sun and the ground
  std::vector<std::string>         notes;         ///< what isn't drawn yet, a line each, for the log
  std::string                      error;         ///< empty on success

  bool ok() const { return error.empty(); }
};

/// Reads a .fvscene (the app's src/lib/scene/sceneFile.ts): the view's free camera (`view.free`: its
/// position, target and lens: its focal length and depth of field), the look (`raster`: the exposure, the tone map, the white
/// balance and the grade, the app's warmth taken into the white balance) and the lighting
/// (`lighting`: the environment and the sun; `raster.ground`). An HDR environment's file (`lighting.hdri`)
/// is found where it says, or by its name beside the scene file or in an `hdri` folder there; the
/// studio stands in for one that isn't. Its props (`props`) are listed with their transforms through
/// their parents and their files; a file that has moved with the scene is found (findMoved).
[[nodiscard]] SceneFile readSceneFile(const std::filesystem::path& path);

/// A file a scene file in `folder` names (`named`, UTF-8), as it was saved: where it says (beside the
/// scene file when relative), or, moved with its folders, at the end of that path below `folder` or a
/// folder above it, the longest end first (".../3d/samples/hdri/sky.hdr" in "samples/hdri" beside a
/// scene file in the repository it moved with). Empty when it isn't in any of those.
[[nodiscard]] std::filesystem::path findMoved(const std::string& named, const std::filesystem::path& folder);

}  // namespace fv::io
