#pragma once

#include "engine/scene/camera.hpp"
#include "engine/scene/look.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fv::io {

/// What the native app takes from a Figure Viewer scene file (.fvscene) so far: its free view and its
/// look. What else the file asks for that isn't drawn yet is listed in `notes`.
struct SceneFile {
  std::optional<scene::CameraView> view;   ///< the free view; none when the file has none
  scene::Look                      look;   ///< the file's, or the defaults where it has none
  std::vector<std::string>         notes;  ///< what isn't drawn yet, a line each, for the log
  std::string                      error;  ///< empty on success

  bool ok() const { return error.empty(); }
};

/// Reads a .fvscene (the app's src/lib/scene/sceneFile.ts): the view's free camera (`view.free`: its
/// position, target and lens's focal length) and the look (`raster`: the exposure). Its props aren't
/// loaded: open a glTF of the scene beside it.
SceneFile readSceneFile(const std::filesystem::path& path);

}  // namespace fv::io
