#include "engine/session/session.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/figure.hpp"
#include "engine/daz/pose.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/daz/shape_preset.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/scene_animation.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/session/pose_gizmo.hpp"
#include "engine/session/session_animation.hpp"
#include "engine/session/session_plants.hpp"
#include "engine/session/session_world.hpp"
#include "engine/session/session_draw.hpp"
#include "engine/session/session_materials.hpp"
#include "engine/session/session_props.hpp"
#include "engine/session/session_walk.hpp"
#include "engine/session/session_wardrobe.hpp"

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

// A figure's reshape longer than this, ms, is logged with its steps: it is more than a slider's drag
// can follow a frame at a time
constexpr double kSlowReshapeMs = 100.0;
// How many undo or redo steps from the document's version keep a figure's own reshaped model: an undo
// that near draws at once. Further back a version shares one model of the figure's and is reshaped when
// it is gone back to, as each step's own model can be tens of MB (its hair, its HD detail).
constexpr size_t kShapedSteps = 4;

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

// What the DAZ loader is asked for a scene file's DAZ asset: it, what it wears, its presets, its pose and its dials
daz::AssetRequest requestOf(const io::SceneProp& prop) {
  daz::AssetRequest request{.asset = prop.asset, .morphs = prop.morphs, .choices = prop.choices, .edits = prop.materials};
  // every item it wears, a hidden one too (hidden once it is on: the Material tab's "#n" keys count it,
  // as the old app's did), each under its key and number, in its colour
  for(const io::SceneProp::Worn& worn : prop.worn)
    request.worn.push_back(
        {.asset = worn.asset, .color = worn.color.value_or(std::string()), .key = worn.key, .label = worn.label, .id = worn.id});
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

// What reading a prop's model brought: it, its pose and its materials as the file has them (a DAZ
// figure's, what shapes it again and what it was shaped at; a DAZ asset's, what its materials are made
// from), or why it couldn't be read; and what the user should hear of it
struct Read {
  std::shared_ptr<const scene::Model>        model;
  scene::NodePose                            pose;
  std::shared_ptr<const doc::PropMaterials>  materials;
  std::shared_ptr<daz::MaterialSource>       source;  // what a DAZ asset's materials are made from
  std::shared_ptr<const daz::EditableFigure> figure;
  std::shared_ptr<const daz::Shape>          shape;
  std::vector<std::string>                   hiddenItems;  // what a figure wears that its file hides
  std::vector<doc::Unworn>                   unworn;       // and what it couldn't put on
  std::string                                problem;
  std::string                                notice;
};

// `prop` as a DAZ figure: what shapes it again, and its dials and pose as it was shaped at them; nothing
// for an asset with none
void takeFigure(doc::Prop& prop, std::shared_ptr<const daz::EditableFigure> figure, std::shared_ptr<const daz::Shape> shape) {
  if(!figure || !shape)
    return;
  prop.figure  = std::move(figure);
  prop.shaping = std::make_shared<const daz::ShapeValues>(shape->values);
  prop.shape   = std::move(shape);
}

// Whether `prop` is a DAZ figure whose model is behind its dials: they changed, and it isn't reshaped yet
bool behind(const doc::Prop& prop) {
  return prop.figure && prop.shaping && prop.model && (!prop.shape || !(prop.shape->values == *prop.shaping));
}

// Whether two versions draw the same: the same props drawing something, each drawing it (its model,
// pose and materials) where it stands in the world, as shown (a figure's new dials, its model not
// reshaped yet, draw nothing new; a material edited does). What draws nothing of its own (a camera, a
// group, one not read yet) counts only through what stands in it: a camera added or moved draws the same.
bool drawnAlike(const doc::Scene& a, const doc::Scene& b) {
  size_t i = 0, j = 0;
  for(;; ++i, ++j) {
    while(i < a.props.size() && !a.props[i].model)
      ++i;
    while(j < b.props.size() && !b.props[j].model)
      ++j;
    if(i == a.props.size() || j == b.props.size())
      return i == a.props.size() && j == b.props.size();
    const doc::Prop &p = a.props[i], &q = b.props[j];
    if(p.id != q.id || p.model != q.model || doc::drawn(a, p) != doc::drawn(b, q) || doc::toWorld(a, p) != doc::toWorld(b, q)
       || p.pose != q.pose || p.settleHair != q.settleHair || doc::drawnMaterials(p) != doc::drawnMaterials(q)
       || p.hiddenItems != q.hiddenItems || detail::lampGroup(p) != detail::lampGroup(q))
      return false;
  }
}

// Whether `b` goes on from `a` as a drag goes: the same props, standing in the same parents and shown as
// they were, but placed elsewhere, a figure reshaped (another model of the same figure), a light's light
// changed (its model made again of it) or a material's value moved. `a` drawn on the way to `b` shows
// the drag going.
bool onTheWay(const doc::Scene& a, const doc::Scene& b) {
  if(a.props.size() != b.props.size())
    return false;
  for(size_t i = 0; i < a.props.size(); ++i) {
    const doc::Prop &p = a.props[i], &q = b.props[i];
    if(p.id != q.id || p.parent != q.parent || p.shown != q.shown || p.settleHair != q.settleHair || p.hiddenItems != q.hiddenItems)
      return false;
    if(p.model != q.model && !(p.figure && p.figure == q.figure) && !(p.light && q.light))
      return false;
  }
  return true;
}

// A DAZ asset loaded for `prop` of the scene file `fileName`, the file's presets and material edits on
// it and its notes logged
Read takeAsset(std::expected<daz::LoadedAsset, std::string>& loaded, const io::SceneProp& prop, const std::string& fileName) {
  if(!loaded)
    return {.problem = std::format("{}: {}", fileName, loaded.error())};
  auto model = std::make_shared<const scene::Model>(std::move(loaded->model));
  // its materials as the file has them, its items' colours among its choices
  io::SceneProp colored                               = prop;
  colored.choices.colors                              = loaded->colors;
  std::shared_ptr<const doc::PropMaterials> materials = detail::fileMaterials(*model, colored, loaded->notes);
  doc::Prop                                 worn;
  detail::takeWorn(prop, *loaded, worn);
  for(const std::string& note : loaded->notes)
    LOGW("Session: %s: %s\n", prop.name.c_str(), note.c_str());
  // the old app's notice; they stay in its dials, and a save writes them back
  std::string notice;
  if(const size_t unknown = loaded->unknownDials.size(); unknown > 0)
    notice = std::format("{}: {} morph dial{} not found", prop.name, unknown, unknown == 1 ? "" : "s");
  const daz::LoadedAsset::Steps& steps = loaded->steps;
  LOGI(
      "Session: %s: read in %.0f ms, subdivided and its hair drawn in %.0f ms, shaped and fitted in %.0f ms; its images "
      "decoded beside them in %.0f ms, %.0f ms longer\n",
      prop.name.c_str(), steps.read, steps.drawn, steps.shaped, steps.images, steps.waited);
  return {.model       = std::move(model),
          .pose        = std::move(loaded->pose),
          .materials   = std::move(materials),
          .source      = std::move(loaded->materials),
          .figure      = std::move(loaded->figure),
          .shape       = std::move(loaded->shape),
          .hiddenItems = std::move(worn.hiddenItems),
          .unworn      = std::move(worn.unworn),
          .notice      = std::move(notice)};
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
    , m_drawn(emptyStage())
    , m_drawCache(std::make_unique<detail::DrawCache>()) {
  m_saved = m_doc.scene;
  m_sent  = m_doc.scene;  // nothing in it: what the display draws before it is sent a scene
  // what the loader reads yields to the frames and the UI, as its imports' helpers do: it takes a
  // share of their work (parallelFor's calling thread)
  m_loader.post([] { core::lowerThisThreadsPriority(); });
  m_imageLoader.post([] { core::lowerThisThreadsPriority(); });
  m_shaper.post([] { core::lowerThisThreadsPriority(); });
  m_drawer.post([] { core::lowerThisThreadsPriority(); });
  m_restyler.post([] { core::lowerThisThreadsPriority(); });
  m_rainer.post([] { core::lowerThisThreadsPriority(); });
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
        drawScene();                           // and its figures' reshapes the open stopped go on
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
      takeTimeline(nullptr);  // its clip shown, playing as the user last chose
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
    m_toUi([this, failed = std::move(failed), stop]() mutable {
      --m_importsUnderWay;
      if(!failed.empty())
        m_errors.push_back(std::move(failed));
      // its document is still the document: what an open of another stopped of it goes on
      if(!stop.stop_requested())
        drawScene();
      else
        updateLoading();
    });
  });
}

