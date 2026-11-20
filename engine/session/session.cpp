#include "engine/session/session.hpp"

#include "engine/io/gltf_import.hpp"
#include "engine/io/scene_file.hpp"

#include <nvutils/logger.hpp>

#include <cctype>
#include <chrono>

namespace fv::session {

namespace {
// The empty stage the camera frames before there is a scene: a standing figure's height and room, in
// metres, on the floor
constexpr float kEmptyStageHeight    = 1.8f;
constexpr float kEmptyStageHalfWidth = 0.5f;

scene::Bounds emptyStage() {
  scene::Bounds bounds;
  bounds.add(glm::vec3(-kEmptyStageHalfWidth, 0.0f, -kEmptyStageHalfWidth));
  bounds.add(glm::vec3(kEmptyStageHalfWidth, kEmptyStageHeight, kEmptyStageHalfWidth));
  return bounds;
}

bool isSceneFile(const std::filesystem::path& path) {
  std::string extension = path.extension().string();
  for(char& c : extension)
    c = char(std::tolower(static_cast<unsigned char>(c)));
  return extension == ".fvscene";
}

double msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

Session::Session(Display& display, ToUi toUi)
    : m_display(display)
    , m_toUi(std::move(toUi))
    , m_drawn(emptyStage()) {
  frameScene();
}

void Session::show() {
  m_display.setFraming(m_framing);
  m_display.setStage(m_doc.stage);
}

void Session::open(const std::filesystem::path& path) {
  if(isSceneFile(path))
    openSceneFile(path);
  else
    openModel(path);
}

void Session::openModel(const std::filesystem::path& path) {
  const std::string name = path.filename().string();
  m_info.loadingName     = name;
  m_info.loading         = true;
  ++m_loadsUnderWay;
  m_loader.post([this, path, name] {
    const auto       started  = std::chrono::steady_clock::now();
    io::ImportResult imported = io::importGltf(path);
    const double     importMs = msSince(started);
    if(!imported.ok()) {
      LOGW("Session: %s\n", imported.error.c_str());
      m_toUi([this, error = std::move(imported.error)]() mutable { loadFailed(std::move(error)); });
      return;
    }
    auto scene = std::make_shared<const scene::Scene>(std::move(imported.scene));
    // here, off the UI thread: a pass over every vertex placed
    const scene::Bounds bounds = scene->bounds();
    m_toUi([this, scene, bounds, name, importMs] {
      m_display.setScene(scene, bounds, [this, bounds, name, importMs](Display::Built built) {
        m_toUi([this, built = std::move(built), bounds, name, importMs] { sceneDone(name, bounds, importMs, built); });
      });
    });
  });
}

void Session::openSceneFile(const std::filesystem::path& path) {
  m_loader.post([this, path] {
    io::SceneFile file = io::readSceneFile(path);
    if(!file.ok()) {
      LOGW("Session: %s\n", file.error.c_str());
      m_toUi([this, error = std::move(file.error)]() mutable { m_errors.push_back(std::move(error)); });
      return;
    }
    const std::string name = path.filename().string();
    for(const std::string& note : file.notes)
      LOGI("Session: %s: %s\n", name.c_str(), note.c_str());
    m_toUi([this, file = std::move(file)] { takeSceneFile(file); });
  });
}

void Session::takeSceneFile(const io::SceneFile& file) {
  // what it doesn't give of the look and the lighting stays as it was
  file.look.applyTo(m_doc.stage.look);
  file.lighting.applyTo(m_doc.stage.lighting);
  if(file.view) {
    m_camera.setView(*file.view);
    m_doc.stage.view = m_camera.view();  // as the camera stands it: upright
    m_keepNextView   = true;             // a scene opened after it keeps this view
    m_fitPending     = false;
  }
  m_display.setStage(m_doc.stage);
}

void Session::sceneDone(const std::string& name, const scene::Bounds& bounds, double importMs, const Display::Built& built) {
  if(!built.error.empty()) {
    LOGW("Session: %s: %s\n", name.c_str(), built.error.c_str());
    loadFailed(name + ": " + built.error);
    return;
  }
  m_info.loading = --m_loadsUnderWay > 0;  // a file opened after this one is still on its way
  LOGI("Session: %s: %llu triangles in %u parts, %u BLASes, %u instances; imported in %.0f ms, built in %.0f ms\n",
       name.c_str(), static_cast<unsigned long long>(built.triangles), built.parts, built.blases, built.instances,
       importMs, built.buildMs);
  m_info.name      = name;
  m_info.triangles = built.triangles;
  m_info.parts     = built.parts;
  m_info.blases    = built.blases;
  m_info.instances = built.instances;
  m_info.importMs  = importMs;
  m_info.buildMs   = built.buildMs;
  m_drawn          = bounds;
  if(!std::exchange(m_keepNextView, false))
    frameScene();
}

void Session::loadFailed(std::string error) {
  m_info.loading = --m_loadsUnderWay > 0;
  m_errors.push_back(std::move(error));  // the scene drawn, and its name, stay
}

void Session::orbit(float dx, float dy) {
  m_camera.orbit(dx, dy);
  viewMoved();
}

void Session::pan(float dx, float dy) {
  m_camera.pan(dx, dy, m_viewSize.x, m_viewSize.y, m_framing);
  viewMoved();
}

void Session::dolly(float steps) {
  m_camera.dolly(steps);
  viewMoved();
}

void Session::frameScene() {
  m_keepNextView = false;  // framed on purpose: a view set before no longer holds the next scene
  if(!(m_viewSize.x > 0.0f && m_viewSize.y > 0.0f)) {
    m_fitPending = true;  // the view's shape isn't known yet: setViewSize fits it
    return;
  }
  m_fitPending = false;
  m_camera.fit(m_drawn, m_framing, m_viewSize.x / m_viewSize.y);
  viewMoved();
}

void Session::setViewSize(float width, float height) {
  m_viewSize = {width, height};
  if(m_fitPending)
    frameScene();
}

void Session::setFraming(const scene::Framing& framing) {
  m_framing = framing;
  m_display.setFraming(framing);
}

void Session::viewMoved() {
  m_doc.stage.view = m_camera.view();
  m_display.setStage(m_doc.stage);
}

}  // namespace fv::session
