#include "app/sky_compare.hpp"

#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>

namespace fv::app {

namespace {
// how often it looks at the viewport, ms
constexpr int kPollMs = 50;
// the median of what each frame read
double medianOf(std::vector<double> values) {
  if(values.empty())
    return 0.0;
  std::ranges::nth_element(values, values.begin() + values.size() / 2);
  return values[values.size() / 2];
}
}  // namespace

SkyCompare::SkyCompare(session::Session& session, render::Viewport& viewport, QObject* parent)
    : QObject(parent)
    , m_session(session)
    , m_viewport(viewport) {
  m_timer.setInterval(kPollMs);
  connect(&m_timer, &QTimer::timeout, this, [this] { poll(); });
  m_timer.start();
}

void SkyCompare::poll() {
  if(m_phase == Phase::Done)
    return;
  const render::Viewport::Stats stats = m_viewport.stats();
  if(m_phase == Phase::Opening) {
    if(m_session.sceneInfo().loading || m_session.document().scene->props.empty())
      return;
    m_phase   = Phase::Warm;
    m_samples = 0;
    return;
  }
  // the still started over: timed from here
  if(stats.samples < m_samples || stats.samples == 0) {
    m_started = Clock::now();
    m_traceMs.clear();
  }
  m_samples = stats.samples;
  if(stats.traceMs > 0.0)
    m_traceMs.push_back(stats.traceMs);
  if(stats.idle && stats.samples > 0 && stats.samples >= stats.maxSamples)
    finish();
}

void SkyCompare::finish() {
  const double ms      = std::chrono::duration<double, std::milli>(Clock::now() - m_started).count();
  const double traceMs = medianOf(m_traceMs);
  const auto   next    = [this](Phase phase) {
    m_phase   = phase;
    m_started = Clock::now();
    m_samples = 0;
    m_traceMs.clear();
  };
  switch(m_phase) {
    case Phase::Warm: {
      // the first still, with what starts with it: not timed. Then the studio in place of the file's light
      scene::Surroundings studio = m_session.document().stage.surroundings;
      studio.environment.source  = scene::Environment::Source::Studio;
      m_session.setSurroundings(studio);
      next(Phase::Studio);
      return;
    }
    case Phase::Studio:
      m_studioMs      = ms;
      m_studioTraceMs = traceMs;
      LOGI("Sky compare: the studio's still refined to %u samples in %.0f ms, %.2f ms a sample on the GPU\n", m_samples, ms, traceMs);
      m_session.undo();  // the file's own light back
      next(Phase::File);
      return;
    default:
      break;
  }
  LOGI(
      "Sky compare: the file's still refined to %u samples in %.0f ms, %.2f ms a sample on the GPU: %.2f times the studio's time, "
      "%.2f times its GPU's a sample\n",
      m_samples, ms, traceMs, m_studioMs > 0.0 ? ms / m_studioMs : 0.0, m_studioTraceMs > 0.0 ? traceMs / m_studioTraceMs : 0.0);
  m_phase = Phase::Done;
  m_timer.stop();
}

}  // namespace fv::app