void Session::takeOpened(std::shared_ptr<const doc::Scene> scene, File file) {
  endWalk(false);  // the document it walked in is gone
  m_doc.scene = std::move(scene);
  m_saved     = m_doc.scene;
  m_savedShown.reset();
  m_animationReads.clear();
  ++m_jumps;
  m_history.clear();
  // the document before is gone: its restyles stop, and what its figures' materials were made from goes
  m_restyleStop.request_stop();
  m_restyleStop = std::stop_source();
  pruneMaterialSources();
  m_file        = std::move(file);
  m_stageEdited = false;
  // the view stays where it is (the file's), and looks through the camera the document does (documentChanged)
  m_viewCamera      = 0;
  m_viewCameraAhead = false;
  m_viewCameraSynced.reset();
  m_frameOnDraw  = !std::exchange(m_keepNextView, false);  // a scene file's view holds
  m_versionSince = Clock::now();
  select(0, std::nullopt);  // a new document: nothing in it is chosen yet
  drawScene();
  documentChanged();
}

void Session::edit(std::shared_ptr<const doc::Scene> scene, std::string label, std::string kind, doc::History::Merge merge) {
  scene = autoKeyed(*m_doc.scene, std::move(scene));  // what it changed of a prop with keys, keyed
  m_history.record(m_doc.scene, std::move(label), std::move(kind), doc::History::Clock::now(), merge);
  setScene(std::move(scene));
  thinHistory();
}

void Session::editLanded(std::shared_ptr<const doc::Scene> scene, std::string label, uint64_t asked, const doc::History::Rebase& rebase) {
  scene = autoKeyed(*m_doc.scene, std::move(scene));
  m_history.recordLanded(m_doc.scene, std::move(label), asked, rebase);
  setScene(std::move(scene));
  thinHistory();
}

void Session::thinHistory() {
  // each figure's stand-in: the farthest version's model of it (its oldest undo, else its farthest
  // redo), which the others far back share; patchBeyond goes from there inwards. A prop that put
  // something on or took it off is another figure since: each of its figures has a stand-in of its own.
  struct StandIn {
    std::shared_ptr<const daz::EditableFigure> figure;
    std::shared_ptr<const scene::Model>        model;
    scene::NodePose                            pose;
    std::shared_ptr<const daz::Shape>          shape;
  };
  std::map<std::pair<uint32_t, const daz::EditableFigure*>, StandIn> standIns;  // by prop id and figure
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>>     thinned;   // each version once
  m_history.patchBeyond(kShapedSteps, [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version || version == m_doc.scene)
      return version;
    const auto [at, added] = thinned.try_emplace(version.get(), version);
    if(!added)
      return at->second;
    std::shared_ptr<doc::Scene> lighter;
    for(size_t i = 0; i < version->props.size(); ++i) {
      const doc::Prop& prop = version->props[i];
      if(!prop.figure || !prop.model)
        continue;
      const auto [standIn, first] =
          standIns.try_emplace({prop.id, prop.figure.get()}, StandIn{prop.figure, prop.model, prop.pose, prop.shape});
      if(first || standIn->second.model == prop.model)
        continue;
      if(!lighter)
        lighter = std::make_shared<doc::Scene>(*version);
      doc::Prop& light = lighter->props[i];
      light.model      = standIn->second.model;
      light.pose       = standIn->second.pose;
      light.shape      = standIn->second.shape;  // behind its dials now, unless they are the same
    }
    if(lighter)
      at->second = std::move(lighter);
    return at->second;
  });
  // the version saved stays the one it is
  if(const auto saved = thinned.find(m_saved.get()); saved != thinned.end())
    m_saved = saved->second;
  if(const auto shown = thinned.find(m_savedShown.get()); shown != thinned.end())
    m_savedShown = shown->second;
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
  // a camera's or a light's marker near the click picks its prop, on the CPU (the old renderer's helperAt)
  if(const std::optional<uint32_t> marker = markerAt(at)) {
    ++m_picks;
    select(*marker, std::nullopt);
    return;
  }
  m_display.pick(at, [this](Display::Pick pick) {
    m_toUi([this, pick] {
      if(pick.held)
        return;  // a picture held while a scene builds: nothing in it was picked, and the selection stays
      // a prop of the document's, or nothing: the background, the ground, or a prop gone since; in
      // posing, a figure's bone
      const bool met = pick.hit && hasProp(pick.prop);
      if(met && m_posing && pickBone(pick))
        return;
      ++m_picks;
      // a part of the scene drawn, which a wear landed since may have numbered otherwise: the same now
      std::optional<uint32_t> part = met ? std::optional(pick.part) : std::nullopt;
      if(const doc::Prop* drawn = met && m_onGpu ? m_onGpu->find(pick.prop) : nullptr)
        part = detail::samePart(*drawn, *m_doc.scene->find(pick.prop), pick.part);
      const bool again = (met ? pick.prop : 0) == m_selected && part == m_selectedPart;
      select(met ? pick.prop : 0, met ? std::optional(pick.node) : std::nullopt, part);
      if(again)
        documentChanged();  // what was selected, met again: what shows it looks again
    });
  });
}

