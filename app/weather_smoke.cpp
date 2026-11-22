#include "app/weather_smoke.hpp"

#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>

namespace fv::app {

namespace {
// how often it looks at the viewport, ms
constexpr int kPollMs = 50;
// the weather it puts on: a room's haze thinning over two metres, in patches; heavy rain in a breeze; a floor
// with puddles; and a downpour on the skin
constexpr float kHazeVisibilityM = 40.0f;
constexpr float kHazeHeightM     = 2.0f;
constexpr float kHazePatches     = 0.5f;
constexpr float kRainMmH         = 10.0f;
constexpr float kRainWindMs      = 3.0f;
constexpr float kFloorWet        = 0.6f;
constexpr float kSkinAmount      = 1.0f;
// the samples of a still each phase times before it goes on (or its whole still, if it takes fewer)
constexpr uint32_t kTimedSamples = 32;
// the most the weather's still is waited on, s: past it the run says what it has
constexpr double kMostWaitS = 20.0;

double medianOf(std::vector<double> values) {
  if(values.empty())
    return 0.0;
  std::ranges::nth_element(values, values.begin() + values.size() / 2);
  return values[values.size() / 2];
}
}  // namespace

WeatherSmoke::WeatherSmoke(session::Session& session, render::Viewport& viewport, QObject* parent)
    : QObject(parent)
    , m_session(session)
    , m_viewport(viewport) {
  m_timer.setInterval(kPollMs);
  connect(&m_timer, &QTimer::timeout, this, [this] { poll(); });
  m_timer.start();
}

void WeatherSmoke::poll() {
  if(m_phase == Phase::Done)
    return;
  const render::Viewport::Stats stats = m_viewport.stats();
  if(m_phase == Phase::Opening) {
    if(m_session.sceneInfo().loading || m_session.document().scene->props.empty())
      return;
    m_phase   = Phase::Clear;
    m_samples = 0;
    m_started = Clock::now();
    return;
  }
  if(stats.samples < m_samples || stats.samples == 0)
    m_traceMs.clear();  // the still started over
  m_samples = stats.samples;
  if(stats.traceMs > 0.0)
    m_traceMs.push_back(stats.traceMs);
  const bool refined = stats.samples > 0 && (stats.samples >= stats.maxSamples || stats.samples >= kTimedSamples);

  if(m_phase == Phase::Clear) {
    if(!refined)
      return;
    m_clearMs = medianOf(m_traceMs);
    // the weather on, an undo step each, as the tabs make them
    scene::Surroundings weather = m_session.document().stage.surroundings;
    weather.haze = {.on = true, .visibilityM = kHazeVisibilityM, .glow = scene::Haze::kDefaultGlow, .heightM = kHazeHeightM, .patches = kHazePatches};
    weather.rain = {.on = true, .rateMmH = kRainMmH, .windMs = kRainWindMs, .falling = true};
    if(weather.ground.mode == scene::Ground::Mode::Floor)
      weather.ground.wet = kFloorWet;
    m_session.setSurroundings(weather);
    ++m_steps;
    for(const doc::Prop& prop : m_session.document().scene->props)
      if(prop.kind == doc::Prop::Kind::Daz && prop.figure) {
        m_figure = prop.id;
        m_session.setSkinRain(prop.id, {.on = true, .amount = kSkinAmount});
        ++m_steps;
        break;
      }
    LOGI("Weather: haze, rain%s%s put on\n", weather.ground.wet > 0.0f ? ", a wet floor" : "",
         m_figure ? " and rain on a figure's skin" : "");
    m_phase   = Phase::Weather;
    m_started = Clock::now();
    m_traceMs.clear();
    m_samples = 0;
    return;
  }
  // the skin's pass, once it lands
  const session::Session::SkinRainStats skin = m_figure ? m_session.skinRainStats(m_figure) : session::Session::SkinRainStats{};
  if(m_figure && !skin.busy && skin.landed > 0 && !std::exchange(m_skinSaid, true))
    LOGI("Weather: the rain left %d beads and %d tracks on the skin (%d drops landed, %d ran, %d dripped off)\n",
         skin.beads, skin.tracks, skin.landed, skin.runs, skin.dripped);
  const bool waited = std::chrono::duration<double>(Clock::now() - m_started).count() > kMostWaitS;
  if(!(refined && (!m_figure || m_skinSaid)) && !waited)
    return;
  const double weatherMs = medianOf(m_traceMs);
  LOGI("Weather: a sample of the still %.2f ms on the GPU with the weather, %.2f ms without: %.2f times%s\n", weatherMs,
       m_clearMs, m_clearMs > 0.0 ? weatherMs / m_clearMs : 0.0, refined ? "" : " (the still not refined in time)");
  for(int i = 0; i < m_steps; ++i)
    m_session.undo();
  LOGI("Weather: undone, the haze %s and the rain %s\n", m_session.document().stage.surroundings.haze.on ? "on" : "off",
       m_session.document().stage.surroundings.rain.on ? "on" : "off");
  m_phase = Phase::Done;
  m_timer.stop();
}

}  // namespace fv::app
