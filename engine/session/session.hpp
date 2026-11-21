#pragma once

#include "engine/core/worker.hpp"
#include "engine/doc/document.hpp"
#include "engine/scene/scene.hpp"
#include "engine/session/orbit_camera.hpp"

#include <glm/glm.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv::io {
struct SceneFile;
}
namespace fv::daz {
class AssetStore;
}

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

/// The document being worked on and what it is drawn with, on the UI thread: the window opens files
/// and moves the camera through it, and reads back what it shows (sceneInfo, takeErrors). Files load
/// on a loader thread of the session's own; what they bring is taken into the document back on the
/// UI thread (through `toUi`), and the display is sent what to draw: a copy of the stage, a scene to
/// build. Nothing is read back from the renderer.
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
  };

  /// Frames the empty stage once the view's size is known (setViewSize)
  Session(Display& display, ToUi toUi);
  Session(const Session&)            = delete;
  Session& operator=(const Session&) = delete;
  ~Session() { stop(); }

  /// Sends the display the stage and the framing, as they are: once it can draw
  void show();
  /// Waits for the file being read; what it would still bring in is dropped
  void stop() { m_loader.stop(); }

  const doc::Document& document() const { return m_doc; }

  /// Opens a .gltf or .glb (imported on the loader, then the document's one prop, in place of what it
  /// held) or a .fvscene: its view, what it gives of the look and the lighting (the rest stays), and its
  /// props in place of the document's, read on the loader: its glTF models, and its DAZ figures (posed,
  /// shaped, and what they wear), sets and vehicles from the content library (setContentLibrary), side
  /// by side, and its lights; its view through the camera it looks through, if it does. One that lists
  /// no props leaves the document's as they are. Whatever is opened after a .fvscene keeps its view,
  /// unless the scene is framed before it comes.
  void open(const std::filesystem::path& path);

  /// Camera moves, in the view's pixels (OrbitCamera)
  void orbit(float dx, float dy);
  void pan(float dx, float dy);
  void dolly(float steps);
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

  /// The prop selected (doc::Prop::id), outlined in the view; 0 for none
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

  const SceneInfo& sceneInfo() const { return m_info; }
  /// Why each open failed since the last call, in order; each is given once
  std::vector<std::string> takeErrors() { return std::exchange(m_errors, {}); }

private:
  void openModel(const std::filesystem::path& path);
  void openSceneFile(const std::filesystem::path& path);
  /// The file's view, look and lighting, into the document
  void takeSceneFile(const io::SceneFile& file);
  /// Makes `scene` the document's version of what is in it, and has it drawn
  void setScene(std::shared_ptr<const doc::Scene> scene);
  /// Poses and places the document's version on the loader (scene::flatten), then has the display
  /// build it, unless a newer version has come by then
  void drawScene();
  /// A version has been drawn, or has failed on its way to the GPU
  void sceneDrawn(const std::shared_ptr<const doc::Scene>& version, const scene::Bounds& bounds, double flattenMs, const Display::Built& built);
  /// Whether anything is still on its way: a file, or the document's version to the display
  void updateLoading();
  /// The camera moved: into the document, and the stage to the display
  void viewMoved();
  /// `wanted` into the document, but for an environment image not yet drawn, which is loaded (loadImage)
  void takeSurroundings(const scene::Surroundings& wanted);
  /// Reads the environment image at `path` on the loader and has the display light with it; once it
  /// does, it is the document's, its source Image if `use`
  void loadImage(const std::filesystem::path& path, bool use);
  /// The display lights with `path`'s image now, or failed to (`error`)
  void imageDrawn(const std::filesystem::path& path, bool use, const std::string& error);
  /// Makes `prop` (0 for none), met at `node` by a click, the selection, and has it outlined
  void select(uint32_t prop, std::optional<uint32_t> node);
  /// Whether the document has the prop `prop`
  bool hasProp(uint32_t prop) const;

  Display&                 m_display;
  ToUi                     m_toUi;
  doc::Document            m_doc;
  OrbitCamera              m_camera;
  scene::Framing           m_framing;
  scene::Bounds            m_drawn;  // the scene drawn's bounds, which a fit frames; the empty stage before one
  glm::vec2                m_viewSize{0.0f};
  bool                     m_fitPending   = false;  // framed before the view's size was known
  bool                     m_keepNextView = false;  // a scene file set the view: the next scene isn't framed
  std::filesystem::path    m_imageDrawn;            // the environment image the display lights with; empty before one
  SceneInfo                m_info;
  std::vector<std::string> m_errors;               // failed opens not yet taken
  std::function<void()>    m_stageListener;        // setStageListener's
  std::function<void()>    m_selectionListener;    // setSelectionListener's
  uint32_t                 m_selected = 0;         // the prop selected, 0 for none
  std::optional<uint32_t>  m_selectedNode;         // the node of it a click met
  uint32_t                 m_importsUnderWay = 0;  // files asked for and not yet in the document
  std::shared_ptr<const doc::Scene> m_drawing;     // the version on its way to the display, until drawn
  uint32_t                          m_nextPropId = 1;
  std::shared_ptr<daz::AssetStore>  m_daz;     // the content library's files, read on the loader; none without one
  core::Worker                      m_loader;  // last: it may still run a job that reads the rest
};

}  // namespace fv::session
