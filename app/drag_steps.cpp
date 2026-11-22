#include "app/drag_steps.hpp"

#include "engine/daz/editable.hpp"
#include "engine/daz/pose.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <format>

namespace fv::app {

namespace {
// How often it looks whether the step on its way is drawn, ms: well under a step's time
constexpr int kPollMs = 5;
// What is dragged where the figure has it (Genesis 9's): a dial of the body's shape and the left upper
// arm's bend; else its first dial and its first bone that bends
constexpr std::string_view kDial = "body_bs_ProportionChestWidth";
constexpr std::string_view kBone = "l_upperarm";
// The rotation axis of the bone it bends (z: the upper arm's bend), else of the first bone that has one
constexpr uint8_t kBendAxis = 2;
// Each step's move: a dial's value, a bone's turn in degrees, a roughness, and a move in metres
constexpr float kDialStep         = 0.08f;
constexpr float kTurnStep         = -3.0f;
constexpr float kRoughnessFrom    = 0.3f;
constexpr float kRoughnessStep    = 0.04f;
constexpr float kMoveStep         = 0.01f;
constexpr char  kRoughnessLabel[] = "Roughness";
// How long the bone waits before it is bent again: past the polish's delay after a drag, and its build
// under way (it goes first, and the next step is made on it)
constexpr auto kPolishWait = render::Viewport::kPolishDelay * 4;
}  // namespace

DragSteps::DragSteps(session::Session& session, int steps, QObject* parent)
    : QObject(parent)
    , m_session(session)
    , m_steps(std::max(steps, 1)) {
  connect(&m_timer, &QTimer::timeout, this, &DragSteps::poll);
  m_timer.start(kPollMs);
}

int DragSteps::stepsOfKind() const {
  return m_kind == Kind::Show ? 2 * m_steps : m_steps;
}

void DragSteps::poll() {
  if(std::chrono::steady_clock::now() < m_waitUntil)
    return;
  const session::Session::SceneInfo& scene = m_session.sceneInfo();
  // a hide's step (Show's even ones) may draw nothing: the figure was all there was
  const bool hiding = m_kind == Kind::Show && m_step >= 0 && m_step % 2 == 0;
  if(scene.loading || (scene.triangles == 0 && !hiding))
    return;  // the scene, or the step, is still on its way
  if(m_step >= 0 && !hiding)
    m_drawn.push_back(
        {.drawnMs = scene.drawnMs, .flattenMs = scene.flattenMs, .buildMs = scene.buildMs, .shapedMs = scene.shapedMs});
  // the next step, or the next kind
  while(m_kind != Kind::Done) {
    if(++m_step < stepsOfKind() && set(m_step))
      return;
    if(!m_drawn.empty())
      report();
    m_drawn.clear();
    m_step = -1;
    m_kind = Kind(int(m_kind) + 1);
    if(m_kind == Kind::Repose) {
      m_waitUntil = std::chrono::steady_clock::now() + kPolishWait;  // the polish first
      return;
    }
  }
  LOGI("Drag steps: done\n");
  m_timer.stop();
}

bool DragSteps::set(int step) {
  const doc::Scene& document = *m_session.document().scene;
  const auto figure = std::ranges::find_if(document.props, [](const doc::Prop& prop) { return prop.figure != nullptr; });
  if(figure == document.props.end())
    return false;
  m_prop           = figure->id;
  using Merge      = doc::History::Merge;
  const auto count = float(step + 1);
  switch(m_kind) {
    case Kind::Dial: {
      std::string name = figure->figure->nameOf(kDial);
      if(name.empty() && !figure->figure->dials().empty())
        name = figure->figure->dials().front().name;
      if(name.empty())
        return false;
      m_what = name;
      m_session.setDials(m_prop, {{name, count * kDialStep}}, "Set " + name, "drag steps dial", Merge::Gesture);
      return true;
    }
    case Kind::Pose:
    case Kind::Repose: {
      const daz::PoseRig&  rig  = figure->figure->poseRig();
      const daz::PoseBone* bone = rig.find(kBone);
      for(size_t b = 0; !bone && b < rig.bones.size(); ++b)
        if(rig.bones[b].find(daz::Motion::Rotation, kBendAxis))
          bone = &rig.bones[b];
      if(!bone || !bone->find(daz::Motion::Rotation, kBendAxis))
        return false;
      m_what            = bone->label;
      const float turns = m_kind == Kind::Repose ? count + float(m_steps) : count;  // on from where the drag left it
      const daz::PoseValue value{.bone = bone->id, .motion = daz::Motion::Rotation, .axis = kBendAxis, .value = turns * kTurnStep};
      m_session.setPose(m_prop, std::span(&value, 1), "Set " + bone->label, "drag steps pose", Merge::Gesture);
      return true;
    }
    case Kind::Material: {
      if(figure->model->materials.empty())
        return false;
      m_what                  = figure->model->materials.front().name + " roughness";
      const std::string error = m_session.setMaterialValues(
          m_prop, {0}, {{std::string(scene::edit::kRoughness), scene::EditValue(kRoughnessFrom + float(step) * kRoughnessStep)}},
          kRoughnessLabel);
      return error.empty();
    }
    case Kind::Move: {
      m_what                     = figure->name + " moved";
      scene::Transform placement = figure->placement;
      placement.translation.x += kMoveStep;
      m_session.setPlacement(m_prop, placement);
      return true;
    }
    case Kind::Show: {
      m_what = figure->name + " shown again";
      m_session.setShown(m_prop, step % 2 == 1);
      return true;
    }
    case Kind::Done:
      break;
  }
  return false;
}

void DragSteps::report() const {
  const auto median = [&](double Drawn::* of) {
    std::vector<double> values;
    for(const Drawn& d : m_drawn)
      values.push_back(d.*of);
    std::ranges::sort(values);
    return values[values.size() / 2];
  };
  const auto [least, most]              = std::ranges::minmax(m_drawn, {}, &Drawn::drawnMs);
  static constexpr const char* kNames[] = {"dial", "pose", "pose after a polish", "material", "move", "show"};
  LOGI(
      "Drag steps: %s %s: %zu steps, each drawn %.1f ms after it was set on median (%.1f to %.1f ms); reshaped in %.1f ms, "
      "posed in %.1f ms, built in %.1f ms on median\n",
      kNames[size_t(m_kind)], m_what.c_str(), m_drawn.size(), median(&Drawn::drawnMs), least.drawnMs, most.drawnMs,
      m_kind == Kind::Dial || m_kind == Kind::Pose || m_kind == Kind::Repose ? median(&Drawn::shapedMs) : 0.0,
      median(&Drawn::flattenMs), median(&Drawn::buildMs));
}

}  // namespace fv::app
