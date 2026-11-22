#include "engine/session/session.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/figure.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/session/session_materials.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <expected>
#include <map>
#include <new>

namespace fv::session {

namespace {
// The empty stage the camera frames before there is a scene: a standing figure's height and room, in
// metres, on the floor
constexpr float kEmptyStageHeight    = 1.8f;
constexpr float kEmptyStageHalfWidth = 0.5f;
// What a glTF opened on its own is to a scene file
constexpr char kModelKind[] = "model";

// A library path as a scene file has it (io::SceneProp::asset): UTF-8, its folders split by '/'
std::string libraryPathOf(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}

using Clock = std::chrono::steady_clock;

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

double msSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Whether a scene file's prop is a DAZ asset the session loads with the file: shown (a figure, a
// character, a set, a vehicle)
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
  daz::AssetRequest request{.asset = prop.asset, .morphs = prop.morphs, .choices = prop.choices, .edits = prop.materials};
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

// the document's kinds of prop are the file's, in the same order
static_assert(int(doc::Prop::Kind::Model) == int(io::SceneProp::Kind::Model)
              && int(doc::Prop::Kind::Daz) == int(io::SceneProp::Kind::Daz)
              && int(doc::Prop::Kind::Camera) == int(io::SceneProp::Kind::Camera)
              && int(doc::Prop::Kind::Light) == int(io::SceneProp::Kind::Light)
              && int(doc::Prop::Kind::Group) == int(io::SceneProp::Kind::Group));

// What reading a prop's model brought: it, its pose and its materials as the file has them, or why it
// couldn't be read
struct Read {
  std::shared_ptr<const scene::Model>       model;
  scene::NodePose                           pose;
  std::shared_ptr<const doc::PropMaterials> materials;
  std::shared_ptr<daz::MaterialSource>      source;  // what a DAZ asset's materials are made from
  std::string                               problem;
};

// A DAZ asset loaded for `prop` of the scene file `fileName`, the file's presets and material edits on
// it and its notes logged
Read takeAsset(std::expected<daz::LoadedAsset, std::string>& loaded, const io::SceneProp& prop, const std::string& fileName) {
  if(!loaded)
    return {.problem = std::format("{}: {}", fileName, loaded.error())};
  auto                                      model     = std::make_shared<const scene::Model>(std::move(loaded->model));
  std::shared_ptr<const doc::PropMaterials> materials = detail::fileMaterials(*model, prop, loaded->notes);
  for(const std::string& note : loaded->notes)
    LOGW("Session: %s: %s\n", prop.name.c_str(), note.c_str());
  const daz::LoadedAsset::Steps& steps = loaded->steps;
  LOGI(
      "Session: %s: read in %.0f ms, subdivided and its hair drawn in %.0f ms, shaped and fitted in %.0f ms; its images "
      "decoded beside them in %.0f ms, %.0f ms longer\n",
      prop.name.c_str(), steps.read, steps.drawn, steps.shaped, steps.images, steps.waited);
  return {.model     = std::move(model),
          .pose      = std::move(loaded->pose),
          .materials = std::move(materials),
          .source    = std::move(loaded->materials)};
}

// A model file's materials as `prop` of a scene file has them, what it edits that isn't there logged
std::shared_ptr<const doc::PropMaterials> modelMaterials(const scene::Model& model, const io::SceneProp& prop) {
  std::vector<std::string>                  notes;
  std::shared_ptr<const doc::PropMaterials> materials = detail::fileMaterials(model, prop, notes);
  for(const std::string& note : notes)
    LOGW("Session: %s: %s\n", prop.name.c_str(), note.c_str());
  return materials;
}
}  // namespace

/// A prop a scene file lists that wasn't read when it was opened (it was hidden): what reads it
struct Session::Unread {
  io::SceneProp prop;
  int           subdivision = 0;  ///< the file's
  std::string   fileName;         ///< the scene file's, for what goes wrong
};

Session::Session(Display& display, ToUi toUi)
    : m_display(display)
    , m_toUi(std::move(toUi))
    , m_drawn(emptyStage()) {
  m_saved = m_doc.scene;
  m_sent  = m_doc.scene;  // nothing in it: what the display draws before it is sent a scene
  // what the loader reads yields to the frames and the UI, as its imports' helpers do: it takes a
  // share of their work (parallelFor's calling thread)
  m_loader.post([] { core::lowerThisThreadsPriority(); });
  m_imageLoader.post([] { core::lowerThisThreadsPriority(); });
  m_restyler.post([] { core::lowerThisThreadsPriority(); });
  frameScene();
}

Session::~Session() {
  stop();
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
  leaveDocumentLoads();
  m_info.loadingName = path.filename().string();
  ++m_importsUnderWay;
  updateLoading();
  postLoad(path.filename().string(), [this, path](std::stop_token stop) {
    const auto       started  = Clock::now();
    io::ImportResult imported = io::importGltf(path, stop);
    core::throwIfStopped(stop);
    const double importMs = msSince(started);
    if(!imported.ok()) {
      LOGW("Session: %s\n", imported.error.c_str());
      toUiUnlessStopped(stop, [this, error = std::move(imported.error)]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));  // the document, and the scene drawn, stay as they were
        updateLoading();
      });
      return;
    }
    for(const std::string& note : imported.notes)
      LOGW("Session: %s: %s\n", path.filename().string().c_str(), note.c_str());
    auto model = std::make_shared<const scene::Model>(std::move(imported.model));
    toUiUnlessStopped(stop, [this, path, model, importMs] {
      --m_importsUnderWay;
      m_info.importMs = importMs;
      // the document's one prop, in place of what it held
      auto scene = std::make_shared<doc::Scene>();
      scene->props.push_back(
          {.id = m_nextPropId++, .kind = doc::Prop::Kind::Model, .kindName = kModelKind, .name = model->name, .source = path, .model = model});
      takeOpened(std::move(scene), {.opened = path});
    });
  });
}

