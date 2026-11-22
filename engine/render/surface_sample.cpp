#include "engine/render/surface_sample.hpp"

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace fv::render {

namespace {

constexpr float kUnormMax = 255.0f;
// A normal shorter than this has no direction (a triangle of no area)
constexpr float kLeastLength = 1e-12f;
// sRGB's decoding (IEC 61966-2-1): linear below the knee, a power curve above it
constexpr float kSrgbKnee   = 0.04045f;
constexpr float kSrgbSlope  = 12.92f;
constexpr float kSrgbOffset = 0.055f;
constexpr float kSrgbGamma  = 2.4f;

float linearOf(float encoded) {
  const float v = std::clamp(encoded, 0.0f, 1.0f);
  return v <= kSrgbKnee ? v / kSrgbSlope : std::pow((v + kSrgbOffset) / (1.0f + kSrgbOffset), kSrgbGamma);
}

// An 8-bit image's texel at column x, row y (wrapped): its channels 0 to 1, a channel it hasn't 0, its
// alpha 1
glm::vec4 texelAt(const scene::Image& image, uint32_t channels, bool bgra, int x, int y) {
  const auto w = int(image.width), h = int(image.height);
  x = ((x % w) + w) % w;
  y = ((y % h) + h) % h;
  const auto* bytes = reinterpret_cast<const uint8_t*>(image.levels[0].data()) + (size_t(y) * size_t(w) + size_t(x)) * channels;
  glm::vec4 texel(0.0f, 0.0f, 0.0f, 1.0f);
  for(uint32_t c = 0; c < channels; ++c)
    texel[glm::length_t(c)] = float(bytes[c]) / kUnormMax;
  if(bgra)
    std::swap(texel.x, texel.z);
  return texel;
}

// KHR_texture_transform's move of `uv`, as the shaders make it (uvMove): scaled, rotated, then offset
glm::vec2 moved(const scene::TextureRef& ref, glm::vec2 uv) {
  const float c = std::cos(ref.rotation), s = std::sin(ref.rotation);
  return {c * ref.scale.x * uv.x + s * ref.scale.y * uv.y + ref.offset.x,
          -s * ref.scale.x * uv.x + c * ref.scale.y * uv.y + ref.offset.y};
}

glm::vec3 corner(const std::vector<glm::vec3>& values, const glm::uvec3& triangle, const glm::vec3& bary) {
  return values[triangle.x] * bary.x + values[triangle.y] * bary.y + values[triangle.z] * bary.z;
}

}  // namespace

std::optional<glm::vec4> readTexel(const scene::Image& image, glm::vec2 uv, bool colour) {
  uint32_t   channels = 0;
  bool       bgra     = false;
  const auto format   = VkFormat(image.format);
  switch(format) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R8_SRGB:
      channels = 1;
      break;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8_SRGB:
      channels = 2;
      break;
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
      bgra = true;
      [[fallthrough]];
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
      channels = 4;
      break;
    default:
      return std::nullopt;
  }
  if(image.width == 0 || image.height == 0 || image.levels.empty()
     || image.levels[0].size() < size_t(image.width) * image.height * channels)
    return std::nullopt;
  // between the four texels whose centres lie about it
  const float x = uv.x * float(image.width) - 0.5f, y = uv.y * float(image.height) - 0.5f;
  const float x0 = std::floor(x), y0 = std::floor(y);
  const float fx = x - x0, fy = y - y0;
  const auto  at    = [&](int dx, int dy) { return texelAt(image, channels, bgra, int(x0) + dx, int(y0) + dy); };
  glm::vec4   texel = glm::mix(glm::mix(at(0, 0), at(1, 0), fx), glm::mix(at(0, 1), at(1, 1), fx), fy);
  const bool  srgb  = format == VK_FORMAT_R8_SRGB || format == VK_FORMAT_R8G8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB
                      || format == VK_FORMAT_B8G8R8A8_SRGB || image.decodeSrgb;
  if(colour && srgb)
    for(glm::length_t c = 0; c < 3; ++c)
      texel[c] = linearOf(texel[c]);
  // the swizzle the GPU reads it through
  const glm::vec4 read = texel;
  for(glm::length_t c = 0; c < 4; ++c) {
    const uint8_t from = image.swizzle[size_t(c)];
    texel[c]           = from < 4 ? read[from] : from == scene::Image::kOne ? 1.0f : 0.0f;
  }
  return texel;
}

