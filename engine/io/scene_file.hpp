#pragma once

#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>
#include "engine/scene/surroundings.hpp"
#include "engine/scene/look.hpp"
#include "engine/scene/material_edits.hpp"
#include "engine/scene/model.hpp"
#include "engine/scene/stage.hpp"
#include "engine/scene/transform.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fv::io {

struct SceneAnimation;  // io/scene_animation.hpp
struct ScenePlayback;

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

  std::string id;  ///< the file's own ("p:1"), which a child's parent names
  /// For a save: a prop the file has no record of yet starts its record from a copy of the first of
  /// this id (the prop it was copied from), so what this app doesn't read of that (a hidden figure's
  /// wardrobe and dials, its nodes, its bone) is kept; empty, or of none the file has: a new record
  std::string           copyOf;
  std::string           parent;  ///< its parent's id; empty at the scene's root
  Kind                  kind = Kind::Group;
  std::string           kindName;                   ///< as the file names it ("figure", "set")
  std::string           name;                       ///< its percent-escapes decoded
  bool                  visible = true;             ///< its own (the file's `visible`)
  bool                  shown   = true;             ///< it and every prop it stands in are visible
  scene::Transform      transform;                  ///< in its parent, as the file gives it
  glm::mat4             toWorld = glm::mat4(1.0f);  ///< its transform through its parents'
  std::filesystem::path file;                       ///< a model's file, where it was found; empty when it wasn't
  std::string           asset;  ///< a DAZ asset's path in the content library, UTF-8 ("People/Genesis 9/…/Leyla 9.duf")

  /// An item a DAZ figure wears (the file's `figure.worn`, as the old app wrote it): its file's path in
  /// the library, its node's label, the key its own dials' names carry ("Loosen Neck@w3": "w3", its
  /// file's first piece; "w3.1" its second) and its number ("i:N" to the old app), whether it shows, and
  /// the colour preset chosen for it
  struct Worn {
    std::string                asset;
    std::string                label;
    std::string                key;          ///< empty in a file from before keys
    int64_t                    id      = 0;  ///< 0 in a file from before ids
    bool                       visible = true;
    std::optional<std::string> color;  ///< a library path; "" (the file's null) its own; none: as it was worn
    bool                       operator==(const Worn&) const = default;
  };
  std::vector<Worn> worn;  ///< what a DAZ figure wears, shown or not, in the file's order
  /// For a save: its `worn` is written (each entry over the record's of its key, else of its file and
  /// label, so what this app doesn't read of one stays: its cloth, how tight, its fit); otherwise the
  /// record's stays as it is
  bool writesWorn = false;
  /// For a save that writes `worn`: the record's entries to keep as they are after those (the items a
  /// figure couldn't put on, a product not installed here), each by wornIdentity()
  std::vector<std::string> keptWorn;
  /// The material presets chosen for a DAZ figure (the file's `materialPresets`, `skin`, `eyes`,
  /// `makeup`, `materialPresetsOver`, `tattoos` and `shaders`)
  scene::MaterialChoices choices;
  /// Its material edits (the Material tab's, over its presets), each by its material's key
  /// (scene::materialKeys), in the file's order
  std::vector<std::pair<std::string, scene::MaterialEdits>> materials;
  /// A save leaves its record's material edits and presets as they are: it wasn't read, so they aren't known
  bool keepMaterials = false;

  /// A value a DAZ figure's pose sets on one of its bones' channels (the file's `pose`)
  struct PoseValue {
    /// Which of a bone's channels: the file's `kind`, "rotation", "translation" or "scale"
    enum class Kind : uint8_t { Rotation, Translation, Scale };
    std::string bone;                    ///< its id ("Genesis9", "l_forearm")
    Kind        kind  = Kind::Rotation;  ///< which of its channels
    int         axis  = 0;               ///< 0 to 2 for x, y and z; kGeneralScaleAxis for a scale's general one
    float       value = 0.0f;            ///< degrees, centimetres, or a scale's factor
    bool        operator==(const PoseValue&) const = default;
  };
  /// What a pose value's axis is for a scale of all three axes
  static constexpr int   kGeneralScaleAxis = 3;
  std::vector<PoseValue> pose;  ///< its bones' channels where they differ from how the figure loads
  /// Its dials the file sets (an expression, a body shape), by name, in the order of their names
  std::vector<std::pair<std::string, float>> morphs;
  /// For a save: its `morphs` are written (its figure's `morphs`, each rounded as the old app rounded
  /// it), in place of the record's (but for what of them isn't a number, which stays); otherwise the
  /// record's stay as they are
  bool writesMorphs = false;
  /// For a save: its `pose` is written (its figure's `pose`, as the old app wrote it), in place of the
  /// record's (but for what of it isn't a value this app reads, which stays); otherwise the record's
  /// stays as it is
  bool writesPose = false;
  /// A DAZ figure's dForce is on (the file's `dforce`): its dForce hair settles under gravity, in
  /// whatever mode the file names (settle, gpu)
  bool dforce = false;
  /// A DAZ figure's rain on its skin (the file's `figure.rain`); none where the file says nothing of it
  std::optional<scene::SkinRain> rain;
  /// For a save: its `rain` is written over the record's (io/scene_weather.hpp), none taking it out;
  /// otherwise the record's stays as it is
  bool writesRain = false;

  /// A light's (the file's `light`): shining down its -Z, a directional light's size from its radius
  /// as the old renderer read it (scene::Light::directionalSize); none for a prop that isn't a light
  std::optional<scene::Light> light;
  /// A light's group in the light mix (its `light.group`, scene::LightMix's lamps): 0 to 2
  uint8_t lightGroup = 0;
  /// A camera's (the file's `camera`): its lens, how far ahead of it, down its -Z, the point it orbits
  /// is, and whether looking through it holds it still
  struct Camera {
    scene::Lens lens;
    float       targetDistance                  = 0.0f;  ///< metres
    bool        locked                          = false;
    bool        operator==(const Camera&) const = default;
  };
  std::optional<Camera> camera;  ///< none for a prop that isn't a camera
  /// What of it moves over time (io/scene_animation.hpp): a DAZ figure's animation, a model's clip that
  /// plays, the user's keys; none for nothing
  std::shared_ptr<const SceneAnimation> animation;
};