void Session::leaveDocumentLoads() {
  m_loads.request_stop();
  m_loads = std::stop_source();
}

void Session::toUiUnlessStopped(std::stop_token stop, std::function<void()> then) {
  m_toUi([this, stop = std::move(stop), then = std::move(then)] {
    if(!stop.stop_requested()) {
      then();
      return;
    }
    --m_importsUnderWay;  // its document was left after it ended: what it made goes with it
    updateLoading();
  });
}

void Session::postLoad(std::string what, std::function<void(std::stop_token)> job) {
  m_loader.post([this, what = std::move(what), job = std::move(job), stop = m_loads.get_token()] {
    std::string failed;
    try {
      job(stop);
      return;
    } catch(const core::Cancelled&) {
      LOGI("Session: %s: stopped\n", what.c_str());
    } catch(const std::bad_alloc&) {
      failed = std::format("{}: there isn't the memory to read it", what);
    } catch(const std::exception& e) {
      failed = std::format("{}: {}", what, e.what());
    }
    if(!failed.empty())
      LOGW("Session: %s\n", failed.c_str());
    m_toUi([this, failed = std::move(failed)]() mutable {
      --m_importsUnderWay;
      if(!failed.empty())
        m_errors.push_back(std::move(failed));
      updateLoading();
    });
  });
}

void Session::takeOpened(std::shared_ptr<const doc::Scene> scene, File file) {
  m_doc.scene = std::move(scene);
  m_saved     = m_doc.scene;
  m_history.clear();
  // the document before is gone: its restyles stop, and what its figures' materials were made from goes
  m_restyleStop.request_stop();
  m_restyleStop = std::stop_source();
  pruneMaterialSources();
  m_file         = std::move(file);
  m_stageEdited  = false;
  m_frameOnDraw  = !std::exchange(m_keepNextView, false);  // a scene file's view holds
  m_versionSince = Clock::now();
  select(0, std::nullopt);  // a new document: nothing in it is chosen yet
  drawScene();
  documentChanged();
}

