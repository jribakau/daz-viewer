// What is in the scene, edited (session.hpp's "what is in the scene"): props added, removed, copied,
// renamed, put in others and taken out, grouped, aimed; a light's light and a camera's lens; File › New
#include "engine/session/session.hpp"

#include "engine/core/cancel.hpp"
#include "engine/daz/editable.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/session/session_props.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nvutils/logger.hpp>

#include <algorithm>
#include <cctype>
#include <format>
#include <set>

namespace fv::session {

namespace {
// What a new light is (the old renderer's LightProp and propAdd): 20 cd, a directional light 3 lux, a
// sphere of 5 cm (a directional light a sun of that radius, as a file's would be read: sharp), a metre and
// a half above the view's target and a metre toward the eye
constexpr float     kNewLightCandela   = 20.0f;
constexpr float     kNewLightLux       = 3.0f;
constexpr float     kNewLightRadius    = 0.05f;
constexpr glm::vec3 kNewLightAbove     = glm::vec3(0.0f, 1.5f, 0.0f);
constexpr float     kNewLightTowardEye = 1.0f;
// A light aimed this near straight up or down takes -Z for its up, as the old renderer's prop.aim did
constexpr float kNearlyVertical = 0.999f;
// A placement's angles as typed stay where its turn moved less than this (1 - |dot| of the two turns'
// quaternions): a float's rounding, not a turn
constexpr float kSameTurn = 1e-6f;
// What a scene file names what it adds
constexpr char kCameraKind[] = "camera";
constexpr char kLightKind[]  = "light";
constexpr char kGroupKind[]  = "group";
constexpr char kModelKind[]  = "model";
// A record id a save gives a prop no file had: "p:" and a number, as the old app's
constexpr char kRecordIdFormat[] = "p:{}";
// What a DAZ prop may be treated as, as a scene file names its kind (the old renderer's DAZ PropKinds),
// and the library folders that say which (classifyDaz's), lower case, with the prefix a Genesis
// figure's root bone has ("Genesis9", "Genesis8Female")
constexpr std::string_view kCharacter = "character", kCreature = "creature", kVehicle = "vehicle", kSet = "set", kProp = "prop";
constexpr std::string_view kDazKinds[]      = {kCharacter, kCreature, kVehicle, kSet, kProp};
constexpr std::string_view kPeopleFolder    = "people";
constexpr std::string_view kAnimalsFolder   = "animals";
constexpr std::string_view kVehiclesFolder  = "vehicles";
constexpr std::string_view kSetFolders[]    = {"environments", "scenes"};
constexpr std::string_view kGenesisRootBone = "genesis";

std::string lowerCase(std::string_view text) {
  std::string out(text);
  for(char& c : out)
    c = char(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

const glm::vec3 kUp(0.0f, 1.0f, 0.0f);

// Where prop `id` stands in the world; the world's own for none
glm::mat4 worldOf(const doc::Scene& scene, uint32_t id) {
  const doc::Prop* prop = id == doc::kNoParent ? nullptr : scene.find(id);
  return prop ? doc::toWorld(scene, *prop) : glm::mat4(1.0f);
}

// `matrix` (a move, a turn and a scale along its axes) as a placement; a shear it may have is dropped
scene::Transform transformOf(const glm::mat4& matrix) {
  scene::Transform out;
  out.translation = glm::vec3(matrix[3]);
  glm::mat3 turn(matrix);
  for(glm::length_t axis = 0; axis < 3; ++axis) {
    out.scale[axis] = glm::length(turn[axis]);
    if(out.scale[axis] > 0.0f)
      turn[axis] /= out.scale[axis];
  }
  // a mirror is a scale of -1 along X, not a turn
  if(glm::determinant(turn) < 0.0f) {
    out.scale.x = -out.scale.x;
    turn[0]     = -turn[0];
  }
  out.setRotation(glm::normalize(glm::quat_cast(turn)));
  return out;
}

// What stands at `eye` looking at `target`, upright, as a placement in what stands at `parentWorld`
scene::Transform lookingAt(const glm::vec3& eye, const glm::vec3& target, const glm::mat4& parentWorld) {
  scene::Transform placed = transformOf(glm::inverse(parentWorld) * glm::inverse(glm::lookAt(eye, target, kUp)));
  placed.scale            = glm::vec3(1.0f);
  return placed;
}

// `name`, or with the first number from 2 on after it that makes a name no prop of `scene` has ("Camera
// 2"), as the old renderer's uniqueName
std::string uniqueName(const doc::Scene& scene, const std::string& name) {
  std::string unique = name;
  for(int n = 2; std::ranges::any_of(scene.props, [&](const doc::Prop& prop) { return prop.name == unique; }); ++n)
    unique = std::format("{} {}", name, n);
  return unique;
}

// What an edit of `ids` is called: the one's name, or how many
std::string namesOf(const doc::Scene& scene, const std::vector<uint32_t>& ids) {
  if(ids.size() == 1)
    if(const doc::Prop* prop = scene.find(ids[0]))
      return prop->name;
  return std::format("{} props", ids.size());
}

// Of `ids`, those the scene has that don't stand in another of them, in order, each once
std::vector<uint32_t> outermost(const doc::Scene& scene, const std::vector<uint32_t>& ids) {
  std::vector<uint32_t> out;
  for(const uint32_t id : ids) {
    const doc::Prop* prop = scene.find(id);
    if(!prop || std::ranges::contains(out, id))
      continue;
    const bool inAnother = std::ranges::any_of(ids, [&](uint32_t other) {
      return other != id && prop->parent != doc::kNoParent && doc::standsIn(scene, prop->parent, other);
    });
    if(!inAnother)
      out.push_back(id);
  }
  return out;
}

// Where prop `id` (of `scene`) stands in the world at `time` (seconds): each prop it stands in, and it,
// where its placement keys put it then, else where it stands; the world's own for none
glm::mat4 worldAt(const doc::Scene& scene, uint32_t id, float time) {
  glm::mat4        world(1.0f);
  const doc::Prop* at = id == doc::kNoParent ? nullptr : scene.find(id);
  // no chain of parents is longer than the props: one that is has looped
  for(size_t depth = 0; at && depth <= scene.props.size(); ++depth) {
    const bool keyed = at->animation && !at->animation->keys.placement.empty();
    world            = (keyed ? doc::placementAt(at->animation->keys.placement, time) : at->placement).matrix() * world;
    at               = at->parent == doc::kNoParent ? nullptr : scene.find(at->parent);
  }
  return world;
}

// `prop` standing in `parent` (of `scene`) where it stands in the world, now and at each of its placement
// keys: each key, of where it stood in the parent it had, made where that put it in the world then
void moveInto(const doc::Scene& scene, doc::Prop& prop, uint32_t parent) {
  const glm::mat4  world  = doc::toWorld(scene, prop);
  scene::Transform placed = transformOf(glm::inverse(worldOf(scene, parent)) * world);
  // a placement's angles as typed, where they still say its turn
  if(std::abs(glm::dot(placed.rotation, prop.placement.rotation)) >= 1.0f - kSameTurn && prop.parent == parent)
    placed.eulerDeg = prop.placement.eulerDeg;
  if(prop.parent != parent && prop.animation && !prop.animation->keys.placement.empty()) {
    doc::Animation animation = *prop.animation;
    for(doc::PlacementKey& key : animation.keys.placement)
      key.placement = transformOf(glm::inverse(worldAt(scene, parent, key.time)) * worldAt(scene, prop.parent, key.time)
                                  * key.placement.matrix());
    prop.animation = std::make_shared<const doc::Animation>(std::move(animation));
  }
  prop.placement = placed;
  prop.parent    = parent;
}
}  // namespace

namespace detail {

std::shared_ptr<const scene::Model> lightModel(const std::string& name, const scene::Light& light) {
  auto model    = std::make_shared<scene::Model>();
  model->name   = name;
  model->nodes  = {{.name = name}};
  model->lights = {{.light = light, .node = 0}};
  return model;
}

uint32_t lampGroup(const doc::Prop& prop) {
  return prop.light ? prop.light->group : 0;
}

void mixLights(scene::RenderScene& into, size_t first, const scene::MixLevel& level) {
  if(level.neutral())
    return;
  const glm::vec3 gain = level.gain();
  // a light's intensity times its colour is what it gives: the gain's brightest channel the first, its
  // tint the second
  const float brightest = std::max({gain.x, gain.y, gain.z});
  for(size_t i = first; i < into.lights.size(); ++i) {
    scene::Light& light = into.lights[i].light;
    light.intensity *= brightest;
    light.color = brightest > 0.0f ? light.color * (gain / brightest) : glm::vec3(0.0f);
  }
}

void mixGlow(scene::RenderScene& into, const scene::MixLevel& level) {
  if(level.neutral())
    return;
  const glm::vec3 gain = level.gain();
  for(scene::Material& material : into.materials)
    material.emissive *= gain;
}

bool isolatedIn(const doc::Scene& scene, const doc::Prop& prop, const std::vector<uint32_t>& isolated) {
  if(std::ranges::none_of(isolated, [&](uint32_t id) { return scene.find(id) != nullptr; }))
    return true;
  return std::ranges::any_of(isolated, [&](uint32_t id) { return doc::standsIn(scene, prop.id, id); });
}

std::string dazKindName(const std::string& kindName, const std::string& asset, const daz::EditableFigure* figure, const std::string& hint) {
  if(std::ranges::contains(kDazKinds, std::string_view(kindName)))
    return kindName;
  // its library path's first folder
  const std::string path = lowerCase(asset);
  const size_t      from = path.find_first_not_of("/\\");
  const std::string top = from == std::string::npos ? std::string() : path.substr(from, path.find_first_of("/\\", from) - from);
  if(top == kPeopleFolder || (figure && lowerCase(figure->rootBone()).starts_with(kGenesisRootBone)))
    return std::string(kCharacter);
  if(top == kAnimalsFolder)
    return std::string(kCreature);
  if(top == kVehiclesFolder)
    return std::string(kVehicle);
  if(std::ranges::contains(kSetFolders, std::string_view(top)))
    return std::string(kSet);
  return std::string(std::ranges::contains(kDazKinds, std::string_view(hint)) ? std::string_view(hint) : kProp);
}

}  // namespace detail

void Session::editSelecting(std::shared_ptr<const doc::Scene> next, std::string label, uint32_t selecting) {
  edit(std::move(next), std::move(label));
  if(selecting != 0)
    select(selecting, std::nullopt);
}

std::string Session::RecordIds::of(const doc::Prop& prop) {
  if(!prop.fileId.empty())
    return prop.fileId;
  if(const auto had = given.find(prop.id); had != given.end())
    return had->second;
  std::string id;
  for(uint32_t n = prop.id; id.empty() || taken.contains(id); ++n)
    id = std::format(kRecordIdFormat, n);
  taken.insert(id);
  given.emplace(prop.id, id);
  return id;
}

void Session::newDocument() {
  stopWalking();  // its walk a step, which an undo of this brings back with the rest
  writeViewCamera();
  // what was being read stops (an undo reads a hidden prop again once it shows), and nothing is isolated
  leaveDocumentLoads();
  m_reading.clear();
  m_isolated.clear();
  m_keepNextView = false;  // what is added next is framed, as on an empty stage
  const bool had = !m_doc.scene->props.empty();
  if(had) {
    // the camera looked through goes with the rest: back to the free view
    auto cleared = std::make_shared<doc::Scene>();
    edit(std::move(cleared), "Clear the scene");
  }
  // a document of no file: a save asks where, what was saved isn't this, and its figures are read at the
  // preference's subdivision (m_file's none)
  m_file        = {};
  m_saved       = m_doc.scene;
  m_stageEdited = false;
  m_savedShown.reset();
  // the timeline at rest at its start: nothing in the scene moves (an undo brings back what did, at rest)
  pause();
  m_playback.time  = 0.0f;
  m_playback.shown = false;
  animationChanged();
  drawScene();  // nothing isolated: the empty scene, or what an undo brings back, drawn whole
  documentChanged();
}

void Session::addModel(const std::filesystem::path& path) {
  const std::string file = path.filename().string();
  m_info.loadingName     = file;
  ++m_importsUnderWay;
  updateLoading();
  // added to a scene, the view on it stays; to none, it is framed
  const bool keepView = !m_doc.scene->props.empty();
  postLoad(file, [this, path, file, keepView](std::stop_token stop) {
    io::ImportResult imported = io::importGltf(path, stop);
    core::throwIfStopped(stop);
    if(!imported.ok()) {
      LOGW("Session: %s\n", imported.error.c_str());
      toUiUnlessStopped(stop, [this, error = std::move(imported.error)]() mutable {
        --m_importsUnderWay;
        m_errors.push_back(std::move(error));  // the scene stays as it was
        updateLoading();
      });
      return;
    }
    for(const std::string& note : imported.notes)
      LOGW("Session: %s: %s\n", file.c_str(), note.c_str());
    auto model = std::make_shared<const scene::Model>(std::move(imported.model));
    toUiUnlessStopped(stop, [this, path, model, keepView] {
      --m_importsUnderWay;
      if(!keepView && m_doc.scene->props.empty())
        m_frameOnDraw = true;
      auto              scene = std::make_shared<doc::Scene>(*m_doc.scene);
      const uint32_t    id    = m_nextPropId++;
      const std::string name  = uniqueName(*scene, model->name.empty() ? path.stem().string() : model->name);
      scene->props.push_back(
          {.id = id, .kind = doc::Prop::Kind::Model, .kindName = kModelKind, .name = name, .source = path, .model = model});
      editSelecting(std::move(scene), std::format("Add {}", name), id);
    });
  });
}

uint32_t Session::addCamera() {
  // where the view is, through its lens (a camera's looked through, else the free view's)
  const scene::CameraView& view  = m_doc.stage.view;
  auto                     scene = std::make_shared<doc::Scene>(*m_doc.scene);
  const uint32_t           id    = m_nextPropId++;
  doc::Prop                camera{.id        = id,
                                  .kind      = doc::Prop::Kind::Camera,
                                  .kindName  = kCameraKind,
                                  .name      = uniqueName(*scene, "Camera"),
                                  .placement = lookingAt(view.eye, view.target, glm::mat4(1.0f))};
  camera.camera =
      doc::PropCamera{.lens = view.lens,
                      .targetDistance = std::max(glm::distance(view.eye, view.target), doc::PropCamera::kNearestTarget)};
  const std::string label = std::format("Add {}", camera.name);
  scene->props.push_back(std::move(camera));
  editSelecting(std::move(scene), label, id);
  return id;
}

uint32_t Session::addLight(scene::Light::Type type) {
  using Type                     = scene::Light::Type;
  const scene::CameraView& view  = m_doc.stage.view;
  const glm::vec3          back  = view.eye - view.target;
  const glm::vec3          toEye = glm::length(back) > 0.0f ? glm::normalize(back) : glm::vec3(0.0f, 0.0f, 1.0f);
  const glm::vec3          at    = view.target + kNewLightAbove + toEye * kNewLightTowardEye;
  scene::Light light{.type      = type,
                     .intensity = type == Type::Directional ? kNewLightLux : kNewLightCandela,
                     .size = type == Type::Directional ? scene::Light::directionalSize(kNewLightRadius) : kNewLightRadius};
  const char*    named = type == Type::Point ? "Point light" : type == Type::Spot ? "Spot light" : "Directional light";
  auto           scene = std::make_shared<doc::Scene>(*m_doc.scene);
  const uint32_t id    = m_nextPropId++;
  doc::Prop      lamp{.id        = id,
                      .kind      = doc::Prop::Kind::Light,
                      .kindName  = kLightKind,
                      .name      = uniqueName(*scene, named),
                      .placement = lookingAt(at, view.target, glm::mat4(1.0f))};
  lamp.model              = detail::lightModel(lamp.name, light);
  lamp.light              = doc::PropLight{.light = light};
  const std::string label = std::format("Add {}", lamp.name);
  scene->props.push_back(std::move(lamp));
  editSelecting(std::move(scene), label, id);
  return id;
}

uint32_t Session::addGroup(std::vector<uint32_t> members) {
  writeViewCamera();  // the camera looked through, where the view took it, first
  const doc::Scene&           before = *m_doc.scene;
  const std::vector<uint32_t> roots  = outermost(before, members);
  // at their bottom middle, else where the view looks
  scene::Bounds box;
  for(const uint32_t id : roots)
    if(const auto drawn = propBounds(id)) {
      box.add(drawn->min);
      box.add(drawn->max);
    }
  const glm::vec3 at    = box.empty() ? m_doc.stage.view.target : glm::vec3(box.center().x, box.min.y, box.center().z);
  auto            scene = std::make_shared<doc::Scene>(before);
  const uint32_t  id    = m_nextPropId++;
  scene->props.push_back(
      {.id = id, .kind = doc::Prop::Kind::Group, .kindName = kGroupKind, .name = uniqueName(before, "Group"), .placement = {.translation = at}});
  for(doc::Prop& prop : scene->props)
    if(std::ranges::contains(roots, prop.id))
      moveInto(*scene, prop, id);
  const std::string label = roots.empty()     ? std::format("Add {}", scene->props.back().name) :
                            roots.size() == 1 ? std::format("Group {}", namesOf(before, roots)) :
                                                std::format("Group {} props", roots.size());
  editSelecting(std::move(scene), label, id);
  return id;
}

void Session::ungroup(uint32_t id) {
  writeViewCamera();
  const doc::Scene& before = *m_doc.scene;
  const doc::Prop*  group  = before.find(id);
  if(!group || group->kind != doc::Prop::Kind::Group)
    return;
  auto     scene = std::make_shared<doc::Scene>(before);
  uint32_t first = 0;
  for(doc::Prop& prop : scene->props)
    if(prop.parent == id) {
      moveInto(*scene, prop, group->parent);
      if(first == 0)
        first = prop.id;
    }
  std::erase_if(scene->props, [id](const doc::Prop& prop) { return prop.id == id; });
  editSelecting(std::move(scene), std::format("Ungroup {}", group->name), first);
}

void Session::removeProps(std::vector<uint32_t> ids) {
  writeViewCamera();
  const doc::Scene&  before = *m_doc.scene;
  std::set<uint32_t> going;
  for(const uint32_t id : ids)
    if(before.find(id))
      going.insert(id);
  if(going.empty())
    return;
  // what stood in one that goes stays where it is in the world, in the world (the old app's removeProp);
  // the camera looked through going, the free view, in the same step
  auto scene = std::make_shared<doc::Scene>(before);
  for(doc::Prop& prop : scene->props)
    if(!going.contains(prop.id) && going.contains(prop.parent))
      moveInto(*scene, prop, doc::kNoParent);
  std::erase_if(scene->props, [&](const doc::Prop& prop) { return going.contains(prop.id); });
  if(going.contains(scene->viewCamera))
    scene->viewCamera = 0;
  edit(std::move(scene), std::format("Remove {}", namesOf(before, std::vector<uint32_t>(going.begin(), going.end()))));
}

std::vector<uint32_t> Session::duplicateProps(std::vector<uint32_t> ids) {
  const doc::Scene&           before = *m_doc.scene;
  const std::vector<uint32_t> roots  = outermost(before, ids);
  if(roots.empty())
    return {};
  auto                  scene = std::make_shared<doc::Scene>(before);
  std::vector<uint32_t> copies;
  std::set<uint32_t>    copied;  // each once, through a loop of parents a file may hold too
  // a copy of `from` in `parent`, then of what stands in it in the copy: its model, what reshapes it and
  // what its materials are made from shared, a hidden one read once it is shown as the original would be
  const auto copy = [&](const auto& self, const doc::Prop& from, uint32_t parent) -> uint32_t {
    copied.insert(from.id);
    doc::Prop made = from;
    made.id        = m_nextPropId++;
    made.parent    = parent;
    made.name      = uniqueName(*scene, from.name);
    // a record of its own in the file, made from its original's, as the original's file had it
    const auto given = m_file.ids.given.find(from.id);
    made.copyOf = !from.fileId.empty() ? from.fileId : given != m_file.ids.given.end() ? given->second : from.copyOf;
    made.fileId.clear();
    if(const auto sources = m_materialSources.find(from.id); sources != m_materialSources.end())
      m_materialSources[made.id] = sources->second;
    if(const auto unread = m_unread.find(from.id); unread != m_unread.end())
      m_unread.emplace(made.id, unread->second);
    for(const auto& [key, colour] : std::map(m_pickedColours))
      if(key.first == from.id)
        m_pickedColours[{made.id, key.second}] = colour;
    const uint32_t id = made.id;
    scene->props.push_back(std::move(made));
    for(const doc::Prop& child : before.props)
      if(child.parent == from.id && !copied.contains(child.id))
        self(self, child, id);
    return id;
  };
  for(const uint32_t id : roots)
    copies.push_back(copy(copy, *before.find(id), before.find(id)->parent));
  editSelecting(std::move(scene), std::format("Duplicate {}", namesOf(before, roots)), copies.front());
  return copies;
}

void Session::renameProp(uint32_t id, std::string name) {
  const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
  while(!name.empty() && blank(static_cast<unsigned char>(name.back())))
    name.pop_back();
  name.erase(0, std::ranges::find_if_not(name, blank) - name.begin());
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || name.empty() || name == prop->name)
    return;
  doc::Prop renamed = *prop;
  renamed.name      = name;
  edit(doc::withProp(*m_doc.scene, renamed), std::format("Rename {} as {}", prop->name, name));
}

void Session::setParent(std::vector<uint32_t> ids, uint32_t parent) {
  writeViewCamera();
  const doc::Scene& before = *m_doc.scene;
  if(parent != doc::kNoParent && !before.find(parent))
    return;
  // what stands in another of them goes with it, not out of it
  std::vector<uint32_t> moving;
  for(const uint32_t id : outermost(before, ids)) {
    const doc::Prop* prop = before.find(id);
    // not into itself, nor into what stands in it: a loop
    if(prop && prop->parent != parent && !(parent != doc::kNoParent && doc::standsIn(before, parent, id)))
      moving.push_back(id);
  }
  if(moving.empty())
    return;
  // each where it stands in the world as the scene was, its keys too: its new parent doesn't move (it
  // isn't among them, and what it stands in keeps its place in the world)
  auto scene = std::make_shared<doc::Scene>(before);
  for(doc::Prop& prop : scene->props)
    if(std::ranges::contains(moving, prop.id))
      moveInto(before, prop, parent);
  const doc::Prop* into = before.find(parent);
  edit(std::move(scene), into ? std::format("Put {} in {}", namesOf(before, moving), into->name) :
                                std::format("Take {} out to the world", namesOf(before, moving)));
}

void Session::setShown(std::vector<uint32_t> ids, bool shown) {
  const doc::Scene&     before = *m_doc.scene;
  std::vector<uint32_t> changing;
  for(const uint32_t id : ids)
    if(const doc::Prop* prop = before.find(id); prop && prop->shown != shown && !std::ranges::contains(changing, id))
      changing.push_back(id);
  if(changing.empty())
    return;
  auto scene = std::make_shared<doc::Scene>(before);
  for(doc::Prop& prop : scene->props)
    if(std::ranges::contains(changing, prop.id))
      prop.shown = shown;
  edit(std::move(scene), std::format("{} {}", shown ? "Show" : "Hide", namesOf(before, changing)));
}

void Session::setKindName(uint32_t id, std::string kindName) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->kind != doc::Prop::Kind::Daz || kindName.empty() || kindName == prop->kindName)
    return;
  doc::Prop treated = *prop;
  treated.kindName  = std::move(kindName);
  edit(doc::withProp(*m_doc.scene, treated), std::format("Treat {} as a {}", prop->name, treated.kindName));
}

