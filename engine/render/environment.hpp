#pragma once

#include <glm/glm.hpp>
#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstdint>
#include <span>
#include <string>

namespace fv::render {

class Device;

/// An environment image on the GPU: lat-long RGBA32F with every mip level, as a blurred background
/// reads it (nvpro_core2's smoothHDRBlur), and the sampler that reads it: wrapping round, clamped at
/// the poles.
class EnvironmentMap {
public:
  EnvironmentMap()                                 = default;
  EnvironmentMap(const EnvironmentMap&)            = delete;
  EnvironmentMap& operator=(const EnvironmentMap&) = delete;
  ~EnvironmentMap() { destroy(); }

  /// Uploads `pixels`, RGBA rows from the top, `width` x `height`, and makes its mips by halving
  /// (nvvk::cmdGenerateMipmaps), on the device's queue, waiting for it.
  /// @return what went wrong; empty on success
  [[nodiscard]] std::string create(Device& device, nvvk::ResourceAllocator& alloc, std::span<const glm::vec4> pixels, uint32_t width, uint32_t height);
  void destroy();

  /// The image's view and sampler, in the layout shaders read it in
  const VkDescriptorImageInfo& descriptor() const { return m_image.descriptor; }
  uint32_t                     width() const { return m_image.extent.width; }
  uint32_t                     height() const { return m_image.extent.height; }

private:
  nvvk::ResourceAllocator* m_alloc  = nullptr;
  VkDevice                 m_device = VK_NULL_HANDLE;
  nvvk::Image              m_image;
  VkSampler                m_sampler = VK_NULL_HANDLE;
};

}  // namespace fv::render