void Session::edit(std::shared_ptr<const doc::Scene> scene, std::string label, std::string kind) {
  m_history.record(m_doc.scene, std::move(label), std::move(kind));
  setScene(std::move(scene));
}

void Session::setScene(std::shared_ptr<const doc::Scene> scene) {
  m_doc.scene    = std::move(scene);
  m_versionSince = Clock::now();
  drawScene();
  documentChanged();
}

bool Session::hasProp(uint32_t prop) const {
  return prop != 0 && std::ranges::any_of(m_doc.scene->props, [prop](const doc::Prop& p) { return p.id == prop; });
}

void Session::setSelected(uint32_t prop) {
  select(hasProp(prop) ? prop : 0, std::nullopt);
}

void Session::pickAt(glm::vec2 at) {
  m_display.pick(at, [this](Display::Pick pick) {
    m_toUi([this, pick] {
      // a prop of the document's, or nothing: the background, the ground, or a prop gone since
      const bool met = pick.hit && hasProp(pick.prop);
      ++m_picks;
      const bool again = (met ? pick.prop : 0) == m_selected && (met ? std::optional(pick.part) : std::nullopt) == m_selectedPart;
      select(met ? pick.prop : 0, met ? std::optional(pick.node) : std::nullopt, met ? std::optional(pick.part) : std::nullopt);
      if(again)
        documentChanged();  // what was selected, met again: what shows it looks again
    });
  });
}

void Session::select(uint32_t prop, std::optional<uint32_t> node, std::optional<uint32_t> part) {
  if(prop == m_selected && node == m_selectedNode && part == m_selectedPart)
    return;
  const bool outlined = prop != m_selected;
  m_selected          = prop;
  m_selectedNode      = node;
  m_selectedPart      = part;
  if(outlined)
    m_display.setSelection(prop);
  if(m_selectionListener)
    m_selectionListener();
  documentChanged();  // the Scene tab shows the selection too
}

void Session::drawScene() {
  readUnread();
  if(!m_drawing && m_doc.scene != m_sent)
    startDraw();
  updateLoading();
}

void Session::startDraw() {
  std::shared_ptr<const doc::Scene> version = m_doc.scene;
  m_drawing                                 = version;
  m_loader.post([this, version, since = m_versionSince] {
    // the version is never changed: it reads here as the UI thread made it
    const auto started   = Clock::now();
    auto       flattened = std::make_shared<scene::RenderScene>();
    for(const doc::Prop& prop : version->props)
      if(prop.model && doc::drawn(*version, prop))
        scene::flatten(*prop.model, prop.pose, doc::toWorld(*version, prop), *flattened,
                       {.settleStrands = prop.settleHair, .prop = prop.id, .materials = doc::drawnMaterials(prop)});
    const scene::Bounds bounds    = flattened->bounds();  // a pass over every vertex placed: here, too
    const double        flattenMs = msSince(started);
    m_toUi([this, version, flattened, bounds, flattenMs, since] {
      if(version != m_doc.scene) {
        // the document has moved on: its newest version goes in place of this one
        m_drawing.reset();
        drawScene();
        return;
      }
      m_sent = version;
      m_display.setScene(flattened, bounds, [this, version, bounds, flattenMs, since](Display::Built built) {
        m_toUi([this, version, built = std::move(built), bounds, flattenMs, since] {
          sceneDrawn(version, bounds, flattenMs, since, built);
        });
      });
    });
  });
}