void Session::select(uint32_t prop, std::optional<uint32_t> node, std::optional<uint32_t> part) {
  ++m_selectionAsked;  // a bone's pick still on its way is older than this: it no longer lands
  if(prop == m_selected && node == m_selectedNode && part == m_selectedPart)
    return;
  const bool outlined = prop != m_selected;
  if(outlined)
    m_selectedBone.reset();  // another figure's, or none
  m_selected     = prop;
  m_selectedNode = node;
  m_selectedPart = part;
  if(outlined) {
    m_display.setSelection(prop);
    updateMarkers();  // a selected camera's or light's marker is drawn in the selection's colour
  }
  if(m_selectionListener)
    m_selectionListener();
  documentChanged();  // the Scene tab shows the selection too
}

void Session::drawScene() {
  readUnread();
  readAnimations();
  reshapeStale();
  // a version that draws as the one sent (a figure's new dials, its model not reshaped yet) is drawn; a
  // light mix of the lamps or the glow other than the one it was flattened with is drawn again
  const bool mixed  = m_sentMix.sameInScene(m_doc.stage.surroundings.mix) && m_sentIsolated == isolated();
  const bool planet = planetStale() || plantsStale();  // the planet's ground streamed in another cut, or the plants
  // and one whose figures' water changed (session_rain.cpp: a figure it no longer rains on dried first)
  updateSkinRain();
  const bool watered = m_skinWaterSent == m_skinWaterVersion;
  if(!m_drawing && (m_doc.scene != m_sent || !mixed || planet || !watered)) {
    if(mixed && !planet && watered && drawnAlike(*m_doc.scene, *m_sent))
      m_sent = m_doc.scene;
    else
      startDraw();
  }
  updateLoading();
}

void Session::startDraw() {
  std::shared_ptr<const doc::Scene> version = m_doc.scene;
  m_drawing                                 = version;
  m_skinWaterSent                           = m_skinWaterVersion;
  m_drawer.post([this, version, since = m_versionSince, jumps = m_jumps, mix = m_doc.stage.surroundings.mix,
                 solo = isolated(), water = skinWaterOf(version)] {
    // the version is never changed: it reads here as the UI thread made it; each prop shares with its
    // last flatten what didn't change (its worn items hidden kept apart), its lights at the mix's level,
    // and each set's bounds are kept while it is placed alike: each prop's, which frames and aims at one
    const auto        started = Clock::now();
    detail::DrawStats stats;
    std::shared_ptr<scene::RenderScene> flattened = m_drawCache->flatten(*version, stats, {.isolated = solo, .mix = mix});
    flattened->water = water(*flattened, m_drawCache->materialBases());  // the figures' water, in its materials
    auto perProp     = std::make_shared<const std::map<uint32_t, scene::Bounds>>(m_drawCache->boundsByProp(*flattened));
    scene::Bounds bounds;
    for(const auto& [id, drawn] : *perProp) {
      bounds.add(drawn.min);
      bounds.add(drawn.max);
    }
    stats.flattenMs = msSince(started);
    m_toUi([this, version, flattened, bounds, perProp, mix, solo, stats, since, jumps] {
      // the document has moved on: a version that draws as this one does takes it as its own (a
      // figure's new dials, not reshaped yet); one edits went on to from it (a drag's) has it drawn on
      // the way, the newest after it, so a drag shows even while its versions come faster than they
      // draw; anything else (an undo, an open) goes in place of it
      std::shared_ptr<const doc::Scene> sent = version;
      if(solo != isolated()) {
        // what is isolated changed meanwhile: drawn again with it
        m_drawing.reset();
        drawScene();
        return;
      }
      // a light mix changed meanwhile (a slider dragged) is drawn after this, as a version edited since
      // is: this shows on the way (m_sentMix says it was drawn with the mix before)
      if(version != m_doc.scene) {
        if(drawnAlike(*version, *m_doc.scene))
          sent = m_doc.scene;
        else if(jumps != m_jumps || !onTheWay(*version, *m_doc.scene)) {
          m_drawing.reset();
          drawScene();
          return;
        }
      }
      m_sent         = sent;
      m_sentMix      = mix;
      m_sentIsolated = solo;
      m_propBounds   = *perProp;
      addPlanet(flattened, bounds, version);  // the planet's ground under it, as streamed for the eye
      addPlants(flattened, bounds, version);  // and what grows on it, or on the land round the scene
      m_display.setScene(flattened, bounds, [this, sent, bounds, stats, since, jumps](Display::Built built) {
        m_toUi([this, sent, built = std::move(built), bounds, stats, since, jumps] {
          sceneDrawn(sent, bounds, stats, since, built, jumps);
        });
      });
    });
  });
}

