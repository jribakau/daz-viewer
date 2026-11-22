#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/display_hdr.hpp"
#include "engine/render/render_settings.hpp"

#include <nvvk/resources.hpp>

#include <string>

namespace fv::render {

class Device;

/// What the HDR display is sent: how, and how bright
struct HdrOutput {
  RenderSettings::HdrSignal signal = RenderSettings::HdrSignal::ScRgb;  ///< the swapchain's colour space's
  HdrLevels                 levels;  ///< the nits its SDR white and its peak are shown at

  bool operator==(const HdrOutput&) const = default;
};

/// HDR display output (the old renderer's HdrOutput): the picture an HDR display is shown, beside the SDR
/// picture everything else takes (a saved image, the pixel readout), which stays as it is. The develop
/// pass writes it into image() (linear, relative to SDR white, its highlights raised by the display's
/// headroom: shaders/hdr_output.h); a copy of the SDR picture is kept before the overlays draw over it,
/// and what they drew (a pixel that differs from the copy) takes its SDR colour at SDR white. Then it is
/// sent as the swapchain's signal: scRGB, or HDR10's PQ (shaders/hdr_compose.slang). Its images exist only
/// while frames are HDR: 16 bytes a pixel.
///
///   hdr.ensure(extent); hdr.begin(cmd);   // before the develop pass writes image()
///   hdr.keep(cmd, picture);               // once the SDR picture is made, before the overlays
///   hdr.compose(cmd, picture, ..., out);  // after them: image() is what the swapchain is given
class HdrPass {
public:
  /// GPU memory a pixel of the frame costs while frames are HDR (the HDR picture and the kept copy, bytes)
  static constexpr uint32_t kBytesPerPixel = 16;

  HdrPass()                          = default;
  HdrPass(const HdrPass&)            = delete;
  HdrPass& operator=(const HdrPass&) = delete;
  ~HdrPass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  /// Frees its pipeline and images; no frame in flight may still use them
  void deinit();

  /// Makes its images `extent`'s size, when they aren't; false when they can't be (said in the log)
  bool ensure(VkExtent2D extent);
  /// Frees its images; the caller makes sure no frame in flight reads them
  void release();
  /// Whether it holds images, of any size
  bool made() const { return m_hdr.image != VK_NULL_HANDLE; }
  /// The HDR picture the develop pass writes, RGBA16F, in VK_IMAGE_LAYOUT_GENERAL after begin()
  VkImageView view() const { return m_hdr.descriptor.imageView; }

  /// Makes image() writable for this frame's develop pass, once the last frame's present has copied it
  void begin(VkCommandBuffer cmd);
  /// Keeps a copy of `picture` (the SDR picture, `extent`'s size, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
  /// as the develop pass left it): what the overlays drew over it since is told by it
  void keep(VkCommandBuffer cmd, VkImage picture, VkExtent2D extent);
  /// After the overlays: the HDR picture with what they drew over the SDR `picture` (its view
  /// `pictureView`, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, left in VK_IMAGE_LAYOUT_GENERAL), sent as
  /// `out` says. @return the image the swapchain is given, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL with
  /// its writes visible to transfers
  VkImage compose(VkCommandBuffer cmd, VkImage picture, VkImageView pictureView, VkExtent2D extent, const HdrOutput& out);

private:
  Device*         m_device = nullptr;
  ComputePipeline m_pipeline;
  nvvk::Image     m_hdr;   ///< the HDR picture; after compose(), the signal
  nvvk::Image     m_kept;  ///< the SDR picture before the overlays
  VkExtent2D      m_extent{};
};

}  // namespace fv::render