void Session::sceneDrawn(const std::shared_ptr<const doc::Scene>& version,
                         const scene::Bounds&                     bounds,
                         double                                   flattenMs,
                         Clock::time_point                        since,
                         const Display::Built&                    built) {
  m_drawing.reset();
  std::vector<const doc::Prop*> shown;  // what draws something
  for(const doc::Prop& prop : version->props)
    if(prop.model && doc::drawn(*version, prop))
      shown.push_back(&prop);
  const std::string name = shown.empty()     ? std::string() :
                           shown.size() == 1 ? shown[0]->name :
                                               std::format("{} and {} more", shown[0]->name, shown.size() - 1);
  if(!built.error.empty()) {
    LOGW("Session: %s: %s\n", name.c_str(), built.error.c_str());
    m_errors.push_back(name + ": " + built.error);  // the scene drawn, and its name, stay
    drawScene();                                    // a version made since may fare better
    return;
  }
  const double drawnMs = msSince(since);
  LOGI(
      "Session: %s: %llu triangles in %u parts, %u BLASes, %u instances, %u textures (%.0f MB), %u lights, %u emitting "
      "triangles, %u settling strands; imported in %.0f ms, posed in %.0f ms, built in %.0f ms; drawn %.0f ms after its "
      "version was made\n",
      name.c_str(), static_cast<unsigned long long>(built.triangles), built.parts, built.blases, built.instances,
      built.textures, double(built.textureBytes) / 1e6, built.lights, built.emitters, built.settling, m_info.importMs,
      flattenMs, built.buildMs, drawnMs);
  m_info.name      = name;
  m_info.triangles = built.triangles;
  m_info.parts     = built.parts;
  m_info.blases    = built.blases;
  m_info.instances = built.instances;
  m_info.flattenMs = flattenMs;
  m_info.buildMs   = built.buildMs;
  m_info.drawnMs   = drawnMs;
  m_drawn          = bounds.empty() ? emptyStage() : bounds;  // a scene of nothing drawn frames as none
  // an opened scene is framed once it is drawn, not a version from before it, nor each edit after
  if(version == m_doc.scene && std::exchange(m_frameOnDraw, false))
    frameScene();
  drawScene();  // the newest version, if one has come since
}

void Session::readUnread() {
  const doc::Scene& scene = *m_doc.scene;
  for(const doc::Prop& prop : scene.props) {
    if(prop.model || m_reading.contains(prop.id) || !doc::drawn(scene, prop))
      continue;
    const auto found = m_unread.find(prop.id);
    if(found == m_unread.end())
      continue;
    m_reading.insert(prop.id);
    m_info.loadingName = prop.name;
    ++m_importsUnderWay;
    postLoad(prop.name, [this, id = prop.id, unread = found->second, daz = m_daz](std::stop_token stop) {
      const io::SceneProp& prop = unread->prop;
      Read                 read;
      if(prop.kind == io::SceneProp::Kind::Daz) {
        if(!daz)
          read.problem = std::format("{}: {} is a DAZ asset, and there is no DAZ content library to read it from",
                                     unread->fileName, prop.name);
        else {
          std::expected<daz::LoadedAsset, std::string> loaded =
              daz::loadAsset(*daz, requestOf(prop), {.subdivision = unread->subdivision, .stop = stop});
          read = takeAsset(loaded, prop, unread->fileName);
        }
      } else if(prop.file.empty())
        read.problem = std::format("{}: its model {} isn't found", unread->fileName, prop.name);
      else if(io::ImportResult imported = io::importGltf(prop.file, stop); !imported.ok())
        read.problem = std::format("{}: {}", unread->fileName, imported.error);
      else {
        for(const std::string& note : imported.notes)
          LOGW("Session: %s: %s\n", prop.file.filename().string().c_str(), note.c_str());
        read.model     = std::make_shared<const scene::Model>(std::move(imported.model));
        read.materials = modelMaterials(*read.model, prop);
      }
      core::throwIfStopped(stop);
      toUiUnlessStopped(stop, [this, id, read = std::move(read)]() mutable {
        --m_importsUnderWay;
        m_reading.erase(id);
        m_unread.erase(id);  // read, or not readable: either way not read again
        if(!read.problem.empty()) {
          LOGW("Session: %s\n", read.problem.c_str());
          m_errors.push_back(std::move(read.problem));
          updateLoading();
          return;
        }
        if(read.source)
          keepMaterialSource(id, read.model, std::move(read.source));
        takeModel(id, std::move(read.model), std::move(read.pose), std::move(read.materials));
      });
    });
  }
}

