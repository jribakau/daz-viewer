#pragma once

#include "engine/core/worker.hpp"
#include "engine/doc/document.hpp"
#include "engine/doc/history.hpp"
#include "engine/scene/gizmo.hpp"
#include "engine/scene/markers.hpp"
#include "engine/scene/material_edits.hpp"
#include "engine/scene/playback.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scene/transform.hpp"
#include "engine/session/gizmo_options.hpp"
#include "engine/session/orbit_camera.hpp"
#include "engine/session/plants_info.hpp"
#include "engine/world/planet.hpp"

#include <glm/glm.hpp>

#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace fv::io {
struct SceneFile;
struct SceneJson;
}  // namespace fv::io
namespace fv::daz {
class AssetStore;
class EditableFigure;
class MaterialSource;
struct FigureClip;
struct Shape;
struct ShapeValues;
struct Reshaped;
struct PoseValue;
enum class Gait : uint8_t;
}  // namespace fv::daz

namespace fv::session {

struct BoneGizmo;
class GizmoDrag;
namespace detail {
class DrawCache;
struct DrawStats;
class Planet;
struct PlanetMade;
class Plants;
struct Walk;
}  // namespace detail

/// What a session draws its document with: the window's viewport (render::Viewport, through the
/// app), or a stand-in in the tests, so the session itself needs no GPU. Called on the UI thread.
class Display {
public:
  /// What came of putting a scene on the GPU
  struct Built {
    std::string error;  ///< empty on success
    uint64_t    triangles    = 0;
    uint32_t    parts        = 0;
    uint32_t    blases       = 0;
    uint32_t    instances    = 0;
    uint32_t    textures     = 0;
    uint64_t    textureBytes = 0;  ///< their levels', as uploaded
    uint32_t    lights       = 0;
    uint32_t    emitters     = 0;  ///< emitting triangles, as placed
    uint32_t    settling     = 0;  ///< strands that settle as it is drawn (a dForce hair's guides)
    double      buildMs      = 0;
    /// On a failure: the scene drawn was let go first to make room for it, and the stage is empty now
    bool dropped = false;
    /// How it updated the scene drawn, for the log: what it shared and made (empty for a scene built whole)
    std::string update;
  };

  /// What a pick found under a point of the view
  struct Pick {
    bool      hit  = false;    ///< the camera's ray met the scene there
    uint32_t  prop = 0;        ///< the prop it met (doc::Prop::id; scene::Placement::prop), 0 for none
    uint32_t  node = 0;        ///< the node of that prop's model the part it met is placed at
    uint32_t  part = 0;        ///< the part of that prop's model it met (scene::Placement::modelPart)
    glm::vec3 position{0.0f};  ///< where it met it, in the world
    /// The picture was held while a scene is built, with nothing to pick in it: the selection stays
    bool held = false;
  };

  virtual ~Display() = default;
  /// Draws with `stage` from the next frame on
  virtual void setStage(const scene::Stage& stage) = 0;
  /// Composes the view for `framing`, drawn as a guide
  virtual void setFraming(const scene::Framing& framing) = 0;
  /// Builds `scene` on the GPU and draws it in place of the scene drawn, its ground under `bounds`.
  /// `done` gets what came of it once it is drawn or has failed, on any thread; a failure leaves the
  /// scene drawn, unless it was let go to make room (Built::dropped).
  virtual void setScene(std::shared_ptr<const scene::RenderScene> scene,
                        const scene::Bounds&                      bounds,
                        std::function<void(Built)>                done) = 0;
  /// Lights an environment of scene::Environment::Source::Image with `image` from the next frame on,
  /// in place of the last. `done` gets what went wrong (empty once it is drawn), on any thread.
  virtual void setEnvironmentImage(std::shared_ptr<const scene::EnvironmentImage> image, std::function<void(std::string)> done) = 0;
  /// Finds what is under `at`, from (0, 0) at the view's top left corner to (1, 1) at its bottom right.
  /// `done` gets it on any thread; a display that can't pick finds nothing.
  virtual void pick(glm::vec2 /*at*/, std::function<void(Pick)> done) { done({}); }
  /// Outlines the prop `prop` (doc::Prop::id) from the next frame on; 0 none
  virtual void setSelection(uint32_t /*prop*/) {}
  /// Draws `gizmo` over the picture from the next frame on (not into a capture of it); one not shown: none
  virtual void setGizmo(const scene::Gizmo& /*gizmo*/) {}
  /// Draws `markers` (the cameras and lights) over the picture from the next frame on (not into a capture of it)
  virtual void setMarkers(std::vector<scene::Marker> /*markers*/) {}
};

/// The document being worked on and what it is drawn with, on the UI thread: the window opens, edits
/// and saves it through here, moves the camera through it, and reads back what it shows (sceneInfo,
/// takeErrors). Files load on a loader thread of the session's own; what they bring is taken into the
/// document back on the UI thread (through `toUi`), and the display is sent what to draw: a copy of
/// the stage, a scene to build. Nothing is read back from the renderer.
///
/// An edit of what is in the document (a prop shown or placed) makes a new version of its scene
/// (doc::Scene), which undo and redo go back and forth between (doc::History); the stage changes in
/// place, saved but not undone. The newest version is drawn whole, one at a time: versions made while
/// one is on its way to the GPU wait, and only the last of them goes after it.
class Session {
public:
  /// Runs a function on the UI thread, later: how the loader and the display hand back what they made
  /// (the app queues it on Qt's event loop)
  using ToUi = std::function<void(std::function<void()>)>;

  /// The scene drawn, and the file on its way
  struct SceneInfo {
    std::string name;               ///< what the scene drawn holds: its prop's name, or the first's and how many more
    std::string loadingName;        ///< the last file asked for, while `loading`
    bool        loading   = false;  ///< until every file asked for is in the document and the scene is drawn
    bool        shaping   = false;  ///< a figure's dials changed, and it is being reshaped (loading too, until drawn)
    double      shapedMs  = 0;      ///< the last reshape's, a figure's new dials to its new model
    uint64_t    triangles = 0;
    uint32_t    parts     = 0;
    uint32_t    blases    = 0;
    uint32_t    instances = 0;
    double      importMs  = 0;  ///< the last file's
    double      flattenMs = 0;  ///< posing and placing the scene drawn's props (scene::flatten)
    double      buildMs   = 0;
    double      drawnMs   = 0;  ///< from its version being made (an open taken in, an edit) to it being drawn
    uint64_t    drawn     = 0;  ///< how many versions have been drawn so far
  };

  /// Something the user is told that isn't a failure: what a shape preset did, what an open left out
  struct Notice {
    /// What it is about, so the window can say it where that was asked for
    enum class About : uint8_t {
      Open,         ///< a scene file opened, or a prop of it read
      ShapePreset,  ///< a shape preset put on a figure (applyShapePreset)
      PosePreset,   ///< a pose preset put on a figure (applyPosePreset)
      Wardrobe,     ///< something put on a figure or taken off (putOn)
      View,         ///< what the view did, or wouldn't (a locked camera looked through)
      Animation,    ///< a DAZ animation put on a figure (openAnimation)
      World,        ///< the World tab's planet (setBackdrop)
      Walk,         ///< a figure walked by the keys (startWalking)
    };
    About       about = About::Open;  ///< what it is about
    std::string text;                 ///< what to say, a sentence
  };

  /// Frames the empty stage once the view's size is known (setViewSize)
  Session(Display& display, ToUi toUi);
  Session(const Session&)            = delete;
  Session& operator=(const Session&) = delete;
  ~Session();

  /// Sends the display the stage and the framing, as they are: once it can draw
  void show();
  /// Waits for the file being read; what it would still bring in is dropped
  /// Stops what the loaders are doing (an import stops where it next looks) and joins them
  void stop() {
    stopPlanet();
    m_loads.request_stop();
    m_restyleStop.request_stop();
    m_rainStop.request_stop();
    m_rainer.stop();
    m_picker.stop();
    m_drawer.stop();
    m_shaper.stop();
    m_imageLoader.stop();
    m_loader.stop();
    m_restyler.stop();
  }

  const doc::Document& document() const { return m_doc; }

  /// Opens a .gltf or .glb (imported on the loader, then the document's one prop, in place of what it
  /// held) or a .fvscene: its view, what it gives of the look and the lighting (the rest stays), and its
  /// props in place of the document's, read on the loader: its glTF models, and its DAZ figures (posed,
  /// shaped, and what they wear), sets and vehicles from the content library (setContentLibrary), side
  /// by side, and its lights; its view through the camera it looks through, if it does. Every prop the
  /// file lists is the document's, as the file has it, even one that isn't drawn: a camera, a group, one
  /// that couldn't be read (takeErrors says why), and one hidden, which is read once it is shown. One
  /// that lists no props only sets the stage, and the document stays the one it was: the light it gives
  /// is a lighting step, as setSurroundings' (its view and look aren't steps). Whatever is opened
  /// after a .fvscene keeps its view, unless the scene is framed before it comes. An open that lists
  /// props is a new document: its history starts again, and it is saved as it is.
  void open(const std::filesystem::path& path);
  /// Adds the DAZ asset at library path `file` (UTF-8: a figure, a character, a prop, a set, a light
  /// preset) to the scene as a new prop at the origin, beside what is there: read on the loader from the
  /// content library (setContentLibrary) as a scene file's DAZ props are, then a new version of the
  /// document's scene with it at the end. A scene that held nothing is framed once it is drawn; one that
  /// did keeps its view. If it can't be read, takeErrors says why and the scene stays as it was. The add
  /// is an undo step, and the prop is saved as a scene file's DAZ prop of the kind the old renderer took
  /// it as by its place and its rig (detail::dazKindName: "character", "set", "prop"...), `kindName` (the
  /// Library's reading of it) making a prop more exact, by its library path.
  void addDazAsset(const std::string& file, const std::string& kindName = {});