/// What tells a scene file's worn item from the others (SceneProp::keptWorn): its key, else its file
/// (lower case, forward slashes) and its label
std::string wornIdentity(const SceneProp::Worn& worn);

/// A scene file whole, as it was read or written, kept so a save writes over it and keeps what this app
/// doesn't read (writeSceneFile)
struct SceneJson;

/// What the native app takes from a Figure Viewer scene file (.fvscene) so far: its free view, what it
/// changes of the look and the lighting, and its props. What else the file asks for that isn't drawn
/// yet is listed in `notes`.
struct SceneFile {
  std::vector<SceneProp> props;  ///< in the file's order
  /// How many times its SubD figures are subdivided (the old app's Subdivision, which its figures were
  /// saved at); none when it doesn't say, or says what the app doesn't offer
  std::optional<int> subdivision;
  /// The view: through the camera prop it looks through, else its free view; none when the file has neither
  std::optional<scene::CameraView> view;
  /// The camera prop the view looks through (its `view.active`), by its id; empty for the free view
  std::string activeCamera;
  /// Its free view (`view.free`), where the view goes back to from the camera it looks through; none
  /// when it has none
  std::optional<scene::CameraView> freeView;
  Changes<scene::Look>             look;          ///< the exposure, the tone map and the grade
  Changes<scene::Surroundings>     surroundings;  ///< the environment, the sun and the ground
  /// What stands round the scene (its `backdrop`, io/scene_backdrop.hpp): the default, nothing, for a
  /// file that has none (the old app's)
  scene::Backdrop                      backdrop;
  std::vector<std::string>             notes;     ///< what isn't drawn yet, a line each, for the log
  std::string                          error;     ///< empty on success
  std::shared_ptr<const SceneJson>     json;      ///< the file whole, for a save to write over
  std::shared_ptr<const ScenePlayback> playback;  ///< its timeline (io/scene_animation.hpp); none when it keeps none