void Session::takeModel(uint32_t                                  id,
                        std::shared_ptr<const scene::Model>       model,
                        scene::NodePose                           pose,
                        std::shared_ptr<const doc::PropMaterials> materials) {
  // each version once, so the versions that were one (the saved one and a step back) stay one
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> patched;
  const auto patch = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version)
      return version;
    const auto [at, added] = patched.try_emplace(version.get(), version);
    if(!added)
      return at->second;
    if(const doc::Prop* prop = version->find(id); prop && !prop->model) {
      doc::Prop with = *prop;
      with.model     = model;
      with.pose      = pose;
      with.materials = materials;
      at->second     = doc::withProp(*version, with);
    }
    return at->second;
  };
  const std::shared_ptr<const doc::Scene> current = patch(m_doc.scene);
  m_saved                                         = patch(m_saved);
  m_history.patch(patch);
  if(current == m_doc.scene)
    return;  // a document opened since has no such prop
  m_doc.scene    = current;
  m_versionSince = Clock::now();
  drawScene();
  documentChanged();
}

void Session::updateLoading() {
  m_info.loading = m_importsUnderWay > 0 || m_drawing != nullptr;
}

void Session::documentChanged() {
  if(m_selected != 0 && !hasProp(m_selected))
    select(0, std::nullopt);  // its prop is gone (an undo); select tells the listener
  else if(m_documentListener)
    m_documentListener();
}

