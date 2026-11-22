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
// A marker's lines' half width, pixels: a line a pixel and a half wide, as thin as reads at a glance
constexpr float kMarkerHalfWidth = 0.75f;
// The most vkCmdUpdateBuffer writes at once, bytes (Vulkan's bound), in whole lines
constexpr VkDeviceSize kMostUpdateBytes = 65536;
constexpr VkDeviceSize kUpdateLines     = kMostUpdateBytes / sizeof(shaderio::GizmoLineGpu);

// The pixels from `lo` to `hi` within a picture of `extent`: its first pixel and the one past its last
std::pair<glm::uvec2, glm::uvec2> pixelsWithin(glm::vec2 lo, glm::vec2 hi, VkExtent2D extent) {
  const glm::vec2 size(float(extent.width), float(extent.height));
  return {glm::uvec2(glm::clamp(lo, glm::vec2(0.0f), size)), glm::uvec2(glm::clamp(glm::ceil(hi), glm::vec2(0.0f), size))};
}

// The picture from what the passes before left it as to what a shader draws on, and back
void pictureToDraw(VkCommandBuffer cmd, VkImage picture) {
  nvvk::cmdImageMemoryBarrier(cmd, {.image     = picture,
                                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
}
void pictureDrawn(VkCommandBuffer cmd, VkImage picture) {
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = picture,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
}

// `lines` into `buffer` in the frame's commands, once the last frame's pass has read it, for the shader
// to read
void uploadLines(VkCommandBuffer cmd, VkBuffer buffer, std::span<const shaderio::GizmoLineGpu> lines) {
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  for(size_t first = 0; first < lines.size(); first += kUpdateLines) {
    const size_t count = std::min<size_t>(kUpdateLines, lines.size() - first);
    vkCmdUpdateBuffer(cmd, buffer, VkDeviceSize(first * sizeof(shaderio::GizmoLineGpu)),
                      VkDeviceSize(count * sizeof(shaderio::GizmoLineGpu)), lines.data() + first);
  }
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}
}  // namespace

std::vector<MarkerRun> markerRunsGpu(std::span<const scene::Marker>       markers,
                                     const scene::RayFrame&               ray,
                                     VkExtent2D                           extent,
                                     std::vector<shaderio::GizmoLineGpu>& lines) {
  lines.clear();
  std::vector<MarkerRun>               runs;
  const glm::vec2                      size(float(extent.width), float(extent.height));
  const std::vector<scene::MarkerLine> laid = scene::markerLines(markers, ray, size);
  for(size_t i = 0; i < laid.size() && lines.size() < kMostMarkerLines;) {
    // a marker's lines, together, over its own pixels: a marker is small, the markers spread over the picture
    const uint32_t marker = laid[i].marker;
    const uint32_t first  = uint32_t(lines.size());
    glm::vec2      lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for(; i < laid.size() && laid[i].marker == marker && lines.size() < kMostMarkerLines; ++i) {
      const shaderio::GizmoLineGpu line{.from = laid[i].from, .to = laid[i].to, .color = markers[marker].color, .halfWidth = kMarkerHalfWidth};
      const glm::vec2 reach(line.halfWidth + kCoverReach);
      lo = glm::min(lo, glm::min(line.from, line.to) - reach);
      hi = glm::max(hi, glm::max(line.from, line.to) + reach);
      lines.push_back(line);
    }
    const auto [origin, past] = pixelsWithin(lo, hi, extent);
    if(past.x > origin.x && past.y > origin.y)
      runs.push_back({.first = first, .count = uint32_t(lines.size()) - first, .origin = origin, .end = past});
  }
  return runs;
}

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
  if(const VkResult r = device.allocator().createBuffer(m_markerLines, sizeof(shaderio::GizmoLineGpu) * kMostMarkerLines,
                                                        VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                                            | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS)
    return std::format("The markers' lines' buffer could not be made ({}).", string_VkResult(r));
  return {};
}

void GizmoPass::deinit() {
  if(!m_device)
    return;
  m_device->allocator().destroyBuffer(m_lines);
  m_device->allocator().destroyBuffer(m_markerLines);
  m_pipeline.deinit();
  m_device = nullptr;
}

void GizmoPass::record(VkCommandBuffer cmd, const Inputs& in) {
  if(!in.picture || in.extent.width == 0 || in.extent.height == 0)
    return;
  recordMarkers(cmd, in);
  recordGizmo(cmd, in);
}

void GizmoPass::recordMarkers(VkCommandBuffer cmd, const Inputs& in) {
  if(m_markers.empty() || !m_markerLines.buffer)
    return;
  std::vector<shaderio::GizmoLineGpu> lines;
  const std::vector<MarkerRun>        runs = markerRunsGpu(m_markers, in.ray, in.extent, lines);
  if(runs.empty())
    return;  // all of them off the picture
  uploadLines(cmd, m_markerLines.buffer, lines);
  pictureToDraw(cmd, in.picture);
  const VkDescriptorImageInfo pictureInfo{.imageView = in.pictureView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {storageImage(kPictureBinding, &pictureInfo)};
  for(size_t r = 0; r < runs.size(); ++r) {
    const MarkerRun& run = runs[r];
    if(r > 0)  // two markers' pixels may overlap: each drawn over the one before
      nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                             VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                             VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    const shaderio::GizmoPush push{.lines = m_markerLines.address + VkDeviceAddress(run.first) * sizeof(shaderio::GizmoLineGpu),
                                   .origin = run.origin,
                                   .size   = glm::uvec2(in.extent.width, in.extent.height),
                                   .count  = std::min(run.count, uint32_t(shaderio::kGizmoMostLines)),
                                   .pad    = 0};
    m_pipeline.dispatch(cmd, writes, &push, {run.end.x - run.origin.x, run.end.y - run.origin.y}, uint32_t(shaderio::kGizmoGroupSide));
  }
  pictureDrawn(cmd, in.picture);
}

void GizmoPass::recordGizmo(VkCommandBuffer cmd, const Inputs& in) {
  if(!m_gizmo.shown || !m_lines.buffer)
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