void Session::sceneDrawn(const std::shared_ptr<const doc::Scene>& version,
                         const scene::Bounds&                     bounds,
                         const detail::DrawStats&                 stats,
                         Clock::time_point                        since,
                         const Display::Built&                    built,
                         uint64_t                                 jumps) {
  m_drawing.reset();
  std::vector<const doc::Prop*> shown;  // what draws something
  for(const doc::Prop& prop : version->props)
    if(prop.model && doc::drawn(*version, prop))
      shown.push_back(&prop);
  const std::string name = shown.empty()     ? std::string() :
                           shown.size() == 1 ? shown[0]->name :
                                               std::format("{} and {} more", shown[0]->name, shown.size() - 1);
  if(!built.error.empty()) {
    LOGW("Session: %s: %s%s\n", name.c_str(), built.error.c_str(), built.dropped ? " (the scene drawn was let go)" : "");
    if(!built.dropped)
      m_errors.push_back(name + ": " + built.error);  // the scene drawn, and its name, stay
    else {
      // the scene drawn went first to make room for it: the stage is empty, and is framed as such
      m_errors.push_back(
          std::format("{}: {}. The scene shown was let go to make room for it: the stage is empty", name, built.error));
      m_info  = {.loadingName = m_info.loadingName, .loading = m_info.loading, .importMs = m_info.importMs};
      m_drawn = emptyStage();
      m_onGpu.reset();
    }
    pause();      // playing, the next frame would fail as this one did
    drawScene();  // a version made since may fare better
    return;
  }
  const double drawnMs = msSince(since);
  if(!moving())  // a frame played or walked isn't logged: the panel's run says how many were drawn
    LOGI(
        "Session: %s: %llu triangles in %u parts, %u BLASes, %u instances, %u textures (%.0f MB), %u lights, %u emitting "
        "triangles, %u settling strands; imported in %.0f ms, posed in %.1f ms (%u of %u vertex sets made again), built in "
        "%.1f ms%s; drawn %.0f ms after its version was made\n",
        name.c_str(), static_cast<unsigned long long>(built.triangles), built.parts, built.blases, built.instances,
        built.textures, double(built.textureBytes) / 1e6, built.lights, built.emitters, built.settling, m_info.importMs,
        stats.flattenMs, stats.setsMade, stats.sets, built.buildMs,
        built.update.empty() ? "" : (" (" + built.update + ")").c_str(), drawnMs);
  m_info.name      = name;
  m_info.triangles = built.triangles;
  m_info.parts     = built.parts;
  m_info.blases    = built.blases;
  m_info.instances = built.instances;
  m_info.flattenMs = stats.flattenMs;
  m_info.buildMs   = built.buildMs;
  m_info.drawnMs   = drawnMs;
  ++m_info.drawn;
  m_drawn = bounds.empty() ? emptyStage() : bounds;  // a scene of nothing drawn frames as none
  m_onGpu = version;
  // an opened scene is framed once it is drawn, not a version from before it, nor each edit after; a
  // version made while it built that draws as it does (a lighting step) is it drawn
  const bool current = version == m_doc.scene || (jumps == m_jumps && drawnAlike(*version, *m_doc.scene));
  if(current && std::exchange(m_frameOnDraw, false))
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
    postLoad(prop.name, [this, id = prop.id, unread = found->second, daz = m_daz,
                         textures = m_loading.maxTextureSize](std::stop_token stop) {
      const io::SceneProp& prop = unread->prop;
      Read                 read;
      if(prop.kind == io::SceneProp::Kind::Daz) {
        if(!daz)
          read.problem = std::format("{}: {} is a DAZ asset, and there is no DAZ content library to read it from",
                                     unread->fileName, prop.name);
        else {
          std::expected<daz::LoadedAsset, std::string> loaded =
              daz::loadAsset(*daz, requestOf(prop), {.maxTextureSize = textures, .subdivision = unread->subdivision, .stop = stop});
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
        if(!read.notice.empty())
          m_notices.push_back({.about = Notice::About::Open, .text = std::move(read.notice)});
        if(!read.problem.empty()) {
          LOGW("Session: %s\n", read.problem.c_str());
          m_errors.push_back(std::move(read.problem));
          updateLoading();
          return;
        }
        if(read.source)
          keepMaterialSource(id, read.model, read.figure, std::move(read.source));
        takeModel(id, std::move(read.model), std::move(read.pose), std::move(read.materials), std::move(read.figure),
                  std::move(read.shape), std::move(read.hiddenItems), std::move(read.unworn));
      });
    });
  }
}

void Session::takeModel(uint32_t                                   id,
                        std::shared_ptr<const scene::Model>        model,
                        scene::NodePose                            pose,
                        std::shared_ptr<const doc::PropMaterials>  materials,
                        std::shared_ptr<const daz::EditableFigure> figure,
                        std::shared_ptr<const daz::Shape>          shape,
                        std::vector<std::string>                   hiddenItems,
                        std::vector<doc::Unworn>                   unworn) {
  doc::Prop figured;  // its figure's, the same in every version
  takeFigure(figured, std::move(figure), std::move(shape));
  // each version once, so the versions that were one (the saved one and a step back) stay one
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> patched;
  const auto patch = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version)
      return version;
    const auto [at, added] = patched.try_emplace(version.get(), version);
    if(!added)
      return at->second;
    if(const doc::Prop* prop = version->find(id); prop && !prop->model) {
      doc::Prop with   = *prop;
      with.model       = model;
      with.pose        = pose;
      with.materials   = materials;
      with.figure      = figured.figure;
      with.shaping     = figured.shaping;
      with.shape       = figured.shape;
      with.hiddenItems = hiddenItems;
      with.unworn      = unworn;
      at->second       = doc::withProp(*version, with);
    }
    return at->second;
  };
  const std::shared_ptr<const doc::Scene> current = patch(m_doc.scene);
  m_saved                                         = patch(m_saved);
  m_savedShown                                    = patch(m_savedShown);
  m_history.patch(patch);
  if(current == m_doc.scene)
    return;  // a document opened since has no such prop
  m_doc.scene    = current;
  m_versionSince = Clock::now();
  drawScene();
  documentChanged();
}

void Session::updateLoading() {
  m_info.shaping = !m_reshaping.empty();
  m_info.loading = m_importsUnderWay > 0 || m_drawing != nullptr || m_info.shaping;
}

