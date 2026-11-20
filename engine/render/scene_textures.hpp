#pragma once

#include <vulkan/vulkan_core.h>

#include <cstdint>

namespace fv::render {

/// The set a scene's textures are read through: set kTextureSet of the path tracer, its binding 0 an
/// array of combined image samplers, as many as the scene has (a variable count, up to kMaxTextures),
/// read by GpuTexture::image. A scene makes its set with a layout of its own, and the pipeline its own
/// alike: Vulkan takes two layouts defined alike as one.
inline constexpr uint32_t kTextureSet = 1;
/// The most textures a scene may have: a figure with its clothes and hair has a hundred or two (the
/// port test's 126); a scene past it is refused
inline constexpr uint32_t kMaxTextures = 4096;

/// Makes the textures' set layout
[[nodiscard]] VkResult makeTextureSetLayout(VkDevice device, VkDescriptorSetLayout& layout);
/// Makes a pool and its one set of `count` textures, none written yet; at least one, as a scene with
/// none binds its set all the same
[[nodiscard]] VkResult makeTextureSet(VkDevice device, VkDescriptorSetLayout layout, uint32_t count, VkDescriptorPool& pool, VkDescriptorSet& set);

}  // namespace fv::render
