#pragma once

#include "engine/core/worker.hpp"
#include "engine/doc/document.hpp"
#include "engine/doc/history.hpp"
#include "engine/scene/material_edits.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scene/transform.hpp"
#include "engine/session/orbit_camera.hpp"

#include <glm/glm.hpp>

#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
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
class MaterialSource;
}  // namespace fv::daz

namespace fv::session {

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
  };

  /// What a pick found under a point of the view
  struct Pick {
    bool      hit  = false;    ///< the camera's ray met the scene there
    uint32_t  prop = 0;        ///< the prop it met (doc::Prop::id; scene::Placement::prop), 0 for none
    uint32_t  node = 0;        ///< the node of that prop's model the part it met is placed at
    uint32_t  part = 0;        ///< the part of that prop's model it met (scene::Placement::modelPart)
    glm::vec3 position{0.0f};  ///< where it met it, in the world
  };

  virtual ~Display() = default;
  /// Draws with `stage` from the next frame on
  virtual void setStage(const scene::Stage& stage) = 0;
  /// Composes the view for `framing`, drawn as a guide
  virtual void setFraming(const scene::Framing& framing) = 0;
  /// Builds `scene` on the GPU and draws it in place of the scene drawn, its ground under `bounds`.
  /// `done` gets what came of it once it is drawn or has failed, on any thread.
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
    uint64_t    triangles = 0;
    uint32_t    parts     = 0;
    uint32_t    blases    = 0;
    uint32_t    instances = 0;
    double      importMs  = 0;  ///< the last file's
    double      flattenMs = 0;  ///< posing and placing the scene drawn's props (scene::flatten)
    double      buildMs   = 0;
    double      drawnMs   = 0;  ///< from its version being made (an open taken in, an edit) to it being drawn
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
    m_loads.request_stop();
    m_restyleStop.request_stop();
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
  /// that lists no props only sets the stage, and the document stays the one it was. Whatever is opened
  /// after a .fvscene keeps its view, unless the scene is framed before it comes. An open that lists
  /// props is a new document: its history starts again, and it is saved as it is.
  void open(const std::filesystem::path& path);
  /// Adds the DAZ asset at library path `file` (UTF-8: a figure, a character, a prop, a set, a light
  /// preset) to the scene as a new prop at the origin, beside what is there: read on the loader from the
  /// content library (setContentLibrary) as a scene file's DAZ props are, then a new version of the
  /// document's scene with it at the end. A scene that held nothing is framed once it is drawn; one that
  /// did keeps its view. If it can't be read, takeErrors says why and the scene stays as it was. The add
  /// is an undo step, and the prop is saved as a scene file's DAZ prop of kind `kindName` ("character",
  /// "set", "prop": io::SceneProp's), by its library path.
  void addDazAsset(const std::string& file, const std::string& kindName = "prop");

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
  /// What surrounds the scene (the environment, the sun, the ground): into the document, and drawn.
  /// An environment image it names that the display doesn't light with yet is read on the loader and
  /// sent to it first: until it is drawn the environment's source and image stay as they were, and
  /// then the image is the document's (its source Image, if that was asked for) and the stage
  /// listener is called. If it can't be read, takeErrors says why and they stay.
  void setSurroundings(const scene::Surroundings& surroundings);
  /// The view's lens: the camera stays where it stands, and its field follows
  void setLens(const scene::Lens& lens);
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

  const SceneInfo& sceneInfo() const { return m_info; }
  /// Why each open failed since the last call, in order; each is given once
  std::vector<std::string> takeErrors() { return std::exchange(m_errors, {}); }