void Session::documentChanged() {
  followViewCamera();  // the camera looked through may have moved, or gone
  updateMarkers();
  updateGizmo();  // its bone may have moved, or gone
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
  postLoad(path.filename().string(), [this, path, daz = m_daz, loading = m_loading](std::stop_token stop) {
    io::SceneFile file = io::readSceneFile(path);
    // its figures at the level it says, else the one figures are read at where none is said
    const int subdivision = file.subdivision.value_or(loading.subdivision);
    if(!file.ok()) {
      LOGW("Session: %s\n", file.error.c_str());
      toUiUnlessStopped(stop, [this, error = std::move(file.error)]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));
        drawScene();  // the document stays, and what the open stopped of it goes on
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
        loadedAssets[k] = daz::loadAsset(*daz, requestOf(file.props[assets[k]]),
                                         {.maxTextureSize = loading.maxTextureSize, .subdivision = subdivision, .stop = stop});
      else
        importedFiles[k - assets.size()] = io::importGltf(files[k - assets.size()], stop);
    });
    core::throwIfStopped(stop);

    // every prop it lists, as it lists it: what it draws with it where it was read
    std::map<std::filesystem::path, std::shared_ptr<const scene::Model>> models;
    std::vector<doc::Prop>                                               props;
    std::vector<std::shared_ptr<const Unread>>                           unread(file.props.size());  // the hidden ones
    std::vector<std::shared_ptr<daz::MaterialSource>> sources(file.props.size());  // what the DAZ assets' materials are made from
    std::vector<std::string> problems, notices;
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
                                                               .fileId     = prop.id,
                                                               .animation  = detail::animationOf(prop)});
      if(prop.kind == io::SceneProp::Kind::Daz)
        out.rain = prop.rain;  // its skin's rain, as the file has it
      const bool read = prop.kind == io::SceneProp::Kind::Daz || prop.kind == io::SceneProp::Kind::Model;
      if(read && !prop.shown) {
        if(prop.kind == io::SceneProp::Kind::Daz)
          out.kindName = detail::dazKindName(prop.kindName, prop.asset, nullptr);  // by its place alone, not read
        unread[i] = std::make_shared<const Unread>(Unread{.prop = prop, .subdivision = subdivision, .fileName = name});
        continue;
      }
      if(prop.kind == io::SceneProp::Kind::Camera && prop.camera)
        out.camera = doc::PropCamera{
            .lens = prop.camera->lens, .targetDistance = prop.camera->targetDistance, .locked = prop.camera->locked};
      if(prop.kind == io::SceneProp::Kind::Light && prop.light) {
        out.light = doc::PropLight{.light = *prop.light, .group = prop.lightGroup};
        out.model = detail::lightModel(prop.name, *prop.light);
      } else if(prop.kind == io::SceneProp::Kind::Daz) {
        if(!daz) {
          problems.push_back(std::format("{}: {} is a DAZ asset, and there is no DAZ content library to read it from",
                                         name, prop.name));
          continue;
        }
        Read loaded  = takeAsset(loadedAssets[nextAsset++], prop, name);
        out.kindName = detail::dazKindName(prop.kindName, prop.asset, loaded.figure.get());
        if(!loaded.problem.empty())
          problems.push_back(std::move(loaded.problem));
        if(!loaded.notice.empty())
          notices.push_back(std::move(loaded.notice));
        out.model       = std::move(loaded.model);
        out.pose        = std::move(loaded.pose);
        out.materials   = std::move(loaded.materials);
        out.hiddenItems = std::move(loaded.hiddenItems);
        out.unworn      = std::move(loaded.unworn);
        sources[i]      = std::move(loaded.source);
        takeFigure(out, std::move(loaded.figure), std::move(loaded.shape));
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
                             sources = std::move(sources), problems = std::move(problems), notices = std::move(notices),
                             importMs]() mutable {
      --m_importsUnderWay;
      for(std::string& problem : problems) {
        LOGW("Session: %s\n", problem.c_str());
        m_errors.push_back(std::move(problem));
      }
      for(std::string& notice : notices)
        m_notices.push_back({.about = Notice::About::Open, .text = std::move(notice)});
      writeViewCamera();  // a gesture's move of the camera looked through, before the view goes elsewhere
      File opened{.path = path, .opened = path, .json = file.json, .subdivision = file.subdivision};
      for(const io::SceneProp& prop : file.props)
        opened.ids.taken.insert(prop.id);
      // a file that lists props is the document; one that lists none sets the stage alone (and what
      // the open stopped of the document goes on), its light a lighting step as the Light tab's
      const bool stageAlone = file.props.empty();
      if(stageAlone) {
        lightVersions();
        backdropVersions();
      }
      takeSceneFile(file, opened);
      if(stageAlone) {
        if(*m_doc.scene->surroundings != surroundingsWanted() || !(*m_doc.scene->backdrop == m_doc.stage.backdrop))
          recordLight({}, doc::History::Merge::Window);
        // looking through a camera, its view is the free view's to go back to: the camera stays looked
        // through, where it stands
        if(file.view && m_viewCamera != 0) {
          m_freeView = m_doc.stage.view;
          m_viewCameraSynced.reset();
          followViewCamera();
        }
        stageEdited();
        drawScene();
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
          keepMaterialSource(prop.id, prop.model, prop.figure, std::move(sources[i]));
        scene->props.push_back(std::move(prop));
      }
      m_info.importMs = importMs;
      // the view through the camera it looks through, which a save keeps; its free view to go back to
      const auto active = file.activeCamera.empty() ? byFileId.end() : byFileId.find(file.activeCamera);
      std::optional<scene::CameraView> free;
      if(active != byFileId.end()) {
        scene->viewCamera = active->second;
        if(file.freeView) {
          OrbitCamera upright;
          upright.setView(*file.freeView);
          free        = upright.view();
          opened.view = free;  // the free view as the file gives it, which a save writes over
        }
      }
      takeOpened(std::move(scene), std::move(opened));
      if(free && m_viewCamera != 0)
        m_freeView = *free;
      takeTimeline(&file);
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
  // at the document's level: its scene file's, else the one figures are read at
  postLoad(name, [this, file, kindName, name, keepView, daz = m_daz, textures = m_loading.maxTextureSize,
                  subdivision = subdivision()](std::stop_token stop) {
    const auto started = Clock::now();
    auto loaded = daz::loadAsset(*daz, {.asset = file}, {.maxTextureSize = textures, .subdivision = subdivision, .stop = stop});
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
                             figure = std::move(loaded->figure), shape = std::move(loaded->shape),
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
        keepMaterialSource(id, model, figure, std::move(source));
      scene->props.push_back({.id       = id,
                              .kind     = doc::Prop::Kind::Daz,
                              .kindName = detail::dazKindName({}, file, figure.get(), kindName),
                              .name     = name,
                              .source   = std::filesystem::path(std::u8string(file.begin(), file.end())),
                              .model    = std::move(model),
                              .pose     = std::move(pose)});
      takeFigure(scene->props.back(), std::move(figure), std::move(shape));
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
  file.look            = m_doc.stage.look;
  file.surroundings    = surroundings;  // as it asks for them: its environment image too, while it loads
  m_doc.stage.backdrop = read.backdrop;
  file.backdrop        = read.backdrop;
  m_display.setStage(m_doc.stage);
  planetWanted();
  plantsWanted();
  if(m_stageListener)
    m_stageListener();
  if(read.view && m_viewListener)
    m_viewListener();
}

std::string Session::documentName() const {
  return m_file.opened.filename().string();
}

bool Session::modified() const {
  return !m_doc.scene->props.empty() && ((m_doc.scene != m_saved && m_doc.scene != m_savedShown) || m_stageEdited);
}

std::string Session::save(const std::filesystem::path& path) {
  writeViewCamera();  // a gesture's move of the camera looked through, saved with it
  io::SceneSave save{.original        = m_file.json,
                     .stage           = m_doc.stage,
                     .wasLook         = m_file.look,
                     .wasSurroundings = m_file.surroundings,
                     .wasView         = m_file.view,
                     .wasBackdrop     = m_file.backdrop,
                     .subdivision     = subdivision()};
  // looking through a camera, the file's free view is where the free view was left
  if(m_viewCamera != 0)
    save.stage.view = m_freeView;
  // while an environment image is on its way, the light asked for is what was asked last
  if(!m_imageLoading.empty()) {
    scene::Environment& environment = save.stage.surroundings.environment;
    environment.image               = m_environmentWanted.image;
    environment.source              = m_environmentWanted.source;
  }
  // each prop by its id in the file; one no file has yet takes one of its own no record has had
  const std::vector<doc::Prop>&   props = m_doc.scene->props;
  RecordIds                       ids   = m_file.ids;
  std::map<uint32_t, std::string> fileIds;
  for(const doc::Prop& prop : props)
    if(!prop.fileId.empty())
      ids.taken.insert(prop.fileId);
  for(const doc::Prop& prop : props)
    fileIds[prop.id] = ids.of(prop);
  for(const doc::Prop& prop : props) {
    const auto     parent = fileIds.find(prop.parent);
    io::SceneProp& saved  = save.props.emplace_back(
        io::SceneProp{.id        = fileIds[prop.id],
                      .copyOf    = prop.copyOf,
                      .parent    = parent == fileIds.end() ? std::string() : parent->second,
                      .kind      = io::SceneProp::Kind(prop.kind),
                      .kindName  = prop.kindName,
                      .name      = prop.name,
                      .visible   = prop.shown,
                      .transform = prop.placement,
                      .file      = prop.kind == doc::Prop::Kind::Daz ? std::filesystem::path() : prop.source,
                      .asset     = prop.kind == doc::Prop::Kind::Daz ? libraryPathOf(prop.source) : std::string()});
    detail::saveMaterials(prop, saved);
    detail::saveWorn(prop, m_saved->find(prop.id), saved);
    if(prop.light) {
      saved.light      = prop.light->light;
      saved.lightGroup = prop.light->group;
    }
    if(prop.camera)
      saved.camera = io::SceneProp::Camera{
          .lens = prop.camera->lens, .targetDistance = prop.camera->targetDistance, .locked = prop.camera->locked};
    saved.animation = detail::sceneAnimationOf(prop, m_playback.playing);
    // a figure's dials as the old app saved them, those off where its file stands them, and those it
    // hasn't as they came (a product not installed here); its bones' channels the scene or a shape
    // preset set, as its pose. Each over the record's only where it changed since it was opened or saved.
    if(prop.figure && prop.shaping) {
      for(const auto& [name, value] : prop.shaping->dials)
        if(const auto loaded = prop.figure->loadedValue(name); !loaded || value != *loaded)
          saved.morphs.emplace_back(name, value);
      for(const daz::PoseValue& value : prop.shaping->pose)
        saved.pose.push_back({.bone  = value.bone,
                              .kind  = io::SceneProp::PoseValue::Kind(value.motion),
                              .axis  = value.axis,
                              .value = value.value});
      const doc::Prop* was = m_saved->find(prop.id);
      saved.writesMorphs   = !was || !was->shaping || !(was->shaping->dials == prop.shaping->dials);
      saved.writesPose     = !was || !was->shaping || !(was->shaping->pose == prop.shaping->pose);
    }
    // its skin's rain over the record's where it changed since it was opened or saved (none: the record's goes)
    if(prop.kind == doc::Prop::Kind::Daz) {
      const doc::Prop* was = m_saved->find(prop.id);
      saved.rain           = prop.rain;
      saved.writesRain     = !was || was->rain != prop.rain;
    }
  }

  if(const auto camera = fileIds.find(m_viewCamera); m_viewCamera != 0 && camera != fileIds.end())
    save.activeCamera = camera->second;
  if(animated())
    save.playback = std::make_shared<const io::ScenePlayback>(io::ScenePlayback{.time    = m_playback.time,
                                                                                .playing = m_playback.playing,
                                                                                .speed   = m_playback.speed,
                                                                                .loop    = m_playback.loop,
                                                                                .fps     = m_playback.fps,
                                                                                .length  = m_playback.length});
  std::expected<std::shared_ptr<const io::SceneJson>, std::string> written = io::writeSceneFile(path, save);
  if(!written) {
    LOGW("Session: %s\n", written.error().c_str());
    return written.error();
  }
  LOGI("Session: saved %s\n", path.filename().string().c_str());
  m_file  = {.path         = path,
             .opened       = path,
             .json         = *written,
             .look         = save.stage.look,
             .surroundings = save.stage.surroundings,
             .view         = save.stage.view,
             .backdrop     = save.stage.backdrop,
             .ids          = std::move(ids),
             .subdivision  = save.subdivision};
  m_saved = m_doc.scene;
  m_savedShown.reset();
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
  writeViewCamera();  // the camera looked through, where the view took it, first
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->placement == placement)
    return;
  doc::Prop changed = *prop;
  changed.placement = placement;
  edit(doc::withProp(*m_doc.scene, changed), std::format("Place {}", changed.name), std::format("place {}", id));
}

void Session::setDials(uint32_t id, const doc::DialValues& changes, std::string label, std::string kind, doc::History::Merge merge) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping)
    return;
  auto values  = std::make_shared<daz::ShapeValues>(*prop->shaping);
  bool changed = false;
  for(const auto& [name, value] : changes) {
    const auto loaded = prop->figure->loadedValue(name);
    if(!loaded)
      continue;
    // back where the figure's file stands it: no longer the user's
    if(value == *loaded) {
      changed = values->dials.erase(name) > 0 || changed;
      continue;
    }
    const auto [at, added] = values->dials.try_emplace(name, value);
    if(!added && at->second == value)
      continue;
    at->second = value;
    changed    = true;
  }
  if(!changed)
    return;
  doc::Prop next = *prop;
  next.shaping   = std::move(values);
  edit(doc::withProp(*m_doc.scene, next), std::move(label), std::move(kind), merge);
}

