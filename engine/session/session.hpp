#pragma once

#include "engine/core/worker.hpp"
#include "engine/doc/document.hpp"
#include "engine/scene/scene.hpp"
#include "engine/session/orbit_camera.hpp"

#include <glm/glm.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fv::io {
struct SceneFile;
}

namespace fv::session {

/// What a session draws its document with: the window's viewport (render::Viewport, through the
/// app), or a stand-in in the tests, so the session itself needs no GPU. Called on the UI thread.
class Display {
public:
  /// What came of putting a scene on the GPU
  struct Built {
    std::string error;  ///< empty on success
    uint64_t    triangles = 0;
    uint32_t    parts     = 0;
    uint32_t    blases    = 0;
    uint32_t    instances = 0;
    double      buildMs   = 0;
  };

  virtual ~Display() = default;
  /// Draws with `stage` from the next frame on
  virtual void setStage(const scene::Stage& stage) = 0;
  /// Composes the view for `framing`, drawn as a guide
  virtual void setFraming(const scene::Framing& framing) = 0;
  /// Builds `scene` on the GPU and draws it in place of the scene drawn, its ground under `bounds`.
  /// `done` gets what came of it once it is drawn or has failed, on any thread.
  virtual void setScene(std::shared_ptr<const scene::Scene> scene, const scene::Bounds& bounds, std::function<void(Built)> done) = 0;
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
    std::string name;               ///< the scene drawn's file; empty before one
    std::string loadingName;        ///< the last file asked for, while `loading`
    bool        loading   = false;  ///< until every load asked for has finished
    uint64_t    triangles = 0;
    uint32_t    parts     = 0;
    uint32_t    blases    = 0;
    uint32_t    instances = 0;
    double      importMs  = 0;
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

  /// Opens a .gltf or .glb (imported on the loader, then drawn in place of the scene drawn) or a
  /// .fvscene (its view, and what it gives of the look and the lighting: the rest stays). A glTF
  /// opened after a .fvscene keeps its view, unless the scene is framed before it comes.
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

  const SceneInfo& sceneInfo() const { return m_info; }
  /// Why each open failed since the last call, in order; each is given once
  std::vector<std::string> takeErrors() { return std::exchange(m_errors, {}); }

private:
  void openModel(const std::filesystem::path& path);
  void openSceneFile(const std::filesystem::path& path);
  /// The file's view, look and lighting, into the document
  void takeSceneFile(const io::SceneFile& file);
  /// A scene opened has been drawn, or has failed on its way
  void sceneDone(const std::string& name, const scene::Bounds& bounds, double importMs, const Display::Built& built);
  /// One load fewer under way, and why it failed
  void loadFailed(std::string error);
  /// The camera moved: into the document, and the stage to the display
  void viewMoved();

  Display&                 m_display;
  ToUi                     m_toUi;
  doc::Document            m_doc;
  OrbitCamera              m_camera;
  scene::Framing           m_framing;
  scene::Bounds            m_drawn;  // the scene drawn's bounds, which a fit frames; the empty stage before one
  glm::vec2                m_viewSize{0.0f};
  bool                     m_fitPending   = false;  // framed before the view's size was known
  bool                     m_keepNextView = false;  // a scene file set the view: the next scene isn't framed
  SceneInfo                m_info;
  std::vector<std::string> m_errors;             // failed opens not yet taken
  uint32_t                 m_loadsUnderWay = 0;  // asked for and not yet drawn or failed
  core::Worker             m_loader;             // last: it may still run a job that reads the rest
};

}  // namespace fv::session
