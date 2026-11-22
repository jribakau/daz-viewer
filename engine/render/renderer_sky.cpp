// The renderer's physical sky: what the frame lights with under it (Sky), the look its light is developed
// through (the exposure following the sun and the clouds), and the light's scale at night.
#include "engine/render/renderer.hpp"

#include <cmath>

namespace fv::render {

namespace {
// The light's scale (PathFrame::lightScale) for an exposure (the old renderer's preExposure): from this
// exposure up, the nearest whole power of four, so a night's light, a millionth of the day's, keeps its
// digits in the moving view's half floats; under it the light as it is
constexpr float kScaledFrom = 256.0f;
constexpr float kScaleStep  = 4.0f;

float lightScaleFor(float exposure) {
  if(!(exposure >= kScaledFrom))
    return 1.0f;
  return std::pow(kScaleStep, std::round(std::log(exposure) / std::log(kScaleStep)));
}
}  // namespace

VkDescriptorImageInfo Renderer::environmentImage() const {
  return m_skyDrawn ? m_sky.lighting() : environmentMap().descriptor();
}

float Renderer::skyExposureFactor() const {
  const float exposure = m_stage.look.exposure;
  return exposure > 0.0f ? scene::skyExposure(m_stage.surroundings, exposure, m_cloudReading) / exposure : 1.0f;
}

scene::Look Renderer::developedLook() const {
  scene::Look look = m_stage.look;
  look.exposure    = scene::skyExposure(m_stage.surroundings, look.exposure, m_cloudReading) / m_lightScale;
  return look;
}

void Renderer::recordSky(VkCommandBuffer cmd, std::chrono::steady_clock::time_point now) {
  // over land round the scene (a planet's ground, a meadow's) the sky's air bounces off the land's colour
  const std::optional<glm::vec3> land = hasScene() && m_scene->world() ? std::optional(m_scene->world()->albedo) : std::nullopt;
  const Sky::Drawn drawn = m_sky.record(cmd, m_stage.surroundings, now, land);
  // the sky drawn from this frame on, or no longer; or a settled bake in place of a drag's
  if(drawn.on != m_skyDrawn || drawn.lightChanged)
    lightChanged(false);
  m_skyDrawn = drawn.on;
  // the light kept at a scale for its exposure: one moved past a step starts the still over
  scene::Look metered = m_stage.look;
  metered.exposure    = scene::skyExposure(m_stage.surroundings, metered.exposure, m_cloudReading);
  const float scale   = showsLight(displayDrawn()) ? lightScaleFor(metered.toneMapExposure()) : 1.0f;
  if(scale != m_lightScale) {
    m_lightScale = scale;
    lightChanged(false);
  }
}

}  // namespace fv::render
