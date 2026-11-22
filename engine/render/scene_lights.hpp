#pragma once

#include "engine/render/blas_layout.hpp"
#include "engine/render/shaders/shader_io.h"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace fv::render {

/// What the path tracer samples a scene's light from beside its environment and its sun
/// (path_trace.slang): its lights, and its emitting triangles in a table a light sample draws one from
/// by its power. Vulkan-free, so a test can check it.
struct SceneLights {
  std::vector<shaderio::GpuLight> lights;
  /// Their photometric webs (GpuLight::profile), each once however many lights it shapes, kProfileSamples each
  std::vector<float> profiles;
  /// Every emitting triangle as placed: instance by instance in the layout's order, each its BLAS's
  /// emitting parts in order, each part's triangles in order (a hit finds its own from its instance's
  /// first, its part's offset and its index); each kept by its power over the table's, or else its
  /// alias's (Vose's alias method)
  std::vector<shaderio::GpuEmitter> emitters;
  /// Each instance's first emitter (PathFrame::instanceEmitters), shaderio::kNoEmitter for none
  std::vector<uint32_t> instanceEmitters;
  /// Each part table entry's first emitter after its instance's (GpuPart::emitterOffset)
  std::vector<uint32_t> entryEmitters;
};

/// Gathers `scene`'s lights, and its emitting triangles as `layout` instances them. A triangle's power
/// is its area times the light it gives off: its material's emissive's luminance, times its emissive
/// texture's mean (`imageMeans`, one an image of the scene's: imageMean), twice that off both sides.
[[nodiscard]] SceneLights gatherLights(const scene::RenderScene& scene, const BlasLayout& layout, std::span<const glm::vec3> imageMeans);

/// An image's mean colour, linear: its smallest level's (decodeImage's levels are each a box filter of
/// the one above, colour in linear light); white for a format that isn't 8 bits a channel RGBA
[[nodiscard]] glm::vec3 imageMean(const scene::Image& image);

}  // namespace fv::render