void Session::aimAt(uint32_t id, uint32_t target) {
  writeViewCamera();
  const doc::Scene& scene = *m_doc.scene;
  const doc::Prop*  prop  = scene.find(id);
  const doc::Prop*  at    = scene.find(target);
  if(!prop || !at || id == target)
    return;
  // the middle of what it draws, else where it stands
  const std::optional<scene::Bounds> drawn = propBounds(target);
  const glm::vec3                    point = drawn ? drawn->center() : glm::vec3(doc::toWorld(scene, *at)[3]);
  const glm::vec3                    from  = glm::vec3(doc::toWorld(scene, *prop)[3]);
  if(!(glm::distance(point, from) > 0.0f))
    return;  // it stands where it would look
  const glm::vec3 ahead  = glm::normalize(point - from);
  const glm::vec3 up     = std::abs(ahead.y) > kNearlyVertical ? glm::vec3(0.0f, 0.0f, -1.0f) : kUp;
  const glm::quat world  = glm::quatLookAt(ahead, up);  // its -Z along `ahead`
  const glm::quat parent = transformOf(worldOf(scene, prop->parent)).rotation;
  doc::Prop       aimed  = *prop;
  aimed.placement.setRotation(glm::normalize(glm::inverse(parent) * world));
  edit(doc::withProp(scene, aimed), std::format("Aim {} at {}", prop->name, at->name));
}

