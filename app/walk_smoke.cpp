#include "app/walk_smoke.hpp"

#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

namespace fv::app {

namespace {
// How often it looks at the session and moves the keys on, ms
constexpr int kPollMs = 50;
// The walk, seconds from setting off: ahead at a walk, then a light run curving to the right, then the
// keys let go, standing at ease, then it stops
constexpr double kRunFromS   = 2.0;
constexpr double kLetGoFromS = 4.0;
constexpr double kStopAtS    = 5.0;
}  // namespace

WalkSmoke::WalkSmoke(session::Session& session, QObject* parent)
    : QObject(parent)
    , m_session(session) {
  m_timer.setInterval(kPollMs);
  connect(&m_timer, &QTimer::timeout, this, [this] { poll(); });
  m_timer.start();
}

void WalkSmoke::poll() {
  if(m_phase == Phase::Done)
    return;
  if(m_phase == Phase::Opening) {
    const session::Session::SceneInfo& scene = m_session.sceneInfo();
    if(scene.loading || scene.triangles == 0)
      return;  // the scene is still on its way
    for(const doc::Prop& prop : m_session.document().scene->props)
      if(prop.figure && prop.shaping) {
        m_figure = prop.id;
        break;
      }
    if(m_figure == 0 || !m_session.startWalking(m_figure)) {
      LOGE("Walk: the scene has no DAZ figure that can walk\n");
      m_phase = Phase::Done;
      return;
    }
    m_session.setWalkInput({.move = {0.0f, 1.0f}});
    m_drawn   = m_session.sceneInfo().drawn;
    m_started = Clock::now();
    m_phase   = Phase::Walking;
    return;
  }
  const double since = std::chrono::duration<double>(Clock::now() - m_started).count();
  if(since < kRunFromS)
    return;
  if(since < kLetGoFromS) {
    m_session.setWalkInput({.move = {0.5f, 1.0f}, .run = true});
    return;
  }
  if(since < kStopAtS) {
    m_session.setWalkInput({});
    return;
  }
  const doc::Prop* prop  = m_session.document().scene->find(m_figure);
  const uint64_t   drawn = m_session.sceneInfo().drawn - m_drawn;
  const glm::vec3  went  = prop ? prop->placement.translation : glm::vec3(0.0f);
  LOGI(
      "Walk: %llu frames drawn in %.1f s while it walked, %.1f a second; it went to (%.2f, %.2f, %.2f) m; its last reshape "
      "took %.0f ms\n",
      static_cast<unsigned long long>(drawn), since, double(drawn) / since, went.x, went.y, went.z,
      m_session.sceneInfo().shapedMs);
  m_session.stopWalking();
  LOGI("Walk: stopped, the step \"%s\"\n", m_session.history().undoLabel().c_str());
  m_session.undo();
  const doc::Prop* back = m_session.document().scene->find(m_figure);
  const glm::vec3  at   = back ? back->placement.translation : glm::vec3(0.0f);
  LOGI("Walk: undone, it stands at (%.2f, %.2f, %.2f) m\n", at.x, at.y, at.z);
  m_phase = Phase::Done;
  m_timer.stop();
}

}  // namespace fv::app
