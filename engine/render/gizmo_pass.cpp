#include "engine/render/gizmo_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"

#include "gizmo.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvvk/barriers.hpp>
#include <nvvk/resource_allocator.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
#include <limits>

namespace fv::render {

namespace {
constexpr uint32_t kPictureBinding = 0;

static_assert(sizeof(shaderio::GizmoLineGpu) == 48);
static_assert(sizeof(shaderio::GizmoPush) == 32);

// How a handle is drawn lit (under the pointer, dragged): its colour this far toward white, its lines
// this much wider
constexpr float kLitWhite = 0.45f;
constexpr float kLitWidth = 1.5f;
// A ring's far side from the eye, this opaque: there, but behind the near side
constexpr float kBehindOpacity = 0.35f;
// The turn under way (its arc and spokes) and the dot at the centre: a warm white, the arc as wide as a
// lit handle and nearly opaque
constexpr glm::vec3 kArcColor   = glm::vec3(1.0f, 0.86f, 0.45f);
constexpr float     kArcOpacity = 0.9f;
constexpr glm::vec3 kDotColor   = glm::vec3(0.95f, 0.95f, 0.95f);
// A line's width at the least, pixels: thinner and it breaks up as it steps across them
constexpr float kLeastWidth = 1.0f;
// How far past its half width a line is drawn, pixels: gizmoCover fades it out over the half pixel past
// it, and a pixel's centre is half a pixel in from its edge
constexpr float kCoverReach = 1.0f;
// The layers lines are drawn in, the later on top: the rings' far sides, the handles, the lit one, the
// turn under way, the dot at the centre
enum Layer : uint8_t { kFarSides, kHandles, kLitHandle, kTurn, kDot, kLayers };
}  // namespace

std::vector<shaderio::GizmoLineGpu> gizmoLinesGpu(const scene::Gizmo& gizmo, const scene::RayFrame& ray, VkExtent2D extent) {
  const glm::vec2                     size(float(extent.width), float(extent.height));
  const float                         half = std::max(gizmo.width * size.y, kLeastWidth) * 0.5f;
  std::vector<shaderio::GizmoLineGpu> layers[kLayers];
  for(const scene::GizmoLine& line : scene::gizmoLines(gizmo, ray, size)) {
    shaderio::GizmoLineGpu drawn{.from = line.from, .to = line.to, .color = glm::vec4(kDotColor, 1.0f), .halfWidth = half};
    Layer layer = kDot;
    if(line.part == scene::GizmoLine::Part::Handle && line.handle < gizmo.handles.size()) {
      const scene::Gizmo::Handle& handle = gizmo.handles[line.handle];
      const glm::vec3 color = handle.lit ? glm::mix(handle.color, glm::vec3(1.0f), kLitWhite) : handle.color;
      drawn.color           = glm::vec4(color, line.behind ? kBehindOpacity : 1.0f);
      drawn.halfWidth       = handle.lit ? half * kLitWidth : half;
      layer                 = line.behind ? kFarSides : handle.lit ? kLitHandle : kHandles;
    } else if(line.part == scene::GizmoLine::Part::Arc) {
      drawn.color     = glm::vec4(kArcColor, kArcOpacity);
      drawn.halfWidth = half * kLitWidth;
      layer           = kTurn;
    }
    layers[layer].push_back(drawn);
  }
  std::vector<shaderio::GizmoLineGpu> out;
  for(const auto& layer : layers)
    for(const shaderio::GizmoLineGpu& line : layer)
      if(out.size() < shaderio::kGizmoMostLines)
        out.push_back(line);
  return out;
}

std::string GizmoPass::init(Device& device) {
  m_device                                   = &device;
  const VkDescriptorSetLayoutBinding binding = {
      .binding = kPictureBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1};
  if(std::string error = m_pipeline.init(device.context().getDevice(), "gizmo", std::span(&binding, 1),
                                         sizeof(shaderio::GizmoPush), gizmo_slang);
     !error.empty())
    return error;
  // read by the shader through its address, written by the frame's commands (vkCmdUpdateBuffer)
  if(const VkResult r = device.allocator().createBuffer(m_lines, sizeof(shaderio::GizmoLineGpu) * shaderio::kGizmoMostLines,
                                                        VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                                            | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS)
    return std::format("The gizmo's lines' buffer could not be made ({}).", string_VkResult(r));
  return {};
}

void GizmoPass::deinit() {
  if(!m_device)
    return;
  m_device->allocator().destroyBuffer(m_lines);
  m_pipeline.deinit();
  m_device = nullptr;
}

void GizmoPass::record(VkCommandBuffer cmd, const Inputs& in) {
  if(!m_gizmo.shown || !m_lines.buffer || !in.picture || in.extent.width == 0 || in.extent.height == 0)
    return;
  const std::vector<shaderio::GizmoLineGpu> lines = gizmoLinesGpu(m_gizmo, in.ray, in.extent);
  if(lines.empty())
    return;
  // the pixels they cross: their ends' bounds, as wide as the widest, within the picture
  glm::vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
  for(const shaderio::GizmoLineGpu& line : lines) {
    const glm::vec2 reach(line.halfWidth + kCoverReach);
    lo = glm::min(lo, glm::min(line.from, line.to) - reach);
    hi = glm::max(hi, glm::max(line.from, line.to) + reach);
  }
  const glm::uvec2 origin(glm::clamp(lo, glm::vec2(0.0f), glm::vec2(float(in.extent.width), float(in.extent.height))));
  const glm::uvec2 end(glm::clamp(glm::ceil(hi), glm::vec2(0.0f), glm::vec2(float(in.extent.width), float(in.extent.height))));
  if(end.x <= origin.x || end.y <= origin.y)
    return;  // all of it off the picture

  // the lines into the frame's commands, once the last frame's pass has read them
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_lines.buffer, 0, VkDeviceSize(lines.size() * sizeof(shaderio::GizmoLineGpu)), lines.data());
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  // the picture, as the passes before left it, drawn over in place
  nvvk::cmdImageMemoryBarrier(cmd, {.image     = in.picture,
                                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  const shaderio::GizmoPush   push{.lines  = m_lines.address,
                                   .origin = origin,
                                   .size   = glm::uvec2(in.extent.width, in.extent.height),
                                   .count  = uint32_t(lines.size()),
                                   .pad    = 0};
  const VkDescriptorImageInfo pictureInfo{.imageView = in.pictureView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {storageImage(kPictureBinding, &pictureInfo)};
  m_pipeline.dispatch(cmd, writes, &push, {end.x - origin.x, end.y - origin.y}, uint32_t(shaderio::kGizmoGroupSide));
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = in.picture,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
}

}  // namespace fv::render