private:
  struct Unread;  // a prop not read yet, and what reads it

  /// The file the document is saved to, and what it held as it was read or last written
  struct File {
    std::filesystem::path                path;    // the scene file; empty for none
    std::filesystem::path                opened;  // what the document came from: the scene file, or a glTF
    std::shared_ptr<const io::SceneJson> json;    // the file whole, which a save writes over
    // the stage as the file gives it: a save writes over what differs from it (io::SceneSave)
    std::optional<scene::Look>         look;
    std::optional<scene::Surroundings> surroundings;
    std::optional<scene::CameraView>   view;
  };

  void openModel(const std::filesystem::path& path);
  void openSceneFile(const std::filesystem::path& path);
  /// The file's view, look and lighting, into the document; `file` the stage as the file gives it
  void takeSceneFile(const io::SceneFile& read, File& file);
  /// An opened file's `scene` as the document's: a new document, saved as it is, its history gone
  void takeOpened(std::shared_ptr<const doc::Scene> scene, File file);
  /// `scene`, made from the document's by an edit named `label`, as the document's: undo goes back
  /// to the one before (History::record, `kind` its merge)
  void edit(std::shared_ptr<const doc::Scene> scene, std::string label, std::string kind = {});
  /// `scene` as the document's version, not an edit (an undo, a redo), and drawn
  void setScene(std::shared_ptr<const doc::Scene> scene);
  /// Has the document's version drawn, unless it is drawn already or on its way: once the version on
  /// its way is drawn, the newest goes. Reads what it shows that isn't read yet (readUnread).
  void drawScene();
  /// Poses and places the document's version on the loader (scene::flatten), then has the display
  /// build it, unless a newer version has come by then
  void startDraw();
  /// A version has been drawn, or has failed on its way to the GPU
  void sceneDrawn(const std::shared_ptr<const doc::Scene>& version,
                  const scene::Bounds&                     bounds,
                  double                                   flattenMs,
                  std::chrono::steady_clock::time_point    since,
                  const Display::Built&                    built);
  /// Reads, on the loader, each prop the document draws that wasn't read when it was opened
  void readUnread();
  /// Prop `id` is read: its model (and pose, and its materials as its file has them) into every version
  /// that has it without one
  void takeModel(uint32_t id, std::shared_ptr<const scene::Model> model, scene::NodePose pose, std::shared_ptr<const doc::PropMaterials> materials);
  /// Whether anything is still on its way: a file, or the document's version to the display
  void updateLoading();
  /// Tells the document listener
  void documentChanged();
  /// The camera moved: into the document, and the stage to the display
  void viewMoved();
  /// `wanted` into the document, but for an environment image not yet drawn, which is loaded (loadImage)
  void takeSurroundings(const scene::Surroundings& wanted);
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
  /// What prop `id`'s materials are made from, a DAZ figure's read as `model`; none for another
  std::shared_ptr<daz::MaterialSource> materialSource(uint32_t id, const scene::Model* model) const;
  /// Keeps what prop `id`'s materials are made from, read as `model`
  void keepMaterialSource(uint32_t id, const std::shared_ptr<const scene::Model>& model, std::shared_ptr<daz::MaterialSource> source);
  /// Lets go of what the materials of props no longer in the document were made from (their images)
  void pruneMaterialSources();
  /// Whether the document has the prop `prop`
  bool hasProp(uint32_t prop) const;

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
  std::vector<std::string> m_errors;                          // failed opens not yet taken
  std::function<void()>    m_stageListener;                   // setStageListener's
  std::function<void()>    m_viewListener;                    // setViewListener's
  std::function<void()>    m_documentListener;                // setDocumentListener's
  std::function<void()>    m_selectionListener;               // setSelectionListener's
  uint32_t                 m_importsUnderWay = 0;             // files asked for and not yet in the document
  std::shared_ptr<const doc::Scene>                 m_saved;  // the version as it was opened or saved
  bool                                              m_stageEdited = false;  // the stage set since then
  uint32_t                                          m_selected    = 0;      // the prop selected, 0 for none
  std::optional<uint32_t>                           m_selectedNode;         // the node of it a click met
  std::optional<uint32_t>                           m_selectedPart;         // and the part of its model
  uint32_t                                          m_picks = 0;            // pickCount's
  std::shared_ptr<const doc::Scene>                 m_drawing;  // the version on its way to the display, until drawn
  std::shared_ptr<const doc::Scene>                 m_sent;     // the version last sent to the display, drawn or failed
  std::chrono::steady_clock::time_point             m_versionSince;  // when the document's version was made
  std::map<uint32_t, std::shared_ptr<const Unread>> m_unread;        // props not read yet, by id
  std::set<uint32_t>                                m_reading;       // of those, the ones being read
  uint32_t                                          m_nextPropId = 1;
  std::shared_ptr<daz::AssetStore> m_daz;    // the content library's files, read on the loader; none without one
  std::stop_source                 m_loads;  // the document's loads under way (leaveDocumentLoads)
  // a DAZ figure's materials made again (session_materials.cpp): what each prop's are made from, as
  // its model was read, and the changes asked for, made one at a time, the first under way
  struct Restyle {
    uint32_t       prop = 0;
    MaterialChange change;  // none until `resolve` gives it, on the restyler
    std::string    label;
    // what it is to the figure with these choices, found on the restyler once its preset is read: its
    // change, the step's name it may tell better (the eyes), or why it can't go on
    std::function<MaterialChange(daz::AssetStore&, const daz::MaterialSource&, const scene::MaterialChoices&, std::string& error, std::string& label)> resolve;
  };
  struct Source {
    std::weak_ptr<const scene::Model>    model;
    std::shared_ptr<daz::MaterialSource> source;
  };
  std::map<uint32_t, Source> m_materialSources;
  std::deque<Restyle>        m_restyles;
  bool                       m_restyleUnderWay = false;
  // stops the restyles of a document left: once another is in its place, not when an open starts
  std::stop_source m_restyleStop;
  // last: they may still run a job that reads the rest. Environment images are read on a loader of
  // their own, so one asked for doesn't wait behind a scene's import.
  core::Worker m_imageLoader;
  core::Worker m_loader;
  core::Worker m_restyler;  // a DAZ figure's materials made again, beside what the loader reads
};

}  // namespace fv::session