  /// The scene file the document was opened from or last saved to; empty for one that has none (a
  /// glTF opened, nothing opened yet), which a save must be told where to put
  const std::filesystem::path& scenePath() const { return m_file.path; }
  /// What the document came from: its scene file, or the glTF it was opened from; empty before either
  const std::filesystem::path& openedPath() const { return m_file.opened; }
  /// What the document is called: openedPath()'s name
  std::string documentName() const;
  /// Whether it has changed since it was opened or saved: an edit of what is in it, or of its look,
  /// its light or its lens. The camera's moves don't count, though a save keeps them; nor does
  /// anything done with nothing in it.
  bool modified() const;
  /// Writes the document to `path` as a scene file (io::writeSceneFile): over the file it was opened
  /// from or last saved to, so what this app doesn't read of that stays, else a new one. Once written
  /// it is the document's file, and saved.
  /// @return what went wrong, for the user; empty once it is written
  [[nodiscard]] std::string save(const std::filesystem::path& path);

  /// Shows or hides prop `id`, and so every prop that stands in it: an undo step. One that wasn't read
  /// when it was opened (it was hidden) is read once it is drawn.
  void setShown(uint32_t id, bool shown);
  /// Places prop `id` in its parent: an undo step, but placings of the same prop within
  /// doc::History::kMergeWindow of each other are one
  void setPlacement(uint32_t id, const scene::Transform& placement);
  /// Sets dials of DAZ figure `id` (Prop::figure), each by the name a scene file gives it
  /// (daz::EditableFigure::dials()): a version named `label`, an undo step, which edits of the same
  /// non-empty `kind` join as `merge` says (doc::History::record: a slider's drag is one step). A dial
  /// set back to where the figure's file stands it is no longer the user's. Its model is reshaped on a
  /// worker of the session's own (daz::EditableFigure::reshape), sharing what doesn't move; until it
  /// is, the version drawn stays, and dials set meanwhile go after it, the newest only.
  void setDials(uint32_t               id,
                const doc::DialValues& changes,
                std::string            label,
                std::string            kind  = {},
                doc::History::Merge    merge = doc::History::Merge::Window);
  /// Every dial of DAZ figure `id` back to where its files stand it untouched, its character's shape
  /// too (daz::EditableFigure::restValues): an undo step. Dials the figure hasn't (kept from its scene
  /// file) stay, to be saved back.
  void resetDials(uint32_t id);
  /// Puts the DAZ shape preset at library path `file` (UTF-8) on figure `id`: its dials and its bones'
  /// channels over the figure's, read on the loader, then an undo step. If it can't be read, takeErrors
  /// says why; what it did (and what of it the figure hasn't) is a notice (takeNotices).
  void applyShapePreset(uint32_t id, const std::string& file);
  /// Sets channels of DAZ figure `id`'s bones (daz::PoseRig's, each by its bone's id or name): a version
  /// named `label`, an undo step that edits of the same non-empty `kind` join as `merge` says (a drag of
  /// a slider or of the gizmo is one step). A value is held within its channel's limits where it is
  /// clamped, one for what the figure doesn't pose is left out, and one back where the figure's files
  /// stand it is no longer the user's (daz::applyPose). Reshaped as setDials reshapes it: its joint
  /// correctives follow.
  void setPose(uint32_t                        id,
               std::span<const daz::PoseValue> changes,
               std::string                     label,
               std::string                     kind  = {},
               doc::History::Merge             merge = doc::History::Merge::Window);
  /// Puts the DAZ pose preset at library path `file` (UTF-8: a pose, an expression; an animation's last
  /// frame) on figure `id`, as applyShapePreset puts a shape preset: its bones' channels the figure poses
  /// and its dials, an undo step; what it did is a notice. With a `library` folder, `file` is read from
  /// there (a content folder the library hasn't: daz::Library::placeOf), the library's after it.
  void applyPosePreset(uint32_t id, const std::string& file, const std::filesystem::path& library = {});
  /// Turns DAZ figure `id`'s eyeballs to look at the camera (the old app's Eyes on camera): an undo step
  void aimEyes(uint32_t id);

  /// Whether a click in the view picks a DAZ figure's bone (the Pose tab's), the bone selected drawn
  /// with its rotate handle; else a prop
  void setPosing(bool posing);
  bool posing() const { return m_posing; }
  /// The bone of the selected figure picked (its place in daz::PoseRig::bones); none
  std::optional<uint32_t> selectedBone() const { return m_selectedBone; }
  /// Selects figure `prop` and its bone `bone` (its place in daz::PoseRig::bones), or the figure alone
  void selectBone(uint32_t prop, std::optional<uint32_t> bone);
  /// How the gizmo turns a bone and how its drag goes
  void                setGizmoOptions(const GizmoOptions& options);
  const GizmoOptions& gizmoOptions() const { return m_gizmoOptions; }
  /// The pointer is at `at` (the view's 0 to 1, as pickAt's): the gizmo's handle under it is lit
  /// @return whether one is under it, or one is dragged
  bool hoverGizmo(glm::vec2 at);
  /// A press at `at`: whether it took a handle of the gizmo, which the pointer then drags
  /// (dragGizmo), the bone posed as it goes, the drag one undo step
  bool pressGizmo(glm::vec2 at);
  void dragGizmo(glm::vec2 at);
  void releaseGizmo();
  /// Whether a handle of the gizmo is being dragged
  bool draggingGizmo() const { return m_gizmoDrag != nullptr; }
  /// Goes back to the version before the last edit, or forward to the one undone last; nothing when
  /// there is none. The stage stays as it is.
  void                undo();
  void                redo();
  const doc::History& history() const { return m_history; }
  /// Whether prop `id` is being read: it was hidden when its file was opened, and is drawn now
  bool reading(uint32_t id) const { return m_reading.contains(id); }

  /// Camera moves, in the view's pixels (OrbitCamera)
  void orbit(float dx, float dy);
  void pan(float dx, float dy);
  void dolly(float steps);
  /// Stands the camera where `view` says (a standard view, session/view_presets.hpp), upright: a move
  /// of the camera, as a drag is
  void setView(const scene::CameraView& view);
  /// Frames the scene drawn (the empty stage before one), as soon as the view's size is known
  void frameScene();
  /// The view's size, in the pixels the moves are given in: a fit and a pan need its shape
  void setViewSize(float width, float height);
  /// Composes the view for `framing` (a frame guide; Framing{} for none)
  void setFraming(const scene::Framing& framing);
  /// How the picture is developed (the exposure, the tone map): into the document, and drawn
  void setLook(const scene::Look& look);
  /// What surrounds the scene (the environment, the sun, the physical sky, the ground, the mix): into the
  /// document as an undo step ("Lighting"; one of the same non-empty `kind` as the last joins it as
  /// doc::History::record says), and drawn; under the physical sky its clock follows the sun's height
  /// (scene::followElevation). An environment image it names that the display doesn't light with yet is
  /// read on the loader and sent to it first: until it is drawn the environment's source and image stay
  /// as they were, and then the image is the document's (its source Image, if that was asked for) and the
  /// stage listener is called. If it can't be read, takeErrors says why and they stay.
  void setSurroundings(const scene::Surroundings& surroundings,
                       std::string                kind  = {},
                       doc::History::Merge        merge = doc::History::Merge::Window);
  /// The view's lens: the camera stays where it stands, and its field follows
  void setLens(const scene::Lens& lens);