void Session::openSceneFile(const std::filesystem::path& path) {
  leaveDocumentLoads();
  m_info.loadingName = path.filename().string();
  ++m_importsUnderWay;
  updateLoading();
  postLoad(path.filename().string(), [this, path, daz = m_daz](std::stop_token stop) {
    io::SceneFile file = io::readSceneFile(path);
    if(!file.ok()) {
      LOGW("Session: %s\n", file.error.c_str());
      toUiUnlessStopped(stop, [this, error = std::move(file.error)]() mutable {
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
    // its model files, each once however many props show it; a hidden prop isn't read until it is shown
    const auto                         started = Clock::now();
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
        loadedAssets[k] = daz::loadAsset(*daz, requestOf(file.props[assets[k]]), {.subdivision = file.subdivision, .stop = stop});
      else
        importedFiles[k - assets.size()] = io::importGltf(files[k - assets.size()], stop);
    });
    core::throwIfStopped(stop);

    // every prop it lists, as it lists it: what it draws with it where it was read
    std::map<std::filesystem::path, std::shared_ptr<const scene::Model>> models;
    std::vector<doc::Prop>                                               props;
    std::vector<std::shared_ptr<const Unread>>                           unread(file.props.size());  // the hidden ones
    std::vector<std::shared_ptr<daz::MaterialSource>> sources(file.props.size());  // what the DAZ assets' materials are made from
    std::vector<std::string> problems;
    size_t                   nextAsset = 0;
    for(size_t i = 0; i < file.props.size(); ++i) {
      const io::SceneProp& prop = file.props[i];
      doc::Prop&           out  = props.emplace_back(doc::Prop{.kind       = doc::Prop::Kind(prop.kind),
                                                               .kindName   = prop.kindName,
                                                               .name       = prop.name,
                                                               .source     = prop.file,
                                                               .placement  = prop.transform,
                                                               .shown      = prop.visible,
                                                               .settleHair = prop.dforce,
                                                               .fileId     = prop.id});
      const bool           read = prop.kind == io::SceneProp::Kind::Daz || prop.kind == io::SceneProp::Kind::Model;
      if(read && !prop.shown) {
        unread[i] = std::make_shared<const Unread>(Unread{.prop = prop, .subdivision = file.subdivision, .fileName = name});
        continue;
      }
      if(prop.kind == io::SceneProp::Kind::Light && prop.light)
        out.model = lightModel(prop.name, *prop.light);
      else if(prop.kind == io::SceneProp::Kind::Daz) {
        if(!daz) {
          problems.push_back(std::format("{}: {} is a DAZ asset, and there is no DAZ content library to read it from",
                                         name, prop.name));
          continue;
        }
        Read loaded = takeAsset(loadedAssets[nextAsset++], prop, name);
        if(!loaded.problem.empty())
          problems.push_back(std::move(loaded.problem));
        out.model     = std::move(loaded.model);
        out.pose      = std::move(loaded.pose);
        out.materials = std::move(loaded.materials);
        sources[i]    = std::move(loaded.source);
      } else if(prop.kind == io::SceneProp::Kind::Model) {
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
        out.model     = model;  // shared by the props of its file, each with its own edits
        out.materials = modelMaterials(*model, prop);
      }
    }
    const double importMs = msSince(started);
    toUiUnlessStopped(stop, [this, path, file = std::move(file), props = std::move(props), unread = std::move(unread),
                             sources = std::move(sources), problems = std::move(problems), importMs]() mutable {
      --m_importsUnderWay;
      for(std::string& problem : problems) {
        LOGW("Session: %s\n", problem.c_str());
        m_errors.push_back(std::move(problem));
      }
      File opened{.path = path, .opened = path, .json = file.json};
      takeSceneFile(file, opened);
      // a file that lists props is the document; one that lists none sets the stage alone
      if(file.props.empty()) {
        stageEdited();
        updateLoading();
        return;
      }
      // its ids, and its parents by them: a parent named twice is the first of the name (readProps')
      std::map<std::string, uint32_t> byFileId;
      for(doc::Prop& prop : props) {
        prop.id = m_nextPropId++;
        byFileId.emplace(prop.fileId, prop.id);
      }
      m_unread.clear();
      auto scene = std::make_shared<doc::Scene>();
      for(size_t i = 0; i < props.size(); ++i) {
        doc::Prop& prop = props[i];
        if(const auto parent = byFileId.find(file.props[i].parent);
           !file.props[i].parent.empty() && parent != byFileId.end() && parent->second != prop.id)
          prop.parent = parent->second;
        if(unread[i])
          m_unread.emplace(prop.id, std::move(unread[i]));
        if(sources[i] && prop.model)
          keepMaterialSource(prop.id, prop.model, std::move(sources[i]));
        scene->props.push_back(std::move(prop));
      }
      m_info.importMs = importMs;
      takeOpened(std::move(scene), std::move(opened));
    });
  });
}

void Session::addDazAsset(const std::string& file, const std::string& kindName) {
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
  postLoad(name, [this, file, kindName, name, keepView, daz = m_daz](std::stop_token stop) {
    const auto started = Clock::now();
    auto       loaded  = daz::loadAsset(*daz, {.asset = file}, {.subdivision = kAddedSubdivision, .stop = stop});
    core::throwIfStopped(stop);
    const auto importMs = msSince(started);
    if(!loaded) {
      LOGW("Session: %s\n", loaded.error().c_str());
      toUiUnlessStopped(stop, [this, error = std::format("{}: {}", name, loaded.error())]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));  // the scene stays as it was
        updateLoading();
      });
      return;
    }
    for(const std::string& note : loaded->notes)
      LOGW("Session: %s: %s\n", name.c_str(), note.c_str());
    auto model = std::make_shared<const scene::Model>(std::move(loaded->model));
    toUiUnlessStopped(stop, [this, file, kindName, name, model, pose = std::move(loaded->pose),
                             source = std::move(loaded->materials), importMs, keepView]() mutable {
      --m_importsUnderWay;
      m_info.importMs = importMs;
      // added to a scene, the view stays; to none, it is framed once drawn
      if(!keepView && m_doc.scene->props.empty())
        m_frameOnDraw = true;
      // a new version, an undo step: what was there, shared, and the asset after it, saved by its
      // library path as a scene file's DAZ prop is
      auto           scene = std::make_shared<doc::Scene>(*m_doc.scene);
      const uint32_t id    = m_nextPropId++;
      if(source)
        keepMaterialSource(id, model, std::move(source));
      scene->props.push_back({.id       = id,
                              .kind     = doc::Prop::Kind::Daz,
                              .kindName = kindName,
                              .name     = name,
                              .source   = std::filesystem::path(std::u8string(file.begin(), file.end())),
                              .model    = std::move(model),
                              .pose     = std::move(pose)});
      edit(std::move(scene), std::format("Add {}", name));
    });
  });
}

