#include "engine/io/scene_file.hpp"

#include "engine/core/mapped_file.hpp"

#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <cmath>
#include <format>
#include <limits>

namespace fv::io {

namespace {

using Json = nlohmann::json;

// The newest scene file version this reader knows (sceneFile.ts's SCENE_VERSION); a newer one is
// read as far as it goes, with a note
constexpr int kSceneVersion = 3;
// A free view's up this close to +Y (the distance between unit vectors) is upright: a saved float's
// noise isn't a lean, and a lean this small wouldn't show
constexpr float kUprightTolerance = 1e-4f;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::optional<float> numberOf(const Json* value) {
  if(!value || !value->is_number())
    return std::nullopt;
  // read wide: a double past a float's range has no float to become
  const double number = value->get<double>();
  if(!std::isfinite(number) || std::abs(number) > double(std::numeric_limits<float>::max()))
    return std::nullopt;
  return float(number);
}

std::optional<glm::vec3> vec3Of(const Json* value) {
  if(!value || !value->is_array() || value->size() != 3)
    return std::nullopt;
  glm::vec3 v;
  for(glm::length_t i = 0; i < 3; ++i) {
    const auto component = numberOf(&(*value)[size_t(i)]);
    if(!component)
      return std::nullopt;
    v[i] = *component;
  }
  return v;
}

std::string stringOf(const Json* value) {
  return value && value->is_string() ? value->get<std::string>() : std::string();
}

bool isTrue(const Json* value) {
  return value && value->is_boolean() && value->get<bool>();
}

void readView(const Json& file, SceneFile& out) {
  const Json* view = member(file, "view");
  if(!view)
    return;
  if(const Json* active = member(*view, "active"); active && !active->is_null())
    out.notes.push_back(std::format("the view looks through camera {}, which isn't read yet: the free view stands in", active->dump()));
  const Json* free = member(*view, "free");
  if(!free)
    return;
  const auto eye    = vec3Of(member(*free, "position"));
  const auto target = vec3Of(member(*free, "target"));
  if(!eye || !target) {
    out.notes.push_back("the free view's position or target isn't three numbers: it isn't used");
    return;
  }
  scene::CameraView camera{.eye = *eye, .target = *target};
  // negated, so an up of no length (whose normal is NaN) is noted too
  if(const auto up = vec3Of(member(*free, "up")); up && !(glm::distance(glm::normalize(*up), glm::vec3(0, 1, 0)) <= kUprightTolerance))
    out.notes.push_back("the free view leans (its up isn't +Y): the camera is kept upright");
  if(const Json* lens = member(*free, "lens")) {
    if(const auto focalLength = numberOf(member(*lens, "focalLength")); focalLength && *focalLength > 0.0f)
      camera.focalLengthMm = *focalLength;
    if(isTrue(member(*lens, "dof")))
      out.notes.push_back("depth of field isn't drawn yet");
  }
  out.view = camera;
}

void readLook(const Json& file, SceneFile& out) {
  const Json* raster = member(file, "raster");
  if(!raster)
    return;
  if(const std::string toneMap = stringOf(member(*raster, "toneMap")); !toneMap.empty() && toneMap != "aces")
    out.notes.push_back(std::format("the {} tone map isn't drawn yet: ACES stands in", toneMap));
  if(stringOf(member(*raster, "exposureMode")) == "physical")
    out.notes.push_back("physical exposure (shutter, ISO) isn't read yet: the simple exposure stands in");
  if(const auto exposure = numberOf(member(*raster, "exposure")); exposure && *exposure > 0.0f)
    out.look.exposure = *exposure;
  if(const std::string ground = stringOf(member(*raster, "ground")); !ground.empty() && ground != "none")
    out.notes.push_back(std::format("the ground ({}) isn't drawn yet", ground));
}

void noteTheRest(const Json& file, SceneFile& out) {
  if(const Json* props = member(file, "props"); props && props->is_array() && !props->empty())
    out.notes.push_back(std::format("its {} prop(s) aren't loaded yet: open a glTF of the scene beside it", props->size()));
  if(const Json* lighting = member(file, "lighting"); lighting && lighting->is_object()) {
    const std::string source = stringOf(member(*lighting, "envSource"));
    out.notes.push_back(source.empty() ? "its lighting isn't drawn yet" : std::format("its lighting ({}) isn't drawn yet", source));
  }
  // a backdrop of no kind, or "none", is nothing to draw
  if(const Json* backdrop = member(file, "backdrop")) {
    if(const std::string kind = stringOf(member(*backdrop, "kind")); !kind.empty() && kind != "none")
      out.notes.push_back(std::format("its backdrop ({}) isn't drawn yet", kind));
  }
}

}  // namespace

SceneFile readSceneFile(const std::filesystem::path& path) {
  SceneFile  out;
  const auto fail = [&](std::string_view what) {
    out       = {};
    out.error = std::format("{}: {}", path.filename().string(), what);
    return out;
  };

  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok()) {
    out.error = file.error();
    return out;
  }
  Json json;
  try {
    const auto* text = reinterpret_cast<const char*>(file.bytes().data());
    json             = Json::parse(text, text + file.bytes().size());
  } catch(const Json::parse_error& error) {
    return fail(error.what());
  }
  const auto version = numberOf(member(json, "version"));
  if(!version)
    return fail("it isn't a Figure Viewer scene (no version)");
  if(*version > float(kSceneVersion))
    out.notes.push_back(std::format("it is version {}, newer than this app knows ({}): read as far as it goes", *version, kSceneVersion));

  readView(json, out);
  readLook(json, out);
  noteTheRest(json, out);
  return out;
}

}  // namespace fv::io