void Session::resetDials(uint32_t id) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping)
    return;
  auto values   = std::make_shared<daz::ShapeValues>(*prop->shaping);
  values->dials = prop->figure->restValues();
  // those it hasn't aren't its to reset: they stay, to be saved back
  for(const auto& [name, value] : prop->shaping->dials)
    if(!prop->figure->loadedValue(name))
      values->dials.try_emplace(name, value);
  if(values->dials == prop->shaping->dials)
    return;
  doc::Prop next = *prop;
  next.shaping   = std::move(values);
  edit(doc::withProp(*m_doc.scene, next), std::format("Reset the dials of {}", next.name));
}

void Session::applyShapePreset(uint32_t id, const std::string& file) {
  applyPreset(id, file, false);
}

void Session::applyPosePreset(uint32_t id, const std::string& file, const std::filesystem::path& library) {
  applyPreset(id, file, true, library);
}

void Session::applyPreset(uint32_t id, const std::string& file, bool pose, const std::filesystem::path& library) {
  const std::string_view base = std::string_view(file).substr(file.rfind('/') + 1);
  const std::string      name(base.substr(0, base.rfind('.')));
  const std::string_view kind  = pose ? "pose preset" : "shape preset";
  const Notice::About    about = pose ? Notice::About::PosePreset : Notice::About::ShapePreset;
  const doc::Prop*       prop  = m_doc.scene->find(id);
  if(!prop || !prop->figure) {
    m_errors.push_back(std::format("{} is a DAZ {}: there is no DAZ figure to put it on; select one first", name, kind));
    return;
  }
  // a content folder of its own first, then the library's for what it refers to (the old app's
  // libraryFor): read through a store of its own, for this file alone
  std::shared_ptr<daz::AssetStore> store = m_daz;
  if(!library.empty()) {
    std::vector<std::filesystem::path> folders{library};
    if(m_daz)
      std::ranges::copy(m_daz->library().roots(), std::back_inserter(folders));
    store = std::make_shared<daz::AssetStore>(daz::Library(std::move(folders)));
  }
  if(!store) {
    m_errors.push_back(std::format("{}: there is no DAZ content library to read it from", name));
    return;
  }
  m_info.loadingName = name;
  ++m_importsUnderWay;
  updateLoading();
  postLoad(name, [this, id, file, name, kind, about, store, library, pose, figure = prop->figure,
                  asked = m_history.mark()](std::stop_token stop) {
    auto preset = daz::readShapePreset(*store, file);
    // a pose's keys over time, or made for another Genesis: what goes on of it is read as keys (animation)
    std::shared_ptr<const daz::FigureClip> clip = pose && preset ? detail::presetClip(*store, file, *figure) : nullptr;
    core::throwIfStopped(stop);
    toUiUnlessStopped(stop, [this, id, name, file, library, clip, kind, about, asked, preset = std::move(preset)]() mutable {
      --m_importsUnderWay;
      updateLoading();
      if(takePresetClip(id, name, file, library, clip, asked, preset ? preset->shown : decltype(preset->shown){}))
        return;
      const doc::Prop* prop = m_doc.scene->find(id);
      if(!preset || !prop || !prop->figure || !prop->shaping) {
        std::string error = preset ? std::format("{}: its figure has left the scene", name) :
                                     std::format("{}: {}", name, preset.error());
        m_notices.push_back({.about = about, .text = error});  // where it was asked for, too
        m_errors.push_back(std::move(error));
        return;
      }
      const std::shared_ptr<const daz::EditableFigure> figure = prop->figure;
      for(daz::PoseValue& value : preset->pose)
        if(value.bone.empty())
          value.bone = figure->rootBone();
      // its dials as the figure names them (one it hasn't, the first worn item's own of that name:
      // a hair's style), its values for the figure's own bone on its root, its bones' channels the
      // figure poses within their limits (the old app's applyPosePreset); a worn item's dial by its
      // node, and the worn items it shows or hides (a geograft's Apply and Remove): on `shaping` and
      // `hidden`, what of it the figure has counted
      struct Put {
        std::shared_ptr<daz::ShapeValues> values;
        std::vector<std::string>          hidden;
        size_t                            matched = 0, missed = 0;
      };
      // the worn item a node's name or label is
      const auto itemNamed = [&](const std::string& node) -> std::optional<uint32_t> {
        for(uint32_t i = 0; i < figure->items().size(); ++i)
          if(figure->items()[i].node == node || figure->items()[i].label == node)
            return i;
        return std::nullopt;
      };
      const auto setDial = [&](Put& out, const std::string& dial, float value) {
        ++out.matched;
        if(figure->loadedValue(dial) == value)
          out.values->dials.erase(dial);
        else
          out.values->dials[dial] = value;
      };
      const auto put = [&](const daz::ShapeValues& shaping, const std::vector<std::string>& hidden) {
        Put out{.values = std::make_shared<daz::ShapeValues>(shaping), .hidden = hidden};
        for(const auto& [modifier, value] : preset->dials) {
          std::string dial = figure->nameOf(modifier);
          for(size_t i = 0; i < figure->items().size() && dial.empty(); ++i)
            dial = figure->nameOf(std::format("{}@{}", modifier, figure->items()[i].key));
          if(dial.empty())
            ++out.missed;
          else
            setDial(out, dial, value);
        }
        for(const daz::ShapePreset::NodeDial& nodeDial : preset->nodeDials) {
          const auto        item = itemNamed(nodeDial.node);
          const std::string dial =
              item ? figure->nameOf(std::format("{}@{}", nodeDial.modifier, figure->items()[*item].key)) : std::string();
          if(dial.empty())
            ++out.missed;
          else
            setDial(out, dial, nodeDial.value);
        }
        out.hidden                   = detail::itemsShown(*figure, std::move(out.hidden), preset->shown, &out.matched);
        const daz::PoseApplied posed = daz::applyPose(*out.values, figure->poseRig(), preset->pose);
        out.matched += posed.applied;
        out.missed += posed.skipped;
        return out;
      };
      Put          now     = put(*prop->shaping, prop->hiddenItems);
      const size_t matched = now.matched, missed = preset->unread + now.missed;
      // said as the old app said it
      const std::string at = preset->animated ? " at its last frame" : "";
      std::string       said =
          matched == 0 ? std::format("{}: nothing in this {} matches {}.", name, kind, prop->name) :
          missed > 0 ? std::format("Applied {}{}. {} of its controls aren't on this figure and were skipped.", name, at, missed) :
                       std::format("Applied {} to {}{}", name, prop->name, at);
      LOGI("Session: %s\n", said.c_str());
      m_notices.push_back({.about = about, .text = std::move(said)});
      if(*now.values == *prop->shaping && now.hidden == prop->hiddenItems)
        return;
      doc::Prop next   = *prop;
      next.shaping     = std::move(now.values);
      next.hiddenItems = std::move(now.hidden);
      // a drag begun since it was asked for stays one step, this one beneath it: put on the version before it
      editLanded(doc::withProp(*m_doc.scene, next), std::format("Put {} on {}", name, next.name), asked,
                 [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
                   const doc::Prop* was = version->find(id);
                   if(!was || was->figure != figure || !was->shaping)
                     return nullptr;
                   Put on = put(*was->shaping, was->hiddenItems);
                   if(*on.values == *was->shaping && on.hidden == was->hiddenItems)
                     return nullptr;
                   doc::Prop with   = *was;
                   with.shaping     = std::move(on.values);
                   with.hiddenItems = std::move(on.hidden);
                   return doc::withProp(*version, with);
                 });
    });
  });
}