void Session::takeSceneFile(const io::SceneFile& read, File& file) {
  // what it doesn't give of the look and the lighting stays as it was
  read.look.applyTo(m_doc.stage.look);
  scene::Surroundings surroundings = m_doc.stage.surroundings;
  read.surroundings.applyTo(surroundings);
  takeSurroundings(surroundings);
  if(read.view) {
    m_camera.setView(*read.view);
    m_doc.stage.view = m_camera.view();  // as the camera stands it: upright
    m_keepNextView   = true;             // a scene opened after it keeps this view
    m_fitPending     = false;
    file.view        = m_doc.stage.view;
  }
  file.look         = m_doc.stage.look;
  file.surroundings = surroundings;  // as it asks for them: its environment image too, while it loads
  m_display.setStage(m_doc.stage);
  if(m_stageListener)
    m_stageListener();
  if(read.view && m_viewListener)
    m_viewListener();
}

std::string Session::documentName() const {
  return m_file.opened.filename().string();
}

bool Session::modified() const {
  return !m_doc.scene->props.empty() && (m_doc.scene != m_saved || m_stageEdited);
}

std::string Session::save(const std::filesystem::path& path) {
  io::SceneSave save{.original        = m_file.json,
                     .stage           = m_doc.stage,
                     .wasLook         = m_file.look,
                     .wasSurroundings = m_file.surroundings,
                     .wasView         = m_file.view};
  // while an environment image is on its way, the light asked for is what was asked last
  if(!m_imageLoading.empty()) {
    scene::Environment& environment = save.stage.surroundings.environment;
    environment.image               = m_environmentWanted.image;
    environment.source              = m_environmentWanted.source;
  }
  // each prop by its id in the file; one no file has yet takes one of its own the others haven't
  const std::vector<doc::Prop>&   props = m_doc.scene->props;
  std::set<std::string>           taken;
  std::map<uint32_t, std::string> fileIds;
  for(const doc::Prop& prop : props)
    if(!prop.fileId.empty())
      taken.insert(prop.fileId);
  for(const doc::Prop& prop : props) {
    std::string id = prop.fileId;
    for(uint32_t n = prop.id; id.empty() || (prop.fileId.empty() && taken.contains(id)); ++n)
      id = std::format("p:{}", n);
    taken.insert(id);
    fileIds[prop.id] = id;
  }
  for(const doc::Prop& prop : props) {
    const auto parent = fileIds.find(prop.parent);
    save.props.push_back({.id        = fileIds[prop.id],
                          .parent    = parent == fileIds.end() ? std::string() : parent->second,
                          .kind      = io::SceneProp::Kind(prop.kind),
                          .kindName  = prop.kindName,
                          .name      = prop.name,
                          .visible   = prop.shown,
                          .transform = prop.placement,
                          .file      = prop.kind == doc::Prop::Kind::Daz ? std::filesystem::path() : prop.source,
                          .asset     = prop.kind == doc::Prop::Kind::Daz ? libraryPathOf(prop.source) : std::string()});
    detail::saveMaterials(prop, save.props.back());
  }

  std::expected<std::shared_ptr<const io::SceneJson>, std::string> written = io::writeSceneFile(path, save);
  if(!written) {
    LOGW("Session: %s\n", written.error().c_str());
    return written.error();
  }
  LOGI("Session: saved %s\n", path.filename().string().c_str());
  m_file        = {.path         = path,
                   .opened       = path,
                   .json         = *written,
                   .look         = save.stage.look,
                   .surroundings = save.stage.surroundings,
                   .view         = save.stage.view};
  m_saved       = m_doc.scene;
  m_stageEdited = false;
  documentChanged();
  return {};
}

void Session::setShown(uint32_t id, bool shown) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->shown == shown)
    return;
  doc::Prop changed = *prop;
  changed.shown     = shown;
  edit(doc::withProp(*m_doc.scene, changed), std::format("{} {}", shown ? "Show" : "Hide", changed.name));
}

