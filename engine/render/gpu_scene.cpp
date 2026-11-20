#include "engine/render/gpu_scene.hpp"

#include "engine/render/blas_layout.hpp"
#include "engine/render/device.hpp"
#include "engine/render/shaders/first_hit_io.h"

#include <nvvk/acceleration_structures.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>

namespace fv::render {

namespace {

constexpr VkBufferUsageFlags2 kGeometryUsage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT
                                               | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT
                                               | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkBufferUsageFlags2 kTableUsage =
    VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT;
constexpr VkBuildAccelerationStructureFlagsKHR kBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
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
void buildToBuildBarrier(VkCommandBuffer cmd) {
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

template <typename T>
std::span<const std::byte> bytesOf(const std::vector<T>& values) {
  return std::as_bytes(std::span(values));
}

}  // namespace

struct GpuScene::Pending {
  std::vector<nvvk::AccelerationStructureBuildData> blasBuilds;
  nvvk::AccelerationStructureBuildData              tlasBuild{.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  // the tables, kept until they are copied in
  std::vector<VkAccelerationStructureInstanceKHR> instances;
  std::vector<shaderio::GpuPart>                  parts;
  std::vector<shaderio::GpuMaterial>              materials;
};

GpuScene::GpuScene() = default;

GpuScene::~GpuScene() {
  destroy();
}

void GpuScene::destroy() {
  if(!m_alloc)
    return;
  for(nvvk::AccelerationStructure& blas : m_blases)
    m_alloc->destroyAcceleration(blas);
  m_blases.clear();
  m_alloc->destroyAcceleration(m_tlas);
  for(nvvk::Buffer* buffer : {&m_positions, &m_normals, &m_indices, &m_parts, &m_materials, &m_instances, &m_scratch})
    m_alloc->destroyBuffer(*buffer);
  m_pending.reset();
  m_tlas  = {};
  m_stats = {};
  m_alloc = nullptr;
}

std::string GpuScene::create(const Device& device, nvvk::ResourceAllocator& alloc, const scene::RenderScene& scene, std::vector<Upload>& uploads) {
  destroy();
  if(std::string problem = scene.firstProblem(); !problem.empty())
    return problem;
  m_alloc                = &alloc;
  m_pending              = std::make_unique<Pending>();
  Pending&       pending = *m_pending;
  const VkDevice dev     = device.context().getDevice();

  // Where every vertex set and every part's triangles go, packed one after the other. A set without
  // normals takes no room among them: its faces are shaded flat.
  std::vector<size_t> vertexOffset(scene.vertices.size()), normalOffset(scene.vertices.size()), indexOffset(scene.parts.size());
  size_t vertices = 0, normals = 0, indices = 0;
  for(size_t v = 0; v < scene.vertices.size(); ++v) {
    vertexOffset[v] = vertices;
    normalOffset[v] = normals;
    vertices += scene.vertices[v].positions.size();
    normals += scene.vertices[v].normals.size();
  }
  for(size_t p = 0; p < scene.parts.size(); ++p) {
    indexOffset[p] = indices;
    indices += scene.parts[p].indices.size();
  }
  auto fail = [&](std::string_view what, VkResult result) {
    destroy();
    return std::format("{} ({})", what, string_VkResult(result));
  };
  VkResult r = alloc.createBuffer(m_positions, vertices * sizeof(glm::vec3), kGeometryUsage);
  if(r == VK_SUCCESS && normals > 0)
    r = alloc.createBuffer(m_normals, normals * sizeof(glm::vec3), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_indices, indices * sizeof(uint32_t), kGeometryUsage);
  if(r != VK_SUCCESS)
    return fail("the scene's geometry doesn't fit in GPU memory", r);
  auto positionsOf = [&](uint32_t set) {
    return m_positions.address + VkDeviceAddress(vertexOffset[set] * sizeof(glm::vec3));
  };
  auto normalsOf = [&](uint32_t set) {  // 0 for a set shaded flat
    return scene.vertices[set].normals.empty() ? VkDeviceAddress(0) :
                                                 m_normals.address + VkDeviceAddress(normalOffset[set] * sizeof(glm::vec3));
  };
  auto indicesOf = [&](size_t part) { return m_indices.address + VkDeviceAddress(indexOffset[part] * sizeof(uint32_t)); };

  // One BLAS a layout entry, each part one of its geometries
  const BlasLayout layout = layOutBlases(scene);
  pending.blasBuilds.resize(layout.blases.size());
  VkDeviceSize scratchSize = 0;
  m_blases.resize(layout.blases.size());
  for(size_t b = 0; b < layout.blases.size(); ++b) {
    nvvk::AccelerationStructureBuildData& build = pending.blasBuilds[b];
    build.asType                                = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    for(const uint32_t p : layout.blases[b].parts) {
      const scene::Part&                 part = scene.parts[p];
      VkAccelerationStructureGeometryKHR geometry{
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
          .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
          .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
      };
      geometry.geometry.triangles = {
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
          .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
          .vertexData   = {.deviceAddress = positionsOf(part.vertices)},
          .vertexStride = sizeof(glm::vec3),
          .maxVertex    = uint32_t(scene.vertices[part.vertices].positions.size() - 1),
          .indexType    = VK_INDEX_TYPE_UINT32,
          .indexData    = {.deviceAddress = indicesOf(p)},
      };
      build.addGeometry(geometry, {.primitiveCount = uint32_t(part.triangleCount())});
    }
    const VkAccelerationStructureBuildSizesInfoKHR sizes = build.finalizeGeometry(dev, kBuildFlags);
    scratchSize                                          = std::max(scratchSize, sizes.buildScratchSize);
    if(r = alloc.createAcceleration(m_blases[b], build.makeCreateInfo()); r != VK_SUCCESS)
      return fail("a BLAS doesn't fit in GPU memory", r);
    m_stats.accelerationBytes += sizes.accelerationStructureSize;
  }

  // The TLAS's instances; a part's table entry is its instance's custom index plus its geometry index
  std::vector<VkAccelerationStructureInstanceKHR>& instances = pending.instances;
  instances.reserve(layout.instances.size());
  for(const BlasLayout::Instance& placed : layout.instances) {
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
  nvvk::AccelerationStructureBuildData& tlasBuild = pending.tlasBuild;
  tlasBuild.addGeometry(tlasBuild.makeInstanceGeometry(instances.size(), m_instances.address));
  const VkAccelerationStructureBuildSizesInfoKHR tlasSizes = tlasBuild.finalizeGeometry(dev, kBuildFlags);
  scratchSize                                              = std::max(scratchSize, tlasSizes.buildScratchSize);
  if(r = alloc.createAcceleration(m_tlas, tlasBuild.makeCreateInfo()); r != VK_SUCCESS)
    return fail("the TLAS doesn't fit in GPU memory", r);
  m_stats.accelerationBytes += tlasSizes.accelerationStructureSize;

  // The part table, in the layout's entry order, and the materials
  std::vector<shaderio::GpuPart>& parts = pending.parts;
  parts.reserve(layout.entries.size());
  for(const uint32_t p : layout.entries)
    parts.push_back({.positions = positionsOf(scene.parts[p].vertices),
                     .normals   = normalsOf(scene.parts[p].vertices),
                     .indices   = indicesOf(p),
                     .material  = scene.parts[p].material,
                     .pad       = 0});
  std::vector<shaderio::GpuMaterial>& materials = pending.materials;
  for(const scene::Material& m : scene.materials)
    materials.push_back({.baseColor = m.baseColor, .metallic = m.metallic, .roughness = m.roughness, .pad0 = 0, .pad1 = 0});
  r = alloc.createBuffer(m_parts, parts.size() * sizeof(shaderio::GpuPart), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_materials, materials.size() * sizeof(shaderio::GpuMaterial), kTableUsage);
  if(r != VK_SUCCESS)
    return fail("the part table doesn't fit in GPU memory", r);

  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &asProperties};
  vkGetPhysicalDeviceProperties2(device.context().getPhysicalDevice(), &properties);
  if(r = alloc.createBuffer(m_scratch, scratchSize, VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT,
                            VMA_MEMORY_USAGE_AUTO, {}, asProperties.minAccelerationStructureScratchOffsetAlignment);
     r != VK_SUCCESS)
    return fail("the build's scratch memory doesn't fit in GPU memory", r);

  // What the caller copies in: each vertex set and part's triangles where they were placed above, then
  // the tables
  uploads.clear();
  uploads.reserve(scene.vertices.size() * 2 + scene.parts.size() + 3);
  for(size_t v = 0; v < scene.vertices.size(); ++v) {
    const scene::Vertices& set = scene.vertices[v];
    uploads.push_back({m_positions.buffer, VkDeviceSize(vertexOffset[v] * sizeof(glm::vec3)), bytesOf(set.positions)});
    if(!set.normals.empty())
      uploads.push_back({m_normals.buffer, VkDeviceSize(normalOffset[v] * sizeof(glm::vec3)), bytesOf(set.normals)});
  }
  for(size_t p = 0; p < scene.parts.size(); ++p)
    uploads.push_back({m_indices.buffer, VkDeviceSize(indexOffset[p] * sizeof(uint32_t)), bytesOf(scene.parts[p].indices)});
  uploads.push_back({m_instances.buffer, 0, bytesOf(instances)});
  uploads.push_back({m_parts.buffer, 0, bytesOf(parts)});
  uploads.push_back({m_materials.buffer, 0, bytesOf(materials)});

  m_stats.triangles = scene.placedTriangleCount();
  m_stats.parts     = uint32_t(scene.parts.size());
  m_stats.blases    = uint32_t(m_blases.size());
  m_stats.instances = uint32_t(instances.size());
  return {};
}

void GpuScene::recordBuilds(VkCommandBuffer cmd) {
  // the copies ran in earlier submissions on this queue: the barrier's first scope reaches them
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
  for(size_t b = 0; b < m_pending->blasBuilds.size(); ++b) {
    m_pending->blasBuilds[b].cmdBuildAccelerationStructure(cmd, m_blases[b].accel, m_scratch.address);
    buildToBuildBarrier(cmd);
  }
  m_pending->tlasBuild.cmdBuildAccelerationStructure(cmd, m_tlas.accel, m_scratch.address);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

void GpuScene::built(double buildMs) {
  m_alloc->destroyBuffer(m_scratch);
  m_pending.reset();
  m_stats.buildMs = buildMs;
}

}  // namespace fv::render
