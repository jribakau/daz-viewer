#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/gpu_timer.hpp"
#include "engine/render/surface_sample.hpp"
#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>
#include <nvvk/resources.hpp>
#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fv::render {

class Device;
class GpuScene;

/// What a pick found under a point of the view (Viewport::pick)
struct Pick {
  bool      hit      = false;  ///< the camera's ray met the scene there
  uint32_t  prop     = 0;  ///< what placed the part it met (scene::Placement::prop): the document's prop, 0 for none
  uint32_t  node     = 0;  ///< the node of that prop's model the part is placed at (scene::Placement::node)
  uint32_t  part     = 0;  ///< the part's place among that model's parts (scene::Placement::modelPart)
  glm::vec3 position = glm::vec3(0.0f);  ///< where the ray met it, in the world
  float     distance = 0.0f;             ///< how far along the ray from the eye, in scene units
  /// The surface it met there, read on the GPU against the scene it was traced against: what the pixel
  /// readout shows. None where it met nothing, or the ground.
  std::optional<SurfaceSample> surface;
  /// The ray met the stage's ground before the scene (`hit` false: no prop; position and distance its),
  /// where the path tracer draws it (shaders/ground.h)
  bool ground = false;
  /// The picture was held while a scene is built (Renderer::dropScene), with no scene to trace: nothing
  /// was picked, and the selection stays as it is
  bool held = false;
};

/// The pixel of a `width` x `height` view under `at`, a point across it from (0, 0) at its top left
/// corner to (1, 1) at its bottom right: the one it lies in, within the view (a point outside it, or not
/// a number, at its nearest edge)
glm::uvec2 pickPixel(glm::vec2 at, uint32_t width, uint32_t height);

/// Where the camera's ray through the centre of `pixel`, in a `width` x `height` picture through `ray`,
/// meets the ground `ground` (SelectionPass::Inputs::ground) where the path tracer draws it (inside its
/// fade disk, from above): xyz the point, w how far along the ray; none where it doesn't
std::optional<glm::vec4> groundMet(const scene::RayFrame& ray, glm::uvec2 pixel, uint32_t width, uint32_t height, const glm::vec4& ground);

/// The selection in the view (shaders/selection.slang), on the render thread: picks, each a camera ray
/// through a pixel's centre traced against the scene, the surface it meets read there, then read back
/// without waiting on the GPU once the frame timeline passes the frame that traced it, the stage's ground
/// met on the CPU; the selected prop's outline over the picture, from each pixel's prop (an image the
/// size of the picture, traced again only once the view, the scene or the size changed); and the ground
/// grid over the picture, where nothing stands in front of it, the empty stage's too. None draws into the
/// light, so none starts the still over.
class SelectionPass {
public:
  using Done = std::function<void(Pick)>;

  /// What a frame's pass reads and draws over
  struct Inputs {
    std::shared_ptr<const GpuScene> scene;  ///< none, or an empty one: nothing to pick or outline
    scene::RayFrame                 ray;    ///< the camera, as the path tracer's for a picture `extent`'s size
    VkExtent2D                      extent      = {};
    VkImage                         picture     = VK_NULL_HANDLE;  ///< RGBA16F, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
    VkImageView                     pictureView = VK_NULL_HANDLE;
    /// The stage's ground as the path tracer draws it (PathFrame::ground: x its height, y and z its fade
    /// disk's centre, w the disk's radius); none when there is none
    std::optional<glm::vec4> ground;
    /// The picture is the last one held while a scene is built, its scene gone (Renderer::dropScene):
    /// picks find it held, the outline is drawn from each pixel's prop as traced for it, and the grid,
    /// with no scene to hide it behind, isn't drawn
    bool held = false;
  };

  SelectionPass()                                = default;
  SelectionPass(const SelectionPass&)            = delete;
  SelectionPass& operator=(const SelectionPass&) = delete;
  ~SelectionPass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  /// Frees what it holds, the GPU done with it; picks waiting or in flight are dropped, none called back
  void deinit();

