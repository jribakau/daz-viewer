#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/sky_atmosphere.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <array>
#include <string>

namespace fv::render {

/// The physical sky's precomputed atmospheric scattering (Bruneton 2008, the old renderer's SkyBruneton,
/// its upstream maths in shaders/sky/sky_bruneton_functions.h.slang): the transmittance, the ground's
/// irradiance and the scattering tables every reader of the sky samples, and the six passes that build
/// them on the GPU. They hang on the atmosphere alone, never on the sun or the camera, so they are built
/// only when it changes (the sky's Air), into the frame's command buffer, behind a wait for the frames
/// still reading the last; a time of day costs nothing here.
class SkyTables {
public:
  SkyTables()                            = default;
  SkyTables(const SkyTables&)            = delete;
  SkyTables& operator=(const SkyTables&) = delete;
  ~SkyTables() { deinit(); }

  /// Makes the passes' pipelines; the tables themselves wait for create()
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice device, nvvk::ResourceAllocator& alloc);
  void                      deinit();
  /// Makes the tables and what building them takes (some 100 MB), the first time the sky is drawn
  /// @return what went wrong; empty on success
  [[nodiscard]] std::string create();
  bool                      created() const { return m_created; }

  /// Whether the tables hold `parameters` at `quality` or better
  [[nodiscard]] bool hold(const ::shaderio::SkyAtmosphereParameters& parameters, atmosphere::Quality quality) const;
  /// Records a build of the tables for `parameters` at `quality` into `cmd`: the parameters written through
  /// the command buffer behind a wait for the frames that read them, then each pass on the last (upstream's
  /// order: transmittance, direct irradiance, single scattering, then each further order's density,
  /// indirect irradiance and multiple scattering), its writes visible to what is recorded after
  void record(VkCommandBuffer cmd, const ::shaderio::SkyAtmosphereParameters& parameters, atmosphere::Quality quality);
  /// The quality the tables hold
  atmosphere::Quality quality() const { return m_quality; }

  // what the readers sample (GENERAL, clamped), and the atmosphere they were built from
  const VkDescriptorImageInfo& transmittance() const { return m_transmittance.descriptor; }
  const VkDescriptorImageInfo& scattering() const { return m_scattering.descriptor; }
  const VkDescriptorImageInfo& singleMie() const { return m_singleMie.descriptor; }
  const VkDescriptorImageInfo& irradiance() const { return m_irradiance.descriptor; }
  VkDescriptorBufferInfo       parameters() const {
    return {.buffer = m_parameters.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
  }

private:
  /// The passes, in upstream's order, each an entry point of sky_bruneton_precompute.slang
  enum Pass : uint32_t {
    Transmittance,
    DirectIrradiance,
    SingleScattering,
    ScatteringDensity,
    IndirectIrradiance,
    MultipleScattering,
    PassCount
  };
  /// Dispatches `pass` over a 2D table `width` x `height`, or each layer of the scattering tables
  void dispatch(VkCommandBuffer cmd, Pass pass, uint32_t width, uint32_t height, int order, int densitySamples, bool layers) const;
  /// Frees the tables and their parameters (what create made, or made of them before it failed)
  void release();

  VkDevice                               m_device = VK_NULL_HANDLE;
  nvvk::ResourceAllocator*               m_alloc  = nullptr;
  std::array<ComputePipeline, PassCount> m_passes;
  VkSampler m_sampler = VK_NULL_HANDLE;  ///< clamped on every axis: a table's f(0) and f(1) are its edge texels' centres
  bool m_created = false;
  // the finished tables
  nvvk::Image m_transmittance, m_irradiance, m_scattering, m_singleMie;
  // what each order is built from: the order before
  nvvk::Image  m_deltaIrradiance, m_deltaRayleigh, m_deltaMie, m_deltaScatteringDensity, m_deltaMultiple;
  nvvk::Buffer m_parameters;  ///< device-local, written by record() through the command buffer
  // what the tables hold
  ::shaderio::SkyAtmosphereParameters m_held{};
  atmosphere::Quality                 m_quality{};
};

}  // namespace fv::render