  // ---- the backdrop (session_world.cpp)
  /// What stands round the scene (the World tab): into the document's stage, and drawn, as the
  /// surroundings are. A planet is made on a worker of its own (its base map is a second or more), the one
  /// being made stopped when another is asked for, and only what changed made again: its waves, wind, air
  /// and bodies are the stage's to draw; its seed, radius, sea, hills or file make another; how far round
  /// the figures it is level (as far as the scene's props reach) its quads alone. Its ground is then
  /// streamed for the eye there, each cut drawn with the document's scene; until the first is, the scene
  /// stands as it did. A planet file's seed, radius, sea and hills come back into the backdrop once read.
  /// An undo step, "Backdrop", as the old app journaled backdrop.set (`kind` and `merge` as
  /// setSurroundings takes them: a slider's drag one step); each version carries the backdrop it asks for
  /// (doc::Scene::backdrop), and an undo or a redo stands the stage as its version does.
  void setBackdrop(const scene::Backdrop& backdrop, std::string kind = {}, doc::History::Merge merge = doc::History::Merge::Window);
  /// Where the planet files an author made are (resources/planets: <id>.json each, a backdrop's `planet`)
  void                         setPlanetsFolder(std::filesystem::path folder);
  const std::filesystem::path& planetsFolder() const { return m_planetsFolder; }
  /// The planet under the scene, as the World tab says it
  struct PlanetInfo {
    enum class Stand : uint8_t {
      Off,     ///< none asked for
      Making,  ///< being made, or its first cut (the last planet's drawn meanwhile)
      Ready,   ///< drawn
    };
    Stand       stand    = Stand::Off;
    uint64_t    made     = 0;    ///< which planet is made, 0 none yet: another number is another planet
    double      makeMs   = 0.0;  ///< the last planet's, its base map and site
    double      radiusKm = 0.0;
    double      levelM   = 0.0;  ///< how far round the figures its ground is level, metres
    glm::dvec2  site{0.0};       ///< where the figures stand on it, latitude and longitude
    std::string name;            ///< its planet file's; empty for a seed's own
    uint32_t    quads     = 0;   ///< of the cut drawn
    uint64_t    triangles = 0;
    uint64_t    meshBytes = 0;  ///< the cut's meshes, as uploaded
    std::string error;          ///< why its planet file couldn't be read
  };
  PlanetInfo planet() const;
  /// What to call, on the UI thread, once the planet's state has changed (made, a cut drawn, gone)
  void setPlanetListener(std::function<void()> listener) { m_planetListener = std::move(listener); }
  /// Draws the planet's map of `view` off the UI thread; `done` gets it on the UI thread, unless another
  /// is asked for first
  void drawPlanetMap(const world::ChartView& view, std::function<void(world::PlanetMap)> done);
  /// Lists Go to's places (world::goToSpots) off the UI thread; `done` gets them on the UI thread
  void listPlanetSpots(std::function<void(std::vector<world::Spot>)> done);
  /// Moves the view to `spot` (world::goToView): a move of the camera, as a standard view is, its
  /// horizon the planet's there
  void goToSpot(const world::Spot& spot);

  // ---- the backdrop's plants (session_plants.cpp)
  /// Where the backdrop's kit is (the app's assets/backdrop: the plants' models and the grounds' maps), read
  /// as it is now the next time the backdrop plants anything: a meadow, a forest, a planet's biomes. Its
  /// plants are read off the UI thread, only those the backdrop plants, and planted on a worker of their own
  /// for the eye (session_plants.hpp).
  void                         setKitFolder(std::filesystem::path folder);
  const std::filesystem::path& kitFolder() const { return m_kitFolder; }
  /// The kit as it is on disk now: read again (a fetch has filled it)
  void kitChanged();
  /// The plants as the World tab says them
  PlantsInfo plants() const;
  /// What to call, on the UI thread, once the plants' state has changed (read, planted, gone)
  void setPlantsListener(std::function<void()> listener) { m_plantsListener = std::move(listener); }

  /// How DAZ assets are read (the app's Preferences)
  struct Loading {
    /// The widest a texture is kept, pixels (daz::LoadOptions::maxTextureSize): a larger one keeps its
    /// levels from this size down (what is put on a figure later, at the size the figure was read at).
    /// 2048: a figure's maps at a quarter of their 4096's memory, and a figure filling a 1080p view shows
    /// no difference.
    uint32_t maxTextureSize = 2048;
    /// How many times a SubD geometry (a figure, most clothes) is subdivided where the scene file doesn't
    /// say: in a document no scene file levels (an asset added to a new one, a file that doesn't name it).
    /// Once, as DAZ Studio draws a figure in its viewport: smooth at a whole figure's distance, with a
    /// quarter of the triangles of twice.
    int  subdivision                      = 1;
    bool operator==(const Loading&) const = default;
  };
  /// Reads DAZ assets as `loading` says from the next one on; a level of subdivision changed is the
  /// document's from then on too (the old app's: the Render tab's Subdivision took over the scene's), so
  /// a save writes it. What is drawn already stays as it was read.
  void           setLoading(const Loading& loading);
  const Loading& loading() const { return m_loading; }
  /// How many times the document's SubD figures are subdivided: its scene file's level, else
  /// loading()'s; what a figure added to it is read at, and what a save writes
  int subdivision() const { return m_file.subdivision.value_or(m_loading.subdivision); }
  /// The DAZ content library a scene file's figures are read from: its folders, searched in order.
  /// Files opened after it read from it; none at first, when a figure is reported missing. What is
  /// slow to make of its files (its Morphs folders' indexes, what clothes are fitted by) is kept in
  /// `cacheFolder` between runs; none with no folder.
  void setContentLibrary(std::vector<std::filesystem::path> folders, std::filesystem::path cacheFolder = {});
  /// What to call, on the UI thread, once a file has set the stage's look, surroundings or view, or an
  /// environment image has come in, so what shows them reads them again; the setters above don't
  /// call it
  void setStageListener(std::function<void()> listener) { m_stageListener = std::move(listener); }
  /// What to call, on the UI thread, each time the camera has moved (a drag, a standard view, a fit, a
  /// scene file's view), so what follows it reads it again (the axis gizmo)
  void setViewListener(std::function<void()> listener) { m_viewListener = std::move(listener); }
  /// What to call, on the UI thread, once the document's version of what is in it, its selection, its
  /// file or whether it is modified may have changed (an open, an edit, an undo, a prop read, a save),
  /// so what shows them reads them again
  void setDocumentListener(std::function<void()> listener) { m_documentListener = std::move(listener); }
  /// What to call, on the UI thread, once a lighting step (setSurroundings) or a backdrop step (setBackdrop)
  /// made a version that differs in its stage alone: the history and whether the document is modified
  /// changed, and what shows the light reads it again. The document listener isn't called for it
  /// (session/session_sky.cpp).
  void setLightListener(std::function<void()> listener) { m_lightListener = std::move(listener); }

  /// The prop selected (doc::Prop::id), outlined in the view and edited by the Scene tab; 0 for none.
  /// Not an edit, nor saved.
  uint32_t selected() const { return m_selected; }
  /// The node of the selected prop's model that the click which selected it met; none when it was
  /// selected otherwise
  std::optional<uint32_t> selectedNode() const { return m_selectedNode; }
  /// Selects the prop `prop` of the document, or none (0, or a prop it doesn't have), and has it outlined
  void setSelected(uint32_t prop);
  /// Selects what is under `at` in the view, from (0, 0) at its top left corner to (1, 1) at its bottom
  /// right, once the display has found it: the prop it meets, or none where it meets nothing
  void pickAt(glm::vec2 at);
  /// What to call, on the UI thread, once the selection has changed (setSelected, pickAt, or its prop
  /// leaving the document)
  void setSelectionListener(std::function<void()> listener) { m_selectionListener = std::move(listener); }
  /// The part of the selected prop's model that the click which selected it met, whose material is the
  /// surface the Material tab shows; none when it was selected otherwise
  std::optional<uint32_t> selectedPart() const { return m_selectedPart; }
  /// How many picks have come back: one that met what was selected already is a pick all the same (the
  /// Material tab picks its surface again)
  uint32_t pickCount() const { return m_picks; }

  // ---- rain on the skin (session_rain.cpp)
  /// What the rain left on a figure's skin at its last pass (the Physics tab's): its beads and tracks, the
  /// drops that landed, the runs and the drips; and whether a pass is due or under way
  struct SkinRainStats {
    int  beads = 0, tracks = 0, landed = 0, runs = 0, dripped = 0;
    bool busy   = false;
    int  passes = 0;  ///< the passes run for it (one asked for while another waited taking its place)
  };
  /// Prop `id`'s (a DAZ figure's) rain on its skin (doc::Prop::rain): an undo step ("Rain on <name>"; one of
  /// the same non-empty `kind` as the last joins it as doc::History::record says), and a pass of it once the
  /// edits pause, on a thread of its own, its water drawn as it lands (scene::simulateRain over the figure as
  /// the version has it: again once its pose, shape, turn or the settings stop changing; not while the timeline
  /// plays, whose frames the water rides); off dries the skin
  void setSkinRain(uint32_t id, const scene::SkinRain& rain, std::string kind = {}, doc::History::Merge merge = doc::History::Merge::Window);
  /// Prop `id`'s rain on its skin as its last pass left it
  SkinRainStats skinRainStats(uint32_t id) const;
  /// What to call, on the UI thread, once a pass of the rain on a figure's skin is asked for or lands
  void setSkinRainListener(std::function<void()> listener) { m_skinRainListener = std::move(listener); }