std::optional<SurfaceSample> sampleSurface(const scene::RenderScene& scene,
                                           uint32_t                  placement,
                                           uint32_t                  primitive,
                                           glm::vec2                 barycentrics,
                                           glm::vec3                 eye) {
  if(placement >= scene.placements.size())
    return std::nullopt;
  const scene::Placement& placed = scene.placements[placement];
  if(placed.part >= scene.parts.size())
    return std::nullopt;
  const scene::Part& part = scene.parts[placed.part];
  if(size_t(primitive) * 3 + 2 >= part.indices.size() || part.vertices >= scene.vertices.size()
     || part.material >= scene.materials.size())
    return std::nullopt;
  const scene::Vertices& set      = scene.vertices[part.vertices];
  const scene::Material& material = scene.materials[part.material];
  const glm::uvec3 triangle(part.indices[primitive * 3], part.indices[primitive * 3 + 1], part.indices[primitive * 3 + 2]);
  if(std::max({triangle.x, triangle.y, triangle.z}) >= set.positions.size())
    return std::nullopt;
  const glm::vec3 bary(1.0f - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y);

  SurfaceSample out;
  out.material             = part.material;
  const glm::mat4& toWorld = placed.toWorld;
  out.position             = glm::vec3(toWorld * glm::vec4(corner(set.positions, triangle, bary), 1.0f));
  const glm::vec3 p0 = set.positions[triangle.x], p1 = set.positions[triangle.y], p2 = set.positions[triangle.z];
  const glm::mat3 normals = glm::transpose(glm::inverse(glm::mat3(toWorld)));
  const glm::vec3 wound   = normals * glm::cross(p1 - p0, p2 - p0);
  const glm::vec3 toEye   = eye - out.position;
  out.front               = glm::dot(wound, toEye) >= 0.0f;
  glm::vec3 smooth = set.normals.size() == set.positions.size() ? normals * corner(set.normals, triangle, bary) : wound;
  if(glm::length(smooth) > kLeastLength)
    smooth = glm::normalize(smooth);
  out.normal = glm::dot(smooth, toEye) < 0.0f ? -smooth : smooth;
  if(set.texCoords.size() == set.positions.size())
    out.uv = set.texCoords[triangle.x] * bary.x + set.texCoords[triangle.y] * bary.y + set.texCoords[triangle.z] * bary.z;

  // each factor times its texture, as the path tracer's surface hit reads them
  const auto read = [&](const scene::TextureRef& ref, bool colour, const char* what) -> glm::vec4 {
    if(!ref.image || *ref.image >= scene.images.size() || !scene.images[*ref.image])
      return glm::vec4(1.0f);
    if(const auto texel = readTexel(*scene.images[*ref.image], moved(ref, out.uv), colour))
      return *texel;
    out.unread.emplace_back(what);
    return glm::vec4(1.0f);
  };
  const glm::vec4 base = read(material.baseColorTexture, true, "base colour");
  const glm::vec4 mr   = read(material.metallicRoughnessTexture, false, "metallic-roughness");
  out.baseColor        = glm::vec3(material.baseColor) * glm::vec3(base);
  out.metallic         = material.metallic * mr.z;  // metallic in blue, roughness in green
  out.roughness        = material.roughness * mr.y;
  out.specular         = material.specular * read(material.specularTexture, false, "specular").w;
  out.specularColor = material.specularColor * glm::vec3(read(material.specularColorTexture, true, "specular colour"));
  out.ior           = material.ior;
  out.specular2     = material.specular2 * read(material.specular2Texture, false, "second specular").x;
  out.specular2Roughness =
      material.specular2Roughness * read(material.specular2RoughnessTexture, false, "second specular's roughness").y;
  if(material.alpha != scene::Material::Alpha::Opaque) {
    out.opacity = std::clamp(material.baseColor.w * base.w, 0.0f, 1.0f);
    if(material.alpha == scene::Material::Alpha::Mask)
      out.opacity = out.opacity >= material.alphaCutoff ? 1.0f : 0.0f;
  }
  if(material.emits() && (!material.emitsFrontOnly || out.front))
    out.emission = material.emissive * glm::vec3(read(material.emissiveTexture, true, "emission"));
  return out;
}

}  // namespace fv::render
