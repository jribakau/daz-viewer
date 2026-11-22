#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/gpu_timer.hpp"
#include "engine/render/sky_clouds.hpp"
#include "engine/render/sky_tables.hpp"
#include "engine/render/shaders/sky/sky_io.h.slang"
#include "engine/scene/sky_light.hpp"
#include "engine/scene/surroundings.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace fv::render {

class Device;

/// The sky set's bindings (makeSkySetLayout): what the sky's bakes (set 1) and the path tracer (set 2) read
/// of the physical sky: its tables and atmosphere, and its cloud images
namespace skyset {
inline constexpr uint32_t kTransmittance = 0;
inline constexpr uint32_t kScattering    = 1;
inline constexpr uint32_t kSingleMie     = 2;
inline constexpr uint32_t kIrradiance    = 3;
inline constexpr uint32_t kAtmosphere    = 4;  ///< a uniform buffer of SkyAtmosphereParameters
inline constexpr uint32_t kClouds        = 5;
inline constexpr uint32_t kCloudsPreview = 6;
inline constexpr uint32_t kCloudShadow   = 7;
inline constexpr uint32_t kCloudShafts   = 8;
inline constexpr uint32_t kBindings      = 9;
}  // namespace skyset
/// Makes the sky set's layout (skyset's bindings), which a pass that reads the sky lays out a set by
VkResult makeSkySetLayout(VkDevice device, VkDescriptorSetLayout& layout);

/// The physical sky as the renderer draws it (the old renderer's sky: SkyBruneton, SkyClouds, EnvBaker and
/// what its path tracer read of them), on the render thread: the atmosphere's tables (SkyTables), its clouds
/// (SkyClouds), and its lighting field, the sky as the scene's origin sees it without its sun, baked into a
/// lat-long image with the sums a light sample is drawn by, the sun's disk through the air beside it. Each
/// frame record() makes again only what the surroundings changed of them, into the frame's command buffer:
/// the tables when the air does, the clouds when they or the sun do, the field when anything it is lit by
/// does; while edits come, a drag's lighter tables and clouds, and once they pause the settled ones. Nothing
/// of it is made until a sky is first drawn; its clouds until a sky first has some.
class Sky {
public:
  /// How long the edits pause before the settled tables and clouds are made in place of a drag's
  static constexpr std::chrono::milliseconds kSettleAfter{250};

  Sky()                      = default;
  Sky(const Sky&)            = delete;
  Sky& operator=(const Sky&) = delete;
  ~Sky() { deinit(); }

  /// Makes the passes and a set of stand-ins for what isn't made yet
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// What the sky gives the frame: whether it draws (the environment is the physical sky and it is made)
  struct Drawn {
    bool on           = false;  ///< the frame draws the physical sky
    bool lightChanged = false;  ///< what it lights with changed since the last frame of its own (a settled bake)
  };
  /// Brings the sky up to `surroundings` for this frame, recording into `cmd` what it makes again; nothing
  /// under another environment. `now` is when the frame began, which the settled bakes wait from; `land`, the
  /// albedo of land that stands round the scene (atmosphere::groundAlbedo), which its air bounces off.
  Drawn record(VkCommandBuffer                       cmd,
               const scene::Surroundings&            surroundings,
               std::chrono::steady_clock::time_point now,
               std::optional<glm::vec3>              land = std::nullopt);
  /// Whether a later frame owes the sky a settled bake (a drag's tables or clouds made, the edits not paused
  /// long enough): the viewport keeps drawing until it has
  bool owes() const { return m_owes; }

  /// The set the path tracer reads the sky through (set 2): stand-ins until the sky is made
  VkDescriptorSet       set() const { return m_sets[m_set]; }
  VkDescriptorSetLayout setLayout() const { return m_setLayout; }
  /// The lighting field, its alpha the pdf a light sample has toward each texel, mipmapped (a blurred
  /// background reads it so), GENERAL: what the path tracer reads as the environment under the sky
  const VkDescriptorImageInfo& lighting() const { return m_lighting.descriptor; }
  /// Where this frame's SkyFrame is (PathFrame::sky); written by record()
  VkDeviceAddress frame() const { return m_frame.address; }
  /// The sun's disk's half angle under the sky, radians (the atmosphere's)
  float sunAngularRadius() const;

  /// What the clouds left of the light at the last settled bake read back (the camera's meter), and whether
  /// it changed since the last call; reads back what frames up to `completedFrame` measured
  std::optional<scene::CloudReading> takeReading(uint64_t completedFrame);
  /// The frame recorded last is submitted, done when the frame timeline reaches `signal`: a settled bake's
  /// meter in it is read back once it is
  void submitted(uint64_t signal) {
    if(std::exchange(m_meterRecorded, false)) {
      m_meterFrame = signal;
      m_meterDue   = true;
    }
  }

