// The cameras (session.hpp's "cameras"): the view looking through a camera prop and moving it, a locked
// one holding it still, and the cameras' and lights' markers over the picture
#include "engine/session/session.hpp"

#include "engine/scene/color.hpp"
#include "engine/session/session_props.hpp"

#include <algorithm>
#include <format>

namespace fv::session {

namespace {
// The markers' colours (the old renderer's drawHelpers), sRGB-encoded as the picture, with how opaque: a
// camera a cool light grey, a light its own colour, the one selected orange over either
constexpr glm::vec4 kCameraMarker   = glm::vec4(0.85f, 0.88f, 0.92f, 0.9f);
constexpr float     kLightOpacity   = 0.95f;
constexpr glm::vec4 kSelectedMarker = glm::vec4(1.0f, 0.62f, 0.2f, 1.0f);
// A camera's marker's shape when the view's is not known yet: a 35 mm still's
constexpr float kStillAspect = 1.5f;

// The view through a camera standing at `world`: from its eye down its -Z, at the point its target
// distance ahead, through its lens, leaning as it leans
scene::CameraView cameraView(const glm::mat4& world, const doc::PropCamera& camera) {
  return scene::viewThrough(world, camera.targetDistance, camera.lens);
}

// The camera prop `scene` looks through, if it has it; 0 for the free view
uint32_t viewCameraOf(const doc::Scene& scene) {
  const doc::Prop* prop = scene.viewCamera == 0 ? nullptr : scene.find(scene.viewCamera);
  return prop && prop->camera ? prop->id : 0;
}
}  // namespace

void Session::lookThrough(uint32_t id) {
  const doc::Prop* prop = id == 0 ? nullptr : m_doc.scene->find(id);
  if(id == viewCameraOf(*m_doc.scene) || (id != 0 && (!prop || !prop->camera)))
    return;
  auto scene        = std::make_shared<doc::Scene>(*m_doc.scene);
  scene->viewCamera = id;
  // the view follows the camera (followViewCamera), and what shows it reads it again
  edit(std::move(scene), prop ? std::format("Look through {}", prop->name) : std::string("Free view"));
}

void Session::followViewCamera() {
  // another camera, or the free view (an undo, an open, a removal): where the free view is left, to come
  // back to
  if(const uint32_t wanted = viewCameraOf(*m_doc.scene); wanted != m_viewCamera) {
    if(m_viewCamera == 0)
      m_freeView = m_camera.view();
    m_viewCamera      = wanted;
    m_lockedNoticed   = false;
    m_viewCameraAhead = false;
    m_viewCameraSynced.reset();
    if(wanted == 0) {
      m_camera.setView(m_freeView);
      viewMoved();
      return;
    }
  }
  if(m_viewCamera == 0 || m_viewCameraAhead)
    return;  // the free view; or the view ahead of its camera, which goes where it is once the gesture ends
  const doc::Prop& prop  = *m_doc.scene->find(m_viewCamera);
  const glm::mat4  world = doc::toWorld(*m_doc.scene, prop);
  if(m_viewCameraSynced && *m_viewCameraSynced == *prop.camera && world == m_viewCameraWorld)
    return;
  m_viewCameraSynced = *prop.camera;
  m_viewCameraWorld  = world;
  m_camera.setView(cameraView(world, *prop.camera));
  viewMoved();
}

bool Session::viewLocked() {
  const doc::Prop* prop = m_viewCamera == 0 ? nullptr : m_doc.scene->find(m_viewCamera);
  if(!prop || !prop->camera || !prop->camera->locked)
    return false;
  if(!std::exchange(m_lockedNoticed, true))
    m_notices.push_back(
        {.about = Notice::About::View,
         .text = std::format("{} is locked: unlock it in the Scene tab to move it, or go back to the free view.", prop->name)});
  return true;
}

void Session::moveViewCamera(ViewMove move) {
  if(m_viewCamera == 0)
    return;
  // a gesture's moves go into the document once it ends, so a drag's many moves make one version, not
  // one each that every panel reads again
  m_viewCameraAhead = true;
  if(move == ViewMove::Jump)
    writeViewCamera();
}

void Session::endViewGesture() {
  writeViewCamera();
  ++m_viewGesture;
}

void Session::writeViewCamera() {
  if(!std::exchange(m_viewCameraAhead, false))
    return;
  const doc::Prop* prop = m_viewCamera == 0 ? nullptr : m_doc.scene->find(m_viewCamera);
  if(!prop || !prop->camera)
    return;
  // where the view is, leaning as it leans, in what it stands in; its target as far ahead as the view's
  const scene::CameraView view     = m_camera.view();
  const doc::Prop*        parent   = prop->parent == doc::kNoParent ? nullptr : m_doc.scene->find(prop->parent);
  const glm::mat4         toParent = parent ? doc::toWorld(*m_doc.scene, *parent) : glm::mat4(1.0f);
  const glm::mat4         local    = glm::inverse(toParent) * scene::cameraToWorld(view);
  doc::Prop               moved    = *prop;
  moved.placement.translation      = glm::vec3(local[3]);
  glm::mat3 turn(local);
  for(glm::length_t axis = 0; axis < 3; ++axis)
    turn[axis] = glm::normalize(turn[axis]);
  moved.placement.setRotation(glm::normalize(glm::quat_cast(turn)));
  moved.placement.scale        = glm::vec3(1.0f);
  moved.camera->targetDistance = std::max(glm::distance(view.eye, view.target), doc::PropCamera::kNearestTarget);
  moved.camera->lens           = view.lens;
  if(moved.placement == prop->placement && moved.camera == prop->camera)
    return;
  std::shared_ptr<const doc::Scene> version = doc::withProp(*m_doc.scene, moved);
  // the view is where the camera is now: it doesn't follow it back
  m_viewCameraSynced = *moved.camera;
  m_viewCameraWorld  = doc::toWorld(*version, *version->find(moved.id));
  edit(std::move(version), std::format("Move {}", moved.name), std::format("view {} {}", moved.id, m_viewGesture),
       doc::History::Merge::Gesture);
}

bool Session::setViewCameraLens(const scene::Lens& lens) {
  const doc::Prop* prop = m_viewCamera == 0 ? nullptr : m_doc.scene->find(m_viewCamera);
  if(!prop || !prop->camera)
    return false;
  doc::PropCamera camera = *prop->camera;
  camera.lens            = lens;
  setCamera(prop->id, camera);  // the view follows it
  return true;
}

void Session::showView(const scene::CameraView& view) {
  m_camera.setView(view);
  viewMoved();
}

void Session::setMarkersShown(bool shown) {
  m_markersShown = shown;
  updateMarkers();
}

void Session::updateMarkers() {
  std::vector<scene::Marker> markers;
  if(m_markersShown) {
    const doc::Scene& scene = *m_doc.scene;
    // a camera's has the shape of the frame the view is composed for, else of the view
    const float aspect = m_framing.aspect > 0.0f                    ? m_framing.aspect :
                         m_viewSize.x > 0.0f && m_viewSize.y > 0.0f ? m_viewSize.x / m_viewSize.y :
                                                                      kStillAspect;
    using Kind         = scene::Marker::Kind;
    for(const doc::Prop& prop : scene.props) {
      if((!prop.camera && !prop.light) || prop.id == m_viewCamera || !doc::drawn(scene, prop)
         || !detail::isolatedIn(scene, prop, m_isolated))
        continue;
      scene::Marker marker{.kind = Kind::Camera, .prop = prop.id, .toWorld = doc::toWorld(scene, prop), .color = kCameraMarker};
      if(prop.camera) {
        marker.focalLengthMm = prop.camera->lens.focalLengthMm;
        marker.aspect        = aspect;
      } else {
        const scene::Light& light = prop.light->light;
        marker.kind               = light.type == scene::Light::Type::Spot        ? Kind::SpotLight :
                                    light.type == scene::Light::Type::Directional ? Kind::DirectionalLight :
                                                                                    Kind::PointLight;
        marker.cone               = light.outerCone;
        marker.color              = glm::vec4(scene::srgbChannels(scene::srgbFromLinear(light.color)), kLightOpacity);
      }
      if(prop.id == m_selected)
        marker.color = kSelectedMarker;
      markers.push_back(marker);
    }
    // the one selected over the others
    std::ranges::stable_partition(markers, [this](const scene::Marker& marker) { return marker.prop != m_selected; });
  }
  if(markers == m_markersSent)
    return;
  m_markersSent = markers;
  m_display.setMarkers(std::move(markers));
}

std::optional<uint32_t> Session::markerAt(glm::vec2 at) const {
  if(m_markersSent.empty() || !(m_viewSize.x > 0.0f && m_viewSize.y > 0.0f))
    return std::nullopt;
  return scene::markerAt(m_markersSent, viewRay(), m_viewSize, at * m_viewSize, scene::Marker::kPickReach);
}

}  // namespace fv::session