  // ---- materials (session_materials.cpp)
  /// Where a DAZ material preset goes on a figure (applyMaterialPreset)
  enum class PresetSlot : uint8_t {
    Auto,  ///< where it lands: on the eyes alone, its eyes; else one of its presets (over the skin and eyes chosen, where it reaches them)
    Eyes,  ///< its eyes, in place of those chosen before
    Skin,  ///< its skin, likewise, its makeup back to the skin's own
    Makeup,   ///< its skin's makeup, likewise
    Shader,   ///< the surfaces given, whatever shader they are
    Tattoo,   ///< over its skin, one more of its tattoos
    Layered,  ///< a layered image: a tattoo where it reaches the skin, else as Auto
  };
  /// A material value set, or taken off (none)
  using MaterialValue = std::pair<std::string, std::optional<scene::EditValue>>;
  /// Sets `values` on the materials `materials` (by index, of its model's) of prop `id`: an undo step
  /// named `label`, one with those before it of the same prop, materials and keys within
  /// doc::History::kMergeWindow (a slider dragged). A map swapped on a DAZ figure's surface has its
  /// materials made again on a thread of the session's own, without reading the figure again; it is a
  /// step once they are.
  /// @return what is wrong with a value, for the user (a DAZ surface's on a glTF's); empty once set
  std::string setMaterialValues(uint32_t id, std::vector<uint32_t> materials, std::vector<MaterialValue> values, std::string label);
  /// Sets each of `materials` its own `values` (values[i] on materials[i], each the same keys), as one
  /// step that setMaterialValues' of those keys and materials merge with: each surface its own colour
  /// back as a colour dialog is cancelled
  /// @return as setMaterialValues'
  std::string setMaterialValuesEach(uint32_t                                id,
                                    std::vector<uint32_t>                   materials,
                                    std::vector<std::vector<MaterialValue>> values,
                                    std::string                             label);
  /// Takes every edit off prop `id`'s materials `materials` (all of them when none): an undo step
  void resetMaterials(uint32_t id, std::vector<uint32_t> materials = {});
  /// Puts the DAZ material preset at library path `file` (UTF-8) on prop `id`, a DAZ figure, in `slot` (a
  /// shader on its `materials`): its materials are made again with it (daz::restyle) on a thread of the
  /// session's own, without reading the figure again, then a new version, an undo step. An empty
  /// `file` takes the slot's choice off: its own eyes, skin or makeup, no shader on `materials`.
  /// Choosing its eyes, skin or makeup takes the colours edited on them off, as the old app did. If it
  /// can't be put on, takeErrors says why.
  void applyMaterialPreset(uint32_t id, std::string file, PresetSlot slot = PresetSlot::Auto, std::vector<uint32_t> materials = {});
  /// Shows or hides prop `id`'s tattoo `file`, or takes it off (`remove`): an undo step
  void setTattoo(uint32_t id, const std::string& file, bool on, bool remove = false);
  /// Takes the material preset `file` off prop `id`'s presets (those opened onto it, and laid over them)
  void removeMaterialPreset(uint32_t id, const std::string& file);
  /// Whether prop `id`'s materials are being made again
  bool restyling(uint32_t id) const;

  // ---- what a DAZ figure wears (session_wardrobe.cpp)
  /// Puts the DAZ file at library path `file` (UTF-8: clothing, shoes, a hair, an accessory) on figure
  /// `id` without reading the figure again (daz::wearItems: read on the restyler, fitted to its shape and
  /// pose), then a new version, an undo step; what it wore of the same garment goes off with it. A file
  /// it wears already is taken off instead (a second click took it off in the old app). What it did is
  /// a notice; why it couldn't, an error. With a `colour` (a material preset's library path), it goes on in
  /// that colour (MaterialChoices::colors), one step with it; else a 3Delight-era item takes the one of
  /// `iray` (its product's material presets) that keeps its look in Iray (daz::chooseIrayPreset).
  void putOn(uint32_t id, const std::string& file, std::string colour = {}, std::vector<std::string> iray = {});
  /// Takes figure `id`'s items `keys` (daz::EditableFigure::Item::key) off, their own dials, colours and
  /// surfaces' edits going with them: an undo step, made on the restyler
  void takeOffItems(uint32_t id, std::vector<std::string> keys);
  /// Shows or hides figure `id`'s items `keys`, which it keeps on: an undo step
  void setItemsShown(uint32_t id, const std::vector<std::string>& keys, bool shown);
  /// Puts the material preset `file` (a library path: a hair's colour, a garment's) on figure `id`'s items
  /// `keys` as their colour, over each as it came; "" their own. Its materials are made again (restyle),
  /// then an undo step.
  void setItemColor(uint32_t id, std::vector<std::string> keys, std::string file);
  /// The keys of the items of figure `id` the file at library path `file` put on; none when it wears none
  std::vector<std::string> itemsFrom(uint32_t id, const std::string& file) const;
  /// Whether something is being put on or taken off figure `id`
  bool dressing(uint32_t id) const;
  /// Whether figure `id`'s item `key` wears `colour` because it was picked as it went on: its installed
  /// Iray material, the item being 3Delight's (putOn's `iray`)
  bool colourPicked(uint32_t id, const std::string& key, const std::string& colour) const;
  /// What tells which material presets land on figure `id`'s items `keys` as their colour
  /// (daz::presetsOnItems): a function to call off the UI thread, as it reads them; none when it can't
  /// be told (the figure wasn't read from the content library)
  std::function<std::vector<uint8_t>(std::span<const std::string> files)> presetsOnItems(uint32_t id,
                                                                                         std::vector<std::string> keys) const;

  // ---- what is in the scene (session_props.cpp)
  /// Takes every prop out of the document (the old app's File › New, "Clear the scene"): an undo step,
  /// which brings them back. The stage (the look, the light, the lens) stays; the free view is looked
  /// through, nothing is isolated, what was being read stops, and the document has no file any more, so
  /// a save asks where.
  void newDocument();
  /// Adds the model file at `path` (.gltf, .glb) to the scene as a new prop at the origin, beside what is
  /// there: imported on the loader, then an undo step, selected. If it can't be read, takeErrors says why.
  void addModel(const std::filesystem::path& path);
  /// Adds a camera where the view is, through its lens, orbiting what the view orbits (the old app's
  /// Camera from view): an undo step, selected
  /// @return its id
  uint32_t addCamera();
  /// Adds a light of `type` a metre and a half above the view's target and a metre toward the eye, aimed
  /// at the target, at the old app's strength (20 cd, a directional light 3 lux): an undo step, selected
  /// @return its id
  uint32_t addLight(scene::Light::Type type);
  /// Adds a group at the bottom middle of what `members` draw (else the view's target) and moves each
  /// member that doesn't stand in another of them into it, where it stands in the world: one undo step,
  /// the group selected
  /// @return its id
  uint32_t addGroup(std::vector<uint32_t> members = {});
  /// Takes group `id` away, what stood in it standing in what the group stood in, where it is in the
  /// world: an undo step, the first of them selected
  void ungroup(uint32_t id);
  /// Removes the props `ids` from the scene: one undo step, which brings them back as they were. What
  /// stood in one and isn't removed stays where it is in the world, standing in the world (the old
  /// app's). The camera looked through going, the view goes back to the free view, in the same step.
  void removeProps(std::vector<uint32_t> ids);
  /// A copy of each of `ids` where it stands, named anew ("Lamp 2"): sharing its model and what reshapes
  /// it, its edits and dials its own from then on; a group's holding a copy of what stands in it (each
  /// once, through a loop of parents too). Saved over a copy of its original's record (Prop::copyOf), so
  /// a copy of one not read yet keeps what its file had. One undo step, the first copy selected.
  /// @return the copies' ids, in the order of `ids`
  std::vector<uint32_t> duplicateProps(std::vector<uint32_t> ids);
  /// Names prop `id` `name` (one of nothing but spaces isn't taken): an undo step
  void renameProp(uint32_t id, std::string name);
  /// Has `ids` stand in `parent` (doc::kNoParent: in the world), each where it stands in the world; one
  /// that `parent` stands in (or is) stays where it stands, and one that stands in another of them goes
  /// with it: one undo step
  void setParent(std::vector<uint32_t> ids, uint32_t parent);
  /// Shows or hides the props `ids`: one undo step
  void setShown(std::vector<uint32_t> ids, bool shown);
  /// What DAZ prop `id` is treated as, as a scene file names its kind ("character", "creature",
  /// "vehicle", "set", "prop"): an undo step
  void setKindName(uint32_t id, std::string kindName);
  /// Turns prop `id` (a camera, a light) where it stands to look at the middle of what `target` draws:
  /// an undo step
  void aimAt(uint32_t id, uint32_t target);
  /// Light prop `id`'s light and mix group: an undo step, which edits of the same light within
  /// doc::History::kMergeWindow join (a slider dragged); its model made again
  void setLight(uint32_t id, const doc::PropLight& light);
  /// Camera prop `id`'s lens, orbit and lock: an undo step, which edits of the same camera's within
  /// doc::History::kMergeWindow join. The camera looked through takes the view with it.
  void setCamera(uint32_t id, const doc::PropCamera& camera);
  /// What prop `id` and what stands in it drew, in the world, as the scene was last sent to be drawn;
  /// none for what draws nothing
  std::optional<scene::Bounds> propBounds(uint32_t id) const;
  /// The props that drew something, or hold one that did, as the scene was last sent to be drawn: those
  /// propBounds has bounds of
  std::set<uint32_t> propsDrawn() const;
  /// Frames what prop `id` and what stands in it draw, as F frames the scene
  void frameProp(uint32_t id) { frameProps({id}); }
  /// Frames what the props `ids` and what stands in them draw together (the old app's F with a
  /// selection); nothing when they draw nothing
  void frameProps(const std::vector<uint32_t>& ids);
  /// Draws only the props `ids` and what stands in them (the old app's Isolate), the rest kept but not
  /// drawn, nor their markers: not an edit, nor saved. None, or none of them left, draws every prop again.
  void setIsolated(std::vector<uint32_t> ids);
  /// The props isolated; none while every prop is drawn
  std::vector<uint32_t> isolated() const;