  /// Picks what is under `at` (pickPixel's) in the next frame recorded; `done` gets it on the render thread
  void request(glm::vec2 at, Done done) { m_waiting.push_back({at, std::move(done)}); }
  /// No pick waits for a frame or for its frame to be done
  bool idle() const { return m_waiting.empty() && m_inFlight.empty(); }
  /// Outlines `prop` (scene::Placement::prop) from the next frame on; 0 none
  void select(uint32_t prop);
  /// The view, the scene or what it draws changed: each pixel's prop is traced again before it is outlined
  void viewChanged() { m_idsStale = true; }
  /// Draws the ground grid over the picture from the next frame on (grid.h), or not: where the scene
  /// doesn't stand in front of it
  void showGrid(bool shown) { m_grid = shown; }

  /// Records the picks asked for, and the selection's outline over the picture, which it leaves as it
  /// found it: in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, its writes visible to transfers. The caller
  /// made the picture's writes available before it.
  void record(VkCommandBuffer cmd, const Inputs& in);
  /// The frame record() last went into is submitted, and is done when the frame timeline reaches `signal`
  void submitted(uint64_t signal);
  /// Hands back the picks of the frames up to `completed` on the frame timeline; with the device idle,
  /// every one submitted
  void poll(uint64_t completed);

private:
  /// A pick's frame not yet submitted
  static constexpr uint64_t kNotSubmitted = std::numeric_limits<uint64_t>::max();

  struct Waiting {
    glm::vec2 at;
    Done      done;
  };
  struct InFlight {
    Done                            done;
    nvvk::Buffer                    buffer;  ///< the GPU's GpuPick, mapped; none where there was no scene to trace
    std::shared_ptr<const GpuScene> scene;   ///< what it traced, which says what placed what it met
    uint64_t                        signal = kNotSubmitted;
    /// Where its ray meets the stage's ground, met on the CPU: before the scene's hit, the pick is the ground's
    std::optional<glm::vec4> ground;  ///< xyz the point, w how far along the ray
  };

  /// Records the picks waiting against `in`'s scene
  void recordPicks(VkCommandBuffer cmd, const Inputs& in);
  /// Records the outline of the selected prop over the picture, each pixel's prop traced first when stale
  void recordOutline(VkCommandBuffer cmd, const Inputs& in);
  /// Records the ground grid over the picture
  void recordGrid(VkCommandBuffer cmd, const Inputs& in);
  /// Makes the image of each pixel's prop `extent`'s size, when it isn't
  bool ensureIds(VkExtent2D extent);

  Device*               m_device        = nullptr;
  VkDescriptorSetLayout m_textureLayout = VK_NULL_HANDLE;  ///< set 1's (scene_textures.hpp)
  ComputePipeline       m_pick, m_ids, m_outline, m_gridPipeline;
  ComputePipeline       m_gridOpen;      ///< the grid over the empty stage: no scene to hide it
  bool                  m_grid = false;  ///< the ground grid is drawn (showGrid)
  GpuTimer              m_idsTimer, m_outlineTimer;
  nvvk::Image           m_idImage;           ///< each pixel's prop, R32_UINT, in VK_IMAGE_LAYOUT_GENERAL once written
  VkExtent2D            m_idExtent{};        ///< its size
  bool                  m_idsFresh = false;  ///< just made: in no layout yet
  bool                  m_idsStale = true;   ///< what it holds isn't what the view shows now
  bool                  m_idsShown = false;  ///< what it holds is of the last picture traced (not held)
  uint32_t              m_selected = 0;
  bool                  m_logDue   = false;  ///< the log is yet to say what this selection's outline costs
  std::vector<Waiting>  m_waiting;
  std::vector<InFlight> m_inFlight;
};

}  // namespace fv::render
