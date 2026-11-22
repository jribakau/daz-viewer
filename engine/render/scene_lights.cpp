#include "engine/render/scene_lights.hpp"

#include "engine/scene/color.hpp"

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace fv::render {

namespace {

static_assert(uint32_t(scene::Light::Type::Point) == shaderio::kLightPoint && uint32_t(scene::Light::Type::Spot) == shaderio::kLightSpot
              && uint32_t(scene::Light::Type::Directional) == shaderio::kLightDirectional);
static_assert(scene::LightProfile::kSamples == shaderio::kProfileSamples);

// How bright a colour looks: Rec. 709's weights, which an emitter's power is measured by
constexpr glm::vec3 kLuminance(0.2126f, 0.7152f, 0.0722f);
constexpr float     kUnormMax = 255.0f;

// 1 - cos of an angle, kept accurate for a small one: 2 sin^2 of half of it
float oneMinusCos(float angle) {
  const float s = std::sin(0.5f * angle);
  return 2.0f * s * s;
}

shaderio::GpuLight gpuLight(const scene::PlacedLight& placed) {
  const scene::Light& l           = placed.light;
  const bool          directional = l.type == scene::Light::Type::Directional;
  const float         size        = std::max(l.size, 0.0f);
  // the cones within a quarter turn of the axis, the inner within the outer
  constexpr float kQuarterTurn = 1.57079633f;
  const float     outer        = std::clamp(l.outerCone, 0.0f, kQuarterTurn);
  const float     inner        = std::clamp(l.innerCone, 0.0f, outer);
  return {.position  = glm::vec4(placed.position, directional ? 0.0f : size),
          .direction = glm::vec4(placed.direction, directional ? oneMinusCos(std::min(size, kQuarterTurn)) : 0.0f),
          .intensity = glm::vec4(l.color * std::max(l.intensity, 0.0f), 0.0f),
          .cosOuter  = std::cos(outer),
          .cosInner  = std::cos(inner),
          .type      = uint32_t(l.type),
          .profile   = shaderio::kNoProfile};
}

// Vose's alias method over `weights`, which sum to more than 0: each entry's chance of being kept
// once drawn, else its alias, so one draw takes each by its weight's share
void makeAliases(const std::vector<double>& weights, std::vector<shaderio::GpuEmitter>& emitters) {
  const size_t n     = weights.size();
  double       total = 0.0;
  for(const double w : weights)
    total += w;
  std::vector<double>   scaled(n);
  std::vector<uint32_t> small, large;
  for(size_t i = 0; i < n; ++i) {
    scaled[i] = weights[i] * double(n) / total;
    (scaled[i] < 1.0 ? small : large).push_back(uint32_t(i));
  }
  while(!small.empty() && !large.empty()) {
    const uint32_t s = small.back(), l = large.back();
    small.pop_back();
    emitters[s].p0.w  = float(scaled[s]);
    emitters[s].alias = l;
    scaled[l] -= 1.0 - scaled[s];  // what the short entry's alias gave it
    if(scaled[l] < 1.0) {
      large.pop_back();
      small.push_back(l);
    }
  }
  // what is left is whole, but for rounding
  for(const std::vector<uint32_t>* rest : {&small, &large})
    for(const uint32_t i : *rest) {
      emitters[i].p0.w  = 1.0f;
      emitters[i].alias = i;
    }
}

}  // namespace

glm::vec3 imageMean(const scene::Image& image) {
  const auto format = VkFormat(image.format);
  const bool srgb   = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB || image.decodeSrgb;
  const bool bgra   = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
  const bool rgba   = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM;
  if(!(rgba || bgra) || image.levels.empty())
    return glm::vec3(1.0f);
  const size_t                  last  = image.levels.size() - 1;
  const std::vector<std::byte>& level = image.levels[last];
  const uint32_t                w = std::max(image.width >> last, 1u), h = std::max(image.height >> last, 1u);
  constexpr size_t              kTexelBytes = 4;
  if(level.size() < size_t(w) * h * kTexelBytes)
    return glm::vec3(1.0f);
  glm::dvec3 sum(0.0);
  for(size_t t = 0; t < size_t(w) * h; ++t) {
    const std::byte* texel = level.data() + t * kTexelBytes;
    glm::vec3 c(std::to_integer<uint8_t>(texel[0]), std::to_integer<uint8_t>(texel[1]), std::to_integer<uint8_t>(texel[2]));
    if(bgra)
      std::swap(c.x, c.z);
    sum += glm::dvec3(srgb ? scene::linearFromSrgb(uint32_t(c.x) << 16 | uint32_t(c.y) << 8 | uint32_t(c.z)) : c / kUnormMax);
  }
  glm::vec3 mean = glm::vec3(sum / double(size_t(w) * h));
  // the swizzle the GPU reads it through
  const glm::vec4 texel(mean, 1.0f);
  const auto channel = [&](uint8_t from) { return from < 4 ? texel[from] : from == scene::Image::kOne ? 1.0f : 0.0f; };
  return {channel(image.swizzle[0]), channel(image.swizzle[1]), channel(image.swizzle[2])};
}

SceneLights gatherLights(const scene::RenderScene& scene, const BlasLayout& layout, std::span<const glm::vec3> imageMeans) {
  SceneLights                             out;
  std::vector<const scene::LightProfile*> profiles;  // those in out.profiles, in order
  for(const scene::PlacedLight& light : scene.lights) {
    shaderio::GpuLight gpu = gpuLight(light);
    const auto*        web = light.light.profile.get();
    if(web && light.light.type != scene::Light::Type::Directional && web->samples.size() == shaderio::kProfileSamples) {
      auto found = std::ranges::find(profiles, web);
      if(found == profiles.end()) {
        profiles.push_back(web);
        out.profiles.insert(out.profiles.end(), web->samples.begin(), web->samples.end());
        found = profiles.end() - 1;
      }
      gpu.profile = uint32_t(found - profiles.begin()) * shaderio::kProfileSamples;
    }
    out.lights.push_back(gpu);
  }

  // each entry's emitting triangles before it in its BLAS, the same for every instance of it
  out.entryEmitters.assign(layout.entries.size(), 0);
  std::vector<uint32_t> blasEmitters(layout.blases.size(), 0);
  for(size_t b = 0; b < layout.blases.size(); ++b) {
    const BlasLayout::Blas& blas = layout.blases[b];
    for(size_t g = 0; g < blas.parts.size(); ++g) {
      out.entryEmitters[blas.firstEntry + g] = blasEmitters[b];
      const scene::Part& part                = scene.parts[blas.parts[g]];
      if(scene.materials[part.material].emits())
        blasEmitters[b] += uint32_t(part.triangleCount());
    }
  }

  // every instance's, as it is placed; each triangle's power, from which the table is drawn
  std::vector<double> power;
  out.instanceEmitters.assign(layout.instances.size(), shaderio::kNoEmitter);
  for(size_t i = 0; i < layout.instances.size(); ++i) {
    const BlasLayout::Instance& instance = layout.instances[i];
    if(blasEmitters[instance.blas] == 0)
      continue;
    out.instanceEmitters[i] = uint32_t(out.emitters.size());
    for(const uint32_t p : layout.blases[instance.blas].parts) {
      const scene::Part&     part     = scene.parts[p];
      const scene::Material& material = scene.materials[part.material];
      if(!material.emits())
        continue;
      const scene::Vertices& set      = scene.vertices[part.vertices];
      glm::vec3              radiance = material.emissive;
      if(material.emissiveTexture.image && *material.emissiveTexture.image < imageMeans.size())
        radiance *= imageMeans[*material.emissiveTexture.image];
      const double sides = material.emitsFrontOnly ? 1.0 : 2.0;
      const double shine = double(glm::dot(radiance, kLuminance)) * sides;
      for(size_t t = 0; t < part.triangleCount(); ++t) {
        shaderio::GpuEmitter e{};
        const uint32_t       a = part.indices[t * 3], b = part.indices[t * 3 + 1], c = part.indices[t * 3 + 2];
        const glm::vec3      p0 = glm::vec3(instance.toWorld * glm::vec4(set.positions[a], 1.0f));
        const glm::vec3      p1 = glm::vec3(instance.toWorld * glm::vec4(set.positions[b], 1.0f));
        const glm::vec3      p2 = glm::vec3(instance.toWorld * glm::vec4(set.positions[c], 1.0f));
        e.p0                    = glm::vec4(p0, 0.0f);
        e.p1                    = glm::vec4(p1, 0.0f);
        e.p2                    = glm::vec4(p2, 0.0f);
        if(!set.texCoords.empty()) {
          e.uv0 = set.texCoords[a];
          e.uv1 = set.texCoords[b];
          e.uv2 = set.texCoords[c];
        }
        e.material = part.material;
        out.emitters.push_back(e);
        const double area = 0.5 * double(glm::length(glm::cross(p1 - p0, p2 - p0)));
        power.push_back(std::isfinite(area) ? area * std::max(shine, 0.0) : 0.0);
      }
    }
  }

  double total = 0.0;
  for(const double p : power)
    total += p;
  if(!(total > 0.0)) {
    // nothing gives off any light a sample could find: no table, and no hit weighs against one
    out.emitters.clear();
    std::ranges::fill(out.instanceEmitters, shaderio::kNoEmitter);
    return out;
  }
  // a triangle's share of the power per unit of its area: what a sample's pdf over solid angle is
  // made from, its area cancelling
  for(size_t i = 0; i < out.emitters.size(); ++i) {
    const glm::vec3 p0 = out.emitters[i].p0, p1 = out.emitters[i].p1, p2 = out.emitters[i].p2;
    const double    area = 0.5 * double(glm::length(glm::cross(p1 - p0, p2 - p0)));
    out.emitters[i].p1.w = area > 0.0 ? float(power[i] / area / total) : 0.0f;
  }
  makeAliases(power, out.emitters);
  return out;
}

}  // namespace fv::render