  // ---- cameras (session_cameras.cpp)
  /// Looks through camera prop `id`, its lens the view's: from then on the view's moves move it, unless it
  /// is locked, when they don't move the view either. 0 goes back to the free view where it was left.
  /// An undo step ("Look through Wide", "Free view": the old app's), saved (a scene file's `view.active`).
  void lookThrough(uint32_t id);
  /// The camera prop looked through; 0 for the free view
  uint32_t viewCamera() const { return m_viewCamera; }
  /// A drag of the view, or a turn of the wheel, has ended: the camera looked through goes where the view
  /// went, one undo step. Until then it moves with the view alone, the document as it was.
  void endViewGesture();
  /// Stands the view where `view` says, upright, without moving the camera looked through, locked or not:
  /// a turntable's frame, which is put back after
  void showView(const scene::CameraView& view);
  /// Whether the cameras and lights show over the picture as markers a click selects (the old app's
  /// line helpers); the camera looked through never does
  void setMarkersShown(bool shown);
  /// Whether the markers show (setMarkersShown)
  bool markersShown() const { return m_markersShown; }
  // ---- animation (session_animation.cpp)
  /// Where the timeline is and how it plays: not an edit, though a save keeps it. While it shows the
  /// document at `time`, each prop that moves (doc::animated) is posed, placed and shaped as its clip and
  /// its keys stand it there, in the document's version itself but as no undo step (the old app's way: a
  /// figure's pose is the one its animation shows, which a save keeps). A figure's DAZ animation is put
  /// at the time as the timeline moves (a seek, a step, a frame played); shown again after an undo or an
  /// edit, a figure stays as its version poses it, so what the user posed of it stays theirs.
  struct Playback {
    float time    = 0.0f;                ///< seconds
    bool  playing = false;               ///< its time runs on with the clock (tickAnimation)
    float speed   = 1.0f;                ///< times real time
    bool  loop    = true;                ///< at its end it starts again, else it stops there
    float fps     = scene::kDefaultFps;  ///< the frames a second a step goes by and a sequence renders
    bool  shown   = false;  ///< the document shows it at `time`; not at rest (restPose), nor before anything moves
    /// How long it runs at least while keys move the scene, or nothing does, seconds: room to key past the
    /// last key (DAZ Studio's play range); a clip or a DAZ animation runs its own length
    float length = scene::kDefaultTimeline;
  };
  /// Where the timeline is and how it plays
  const Playback& playback() const { return m_playback; }
  /// How long the document's timeline is, seconds: its longest clip or DAZ animation (doc::timelineEnd), and
  /// with keys, or nothing that plays, at least Playback::length
  float timelineEnd() const;
  /// Whether anything in the document moves over time (doc::animated)
  bool animated() const;
  /// Plays from where it is: from the start when it stands at the end and doesn't loop
  void play();
  /// Stops where it is
  void pause();
  /// Stops and shows the document at `time` (held within the timeline)
  void seek(float time);
  /// Stops and goes `frames` frames (Playback::fps) on, or back, held within the timeline
  void stepFrames(int frames);
  /// Stops, the timeline at its start, and what moves back at rest: a DAZ animation's figure in the pose
  /// it found, a model in its own pose; nothing is shown at a time until it plays or is sought again
  void restPose();
  /// How it plays; `fps` 1 to 240
  void setPlaybackOptions(float speed, bool loop, float fps);
  /// How long it runs at least (Playback::length), seconds
  void setTimelineLength(float seconds);
  /// While it plays: the time now, shown unless a figure of the frame before is still being reshaped (so
  /// a figure goes at the rate it can be shaped, each frame's step at most a quarter of a second); frames
  /// shown while one is built coalesce into the newest, drawn after it. The UI never waits on it. The
  /// app's timer calls it.
  void tickAnimation();
  /// Whether the document's version is drawn as it stands: none on its way, no figure behind its dials
  /// (a frame of a sequence, refined to its still once it is)
  bool frameDrawn() const;
  /// Whether an edit of a prop with keys keys what it changed at the time shown (DAZ Studio's way)
  void setAutoKey(bool on) { m_autoKey = on; }
  /// Whether an edit of a prop with keys keys what it changed (setAutoKey)
  bool autoKey() const { return m_autoKey; }
  /// Whether a document opened with something that moves plays, unless its file says otherwise (the old
  /// app played a model's clip as it opened, as the user last chose)
  void setPlayOnOpen(bool on) { m_playOnOpen = on; }
  /// Plays clip `clip` of prop `id`'s model (scene::Model::clips; doc::kNoClip for none): no undo step,
  /// nor a change to save, though a save keeps it (the old app's anim.select); an undo doesn't take it back
  void setClip(uint32_t id, int32_t clip);
  /// Puts the DAZ animation at library path `file` (UTF-8: a pose preset whose keys run over time; with a
  /// `library` folder, from there, the library's after it) on figure `id`, playing from its start (the
  /// old app's Import): read on the loader, its channels on the figure's (one made for another Genesis
  /// retargeted; one it had before taken off first), an undo step, said in a notice. If it can't be put
  /// on, takeErrors says why.
  void openAnimation(uint32_t id, const std::string& file, const std::filesystem::path& library = {});
  /// Takes figure `id`'s DAZ animation off it, its channels back where they stood before it came: an undo step
  void removeAnimation(uint32_t id);
  /// Whether figure `id`'s DAZ animation, as a scene file named it, is being read (readAnimations)
  bool readingAnimation(uint32_t id) const;
  /// Keys prop `id` at the time shown: where it stands, and a DAZ figure's bones the user posed (those its
  /// DAZ animation doesn't move) and those keyed before: an undo step
  void setKey(uint32_t id);
  /// Takes prop `id`'s keys at `time` off: an undo step
  void deleteKey(uint32_t id, float time);
  /// Moves prop `id`'s keys at `from` to `to`, over those there: an undo step
  void moveKey(uint32_t id, float from, float to);
  /// Takes every key of prop `id` off: an undo step
  void clearKeys(uint32_t id);
  /// What to call, on the UI thread, once the timeline has moved or how it plays has changed
  void setAnimationListener(std::function<void()> listener) { m_animationListener = std::move(listener); }
  /// Puts DAZ figure `id` through `gait` (daz/gait.hpp: an idle, a walk, a light run, made from its
  /// skeleton) on the timeline: a loop of it as the figure's DAZ animation, playing from its start, as
  /// Import puts one on (an undo step, said in a notice). A scene file keeps it as its `figure.animation`
  /// of "fv:gait/<gait>", which is made again as the file opens. One without a hip, legs and feet can't.
  void putGait(uint32_t id, daz::Gait gait);

  // ---- walking a figure by the keys (session_walk.cpp)
  /// What the keys ask of the figure walked: which way on the ground as the view looks (x to its right, y
  /// away from it, each -1 to 1), and whether it runs
  struct WalkInput {
    glm::vec2 move = glm::vec2(0.0f);
    bool      run  = false;
  };
  /// Walks DAZ figure `id` by the keys (View › Walk the figure), as a game's third-person character: it
  /// stands at ease, walks and runs where setWalkInput asks (daz/gait.hpp's gaits, mixed by its pace, a
  /// stride a cycle so its feet don't slide), turning to face its way, on the level it stands on; the free
  /// view follows it from behind, orbited and dollied as ever. Each step is a version but no undo step, as
  /// the timeline's frames are, its model reshaped as fast as it can be and placed at once; stopWalking
  /// makes where it went one step. The timeline stops, and a camera looked through gives way to the free
  /// view. A walk already under way stops first.
  /// @return whether it walks; one that isn't a figure with a hip, legs and feet doesn't (a notice says why)
  bool startWalking(uint32_t id);
  /// Stops walking: the figure stands where it went, an undo step ("Walk <name>"; none when it went
  /// nowhere), in the pose it had as it set off. An undo, a redo, an open, File › New and Play stop it first.
  void stopWalking();
  /// The figure walked (doc::Prop::id); 0 for none
  uint32_t walking() const;
  /// What the keys ask from now on
  void setWalkInput(const WalkInput& input);
  /// A step of the walk by the time since the last, at most a tenth of a second: the app's timer, a
  /// display's frame apart. The UI never waits on it.
  void tickWalking();
  /// A step of the walk of `seconds`
  void stepWalking(float seconds);
  /// What to call, on the UI thread, once walking starts or stops
  void setWalkListener(std::function<void()> listener) { m_walkListener = std::move(listener); }

  const SceneInfo& sceneInfo() const { return m_info; }
  /// Why each open failed since the last call, in order; each is given once
  std::vector<std::string> takeErrors() { return std::exchange(m_errors, {}); }
  /// What the user should hear of since the last call that isn't a failure, in order; each once
  std::vector<Notice> takeNotices() { return std::exchange(m_notices, {}); }

private:
  struct Unread;  // a prop not read yet, and what reads it

  /// The record ids a scene file's props go by (save): every one the file held as read and every one
  /// given since, none given twice, and those given to props that had none
  struct RecordIds {
    std::set<std::string>           taken;
    std::map<uint32_t, std::string> given;  // by prop id
    /// Prop `prop`'s: its file's (doc::Prop::fileId), else the one it was given, else a new one
    /// ("p:<n>", n from its id on) none has had (session_props.cpp)
    std::string of(const doc::Prop& prop);
  };

