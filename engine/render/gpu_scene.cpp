#include "engine/render/gpu_scene.hpp"

#include "engine/render/blas_layout.hpp"
#include "engine/render/device.hpp"
#include "engine/render/shaders/first_hit_io.h"

#include <nvvk/acceleration_structures.hpp>
#include <nvvk/commands.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <execution>
#include <format>
#include <numeric>
#include <span>

namespace fv::render {

namespace {

constexpr VkBufferUsageFlags2 kGeometryUsage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                               | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT
                                               | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkBufferUsageFlags2 kTableUsage =
    VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT;
constexpr VkBuildAccelerationStructureFlagsKHR kBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess)
{
  const VkMemoryBarrier2 barrier{
      .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
      .srcStageMask  = srcStage,
      .srcAccessMask = srcAccess,
      .dstStageMask  = dstStage,
      .dstAccessMask = dstAccess,
  };
  const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier};
  vkCmdPipelineBarrier2(cmd, &dependency);
}

// AS builds that reuse one scratch buffer must not overlap
void buildToBuildBarrier(VkCommandBuffer cmd)
{
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

}  // namespace

GpuScene::~GpuScene()
{
  destroy();
}

void GpuScene::destroy()
{
  if(!m_alloc)
    return;
  for(nvvk::AccelerationStructure& blas : m_blases)
    m_alloc->destroyAcceleration(blas);
  m_blases.clear();
  m_alloc->destroyAcceleration(m_tlas);
  for(nvvk::Buffer* buffer : {&m_positions, &m_normals, &m_indices, &m_parts, &m_materials, &m_instances})
    m_alloc->destroyBuffer(*buffer);
  m_tlas  = {};
  m_stats = {};
  m_alloc = nullptr;
}

