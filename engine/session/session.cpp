#include "engine/session/session.hpp"

#include "engine/daz/figure.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/scene_file.hpp"

#include <nvutils/logger.hpp>

#include <cctype>
#include <chrono>
#include <format>
#include <map>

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
  m_drawn          = bounds.empty() ? emptyStage() : bounds;  // a scene of nothing drawn frames as none
  if(!std::exchange(m_keepNextView, false))
    frameScene();
}

void Session::updateLoading() {
  m_info.loading = m_importsUnderWay > 0 || m_drawing != nullptr;
}

void Session::openSceneFile(const std::filesystem::path& path) {
  m_info.loadingName = path.filename().string();
  ++m_importsUnderWay;
  updateLoading();
  m_loader.post([this, path, daz = m_daz] {
    io::SceneFile file = io::readSceneFile(path);
    if(!file.ok()) {
      LOGW("Session: %s\n", file.error.c_str());
      m_toUi([this, error = std::move(file.error)]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));
        updateLoading();
      });
      return;
    }
    const std::string name = path.filename().string();
    for(const std::string& note : file.notes)
      LOGI("Session: %s: %s\n", name.c_str(), note.c_str());

    // its models, each file read once however many props show it; a hidden prop isn't read
    const auto                                                           started = std::chrono::steady_clock::now();
    std::map<std::filesystem::path, std::shared_ptr<const scene::Model>> models;
    std::vector<doc::Prop>                                               props;
    std::vector<std::string>                                             problems;
    size_t sets = 0;  // DAZ props whose nodes stand apart, which aren't placed yet
    for(const io::SceneProp& prop : file.props) {
      if(prop.kind == io::SceneProp::Kind::Daz && prop.shown) {
        if(prop.kindName != "figure" && prop.kindName != "character") {
          ++sets;
          continue;
        }
        if(!daz) {
          problems.push_back(std::format("{}: {} is a DAZ figure, and there is no DAZ content library to read it from",
                                         name, prop.name));
          continue;
        }
        daz::AssetRequest request{.asset = prop.asset, .presets = prop.presets};
        for(const io::SceneProp::Worn& worn : prop.worn)
          request.worn.push_back({.asset = worn.asset, .color = worn.color});
        // the file's kinds of motion are the DAZ channels', in the same order
        using Kind = io::SceneProp::PoseValue::Kind;
        static_assert(int(Kind::Rotation) == int(daz::Motion::Rotation) && int(Kind::Translation) == int(daz::Motion::Translation)
                      && int(Kind::Scale) == int(daz::Motion::Scale) && io::SceneProp::kGeneralScaleAxis == daz::kGeneralAxis);
        request.morphs = prop.morphs;
        for(const io::SceneProp::PoseValue& value : prop.pose)
          request.pose.push_back(
              {.bone = value.bone, .motion = daz::Motion(value.kind), .axis = value.axis, .value = value.value});
        auto loaded = daz::loadAsset(*daz, request);
        if(!loaded) {
          problems.push_back(std::format("{}: {}", name, loaded.error()));
          continue;
        }
        for(std::string& note : io::applyMaterialEdits(loaded->model, prop.materials))
          loaded->notes.push_back(std::move(note));
        for(const std::string& note : loaded->notes)
          LOGW("Session: %s: %s\n", prop.name.c_str(), note.c_str());
        props.push_back({.name    = prop.name,
                         .model   = std::make_shared<const scene::Model>(std::move(loaded->model)),
                         .toWorld = prop.toWorld,
                         .pose    = std::move(loaded->pose)});
        continue;
      }
      if(prop.kind != io::SceneProp::Kind::Model || !prop.shown)
        continue;
      if(prop.file.empty()) {
        problems.push_back(std::format("{}: its model {} isn't found", name, prop.name));
        continue;
      }
      std::shared_ptr<const scene::Model>& model = models[prop.file];
      if(!model) {
        io::ImportResult imported = io::importGltf(prop.file);
        if(!imported.ok()) {
          problems.push_back(std::format("{}: {}", name, imported.error));
          continue;
        }
        for(const std::string& note : imported.notes)
          LOGW("Session: %s: %s\n", prop.file.filename().string().c_str(), note.c_str());
        model = std::make_shared<const scene::Model>(std::move(imported.model));
      }
      // its own materials where the file edits them: a copy of the model the other props share
      std::shared_ptr<const scene::Model> shown = model;
      if(!prop.materials.empty()) {
        auto edited = std::make_shared<scene::Model>(*model);
        for(const std::string& note : io::applyMaterialEdits(*edited, prop.materials))
          LOGW("Session: %s: %s\n", prop.name.c_str(), note.c_str());
        shown = std::move(edited);
      }
      props.push_back({.name = prop.name, .source = prop.file, .model = std::move(shown), .toWorld = prop.toWorld});
    }
    if(sets > 0)
      LOGI("Session: %s: its %zu DAZ set(s) and vehicle(s) aren't loaded yet\n", name.c_str(), sets);
    const double importMs = msSince(started);
    m_toUi([this, file = std::move(file), props = std::move(props), problems = std::move(problems), importMs]() mutable {
      --m_importsUnderWay;
      for(std::string& problem : problems) {
        LOGW("Session: %s\n", problem.c_str());
        m_errors.push_back(std::move(problem));
      }
      takeSceneFile(file);
      // a file that lists props is the scene; one that lists none sets the stage alone
      if(!file.props.empty()) {
        auto scene = std::make_shared<doc::Scene>();
        for(doc::Prop& prop : props) {
          prop.id = m_nextPropId++;
          scene->props.push_back(std::move(prop));
        }
        m_info.importMs = importMs;
        setScene(std::move(scene));
      } else
        updateLoading();
    });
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

void Session::setContentLibrary(std::vector<std::filesystem::path> folders) {
  m_daz = folders.empty() ? nullptr : std::make_shared<daz::AssetStore>(daz::Library(std::move(folders)));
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
