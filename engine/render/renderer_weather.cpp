// The renderer's weather: the rain's drops in the air (RainPass), prepared before the path tracer (its clock,
// its shelter map) and drawn over the light after it, and what the path tracer reads each frame of the haze,
// the ground's water, the rain where it lands and the skin's water (render/weather.hpp).
#include "engine/render/renderer.hpp"

#include "engine/render/shaders/shader_io.h"

namespace fv::render {

void Renderer::recordWeather(VkCommandBuffer cmd, VkExtent2D extent, std::chrono::steady_clock::time_point now) {
  const scene::Surroundings& surroundings = m_stage.surroundings;
  const bool                 hasScene     = this->hasScene();
  const scene::RayFrame      ray          = scene::rayFrame(m_stage.view, m_framing, extent.width, extent.height);
  const bool                 ground       = floorDrawn();  // (land round the scene takes the floor's place)
  const float                floor        = groundHeightOf(m_sceneBounds, hasScene);
  const float                water        = surroundings.ground.mode == scene::Ground::Mode::Water ?
                                                std::clamp(surroundings.ground.depthM, 0.0f, scene::Ground::kDeepestM) :
                                                0.0f;
  // the rain: the shelter map over the scene's TLAS (built by now), its clock moved on
  const RainNow rain = m_rain.prepare(cmd, {.surroundings = &surroundings,
                                            .ray          = ray,
                                            .extent       = extent,
                                            .tlas         = hasScene ? m_scene->tlas() : m_emptyTlas.accel,
                                            .hasScene     = hasScene,
                                            .groundHeight = floor + water,
                                            .ground       = ground,
                                            .now          = now});
  static const std::vector<glm::vec3> kNoLamps;
  m_weather = pathWeather(surroundings, {.bounds   = m_sceneBounds,
                                         .hasScene = hasScene,
                                         .floor    = ground,
                                         .eye      = ray.eye,
                                         .lamps    = hasScene ? std::span(m_scene->lamps()) : std::span(kNoLamps),
                                         .water    = hasScene ? m_scene->water() : WaterAddresses{},
                                         .rain     = rain});
}

VkImageView Renderer::composeRain(VkCommandBuffer cmd, VkImageView light, VkImageView denoised, float lightShare, bool sameView) {
  if(!m_rain.active() || !showsLight(displayDrawn()))
    return VK_NULL_HANDLE;  // display values have no rain
  return m_rain.compose(cmd, {.light       = light,
                              .denoised    = denoised,
                              .lightShare  = lightShare,
                              .environment = environmentImage(),
                              .textures    = hasScene() ? m_scene->textureSet() : VK_NULL_HANDLE,
                              .parts       = hasScene() ? m_scene->partTable() : 0,
                              .materials   = hasScene() ? m_scene->materials() : 0,
                              .pathFrame   = m_frameData.address,
                              .lightScale  = m_lightScale,
                              .sameView    = sameView});
}

}  // namespace fv::render