void Session::setPose(uint32_t id, std::span<const daz::PoseValue> changes, std::string label, std::string kind, doc::History::Merge merge) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping)
    return;
  auto values = std::make_shared<daz::ShapeValues>(*prop->shaping);
  if(!daz::applyPose(*values, prop->figure->poseRig(), changes).changed)
    return;
  doc::Prop next = *prop;
  next.shaping   = std::move(values);
  edit(doc::withProp(*m_doc.scene, next), std::move(label), std::move(kind), merge);
}

void Session::reshapeStale() {
  if(!m_daz)
    return;
  const doc::Scene& scene = *m_doc.scene;
  for(const doc::Prop& prop : scene.props) {
    if(!behind(prop) || !doc::drawn(scene, prop) || m_reshaping.contains(prop.id))
      continue;
    // from the model it has and the shape it was made at: what comes out the same is shared
    m_reshaping.insert(prop.id);
    m_shaper.post([this, id = prop.id, figure = prop.figure, shaping = prop.shaping, model = prop.model,
                   shape = prop.shape, daz = m_daz, stop = m_loads.get_token(), jumps = m_jumps] {
      std::shared_ptr<daz::Reshaped> made;
      std::string                    failed;
      const auto                     started = Clock::now();
      try {
        made = std::make_shared<daz::Reshaped>(figure->reshape(*daz, *shaping, *model, shape.get(), stop));
      } catch(const core::Cancelled&) {
      } catch(const std::bad_alloc&) {
        failed = "there isn't the memory to shape it";
      } catch(const std::exception& e) {
        failed = e.what();
      }
      m_toUi([this, id, figure, shaping, made, failed, ms = msSince(started), jumps] {
        reshaped(id, figure, shaping, made, failed, ms, jumps);
      });
    });
  }
}