  /// The file the document is saved to, and what it held as it was read or last written
  struct File {
    std::filesystem::path                path;    // the scene file; empty for none
    std::filesystem::path                opened;  // what the document came from: the scene file, or a glTF
    std::shared_ptr<const io::SceneJson> json;    // the file whole, which a save writes over
    // the stage as the file gives it: a save writes over what differs from it (io::SceneSave)
    std::optional<scene::Look>         look;
    std::optional<scene::Surroundings> surroundings;
    std::optional<scene::CameraView>   view;
    std::optional<scene::Backdrop>     backdrop;
    RecordIds                          ids;          // its records' ids, and those given since
    std::optional<int>                 subdivision;  // the level the file says its figures are at
  };

  // the planet (session_world.cpp)
  /// Asks the planet for what the document's backdrop stands on, the eye there
  void planetWanted();
  void planetMade(const detail::PlanetMade& made);
  void planetCutChanged();
  /// How far round the figures the planet is level: as far as what stands in the scene reaches, as measured
  double planetClearing() const;
  /// Adds the planet's cut to `scene`, the flattening of `version` with `bounds`, on its floor; and has
  /// what stands in it measured once it stands still
  void addPlanet(const std::shared_ptr<scene::RenderScene>& scene,
                 const scene::Bounds&                       bounds,
                 const std::shared_ptr<const doc::Scene>&   version);
  /// Whether the planet's cut changed since it was drawn
  bool planetStale() const;
  /// The view moved: the planet's ground follows it
  void planetFollows();
  void stopPlanet();
  // the plants (session_plants.cpp)
  /// Asks the plants for what the document's backdrop plants, and gives the planet their plan
  void plantsWanted();
  /// Adds the plants' cut to `scene` (after the planet's), on the planet's floor or the land's own, and has
  /// what stands in it measured for them once it stands still
  void addPlants(const std::shared_ptr<scene::RenderScene>& scene,
                 const scene::Bounds&                       bounds,
                 const std::shared_ptr<const doc::Scene>&   version);
  bool plantsStale() const;
  /// The view moved: the plants follow it
  void plantsFollow();

