#include "engine/session/session.hpp"

#include "engine/core/parallel.hpp"
#include "engine/daz/figure.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/scene_file.hpp"

#include <nvutils/logger.hpp>

#include <cctype>
#include <chrono>
#include <format>
#include <expected>
#include <map>

namespace fv::session {

namespace {
// The empty stage the camera frames before there is a scene: a standing figure's height and room, in
// metres, on the floor
constexpr float kEmptyStageHeight    = 1.8f;
constexpr float kEmptyStageHalfWidth = 0.5f;
// How many times an added DAZ asset's SubD geometry (a figure, most clothes) is subdivided: once, as
// DAZ Studio draws a figure in its viewport; smooth at a whole figure's distance, with a quarter of the
// triangles of twice. A scene file says its own (io::SceneFile::subdivision).
constexpr int kAddedSubdivision = 1;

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

// Whether a scene file's prop is a DAZ asset the session loads: shown (a figure, a character, a set,
// a vehicle)
bool isDazAsset(const io::SceneProp& prop) {
  return prop.kind == io::SceneProp::Kind::Daz && prop.shown;
}

// A light prop's model: one node, its light at it
std::shared_ptr<const scene::Model> lightModel(const std::string& name, const scene::Light& light) {
  auto model    = std::make_shared<scene::Model>();
  model->name   = name;
  model->nodes  = {{.name = name}};
  model->lights = {{.light = light, .node = 0}};
  return model;
}

// What the DAZ loader is asked for a scene file's DAZ asset: it, what it wears, its presets, its pose and its dials
daz::AssetRequest requestOf(const io::SceneProp& prop) {
  daz::AssetRequest request{.asset = prop.asset, .presets = prop.presets, .morphs = prop.morphs};
  for(const io::SceneProp::Worn& worn : prop.worn)
    request.worn.push_back({.asset = worn.asset, .color = worn.color});
  // the file's kinds of motion are the DAZ channels', in the same order
  using Kind = io::SceneProp::PoseValue::Kind;
  static_assert(int(Kind::Rotation) == int(daz::Motion::Rotation) && int(Kind::Translation) == int(daz::Motion::Translation)
                && int(Kind::Scale) == int(daz::Motion::Scale) && io::SceneProp::kGeneralScaleAxis == daz::kGeneralAxis);
  for(const io::SceneProp::PoseValue& value : prop.pose)
    request.pose.push_back({.bone = value.bone, .motion = daz::Motion(value.kind), .axis = value.axis, .value = value.value});
  return request;
}
}  // namespace

Session::Session(Display& display, ToUi toUi)
    : m_display(display)
    , m_toUi(std::move(toUi))
    , m_drawn(emptyStage()) {
  // what the loader reads yields to the frames and the UI, as its imports' helpers do: it takes a
  // share of their work (parallelFor's calling thread)
  m_loader.post([] { core::lowerThisThreadsPriority(); });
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
      scene::flatten(*prop.model, prop.pose, prop.toWorld, *flattened, {.settleStrands = prop.settleHair});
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
      "Session: %s: %llu triangles in %u parts, %u BLASes, %u instances, %u textures (%.0f MB), %u lights, %u emitting "
      "triangles, %u settling strands; imported in %.0f ms, posed in %.0f ms, built in %.0f ms\n",
      name.c_str(), static_cast<unsigned long long>(built.triangles), built.parts, built.blases, built.instances, built.textures,
      double(built.textureBytes) / 1e6, built.lights, built.emitters, built.settling, m_info.importMs, flattenMs, built.buildMs);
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

    // what its props show, read side by side, as many at once as an import has threads (each with
    // helpers of its own): its DAZ assets (the files two of them read are read once, by the store), and
    // its model files, each once however many props show it; a hidden prop isn't read
    const auto                         started = std::chrono::steady_clock::now();
    std::vector<size_t>                assets;  // the DAZ props, by index
    std::vector<std::filesystem::path> files;   // the model files
    for(size_t i = 0; i < file.props.size(); ++i) {
      const io::SceneProp& prop = file.props[i];
      if(isDazAsset(prop)) {
        if(daz)
          assets.push_back(i);
      } else if(prop.kind == io::SceneProp::Kind::Model && prop.shown && !prop.file.empty()
                && !std::ranges::contains(files, prop.file))
        files.push_back(prop.file);
    }
    std::vector<std::expected<daz::LoadedAsset, std::string>> loadedAssets(assets.size());
    std::vector<io::ImportResult>                             importedFiles(files.size());
    core::parallelFor(assets.size() + files.size(), core::backgroundThreads(), [&](size_t k) {
      if(k < assets.size())
        loadedAssets[k] = daz::loadAsset(*daz, requestOf(file.props[assets[k]]), {.subdivision = file.subdivision});
      else
        importedFiles[k - assets.size()] = io::importGltf(files[k - assets.size()]);
    });

