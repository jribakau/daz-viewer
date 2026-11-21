#include "engine/session/session.hpp"

#include "engine/io/gltf_import.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/scene_file.hpp"

#include <nvutils/logger.hpp>

#include <cctype>
#include <chrono>
#include <format>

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
  m_info.loadingName = path.filename().string();
  ++m_importsUnderWay;
  updateLoading();
  m_loader.post([this, path] {
    const auto       started  = std::chrono::steady_clock::now();
    io::ImportResult imported = io::importGltf(path);
    const double     importMs = msSince(started);
    if(!imported.ok()) {
      LOGW("Session: %s\n", imported.error.c_str());
      m_toUi([this, error = std::move(imported.error)]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));  // the document, and the scene drawn, stay as they were
        updateLoading();
      });
      return;
    }
    for(const std::string& note : imported.notes)
      LOGW("Session: %s: %s\n", path.filename().string().c_str(), note.c_str());
    auto model = std::make_shared<const scene::Model>(std::move(imported.model));
    m_toUi([this, path, model, importMs] {
      --m_importsUnderWay;
      m_info.importMs = importMs;
      // the document's one prop, in place of what it held
      auto scene = std::make_shared<doc::Scene>();
      scene->props.push_back({.id = m_nextPropId++, .name = model->name, .source = path, .model = model});
      setScene(std::move(scene));
    });
  });
}

void Session::setScene(std::shared_ptr<const doc::Scene> scene) {
  m_doc.scene = std::move(scene);
  drawScene();
}

void Session::drawScene() {
  std::shared_ptr<const doc::Scene> version = m_doc.scene;
  m_drawing                                 = version;
  updateLoading();
  m_loader.post([this, version] {
    // the version is never changed: it reads here as the UI thread made it
    const auto started   = std::chrono::steady_clock::now();
    auto       flattened = std::make_shared<scene::RenderScene>();
    for(const doc::Prop& prop : version->props)
      scene::flatten(*prop.model, prop.pose, prop.toWorld, *flattened);
    const scene::Bounds bounds    = flattened->bounds();  // a pass over every vertex placed: here, too
    const double        flattenMs = msSince(started);
    m_toUi([this, version, flattened, bounds, flattenMs] {
      if(version != m_doc.scene)
        return;  // the document has moved on: its own version is on its way after this one
      m_display.setScene(flattened, bounds, [this, version, bounds, flattenMs](Display::Built built) {
        m_toUi([this, version, built = std::move(built), bounds, flattenMs] {
          sceneDrawn(version, bounds, flattenMs, built);
        });
      });
    });
  });
}

void Session::sceneDrawn(const std::shared_ptr<const doc::Scene>& version,
                         const scene::Bounds&                     bounds,
                         double                                   flattenMs,
                         const Display::Built&                    built) {
  if(version == m_drawing)
    m_drawing.reset();
  const std::vector<doc::Prop>& props = version->props;
  const std::string name = props.empty()     ? std::string() :
                           props.size() == 1 ? props[0].name :
                                               std::format("{} and {} more", props[0].name, props.size() - 1);
  updateLoading();
  if(!built.error.empty()) {
    LOGW("Session: %s: %s\n", name.c_str(), built.error.c_str());
    m_errors.push_back(name + ": " + built.error);  // the scene drawn, and its name, stay
    return;
  }
  LOGI(
      "Session: %s: %llu triangles in %u parts, %u BLASes, %u instances, %u textures (%.0f MB); imported in %.0f ms, "
      "posed in %.0f ms, "
      "built in %.0f ms\n",
      name.c_str(), static_cast<unsigned long long>(built.triangles), built.parts, built.blases, built.instances,
      built.textures, double(built.textureBytes) / 1e6, m_info.importMs, flattenMs, built.buildMs);
  m_info.name      = name;
  m_info.triangles = built.triangles;
  m_info.parts     = built.parts;
  m_info.blases    = built.blases;
  m_info.instances = built.instances;
  m_info.flattenMs = flattenMs;
  m_info.buildMs   = built.buildMs;
  m_drawn          = bounds;
  if(!std::exchange(m_keepNextView, false))
    frameScene();
}

void Session::updateLoading() {
  m_info.loading = m_importsUnderWay > 0 || m_drawing != nullptr;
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
  scene::Surroundings surroundings = m_doc.stage.surroundings;
  file.surroundings.applyTo(surroundings);
  takeSurroundings(surroundings);
  if(file.view) {
    m_camera.setView(*file.view);
    m_doc.stage.view = m_camera.view();  // as the camera stands it: upright
    m_keepNextView   = true;             // a scene opened after it keeps this view
    m_fitPending     = false;
  }
  m_display.setStage(m_doc.stage);
  if(m_stageListener)
    m_stageListener();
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

void Session::setLook(const scene::Look& look) {
  m_doc.stage.look = look;
  m_display.setStage(m_doc.stage);
}

void Session::setSurroundings(const scene::Surroundings& surroundings) {
  takeSurroundings(surroundings);
  m_display.setStage(m_doc.stage);
}

void Session::takeSurroundings(const scene::Surroundings& wanted) {
  scene::Surroundings       taken = wanted;
  const scene::Environment& was   = m_doc.stage.surroundings.environment;
  if(const std::filesystem::path& image = wanted.environment.image; !image.empty() && image != m_imageDrawn) {
    taken.environment.source = was.source;  // until the display has it
    taken.environment.image  = was.image;
    loadImage(image, wanted.environment.source == scene::Environment::Source::Image);
  }
  m_doc.stage.surroundings = taken;
}

void Session::loadImage(const std::filesystem::path& path, bool use) {
  m_info.loadingName = path.filename().string();
  ++m_importsUnderWay;
  updateLoading();
  m_loader.post([this, path, use] {
    const auto             started = std::chrono::steady_clock::now();
    io::DecodedEnvironment decoded = io::readEnvironmentImage(path);
    LOGI("Session: %s read in %.0f ms\n", path.filename().string().c_str(), msSince(started));
    if(!decoded.ok()) {
      m_toUi([this, path, use, error = std::move(decoded.error)] { imageDrawn(path, use, error); });
      return;
    }
    auto image = std::make_shared<const scene::EnvironmentImage>(std::move(decoded.image));
    m_toUi([this, path, use, image] {
      m_display.setEnvironmentImage(image, [this, path, use](std::string error) {
        m_toUi([this, path, use, error = std::move(error)] {
          imageDrawn(path, use, error.empty() ? error : std::format("{}: {}", path.filename().string(), error));
        });
      });
    });
  });
}

void Session::imageDrawn(const std::filesystem::path& path, bool use, const std::string& error) {
  --m_importsUnderWay;
  updateLoading();
  if(!error.empty()) {
    LOGW("Session: %s\n", error.c_str());
    m_errors.push_back(error);  // the environment stays as it was
    return;
  }
  m_imageDrawn             = path;
  scene::Environment& took = m_doc.stage.surroundings.environment;
  took.image               = path;
  if(use)
    took.source = scene::Environment::Source::Image;
  m_display.setStage(m_doc.stage);
  if(m_stageListener)
    m_stageListener();
}

void Session::setLens(const scene::Lens& lens) {
  scene::CameraView view = m_camera.view();
  view.lens              = lens;
  m_camera.setView(view);
  viewMoved();
}

void Session::viewMoved() {
  m_doc.stage.view = m_camera.view();
  m_display.setStage(m_doc.stage);
}

}  // namespace fv::session