  void openModel(const std::filesystem::path& path);
  void openSceneFile(const std::filesystem::path& path);
  /// The file's view, look and lighting, into the document; `file` the stage as the file gives it
  void takeSceneFile(const io::SceneFile& read, File& file);
  /// An opened file's `scene` as the document's: a new document, saved as it is, its history gone
  void takeOpened(std::shared_ptr<const doc::Scene> scene, File file);
  /// `scene`, made from the document's by an edit named `label`, as the document's: undo goes back
  /// to the one before (History::record, `kind` and `merge` its merge)
  void edit(std::shared_ptr<const doc::Scene> scene,
            std::string                       label,
            std::string                       kind  = {},
            doc::History::Merge               merge = doc::History::Merge::Window);
  /// edit() for an edit asked for at History::mark() `asked` that lands of itself (a restyle, a preset
  /// read): History::recordLanded, so a drag begun since stays one step, `rebase` making the version
  /// before the drag with this edit too
  void editLanded(std::shared_ptr<const doc::Scene> scene, std::string label, uint64_t asked, const doc::History::Rebase& rebase);
  /// Lets the versions more than kShapedSteps from the document's go of their figures' own reshaped
  /// models: each shares one model a figure was made at, and is reshaped if it is gone back to
  void thinHistory();
  /// `scene` as the document's version, not an edit (an undo, a redo), and drawn
  void setScene(std::shared_ptr<const doc::Scene> scene);
  /// Has the document's version drawn, unless it is drawn already or on its way: once the version on
  /// its way is drawn, the newest goes. Reads what it shows that isn't read yet (readUnread).
  void drawScene();
  /// Poses and places the document's version on the draw worker (detail::DrawCache: each prop shares
  /// with its last flatten what didn't change), then has the display build it, unless the document has
  /// gone elsewhere by then: a version made since that draws the same takes it as its own, and one edits
  /// went on to from it (a drag of a slider or of a prop) has it drawn on the way, the newest after it
  void startDraw();
  /// A version has been drawn, or has failed on its way to the GPU; its draw began at m_jumps `jumps`
  void sceneDrawn(const std::shared_ptr<const doc::Scene>& version,
                  const scene::Bounds&                     bounds,
                  const detail::DrawStats&                 stats,
                  std::chrono::steady_clock::time_point    since,
                  const Display::Built&                    built,
                  uint64_t                                 jumps);
  /// Reads, on the loader, each prop the document draws that wasn't read when it was opened
  void readUnread();
  /// Prop `id` is read: its model (and pose; its materials as its file has them; a DAZ figure's editable
  /// figure and shape, what it wears that its file hides and what it couldn't put on) into every
  /// version that has it without one
  void takeModel(uint32_t                                   id,
                 std::shared_ptr<const scene::Model>        model,
                 scene::NodePose                            pose,
                 std::shared_ptr<const doc::PropMaterials>  materials,
                 std::shared_ptr<const daz::EditableFigure> figure      = {},
                 std::shared_ptr<const daz::Shape>          shape       = {},
                 std::vector<std::string>                   hiddenItems = {},
                 std::vector<doc::Unworn>                   unworn      = {});
  /// Reshapes, on the shaper, each DAZ figure the document draws whose model is behind its dials,
  /// unless one is on its way already
  void reshapeStale();
  /// Figure `id` reshaped at `shaping` (none: stopped; `failed` says why it failed): into every version
  /// at those values, and into the document's as the newest it has while it is still behind them, if
  /// it went on from them by edits (`jumps`, m_jumps when it was asked for, is still m_jumps). Its
  /// materials stay each version's: a restyle's, made beside it, isn't lost.
  void reshaped(uint32_t                                   id,
                std::shared_ptr<const daz::EditableFigure> figure,
                std::shared_ptr<const daz::ShapeValues>    shaping,
                std::shared_ptr<daz::Reshaped>             made,
                const std::string&                         failed,
                double                                     ms,
                uint64_t                                   jumps);
  /// Whether anything is still on its way: a file, or the document's version to the display
  void updateLoading();
  /// Tells the document listener
  void documentChanged();
  /// The camera moved: into the document, and the stage to the display
  void viewMoved();
  /// `wanted` into the document, but for an environment image not yet drawn, which is loaded (loadImage)
  void takeSurroundings(const scene::Surroundings& wanted);
  /// The surroundings asked for last: the stage's, with the environment asked for (an image on its way)
  scene::Surroundings surroundingsWanted() const;
  /// Gives every version that has no light of its own (doc::Scene::surroundings: of before the first
  /// lighting edit) the stage's, as it is asked for now, in the document and its history alike
  /// (session/session_sky.cpp)
  void lightVersions();
  /// After an undo or a redo: the stage lit as the version is, where it has a light of its own
  void lightAsVersion();
  /// A version with the surroundings asked for now (surroundingsWanted) as a "Lighting" undo step (`kind`
  /// and `merge` as doc::History::record takes them), drawn, and the light listener told; what is far
  /// back is made lighter only when it is a step of its own
  void recordLight(std::string kind, doc::History::Merge merge);
  /// Gives every version that has no backdrop of its own (doc::Scene::backdrop: of before the first
  /// backdrop edit) the stage's as it is now, in the document and its history alike (session_sky.cpp)
  void backdropVersions();
  /// After an undo or a redo: the stage's backdrop the version's, where it has one of its own, its planet
  /// and plants asked for
  void backdropAsVersion();
  /// A version with the stage's light (where versions carry it) and backdrop (likewise) as they are now, an
  /// undo step `label` (`kind` and `merge` as doc::History::record takes them), drawn, and the light
  /// listener told
  void recordStage(const char* label, std::string kind, doc::History::Merge merge);
  /// Reads the environment image at `path` on the image loader and has the display light with it;
  /// once it does, it is the document's, and its source Image if that is still what was last asked
  void loadImage(const std::filesystem::path& path);
  /// The display lights with `path`'s image now, or failed to (`error`)
  void imageDrawn(const std::filesystem::path& path, const std::string& error);
  /// A stage setter changed it: the document is modified
  void stageEdited();
  /// Another document is being opened: the loads of the one before (its open, its adds, its hidden
  /// props' reads) stop, and those from here on are the new one's
  void leaveDocumentLoads();
  /// Posts `job` to the loader as one of the document's loads, an import it counted
  /// (m_importsUnderWay), given the stop token to pass on (daz::LoadOptions::stop,
  /// io::importGltf's). Stopped (core::Cancelled), it is dropped quietly; failing otherwise (an
  /// exception), it is reported as `what` failing. Either way its import is let go.
  void postLoad(std::string what, std::function<void(std::stop_token)> job);
  /// Has the UI thread call `then`, what a load made, unless its loads (`stop`) were stopped before
  /// it runs: then its import is let go and what it made dropped
  void toUiUnlessStopped(std::stop_token stop, std::function<void()> then);
  /// Makes `prop` (0 for none), met at `node` and `part` by a click, the selection, and has it outlined
  void select(uint32_t prop, std::optional<uint32_t> node, std::optional<uint32_t> part = std::nullopt);
  /// What a change of a prop's materials does to its choices and edits (one a material of its model)
  using MaterialChange = std::function<void(scene::MaterialChoices&, std::vector<scene::MaterialEdits>&)>;
  /// Makes `change` to prop `id`'s materials: a new version and an undo step (`kind` its merge), at once
  /// when only their values change, or once restyled when its presets or maps do (a DAZ figure's)
  void changeMaterials(uint32_t id, MaterialChange change, std::string label, std::string kind = {});
  /// Makes the next restyle asked for, unless one is under way
  void startRestyle();
  /// Prop `id`'s materials as `choices`, `made` and `edits` now: a new version, an undo step
  void takeMaterials(uint32_t                                  id,
                     scene::MaterialChoices                    choices,
                     std::shared_ptr<const scene::MaterialSet> made,
                     std::vector<scene::MaterialEdits>         edits,
                     std::string                               label,
                     std::string                               kind);
  /// What `prop`'s materials are made from: a DAZ asset's read as its model, or a figure's read with its
  /// editable figure, whose every reshaped model has the materials it was read with; none for another
  std::shared_ptr<daz::MaterialSource> materialSource(const doc::Prop& prop) const;
  /// Keeps what prop `id`'s materials are made from, read as `model` (with `figure`, what reshapes it:
  /// a model of it reshaped since has them too)
  void keepMaterialSource(uint32_t                                          id,
                          const std::shared_ptr<const scene::Model>&        model,
                          const std::shared_ptr<const daz::EditableFigure>& figure,
                          std::shared_ptr<daz::MaterialSource>              source);
  /// Lets go of what the materials of props no longer in the document were made from (their images)
  void pruneMaterialSources();
  /// Whether the document has the prop `prop`
  bool hasProp(uint32_t prop) const;
  /// A shape preset (`pose` false) or a pose preset put on figure `id` (applyShapePreset, applyPosePreset),
  /// read from `library` first where it names a folder
  void applyPreset(uint32_t id, const std::string& file, bool pose, const std::filesystem::path& library = {});
  /// A click in posing met `pick`: when it met a posed DAZ figure, its bone under it is found on the
  /// shaper and selected (session_pose.cpp)
  /// @return false for anything else, which is selected whole
  bool pickBone(const Display::Pick& pick);
  /// The gizmo as the selected bone, the hover and the drag have it, sent to the display when it changed
  void updateGizmo();
  /// The camera's frame for the view's size, which the gizmo is hit and dragged through
  scene::RayFrame viewRay() const;
  /// The view moves while looking through a locked camera: said once a look through, and refused
  /// @return whether the move is refused (session_cameras.cpp)
  bool viewLocked();
  /// How the view moved, which says when the camera looked through goes with it
  enum class ViewMove : uint8_t {
    Gesture,  ///< a drag or the wheel: once it ends (endViewGesture)
    Jump,     ///< a standard view, a fit: at once, a step of its own
  };
  /// The view has moved: the camera looked through, if any, goes where it is as `move` says, an undo step
  void moveViewCamera(ViewMove move);
  /// The camera looked through goes where the view went since its last move was written: an undo step
  void writeViewCamera();
  /// The lens of the camera looked through set to `lens`: an undo step
  /// @return false when the free view is looked through
  bool setViewCameraLens(const scene::Lens& lens);
  /// The camera the document looks through (doc::Scene::viewCamera) is another (an undo, an open), or
  /// has moved or changed (an edit, its parent moved): the view goes with it; gone, back to the free view
  void followViewCamera();
  /// The markers of the document's cameras and lights, sent to the display when they changed
  void updateMarkers();
  /// The marker a click at `at` (the view's 0 to 1) picks, its prop; none
  std::optional<uint32_t> markerAt(glm::vec2 at) const;
  /// `next` as the document's version, an edit named `label` that selects `select` (0 leaves the
  /// selection)
  void editSelecting(std::shared_ptr<const doc::Scene> next, std::string label, uint32_t select);
  // animation (session_animation.cpp)
  /// The document as its timeline stands it at Playback::time, put in place of its version as no undo
  /// step (a version saved stays saved), and drawn. `moved`: the timeline moved (a seek, a frame played),
  /// so its DAZ animations are put at the time too; else each figure stays as its version poses it.
  void showAnimation(bool moved = false);
  /// What shows the document told it changed: at once, but at most ten times a second while the timeline
  /// plays (a frame's figure reshaped, a frame shown); the view through a camera and the markers follow
  /// every frame all the same
  void documentShown();
  /// Puts `change`'s version (none: the same) in place of every version it changes, each once: the
  /// document's, the saved one and the history's, as for what is no undo step (a figure's DAZ animation
  /// read late, a model's clip chosen)
  /// @return whether the document's version changed
  bool patchEvery(const doc::History::Rebase& change);
  /// Reads each figure's DAZ animation that a scene file named and isn't read yet, once its figure is (a
  /// hidden one once shown), on the loader; one an open of another stopped is read again
  void readAnimations();
  /// Figure `id`'s DAZ animation `wanted` read as `clip` (none when it couldn't be: `problem` says why),
  /// in a content folder of its own `library` (empty: the library's): into every version that has it,
  /// whatever it wears there (a wear since it was asked for)
  void animationRead(uint32_t                                           id,
                     const std::shared_ptr<const doc::FigureAnimation>& wanted,
                     std::shared_ptr<const daz::FigureClip>             clip,
                     const std::filesystem::path&                       library,
                     const std::string&                                 problem);
  /// `after`, an edit's version of `before`, with what the edit changed of a prop with keys keyed at the
  /// time shown (setAutoKey)
  std::shared_ptr<const doc::Scene> autoKeyed(const doc::Scene& before, std::shared_ptr<const doc::Scene> after) const;
  /// A DAZ animation read for figure `id`, named `name` from library path `file` (in `library`, a content
  /// folder of its own; empty: the library's): its figure's animation, an undo step, shown at its start
  /// playing, or held at its end (`play` false: a pose preset's), the worn items of `shown` (a pose
  /// preset's, by node) shown or hidden in the same step. It goes on whatever the figure wears now (a
  /// wear landed since it was read).
  void putAnimation(uint32_t                                      id,
                    std::string                                   name,
                    std::string                                   file,
                    std::filesystem::path                         library,
                    std::shared_ptr<const daz::FigureClip>        clip,
                    bool                                          play,
                    uint64_t                                      asked,
                    std::span<const std::pair<std::string, bool>> shown = {});
  /// A pose preset read with its keys as `clip`: held as figure `id`'s animation when they run over time,
  /// its last frame put on when it was made for another Genesis (retargeted); with either, the worn
  /// items of `shown` (by node) shown or hidden
  /// @return whether it was taken so, or is left to applyPreset
  bool takePresetClip(uint32_t                                         id,
                      const std::string&                               name,
                      const std::string&                               file,
                      const std::filesystem::path&                     library,
                      std::shared_ptr<const daz::FigureClip>           clip,
                      uint64_t                                         asked,
                      const std::vector<std::pair<std::string, bool>>& shown);
  /// An opened document's timeline, as its file (none for a glTF) keeps it, shown, each figure as the file
  /// poses it (its DAZ animation's own time); its figures' DAZ animations are read once their figures are
  /// (readAnimations)
  void takeTimeline(const io::SceneFile* file);
  /// Prop `id`'s keys made `keys`: an undo step named `label`, then shown
  void changeKeys(uint32_t id, doc::Keys keys, std::string label);
  /// Tells the animation listener
  void animationChanged();
  // walking a figure (session_walk.cpp)
  /// Whether the document moves of itself: the timeline plays, or a figure walks (what shows it reads it
  /// ten times a second, and a frame drawn isn't logged)
  bool moving() const;
  /// The walk ends: `record`, the figure stays where it went as an undo step, in its pose as it set off;
  /// else (the document left, the figure gone) it is dropped as it stands
  void endWalk(bool record);
  /// The view looks at the walked figure: at once from behind it (`jump`), else after it by `seconds`
  void followWalker(float seconds, bool jump);

