#pragma once

#include "engine/scene/camera.hpp"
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

/// What the native app takes from a Figure Viewer scene file (.fvscene) so far: its free view, and
/// what it changes of the look and the lighting. What else the file asks for that isn't drawn yet is
/// listed in `notes`.
struct SceneFile {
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
/// studio stands in for one that isn't. Its props aren't loaded: open a glTF of the scene beside it.
[[nodiscard]] SceneFile readSceneFile(const std::filesystem::path& path);

}  // namespace fv::io
