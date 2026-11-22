#pragma once

#include "engine/scene/look.hpp"

#include <glm/glm.hpp>
#include <nvvk/resources.hpp>
#include <vulkan/vulkan_core.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace nvvk {
class ResourceAllocator;
}

namespace fv::render {

/// A rectangle of an image's pixels
struct PixelRect {
  uint32_t x      = 0;
  uint32_t y      = 0;
  uint32_t width  = 0;
  uint32_t height = 0;

  bool operator==(const PixelRect&) const = default;
};

/// The pixels of a `width` x `height` picture that the frame guide at `frameRect` (scene::Framing::rect,
/// as the develop pass draws it) leaves as they are: those whose centres lie within it, neither dimmed
/// nor under its outline. The whole picture without a frame.
PixelRect frameCrop(glm::vec4 frameRect, uint32_t width, uint32_t height);

/// What a capture reads back of the picture drawn
enum class CaptureKind : uint8_t {
  Developed,  ///< the picture as the viewport shows it: tone mapped, graded and sRGB-encoded
  Linear,     ///< the light it was developed from, exposed and white balanced, before the tone map
};

/// The texel formats a capture reads back, as the GPU holds them
enum class TexelFormat : uint8_t {
  Rgba16f,  ///< four half floats a pixel
  Rgba32f,  ///< four floats a pixel
};

/// An image's texels as read back: rows of the capture's width, packed, top row first
struct Texels {
  TexelFormat            format = TexelFormat::Rgba32f;
  std::vector<std::byte> bytes;  ///< empty when the capture didn't read this image
};

/// A picture the viewport drew, read back (Viewport::capture) and cropped to its frame (frameCrop), in
/// the GPU's own formats: developedRgb8 and linearRgb make a file's pixels of it, off the render thread.
struct Capture {
  std::string error;  ///< why it couldn't be read back; empty on success
  CaptureKind kind   = CaptureKind::Developed;
  uint32_t    width  = 0;
  uint32_t    height = 0;
  Texels      picture;  ///< Developed: the picture
  /// Linear: the still's light the picture was developed from (its accumulation, or that denoised);
  /// empty when the picture was Ray Reconstruction's alone
  Texels light;
  /// Linear: Ray Reconstruction's light, which the picture blends into `light` at 1 - `lightShare`;
  /// empty when it took none of it
  Texels denoised;
  float  lightShare = 1.0f;
  /// Linear: the matrix the light goes through, a row at a time (linearRows)
  std::array<glm::vec3, 3> rows{glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)};
  /// Linear: the scale the frame's light is kept at (PathFrame::lightScale, a night's whole power of four):
  /// `light` and `denoised` hold the scene's light times it, and `rows` take it back out
  float    lightScale = 1.0f;
  uint32_t samples    = 0;  ///< of each pixel's light in the still; 0 for a moving view's frame
  uint32_t maxSamples = 0;  ///< the samples the still stops at
};

/// The matrix a linear capture's light goes through, a row at a time: the look's exposure, white balance
/// and tint, as the develop pass's (developInputRows), but the exposure as the user set it, without the
/// scale ACES's curve takes it at, so that a saved EXR is as bright under either tone map
std::array<glm::vec3, 3> linearRows(const scene::Look& look);

/// The scene's light (radiance, the path tracer's units) of a Linear capture's pixel that linearRgb gave as
/// `developed`: back through its rows, and the frame's light scale taken out; black where the rows can't
/// be undone (an exposure of 0)
glm::vec3 sceneLightOf(const Capture& capture, const glm::vec3& developed);

/// A Developed capture as 8-bit sRGB RGB, three bytes a pixel, rows top first: the levels the screen
/// shows (the picture's dithered colour, rounded as the swapchain's copy rounds it). Empty for a Linear
/// capture, or one whose picture isn't its size.
std::vector<uint8_t> developedRgb8(const Capture& capture);

/// A Linear capture as linear Rec. 709 RGB floats, three a pixel, rows top first: the light as the
/// develop pass takes it into its tone map (the two blended as it blends them, through `rows`),
/// unclamped but for a half float's range, which a brighter value (the sun's disk) is kept within, and
/// a NaN channel, which comes out black. Empty for a Developed capture, or one whose light isn't its size.
std::vector<float> linearRgb(const Capture& capture);

/// An image of a frame's, as a capture copies it
struct FrameImage {
  VkImage       image  = VK_NULL_HANDLE;
  VkFormat      format = VK_FORMAT_UNDEFINED;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;  ///< as the frame leaves it
};