  bool ok() const { return error.empty(); }
};

/// Reads a .fvscene (the app's src/lib/scene/sceneFile.ts): the view, through the camera prop it looks
/// through (`view.active`) or its free camera (`view.free`: its position, target and lens: its focal
/// length and depth of field), kept upright, the look (`raster`: the exposure, the tone map, the white
/// balance and the grade, the app's warmth taken into the white balance) and the lighting
/// (`lighting`: the environment and the sun; `raster.ground`, and this app's floor: `groundColor`,
/// `groundRoughness`, `groundFade`). An HDR environment's file (`lighting.hdri`)
/// is found where it says, or by its name beside the scene file or in an `hdri` folder there; the
/// studio stands in for one that isn't. Its props (`props`) are listed with their transforms through
/// their parents and their files (a file that has moved with the scene is found: findMoved), a light's
/// light and a camera's lens.
[[nodiscard]] SceneFile readSceneFile(const std::filesystem::path& path);

/// What a scene file is written from (writeSceneFile)
struct SceneSave {
  /// The file as it was read (SceneFile::json) or last written, written over: what this app doesn't
  /// read of it stays as it is. None for a new file.
  std::shared_ptr<const SceneJson> original;
  /// The look, the surroundings and the free view: where the view goes back to from a camera it looks
  /// through, else the view
  scene::Stage stage;
  /// The camera prop the view looks through (`view.active`), by its id among `props`; empty for the
  /// free view
  std::string activeCamera;
  /// The look, the surroundings and the view as `original` gives them (as they stood once it was read
  /// or written): a value the same in both isn't written over, so one the file has that this app stood
  /// another in for (a tone map it doesn't draw, a sky) stays as the file had it. None: all of it is
  /// written.
  std::optional<scene::Look>         wasLook;
  std::optional<scene::Surroundings> wasSurroundings;
  std::optional<scene::CameraView>   wasView;
  /// The backdrop as `original` gives it, likewise: a value the same in both isn't written over
  std::optional<scene::Backdrop> wasBackdrop;
  /// The props, in the order written. Each goes over its record in `original` (the n-th of an id over
  /// the n-th record of that id), its visibility and transform written where they differ from the
  /// record's, a DAZ figure's morphs and pose where it says to write them (SceneProp::writesMorphs,
  /// writesPose); one the original hasn't is a copy of the record it was copied from written over so
  /// (SceneProp::copyOf), else a new record of its id, kind, name, parent, visibility, transform and
  /// model file (a figure's morphs and pose too, a light's light and a camera's lens). A record's name,
  /// parent, kind, light and camera are written where they differ from it. A record no prop is written
  /// over is left out.
  std::vector<SceneProp> props;
  /// The timeline (io/scene_animation.hpp), written over the file's; none leaves the file's as it is
  std::shared_ptr<const ScenePlayback> playback;
  /// How many times its SubD figures are subdivided (`subdivision`, as the old app wrote it each save),
  /// written over the file's; none leaves the file's as it is
  std::optional<int> subdivision;
};

/// Writes a .fvscene (the app's src/lib/scene/sceneFile.ts) to `path`, whole or not at all: into a file
/// beside it first, which then takes its place. Over `save.original` where it has one, so the rest of
/// that file is kept; a new file is version 3, its view the free view.
/// @return what was written, the original of the next save; or what went wrong, for the user
[[nodiscard]] std::expected<std::shared_ptr<const SceneJson>, std::string> writeSceneFile(const std::filesystem::path& path,
                                                                                          const SceneSave& save);

/// A file a scene file in `folder` names (`named`, UTF-8), as it was saved: where it says (beside the
/// scene file when relative), or, moved with its folders, at the end of that path below `folder` or a
/// folder above it, the longest end first (".../3d/samples/hdri/sky.hdr" in "samples/hdri" beside a
/// scene file in the repository it moved with). Empty when it isn't in any of those.
[[nodiscard]] std::filesystem::path findMoved(const std::string& named, const std::filesystem::path& folder);

}  // namespace fv::io