  Display&                 m_display;
  ToUi                     m_toUi;
  doc::Document            m_doc;
  doc::History             m_history;
  File                     m_file;
  OrbitCamera              m_camera;
  scene::Framing           m_framing;
  scene::Bounds            m_drawn;  // the scene drawn's bounds, which a fit frames; the empty stage before one
  glm::vec2                m_viewSize{0.0f};
  bool                     m_fitPending   = false;  // framed before the view's size was known
  bool                     m_keepNextView = false;  // a scene file set the view: the next scene isn't framed
  bool                     m_frameOnDraw  = false;  // an opened scene is framed once it is drawn
  std::filesystem::path    m_imageDrawn;            // the environment image the display lights with; empty before one
  std::filesystem::path    m_imageLoading;          // the one last sent to be read and drawn, until it is
  scene::Environment       m_environmentWanted;  // the environment last asked for, which an image drawn late answers to
  SceneInfo                m_info;
  std::vector<std::string> m_errors;  // failed opens not yet taken
  // the cameras (session_cameras.cpp): the camera prop the view follows (the document's, 0: the free
  // view), where the free view was left, the camera as the view last followed it (its world and its own),
  // the view's drags begun, whether the view has moved through it since it was last written, whether a
  // locked camera's refusal was said this look through, and the markers
  uint32_t                              m_viewCamera = 0;
  scene::CameraView                     m_freeView;
  glm::mat4                             m_viewCameraWorld{1.0f};
  std::optional<doc::PropCamera>        m_viewCameraSynced;
  uint64_t                              m_viewGesture     = 0;
  bool                                  m_viewCameraAhead = false;  // the view moved through it, not yet written
  bool                                  m_lockedNoticed   = false;
  bool                                  m_markersShown    = true;
  std::vector<scene::Marker>            m_markersSent;
  std::map<uint32_t, scene::Bounds>     m_propBounds;           // what each prop drew, as the scene was last sent
  scene::LightMix                       m_sentMix;              // what the scene last sent was flattened with
  std::vector<uint32_t>                 m_isolated;             // the props isolated (setIsolated); none: every one
  std::vector<uint32_t>                 m_sentIsolated;         // and those the scene last sent was flattened with
  std::vector<Notice>                   m_notices;              // what to tell, not yet taken
  std::function<void()>                 m_stageListener;        // setStageListener's
  std::function<void()>                 m_viewListener;         // setViewListener's
  std::function<void()>                 m_documentListener;     // setDocumentListener's
  std::function<void()>                 m_selectionListener;    // setSelectionListener's
  std::function<void()>                 m_lightListener;        // setLightListener's
  uint32_t                              m_importsUnderWay = 0;  // files asked for and not yet in the document
  std::shared_ptr<const doc::Scene>     m_saved;                // the version as it was opened or saved
  std::shared_ptr<const doc::Scene>     m_savedShown;           // that one as the timeline shows it: no change to save
  bool                                  m_stageEdited = false;  // the stage set since then
  uint32_t                              m_selected    = 0;      // the prop selected, 0 for none
  std::optional<uint32_t>               m_selectedNode;         // the node of it a click met
  std::optional<uint32_t>               m_selectedPart;         // and the part of its model
  uint32_t                              m_picks = 0;            // pickCount's
  std::shared_ptr<const doc::Scene>     m_drawing;              // the version on its way to the display, until drawn
  std::shared_ptr<const doc::Scene>     m_sent;                 // the version last sent to the display, drawn or failed
  std::shared_ptr<const doc::Scene>     m_onGpu;                // the version the display draws, which a pick meets
  std::chrono::steady_clock::time_point m_versionSince;         // when the document's version was made
  // how often the document went to a version not edited from the one before (an undo, a redo, an
  // open): a draw or a reshape asked for before one isn't on the way to the document's version
  uint64_t                                          m_jumps = 0;
  std::map<uint32_t, std::shared_ptr<const Unread>> m_unread;   // props not read yet, by id
  std::set<uint32_t>                                m_reading;  // of those, the ones being read
  uint32_t                                          m_nextPropId = 1;
  Loading                                           m_loading;  // setLoading's
  std::shared_ptr<daz::AssetStore> m_daz;        // the content library's files, read on the loader; none without one
  std::stop_source                 m_loads;      // the document's loads under way (leaveDocumentLoads)
  std::set<uint32_t>               m_reshaping;  // the figures being reshaped, by prop id
  std::set<std::string>            m_noted;      // what reshapes noted, logged once ("<id>|<note>")
  // posing (session_pose.cpp): whether a click picks a bone, the bone picked, the gizmo's options, its
  // handle under the pointer, the gizmo as last sent and as drawn, and its drag (of which gesture, on
  // which prop)
  bool                       m_posing = false;
  std::optional<uint32_t>    m_selectedBone;
  GizmoOptions               m_gizmoOptions;
  std::optional<uint32_t>    m_gizmoHot;
  scene::Gizmo               m_gizmoSent;
  std::unique_ptr<BoneGizmo> m_boneGizmo;
  std::unique_ptr<GizmoDrag> m_gizmoDrag;
  uint32_t                   m_gizmoProp    = 0;
  uint64_t                   m_gizmoGesture = 0;
  // how often the selection was asked for (a click, a choice, Esc): a bone's pick lands only if nothing
  // was asked since its click
  uint64_t m_selectionAsked = 0;
  // a DAZ figure's materials made again (session_materials.cpp): what each prop's are made from, as
  // its model was read, and the changes asked for, made one at a time, the first under way
  struct Restyle {
    uint32_t       prop = 0;
    MaterialChange change;  // none until `resolve` gives it, on the restyler
    std::string    label;
    // what it is to the figure with these choices, found on the restyler once its preset is read: its
    // change, the step's name it may tell better (the eyes), or why it can't go on
    std::function<MaterialChange(daz::AssetStore&, const daz::MaterialSource&, const scene::MaterialChoices&, std::string& error, std::string& label)> resolve;
    uint64_t asked = 0;  // the history's mark as it was asked for: a drag begun since stays one step (editLanded)
    // what a drag's values are of (a tint dragged): one waiting is replaced by the next of its kind, and
    // each that lands joins the step of the one before it (History::record's kind); empty: neither
    std::string kind;
  };
  // what a prop's materials are made from, and what it was read as: its model, and a figure's editable
  // figure, whose reshaped models share its materials (a reshape changes the geometry alone)
  struct Source {
    std::weak_ptr<const scene::Model>        model;
    std::weak_ptr<const daz::EditableFigure> figure;
    std::shared_ptr<daz::MaterialSource>     source;
  };
  std::map<uint32_t, std::vector<Source>> m_materialSources;  // each figure a prop has been (a wear makes another)
  std::deque<Restyle>                     m_restyles;
  bool                                    m_restyleUnderWay = false;
  // stops the restyles of a document left: once another is in its place, not when an open starts
  std::stop_source m_restyleStop;
  // what is put on a figure or taken off (session_wardrobe.cpp), one at a time on the restyler
  struct Dressing;
  std::deque<std::shared_ptr<Dressing>> m_dressings;
  bool                                  m_dressingUnderWay = false;
  // the colours picked as an item went on (its Iray material), by prop and item key
  std::map<std::pair<uint32_t, std::string>, std::string> m_pickedColours;
  /// Makes the next wear or take-off asked for, unless one is under way
  void startDressing();
  // the rain on the figures' skin (session_rain.cpp): each figure's, what its last pass was asked for and
  // what it left; how often the water drawn changed, and as it was last sent to be drawn
  struct SkinWater;
  std::map<uint32_t, std::shared_ptr<SkinWater>> m_skinWater;
  uint64_t                                       m_skinWaterVersion = 0, m_skinWaterSent = 0;
  std::function<void()>                          m_skinRainListener;
  std::stop_source                               m_rainStop;  // stops the pass running (stop)
  /// Asks a pass of each figure's rain whose figure, pose, turn, what it hides or settings changed since its
  /// last (on the rainer, of the version as it is); dries those it no longer rains on
  void updateSkinRain();
  /// What the draw of `version` puts with its scene: its figures' water, each in its materials, and what each
  /// material takes of the rain (RenderScene::water), as m_skinWater has it now
  std::function<std::shared_ptr<const scene::WaterTables>(const scene::RenderScene&, const std::map<uint32_t, uint32_t>&)> skinWaterOf(
      const std::shared_ptr<const doc::Scene>& version) const;
  // what the draw worker keeps from one draw to the next (each prop's last flatten): read and written there alone
  std::unique_ptr<detail::DrawCache> m_drawCache;
  // the timeline (session_animation.cpp): where it is, when it last moved on, whether an edit keys what it
  // changes and an open plays, and when what shows the document last read a frame played
  Playback                              m_playback;
  std::chrono::steady_clock::time_point m_playedAt;
  bool                                  m_autoKey    = true;
  bool                                  m_playOnOpen = false;
  std::chrono::steady_clock::time_point m_toldPlaying;
  std::function<void()>                 m_animationListener;
  // the figures' DAZ animations a scene file named, each read or being read: done, or the loads it was
  // asked for in (read again if those were stopped while the document stayed)
  std::map<std::shared_ptr<const doc::FigureAnimation>, std::stop_token> m_animationReads;
  // the figure walked by the keys (session_walk.cpp), and who is told it starts or stops
  std::unique_ptr<detail::Walk> m_walk;
  std::function<void()>         m_walkListener;
  // the backdrop's planet (session_world.cpp): made and streamed on workers of its own, made the first time
  // one is asked for; where its files are, what came of the last made, and who is told it changed
  std::unique_ptr<detail::Planet> m_planet;
  std::filesystem::path           m_planetsFolder;
  double                          m_planetMadeMs = 0.0;
  std::string                     m_planetError;
  std::function<void()>           m_planetListener;
  // the backdrop's plants (session_plants.cpp): read and planted on workers of their own, made the first time
  // something planted is asked for; the land's floor, taken as props come and go (as the planet's)
  std::unique_ptr<detail::Plants>      m_plants;
  std::filesystem::path                m_kitFolder;
  std::function<void()>                m_plantsListener;
  float                                m_landFloor = 0.0f;
  std::optional<std::vector<uint32_t>> m_landFloorFor;
  // last: they may still run a job that reads the rest. Environment images are read on a loader of
  // their own, so one asked for doesn't wait behind a scene's import; figures are reshaped on one of
  // their own, so a slider's drag doesn't wait behind one either; versions are flattened for drawing on
  // another, so a draw doesn't wait behind an import; and a click's bone is looked for on another, so it
  // doesn't wait behind a reshape.
  core::Worker m_shaper;
  core::Worker m_drawer;
  core::Worker m_imageLoader;
  core::Worker m_loader;
  core::Worker m_picker;
  core::Worker m_restyler;  // a DAZ figure's materials made again, beside what the loader reads
  core::Worker m_rainer;    // the rain on a figure's skin, a pass at a time
};

}  // namespace fv::session