/// What a frame's picture was developed from (Renderer::developed): what a capture reads back of it
struct DevelopedFrame {
  FrameImage  picture;            ///< sRGB-encoded, the frame guide drawn over it
  FrameImage  light;              ///< the still's light the develop pass read: its accumulation, or that denoised
  FrameImage  denoised;           ///< Ray Reconstruction's light; none when the picture took none of it
  float       lightShare = 1.0f;  ///< how much of the picture's light is `light`'s, the rest `denoised`'s
  scene::Look look;
  glm::vec4   frameRect  = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);  ///< the frame guide's (scene::Framing::rect)
  VkExtent2D  extent     = {};
  uint32_t    samples    = 0;
  uint32_t    maxSamples = 0;
  /// The light is display values (a View › Display mode that checks the scene): a linear capture takes
  /// them as they are, as the old renderer's EXR of a debug view did
  bool flat = false;
  /// The scale the light is kept at (PathFrame::lightScale): the scene's light times it
  float lightScale = 1.0f;
};

/// Reads pictures back from the frames on the render thread, never waiting on the GPU: a request waits
/// for the next frame drawn, whose command buffer copies the images it asks for, cropped to the frame,
/// into a buffer of the host's; once the frame timeline says that frame is done, the texels go to the
/// request's callback as they are (Capture), for another thread to convert.
class CaptureReadback {
public:
  using Done = std::function<void(Capture)>;

  CaptureReadback()                                  = default;
  CaptureReadback(const CaptureReadback&)            = delete;
  CaptureReadback& operator=(const CaptureReadback&) = delete;
  ~CaptureReadback() { deinit(); }

  /// Makes its buffers with `alloc`, which outlives it
  void init(nvvk::ResourceAllocator& alloc) { m_alloc = &alloc; }
  /// Frees what is in flight, which no frame may still be copying into, and drops every request,
  /// none of them called back
  void deinit();

  /// Asks for the next frame drawn, read back as `kind`; `done` gets it on the render thread. With
  /// `at`, a point across the picture from (0, 0) at its top left corner to (1, 1) at its bottom right,
  /// only the pixel under it (SelectionPass's pickPixel: the pixel readout's), the frame guide or not.
  void request(CaptureKind kind, Done done, std::optional<glm::vec2> at = std::nullopt) {
    m_waiting.push_back({kind, std::move(done), at});
  }
  /// No capture waits for a frame or for its frame to be done
  bool idle() const { return m_waiting.empty() && m_inFlight.empty(); }
  /// Records the copies the waiting requests ask for of `frame` into `cmd`, after the frame's picture
  /// is made; a request that can't be recorded is called back with why at once
  void record(VkCommandBuffer cmd, const DevelopedFrame& frame);
  /// The frame record() last went into is submitted, and is done when the frame timeline reaches `signal`
  void submitted(uint64_t signal);
  /// Hands back what the frames up to `completed` on the frame timeline read back; with the device
  /// idle, everything submitted
  void poll(uint64_t completed);

private:
  /// A buffer's frame not yet submitted
  static constexpr uint64_t kNotSubmitted = std::numeric_limits<uint64_t>::max();

  struct Waiting {
    CaptureKind              kind;
    Done                     done;
    std::optional<glm::vec2> at;  ///< the pixel under it alone; none: the frame
  };
  /// One image's texels in an in-flight buffer, and which of the capture's they are
  struct Part {
    Texels Capture::* texels = nullptr;  ///< none: the part is unused
    TexelFormat       format = TexelFormat::Rgba32f;
    VkDeviceSize      offset = 0;
    VkDeviceSize      size   = 0;
  };
  struct InFlight {
    Capture             capture;  ///< all but its texels
    Done                done;
    nvvk::Buffer        buffer;
    std::array<Part, 2> parts;
    uint64_t            signal = kNotSubmitted;  ///< the frame timeline's value its frame signals
  };

  /// Records the copies `kind` asks for of `frame`'s images, cropped to `crop`, into a buffer of its own
  /// @return what went wrong, for the user; empty on success
  std::string recordCopies(VkCommandBuffer cmd, const DevelopedFrame& frame, const PixelRect& crop, InFlight& flight);

  nvvk::ResourceAllocator* m_alloc = nullptr;
  std::vector<Waiting>     m_waiting;
  std::vector<InFlight>    m_inFlight;
};

}  // namespace fv::render