void Session::setPlacement(uint32_t id, const scene::Transform& placement) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->placement == placement)
    return;
  doc::Prop changed = *prop;
  changed.placement = placement;
  edit(doc::withProp(*m_doc.scene, changed), std::format("Place {}", changed.name), std::format("place {}", id));
}

void Session::undo() {
  if(std::shared_ptr<const doc::Scene> before = m_history.undo(m_doc.scene))
    setScene(std::move(before));
}

void Session::redo() {
  if(std::shared_ptr<const doc::Scene> after = m_history.redo(m_doc.scene))
    setScene(std::move(after));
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

void Session::setView(const scene::CameraView& view) {
  m_camera.setView(view);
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
  stageEdited();
}

void Session::setSurroundings(const scene::Surroundings& surroundings) {
  takeSurroundings(surroundings);
  m_display.setStage(m_doc.stage);
  stageEdited();
}

void Session::stageEdited() {
  if(!std::exchange(m_stageEdited, true))
    documentChanged();
}

void Session::takeSurroundings(const scene::Surroundings& wanted) {
  scene::Surroundings       taken = wanted;
  const scene::Environment& was   = m_doc.stage.surroundings.environment;
  m_environmentWanted             = wanted.environment;
  if(const std::filesystem::path& image = wanted.environment.image; !image.empty() && image != m_imageDrawn) {
    // until the display has it, the image drawn stays, and lighting by an image with it; another
    // source asked for meanwhile is taken at once
    taken.environment.image = was.image;
    if(wanted.environment.source == scene::Environment::Source::Image)
      taken.environment.source = was.source;
    if(image != m_imageLoading)
      loadImage(image);
  }
  m_doc.stage.surroundings = taken;
}

void Session::loadImage(const std::filesystem::path& path) {
  m_info.loadingName = path.filename().string();
  m_imageLoading     = path;
  ++m_importsUnderWay;
  updateLoading();
  m_imageLoader.post([this, path] {
    const auto             started = Clock::now();
    io::DecodedEnvironment decoded = io::readEnvironmentImage(path);
    LOGI("Session: %s read in %.0f ms\n", path.filename().string().c_str(), msSince(started));
    if(!decoded.ok()) {
      m_toUi([this, path, error = std::move(decoded.error)] { imageDrawn(path, error); });
      return;
    }
    auto image = std::make_shared<const scene::EnvironmentImage>(std::move(decoded.image));
    m_toUi([this, path, image] {
      m_display.setEnvironmentImage(image, [this, path](std::string error) {
        m_toUi([this, path, error = std::move(error)] {
          imageDrawn(path, error.empty() ? error : std::format("{}: {}", path.filename().string(), error));
        });
      });
    });
  });
}

void Session::imageDrawn(const std::filesystem::path& path, const std::string& error) {
  --m_importsUnderWay;
  if(path == m_imageLoading)
    m_imageLoading.clear();
  updateLoading();
  if(!error.empty()) {
    LOGW("Session: %s\n", error.c_str());
    m_errors.push_back(error);  // the environment stays as it was
    // and a file that asked for it keeps asking: a save doesn't write the environment over
    if(m_file.surroundings && m_file.surroundings->environment.image == path)
      m_file.surroundings->environment = m_doc.stage.surroundings.environment;
    return;
  }
  // the display lights with it now, whatever was asked since; it is the source only if, of what was
  // asked last, it is the image and an image the source (a studio picked while it loaded stays)
  m_imageDrawn             = path;
  scene::Environment& took = m_doc.stage.surroundings.environment;
  took.image               = path;
  if(m_environmentWanted.image == path && m_environmentWanted.source == scene::Environment::Source::Image)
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
  stageEdited();
}

void Session::viewMoved() {
  m_doc.stage.view = m_camera.view();
  m_display.setStage(m_doc.stage);
  if(m_viewListener)
    m_viewListener();
}

}  // namespace fv::session