  /// What of the sky's light the field's bake reads (SkyBakePush): the light's, the other body's and the
  /// moon's directions, the other body's scale and the night's. The rest (the sun's strength, the moon's
  /// face, the celestial axes but by the clock that moves the light) the frame's SkyFrame carries: an edit
  /// of only those bakes nothing (writeFrame).
  struct BakedLight {
    glm::vec3 toLight{0.0f};
    glm::vec3 toSecond{0.0f};
    glm::vec3 toMoon{0.0f};
    float     secondScale                         = 0.0f;
    float     nightScale                          = 0.0f;
    bool      operator==(const BakedLight&) const = default;
  };
  /// What `light` gives the bake
  static BakedLight bakedOf(const scene::SkyLight& light);
  /// Whether `a` and `b` make the same sky: what its tables, its clouds and its field are made of (the
  /// environment's source, the sun, the sky, the ground its air bounces off). An edit of any of them waits
  /// kSettleAfter for its settled bakes, a drag's own quick ones meanwhile.
  static bool sameSky(const scene::Surroundings& a, const scene::Surroundings& b);

private:
  /// Makes the tables, the field and their set, the first time a sky is drawn; and the clouds and theirs
  /// the first time it has clouds
  bool ensure(VkCommandBuffer cmd, bool clouds);
  /// A new set of what is made now (stand-ins for the rest); the last stays for the frames that read it
  void makeSet();
  /// Frees the field and what its bake publishes (ensure's, after it failed partway: no frame read them)
  void releaseField();
  /// Records the lighting field's bake for `light` and the clouds as they are
  void recordBake(VkCommandBuffer cmd, const scene::SkyLight& light, const scene::Clouds& clouds, bool settled);
  /// Writes this frame's SkyFrame
  void writeFrame(VkCommandBuffer cmd, const scene::SkyLight& light);
  /// Logs the GPU's times of the bakes read back since the last
  void logTimes();

  Device*                  m_device = nullptr;
  nvvk::ResourceAllocator* m_alloc  = nullptr;
  SkyTables                m_tables;
  SkyClouds                m_clouds;
  ComputePipeline          m_bake, m_pyramid, m_pdf;
  VkDescriptorSetLayout    m_setLayout = VK_NULL_HANDLE;
  VkDescriptorPool         m_pool      = VK_NULL_HANDLE;
  /// Sets made so far: stand-ins, the tables, the tables and clouds; the last made is `m_set`
  static constexpr uint32_t              kMostSets = 3;
  std::array<VkDescriptorSet, kMostSets> m_sets{};
  uint32_t                               m_set      = 0;
  uint32_t                               m_setsMade = 0;
  // what stands in for what isn't made: a texel of nothing (no clouds, the sun let through) and a voxel
  nvvk::Image  m_flat, m_volume, m_unshaded;
  VkSampler    m_sampler = VK_NULL_HANDLE;
  nvvk::Buffer m_noAtmosphere;  ///< a uniform block of Earth, until the tables' own is made
  // the lighting field and what its bake publishes
  nvvk::Image  m_lighting;
  VkImageView  m_lightingLevel  = VK_NULL_HANDLE;  ///< its first level, which the bake writes
  VkSampler    m_roundSampler   = VK_NULL_HANDLE;  ///< round the horizon, clamped at the poles
  uint32_t     m_lightingLevels = 1;
  nvvk::Buffer m_pyramidBuffer;       ///< SKY_PYRAMID_FLOATS: the grid's importance and its sums
  nvvk::Buffer m_sunDisk;             ///< a SkySunDisk
  nvvk::Buffer m_meter;               ///< host-visible: the meter's sums, read back once their frame is done
  nvvk::Buffer m_frame;               ///< this frame's SkyFrame
  nvvk::Buffer m_stars, m_starCells;  // the night's, host-visible, written once
  bool         m_made = false;
  /// Making the sky (or its clouds) failed: not tried again each frame, but once it is asked for anew (another
  /// environment, or a clear sky, first)
  bool m_failed       = false;
  bool m_cloudsFailed = false;

  // what the field, the clouds and the tables were last made of, and how
  struct Made {
    BakedLight    light;
    scene::Clouds clouds;
    bool          cloudsSettled                 = false;
    bool          tablesSettled                 = false;
    bool          operator==(const Made&) const = default;
  };
  std::optional<Made>          m_baked;        ///< the field's
  std::optional<scene::Clouds> m_cloudsBaked;  ///< the clouds' (and the light's direction they were lit by)
  glm::vec3                    m_cloudsSun{0.0f};
  glm::vec2                    m_cloudsDrift{0.0f};  ///< ... and where the wind had carried them
  // how far the wind has carried the clouds over the land, km along x and z, and when it was last moved
  glm::vec2                             m_drift{0.0f};
  std::chrono::steady_clock::time_point m_driftAt;
  bool                                  m_cloudsPreview = false;
  std::optional<scene::SkyLight>        m_written;   ///< the SkyFrame's
  std::chrono::steady_clock::time_point m_lastEdit;  ///< when what the sky is made of last changed
  std::optional<scene::Surroundings>    m_last;      ///< as the last frame had them
  std::optional<glm::vec3>              m_lastLand;  ///< and the land round the scene (record's `land`)
  bool                                  m_owes = false;
  // the meter's read back: the frame its last settled bake is in, and what it read
  uint64_t            m_meterFrame    = 0;
  bool                m_meterDue      = false;
  bool                m_meterRecorded = false;  ///< in the frame being recorded
  scene::CloudReading m_reading;
  // the GPU's times, for the log
  GpuTimer m_tablesTimer, m_cloudsTimer, m_bakeTimer;
  uint32_t m_tablesTimed = 0, m_cloudsTimed = 0, m_bakeTimed = 0;
  bool     m_tablesFinal = false, m_cloudsFull = false;
};

}  // namespace fv::render
