#include "engine/render/strand_settle_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/gpu_scene.hpp"
#include "engine/render/shaders/strand_settle.h"

#include "strand_ribbons.slang.h"  // the passes' SPIR-V, compiled from Slang at build time
#include "strand_settle.slang.h"   //

#include <nvvk/barriers.hpp>
#include <volk.h>

#include <format>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize   = 64;  // the shaders' numthreads, in x
constexpr uint32_t kTlasBinding = 0;   // strand_settle.slang's

static_assert(sizeof(shaderio::GpuSettleChain) == 16);
static_assert(sizeof(shaderio::GpuSettleDynamics) == 32);
static_assert(sizeof(shaderio::SettlePush) == 80);
static_assert(sizeof(shaderio::GpuRibbonStrand) == 16);
static_assert(sizeof(shaderio::GpuRibbonSet) == 32);
static_assert(sizeof(shaderio::RibbonPush) == 88);
}  // namespace

std::string StrandSettlePass::init(Device& gpu) {
  for(GpuTimer* timer : timers())
    if(std::string error = timer->init(gpu); !error.empty())
      return error;
  const VkDevice                     device = gpu.context().getDevice();
  const VkDescriptorSetLayoutBinding tlas{
      .binding = kTlasBinding, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1};
  if(std::string error = m_settle.init(device, "strand settle", std::span(&tlas, 1), sizeof(shaderio::SettlePush), strand_settle_slang);
     !error.empty())
    return error;
  return m_ribbons.init(device, "strand ribbons", {}, sizeof(shaderio::RibbonPush), strand_ribbons_slang);
}

void StrandSettlePass::deinit() {
  m_settle.deinit();
  m_ribbons.deinit();
  for(GpuTimer* timer : timers())
    timer->deinit();
}

void StrandSettlePass::poll() {
  for(GpuTimer* timer : timers())
    timer->poll();
}

void StrandSettlePass::resetTimes() {
  for(GpuTimer* timer : timers())
    timer->resetTotal();
}

std::string StrandSettlePass::times() const {
  const auto  mean = [](const GpuTimer& t) { return t.count() > 0 ? t.totalMs() / t.count() : 0.0; };
  std::string out  = std::format("{:.2f} ms its steps a frame, {:.2f} ms its ribbons, {:.2f} ms its BLASes' build",
                                 mean(m_stepTimer), mean(m_ribbonTimer), mean(m_buildTimer));
  if(m_liveBuildTimer.count() > 0)
    out += std::format("; drawn as it moved over {} frames, {:.2f} ms a frame its live ribbons and {:.2f} ms their BLASes' build",
                       m_liveBuildTimer.count(), mean(m_liveRibbonTimer), mean(m_liveBuildTimer));
  return out;
}

StrandSettlePass::Draw StrandSettlePass::record(VkCommandBuffer cmd, GpuScene& scene, uint32_t steps, float step, float ground, bool reset, Draw draw) {
  if(reset)
    scene.recordSettleReset(cmd);
  // the last frame's reads of the points, the cage and the vertices done before they are written
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  if(steps > 0) {
    shaderio::SettlePush push             = scene.settlePush();
    push.steps                            = steps;
    push.step                             = step;
    push.ground                           = ground;
    const VkAccelerationStructureKHR tlas = scene.tlas();
    const VkWriteDescriptorSetAccelerationStructureKHR tlasInfo{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                                                                .accelerationStructureCount = 1,
                                                                .pAccelerationStructures    = &tlas};
    const VkWriteDescriptorSet write{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .pNext           = &tlasInfo,
                                     .dstBinding      = kTlasBinding,
                                     .descriptorCount = 1,
                                     .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
    m_stepTimer.begin(cmd);
    m_settle.dispatch(cmd, std::span(&write, 1), &push, {push.chainCount, 1}, kGroupSize);
    m_stepTimer.end(cmd);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  }
  if(draw == Draw::None)
    return Draw::None;
  if(draw == Draw::Live) {
    // each settling set's live hair: a share of its strands into its own vertex set's buffer, wider, and
    // the BLASes of that share alone built over them; nothing where those can't be made, so the vertices
    // stay as the TLAS's BLASes were built over
    if(!scene.makeLiveHair())
      return Draw::None;
    m_liveRibbonTimer.begin(cmd);
    for(uint32_t set = 0; set < scene.ribbonSets(); ++set) {
      const shaderio::RibbonPush ribbons = scene.liveRibbonPush(set);
      if(ribbons.strandCount > 0)
        m_ribbons.dispatch(cmd, {}, &ribbons, {ribbons.strandCount, 1}, kGroupSize);
    }
    m_liveRibbonTimer.end(cmd);
    m_liveBuildTimer.begin(cmd);
    scene.recordLiveBuild(cmd);
    m_liveBuildTimer.end(cmd);
    return Draw::Live;
  }
  // each settling set's ribbons into its own vertex set's buffer
  m_ribbonTimer.begin(cmd);
  for(uint32_t set = 0; set < scene.ribbonSets(); ++set) {
    const shaderio::RibbonPush ribbons = scene.ribbonPush(set);
    m_ribbons.dispatch(cmd, {}, &ribbons, {ribbons.strandCount, 1}, kGroupSize);
  }
  m_ribbonTimer.end(cmd);
  m_buildTimer.begin(cmd);
  scene.recordSettleBuild(cmd);
  m_buildTimer.end(cmd);
  return Draw::Full;
}

}  // namespace fv::render