void Session::setLight(uint32_t id, const doc::PropLight& light) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->kind != doc::Prop::Kind::Light || (prop->light && *prop->light == light))
    return;
  doc::Prop lit = *prop;
  lit.light     = light;
  lit.model     = detail::lightModel(lit.name, light.light);
  edit(doc::withProp(*m_doc.scene, lit), std::format("Change {}", prop->name), std::format("light {}", id));
}

void Session::setCamera(uint32_t id, const doc::PropCamera& camera) {
  writeViewCamera();  // its move with the view first, or this would take it back
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->camera || *prop->camera == camera)
    return;
  doc::Prop changed  = *prop;
  changed.camera     = camera;
  const bool locking = camera.locked != prop->camera->locked;
  edit(doc::withProp(*m_doc.scene, changed),
       locking ? std::format("{} {}", camera.locked ? "Lock" : "Unlock", prop->name) :
                 std::format("Change the lens of {}", prop->name),
       locking ? std::string() : std::format("camera {}", id));
}

std::optional<scene::Bounds> Session::propBounds(uint32_t id) const {
  scene::Bounds bounds;
  for(const auto& [prop, drawn] : m_propBounds)
    if(doc::standsIn(*m_doc.scene, prop, id)) {
      bounds.add(drawn.min);
      bounds.add(drawn.max);
    }
  return bounds.empty() ? std::nullopt : std::optional(bounds);
}