    std::map<std::filesystem::path, std::shared_ptr<const scene::Model>> models;
    std::vector<doc::Prop>                                               props;
    std::vector<std::string>                                             problems;
    size_t                                                               nextAsset = 0;
    for(size_t i = 0; i < file.props.size(); ++i) {
      const io::SceneProp& prop = file.props[i];
      if(isDazAsset(prop)) {
        if(!daz) {
          problems.push_back(std::format("{}: {} is a DAZ asset, and there is no DAZ content library to read it from",
                                         name, prop.name));
          continue;
        }
        std::expected<daz::LoadedAsset, std::string>& loaded = loadedAssets[nextAsset++];
        if(!loaded) {
          problems.push_back(std::format("{}: {}", name, loaded.error()));
          continue;
        }
        for(std::string& note : io::applyMaterialEdits(loaded->model, prop.materials))
          loaded->notes.push_back(std::move(note));
        for(const std::string& note : loaded->notes)
          LOGW("Session: %s: %s\n", prop.name.c_str(), note.c_str());
        const daz::LoadedAsset::Steps& steps = loaded->steps;
        LOGI(
            "Session: %s: read in %.0f ms, subdivided and its hair drawn in %.0f ms, shaped and fitted in %.0f ms; its images "
            "decoded beside them in %.0f ms, %.0f ms longer\n",
            prop.name.c_str(), steps.read, steps.drawn, steps.shaped, steps.images, steps.waited);
        props.push_back({.name       = prop.name,
                         .model      = std::make_shared<const scene::Model>(std::move(loaded->model)),
                         .toWorld    = prop.toWorld,
                         .pose       = std::move(loaded->pose),
                         .settleHair = prop.dforce});
        continue;
      }
      if(prop.kind == io::SceneProp::Kind::Light && prop.shown && prop.light) {
        props.push_back({.name = prop.name, .model = lightModel(prop.name, *prop.light), .toWorld = prop.toWorld});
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
        io::ImportResult& imported = importedFiles[size_t(std::ranges::find(files, prop.file) - files.begin())];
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

void Session::addDazAsset(const std::string& file) {
  // its file's name without the folders and the extension (UTF-8, as the path is)
  const std::string_view base = std::string_view(file).substr(file.rfind('/') + 1);
  const std::string      name(base.substr(0, base.rfind('.')));
  if(!m_daz) {
    m_errors.push_back(std::format("{}: there is no DAZ content library to read it from", name));
    return;
  }
  m_info.loadingName = name;
  ++m_importsUnderWay;
  updateLoading();
  // added to a scene, the view on it stays; to none, it is framed (two added at once to none, too)
  const bool keepView = !m_doc.scene->props.empty();
  m_loader.post([this, file, name, keepView, daz = m_daz] {
    const auto started  = std::chrono::steady_clock::now();
    auto       loaded   = daz::loadAsset(*daz, {.asset = file}, {.subdivision = kAddedSubdivision});
    const auto importMs = msSince(started);
    if(!loaded) {
      LOGW("Session: %s\n", loaded.error().c_str());
      m_toUi([this, error = std::format("{}: {}", name, loaded.error())]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));  // the scene stays as it was
        updateLoading();
      });
      return;
    }
    for(const std::string& note : loaded->notes)
      LOGW("Session: %s: %s\n", name.c_str(), note.c_str());
    auto model = std::make_shared<const scene::Model>(std::move(loaded->model));
    m_toUi([this, name, model, pose = std::move(loaded->pose), importMs, keepView]() mutable {
      --m_importsUnderWay;
      m_info.importMs = importMs;
      m_keepNextView  = m_keepNextView || keepView;
      // a new version: what was there, shared, and the asset after it
      auto scene = std::make_shared<doc::Scene>(*m_doc.scene);
      scene->props.push_back({.id = m_nextPropId++, .name = name, .model = std::move(model), .pose = std::move(pose)});
      setScene(std::move(scene));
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

void Session::setContentLibrary(std::vector<std::filesystem::path> folders, std::filesystem::path cacheFolder) {
  m_daz = folders.empty() ? nullptr : std::make_shared<daz::AssetStore>(daz::Library(std::move(folders)), std::move(cacheFolder));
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
