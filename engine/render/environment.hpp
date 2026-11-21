#pragma once

#include <glm/glm.hpp>
#include <nvshaders/hdr_io.h.slang>  // shaderio::EnvAccel
#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fv::render {

class Device;

/// How a lat-long environment image is sampled as light, as nvvk samples one loaded from a file
/// (hdr_ibl.cpp's createEnvironmentAccel, which the old renderer's studio went through): each texel
/// picked in proportion to its brightest channel times the solid angle it spans, through an alias
/// table (nvvk::buildEnvAliasmap), and a direction picked uniformly within it.
struct EnvironmentSampling {
  std::vector<glm::vec4>            pixels;  ///< the image, each texel's alpha its directions' pdf over solid angle
  std::vector<::shaderio::EnvAccel> table;   ///< the alias table, an entry a texel, rows from the top
};

/// The sampling of `pixels`, RGBA rows from the top, `width` x `height`. An image with no light has
/// every pdf 0.
EnvironmentSampling environmentSampling(std::span<const glm::vec4> pixels, uint32_t width, uint32_t height);

/// An environment image on the GPU: lat-long RGBA32F with every mip level, as a blurred background
/// reads it (nvpro_core2's smoothHDRBlur), its alpha the pdf a light sample has toward each texel, the
/// sampler that reads it (wrapping round, clamped at the poles), and the alias table light samples
/// pick texels by (EnvironmentSampling).
class EnvironmentMap {
public:
  EnvironmentMap()                                 = default;
  EnvironmentMap(const EnvironmentMap&)            = delete;
  EnvironmentMap& operator=(const EnvironmentMap&) = delete;
  ~EnvironmentMap() { destroy(); }

  /// Uploads `pixels`, RGBA rows from the top, `width` x `height` (their alpha is replaced by the
  /// pdf), with its alias table, and makes its mips by halving (nvvk::cmdGenerateMipmaps), on the
  /// device's queue, waiting for it.
  /// @return what went wrong; empty on success
  [[nodiscard]] std::string create(Device& device, nvvk::ResourceAllocator& alloc, std::span<const glm::vec4> pixels, uint32_t width, uint32_t height);
  /// The same from its sampling, made beforehand (environmentSampling), so the thread that uploads it
  /// doesn't spend the time
  [[nodiscard]] std::string create(Device& device, nvvk::ResourceAllocator& alloc, const EnvironmentSampling& sampling, uint32_t width, uint32_t height);
  void destroy();

  /// The image's view and sampler, in the layout shaders read it in
  const VkDescriptorImageInfo& descriptor() const { return m_image.descriptor; }
  /// The alias table, a storage buffer of ::shaderio::EnvAccel
  VkDescriptorBufferInfo tableDescriptor() const {
    return {.buffer = m_table.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
  }
  uint32_t width() const { return m_image.extent.width; }
  uint32_t height() const { return m_image.extent.height; }

private:
  nvvk::ResourceAllocator* m_alloc  = nullptr;
  VkDevice                 m_device = VK_NULL_HANDLE;
  nvvk::Image              m_image;
  nvvk::Buffer             m_table;
  VkSampler                m_sampler = VK_NULL_HANDLE;
};

}  // namespace fv::render