std::set<uint32_t> Session::propsDrawn() const {
  // each prop's parent by id, once, so each drawn prop's way up is a lookup a step
  const doc::Scene&            scene = *m_doc.scene;
  std::map<uint32_t, uint32_t> parentOf;
  for(const doc::Prop& prop : scene.props)
    parentOf.emplace(prop.id, prop.parent);
  std::set<uint32_t> drawn;
  for(const auto& [id, bounds] : m_propBounds) {
    uint32_t at = id;
    // up to one counted already, or the world; a loop of parents ends the walk
    for(size_t depth = 0;
        at != doc::kNoParent && depth <= scene.props.size() && parentOf.contains(at) && drawn.insert(at).second; ++depth)
      at = parentOf[at];
  }
  return drawn;
}

void Session::setIsolated(std::vector<uint32_t> ids) {
  std::erase_if(ids, [this](uint32_t id) { return !hasProp(id); });
  if(ids == m_isolated)
    return;
  m_isolated = std::move(ids);
  updateMarkers();
  drawScene();
  documentChanged();  // what shows it reads it again
}

std::vector<uint32_t> Session::isolated() const {
  std::vector<uint32_t> left;
  for(const uint32_t id : m_isolated)
    if(hasProp(id))
      left.push_back(id);
  return left;
}

void Session::frameProps(const std::vector<uint32_t>& ids) {
  std::optional<scene::Bounds> bounds;
  for(const uint32_t id : ids)
    if(const std::optional<scene::Bounds> drawn = propBounds(id)) {
      if(!bounds)
        bounds = scene::Bounds{};
      bounds->add(drawn->min);
      bounds->add(drawn->max);
    }
  if(!bounds || !(m_viewSize.x > 0.0f && m_viewSize.y > 0.0f))
    return;
  // from where the view looks, near enough that it fills the picture as a fit of the scene would
  OrbitCamera fitted;
  fitted.setView(m_camera.view());
  fitted.fit(*bounds, m_framing, m_viewSize.x / m_viewSize.y);
  const scene::CameraView now  = m_camera.view();
  const glm::vec3         back = now.eye - now.target;
  scene::CameraView       view = now;
  view.target                  = bounds->center();
  view.eye = view.target + (glm::length(back) > 0.0f ? glm::normalize(back) : glm::vec3(0.0f, 0.0f, 1.0f)) * fitted.distance();
  setView(view);
}

}  // namespace fv::session