void Session::reshaped(uint32_t                                   id,
                       std::shared_ptr<const daz::EditableFigure> figure,
                       std::shared_ptr<const daz::ShapeValues>    shaping,
                       std::shared_ptr<daz::Reshaped>             made,
                       const std::string&                         failed,
                       double                                     ms,
                       uint64_t                                   jumps) {
  m_reshaping.erase(id);
  const doc::Prop* now = m_doc.scene->find(id);
  if(!failed.empty()) {
    const std::string problem = std::format("{}: {}", now ? now->name : std::string("a figure"), failed);
    LOGW("Session: %s\n", problem.c_str());
    m_errors.push_back(problem);
    pause();  // playing, the next frame's reshape would fail as this one did
    updateLoading();
    return;
  }
  if(!made) {
    // stopped: another document is being opened in place of its own, which is reshaped again only if
    // that open fails (its failure draws the document again)
    updateLoading();
    return;
  }
  const char* name = now ? now->name.c_str() : "a figure";
  for(const std::string& note : made->notes)
    if(m_noted.insert(std::format("{}|{}", id, note)).second)
      LOGW("Session: %s: %s\n", name, note.c_str());
  m_info.shapedMs = ms;
  if(ms > kSlowReshapeMs && !moving()) {  // a frame played or walked isn't logged
    const daz::Reshaped::Steps& steps = made->steps;
    LOGI(
        "Session: %s reshaped in %.0f ms: its formulas in %.0f ms, %zu dials' deltas read in %.0f ms, shaped in %.0f ms, "
        "what it wears fitted in %.0f ms (%zu meshes kept), posed in %.0f ms\n",
        name, ms, steps.channels, made->read, steps.read, steps.shaped, steps.fitted, made->kept, steps.posed);
  }
  // into the versions at those values; and into the document's, as the newest it has, while it is
  // still behind its own and went on from them by edits (they changed again meanwhile, a drag's: it
  // is reshaped again, from this). After an undo or a redo, a shape asked for before it is on no way
  // to the document's version, and would show what was undone until the next reshape lands.
  const bool                              forward = jumps == m_jumps;
  const auto                              model   = std::make_shared<const scene::Model>(std::move(made->model));
  const std::shared_ptr<const daz::Shape> shape   = made->shape;
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> patched;
  const auto patch = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version)
      return version;
    const auto [at, added] = patched.try_emplace(version.get(), version);
    if(!added)
      return at->second;
    const doc::Prop* prop = version->find(id);
    if(!prop || prop->figure != figure || !behind(*prop))
      return version;
    if(prop->shaping != shaping && !(*prop->shaping == *shaping) && (version != m_doc.scene || !forward))
      return version;
    doc::Prop with = *prop;
    with.model     = model;
    with.pose      = made->pose;
    with.shape     = shape;
    at->second     = doc::withProp(*version, with);
    return at->second;
  };
  const std::shared_ptr<const doc::Scene> current = patch(m_doc.scene);
  m_saved                                         = patch(m_saved);
  m_savedShown                                    = patch(m_savedShown);
  m_history.patch(patch);
  if(current != m_doc.scene) {
    m_doc.scene = current;
    documentShown();  // playing, ten times a second
  }
  drawScene();
}

void Session::undo() {
  stopWalking();      // a walk under way is a step, the one undone
  writeViewCamera();  // a gesture's move of the camera looked through is the step undone
  if(std::shared_ptr<const doc::Scene> before = m_history.undo(m_doc.scene)) {
    ++m_jumps;
    setScene(std::move(before));
    lightAsVersion();
    backdropAsVersion();
    thinHistory();
    showAnimation();  // what moves, as its timeline stands it now
  }
}

void Session::redo() {
  stopWalking();
  writeViewCamera();
  if(std::shared_ptr<const doc::Scene> after = m_history.redo(m_doc.scene)) {
    ++m_jumps;
    setScene(std::move(after));
    lightAsVersion();
    backdropAsVersion();
    thinHistory();
    showAnimation();
  }
}

void Session::orbit(float dx, float dy) {
  if(viewLocked())
    return;
  m_camera.orbit(dx, dy);
  viewMoved();
  moveViewCamera(ViewMove::Gesture);
}

void Session::pan(float dx, float dy) {
  if(viewLocked())
    return;
  m_camera.pan(dx, dy, m_viewSize.x, m_viewSize.y, m_framing);
  viewMoved();
  moveViewCamera(ViewMove::Gesture);
}

void Session::dolly(float steps) {
  if(viewLocked())
    return;
  m_camera.dolly(steps);
  viewMoved();
  moveViewCamera(ViewMove::Gesture);
}

void Session::setView(const scene::CameraView& view) {
  if(viewLocked())
    return;
  m_camera.setView(view);
  viewMoved();
  moveViewCamera(ViewMove::Jump);
}

void Session::frameScene() {
  m_keepNextView = false;  // framed on purpose: a view set before no longer holds the next scene
  if(!(m_viewSize.x > 0.0f && m_viewSize.y > 0.0f)) {
    m_fitPending = true;  // the view's shape isn't known yet: setViewSize fits it
    return;
  }
  m_fitPending = false;
  if(viewLocked())
    return;
  m_camera.fit(m_drawn, m_framing, m_viewSize.x / m_viewSize.y);
  viewMoved();
  moveViewCamera(ViewMove::Jump);
}

void Session::setViewSize(float width, float height) {
  m_viewSize = {width, height};
  if(m_fitPending)
    frameScene();
  updateGizmo();    // its size is the view's share
  updateMarkers();  // a camera's is the view's shape
}

void Session::setFraming(const scene::Framing& framing) {
  m_framing = framing;
  m_display.setFraming(framing);
  updateMarkers();  // a camera's is the frame's shape
}

void Session::setLoading(const Loading& loading) {
  // a level chosen is the document's from now on, its file's or not (the old app's Render tab took
  // over the scene's): what it adds is read at it, and a save writes it
  if(loading.subdivision != m_loading.subdivision)
    m_file.subdivision.reset();
  m_loading = loading;
}

void Session::setContentLibrary(std::vector<std::filesystem::path> folders, std::filesystem::path cacheFolder) {
  m_daz = folders.empty() ? nullptr : std::make_shared<daz::AssetStore>(daz::Library(std::move(folders)), std::move(cacheFolder));
}

void Session::setLook(const scene::Look& look) {
  m_doc.stage.look = look;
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
  if(setViewCameraLens(lens))
    return;  // the camera looked through's, an edit of it
  scene::CameraView view = m_camera.view();
  view.lens              = lens;
  m_camera.setView(view);
  viewMoved();
  stageEdited();
}

void Session::viewMoved() {
  m_doc.stage.view = m_camera.view();
  m_display.setStage(m_doc.stage);
  planetFollows();
  plantsFollow();
  if(m_viewListener)
    m_viewListener();
}

}  // namespace fv::session