std::string GpuScene::create(const Device& device, nvvk::ResourceAllocator& alloc, nvvk::StagingUploader& uploader,
                             VkCommandPool pool, const scene::Scene& scene)
{
  destroy();
  if(std::string problem = scene.firstProblem(); !problem.empty())
    return problem;
  const auto started = std::chrono::steady_clock::now();
  m_alloc            = &alloc;
  const VkDevice dev = device.context().getDevice();

  // Where every part's vertices and triangles go, packed one after the other
  std::vector<uint32_t> vertexOffset(scene.parts.size()), indexOffset(scene.parts.size());
  size_t                vertices = 0, indices = 0;
  for(size_t p = 0; p < scene.parts.size(); ++p)
  {
    vertexOffset[p] = uint32_t(vertices);
    indexOffset[p]  = uint32_t(indices);
    vertices += scene.parts[p].positions.size();
    indices += scene.parts[p].indices.size();
  }
  auto fail = [&](std::string_view what, VkResult result) {
    destroy();
    return std::format("{} ({})", what, string_VkResult(result));
  };
  VkResult r = alloc.createBuffer(m_positions, vertices * sizeof(glm::vec3), kGeometryUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_normals, vertices * sizeof(glm::vec3), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_indices, indices * sizeof(uint32_t), kGeometryUsage);
  if(r != VK_SUCCESS)
    return fail("the scene's geometry doesn't fit in GPU memory", r);

  // One BLAS a layout entry, each part one of its geometries
  const BlasLayout layout = layOutBlases(scene);
  std::vector<nvvk::AccelerationStructureBuildData> blasBuilds(layout.blases.size());
  VkDeviceSize                                      scratchSize = 0;
  m_blases.resize(layout.blases.size());
  for(size_t b = 0; b < layout.blases.size(); ++b)
  {
    nvvk::AccelerationStructureBuildData& build = blasBuilds[b];
    build.asType                                = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    for(const uint32_t p : layout.blases[b].parts)
    {
      const scene::Part& part = scene.parts[p];
      VkAccelerationStructureGeometryKHR geometry{
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
          .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
          .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
      };
      geometry.geometry.triangles = {
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
          .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
          .vertexData   = {.deviceAddress = m_positions.address + VkDeviceAddress(vertexOffset[p]) * sizeof(glm::vec3)},
          .vertexStride = sizeof(glm::vec3),
          .maxVertex    = uint32_t(part.positions.size() - 1),
          .indexType    = VK_INDEX_TYPE_UINT32,
          .indexData    = {.deviceAddress = m_indices.address + VkDeviceAddress(indexOffset[p]) * sizeof(uint32_t)},
      };
      build.addGeometry(geometry, {.primitiveCount = uint32_t(part.triangleCount())});
    }
    const VkAccelerationStructureBuildSizesInfoKHR sizes = build.finalizeGeometry(dev, kBuildFlags);
    scratchSize = std::max(scratchSize, sizes.buildScratchSize);
    if(r = alloc.createAcceleration(m_blases[b], build.makeCreateInfo()); r != VK_SUCCESS)
      return fail("a BLAS doesn't fit in GPU memory", r);
    m_stats.accelerationBytes += sizes.accelerationStructureSize;
  }

  // The TLAS's instances; a part's table entry is its instance's custom index plus its geometry index
  std::vector<VkAccelerationStructureInstanceKHR> instances;
  instances.reserve(layout.instances.size());
  for(const BlasLayout::Instance& placed : layout.instances)
  {
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform                              = nvvk::toTransformMatrixKHR(placed.toWorld);
    instance.instanceCustomIndex                    = layout.blases[placed.blas].firstEntry;
    instance.mask                                   = 0xFF;
    instance.instanceShaderBindingTableRecordOffset = 0;
    instance.flags                                  = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference         = m_blases[placed.blas].address;
    instances.push_back(instance);
  }
  r = alloc.createBuffer(m_instances, instances.size() * sizeof(VkAccelerationStructureInstanceKHR),
                         VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT
                             | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
  if(r != VK_SUCCESS)
    return fail("the TLAS's instances don't fit in GPU memory", r);
  nvvk::AccelerationStructureBuildData tlasBuild{.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  tlasBuild.addGeometry(tlasBuild.makeInstanceGeometry(instances.size(), m_instances.address));
  const VkAccelerationStructureBuildSizesInfoKHR tlasSizes = tlasBuild.finalizeGeometry(dev, kBuildFlags);
  scratchSize = std::max(scratchSize, tlasSizes.buildScratchSize);
  if(r = alloc.createAcceleration(m_tlas, tlasBuild.makeCreateInfo()); r != VK_SUCCESS)
    return fail("the TLAS doesn't fit in GPU memory", r);
  m_stats.accelerationBytes += tlasSizes.accelerationStructureSize;

  // The part table, in the layout's entry order, and the materials
  std::vector<shaderio::GpuPart> parts;
  parts.reserve(layout.entries.size());
  for(const uint32_t p : layout.entries)
    parts.push_back({.positions = m_positions.address + VkDeviceAddress(vertexOffset[p]) * sizeof(glm::vec3),
                     .normals   = m_normals.address + VkDeviceAddress(vertexOffset[p]) * sizeof(glm::vec3),
                     .indices   = m_indices.address + VkDeviceAddress(indexOffset[p]) * sizeof(uint32_t),
                     .material  = scene.parts[p].material,
                     .pad       = 0});
  std::vector<shaderio::GpuMaterial> materials;
  for(const scene::Material& m : scene.materials)
    materials.push_back({.baseColor = m.baseColor, .metallic = m.metallic, .roughness = m.roughness, .pad0 = 0, .pad1 = 0});
  r = alloc.createBuffer(m_parts, parts.size() * sizeof(shaderio::GpuPart), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_materials, materials.size() * sizeof(shaderio::GpuMaterial), kTableUsage);
  if(r != VK_SUCCESS)
    return fail("the part table doesn't fit in GPU memory", r);

  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &asProperties};
  vkGetPhysicalDeviceProperties2(device.context().getPhysicalDevice(), &properties);
  nvvk::Buffer scratch;
  if(r = alloc.createBuffer(scratch, scratchSize, VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT,
                            VMA_MEMORY_USAGE_AUTO, {}, asProperties.minAccelerationStructureScratchOffsetAlignment);
     r != VK_SUCCESS)
    return fail("the build's scratch memory doesn't fit in GPU memory", r);

  // Every part's geometry copied into its place in staging memory, all parts at once (not packed into
  // one array first), then the tables; then every BLAS and the TLAS built, in one submission. Writing
  // geometry straight into VRAM the CPU can see (resizable BAR) instead halved the copy but made the
  // BLAS build twice as slow on an RTX 4080.
  const std::array<nvvk::Buffer*, 3> geometry = {&m_positions, &m_normals, &m_indices};
  std::array<void*, 3>               to{};
  for(size_t i = 0; i < geometry.size() && r == VK_SUCCESS; ++i)
    r = uploader.appendBufferMapping(*geometry[i], 0, VK_WHOLE_SIZE, to[i]);
  if(r != VK_SUCCESS)
    return fail("the scene's geometry doesn't fit in staging memory", r);
  std::vector<size_t> partOrder(scene.parts.size());
  std::iota(partOrder.begin(), partOrder.end(), size_t(0));
  std::for_each(std::execution::par, partOrder.begin(), partOrder.end(), [&](size_t p) {
    const scene::Part& part = scene.parts[p];
    std::memcpy(static_cast<glm::vec3*>(to[0]) + vertexOffset[p], part.positions.data(), part.positions.size() * sizeof(glm::vec3));
    std::memcpy(static_cast<glm::vec3*>(to[1]) + vertexOffset[p], part.normals.data(), part.normals.size() * sizeof(glm::vec3));
    std::memcpy(static_cast<uint32_t*>(to[2]) + indexOffset[p], part.indices.data(), part.indices.size() * sizeof(uint32_t));
  });
  uploader.appendBuffer(m_instances, 0, std::span(instances));
  uploader.appendBuffer(m_parts, 0, std::span(parts));
  uploader.appendBuffer(m_materials, 0, std::span(materials));

  VkCommandBuffer cmd = nvvk::createSingleTimeCommands(dev, pool);
  uploader.cmdUploadAppended(cmd);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
  for(size_t b = 0; b < blasBuilds.size(); ++b)
  {
    blasBuilds[b].cmdBuildAccelerationStructure(cmd, m_blases[b].accel, scratch.address);
    buildToBuildBarrier(cmd);
  }
  tlasBuild.cmdBuildAccelerationStructure(cmd, m_tlas.accel, scratch.address);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  r = nvvk::endSingleTimeCommands(cmd, dev, pool, device.queue().queue);  // waits
  uploader.releaseStaging(true);
  alloc.destroyBuffer(scratch);
  if(r != VK_SUCCESS)
    return fail("the scene's build failed on the GPU", r);

  m_stats.triangles = scene.placedTriangleCount();
  m_stats.parts     = uint32_t(scene.parts.size());
  m_stats.blases    = uint32_t(m_blases.size());
  m_stats.instances = uint32_t(instances.size());
  m_stats.buildMs   = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  return {};
}

}  // namespace fv::render
