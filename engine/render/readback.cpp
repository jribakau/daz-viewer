#include "engine/render/readback.hpp"

#include "engine/render/develop_pass.hpp"
#include "engine/render/selection_pass.hpp"  // pickPixel

#include <glm/gtc/packing.hpp>
#include <nvvk/barriers.hpp>
#include <nvvk/resource_allocator.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <utility>

namespace fv::render {

namespace {
// The channels a pixel of a file's image has: red, green and blue (the picture is opaque)
constexpr size_t kRgbChannels = 3;
// An 8-bit channel's largest level
constexpr float kByteMax = 255.0f;
// The largest finite half float (IEEE 754 binary16): a saved EXR's halves hold no more
constexpr float kHalfMax = 65504.0f;
// Where a buffer's second image begins: a multiple of every texel's size, as a copy's offset must be
constexpr VkDeviceSize kPartAlignment = 16;
// A linear capture's matrix where the light is display values (DevelopedFrame::flat): none, a row at a time
const std::array<glm::vec3, 3> kAsTheyAre = {glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)};

// How many bytes a texel of `format` takes
size_t texelSize(TexelFormat format) {
  return format == TexelFormat::Rgba16f ? sizeof(uint16_t) * 4 : sizeof(float) * 4;
}

// The texel format a capture reads a frame's image in; none for one it doesn't read
std::optional<TexelFormat> texelFormatOf(VkFormat format) {
  switch(format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
      return TexelFormat::Rgba16f;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      return TexelFormat::Rgba32f;
    default:
      return std::nullopt;
  }
}

// Whether `texels` hold `pixels` texels
bool holds(const Texels& texels, size_t pixels) {
  return texels.bytes.size() == pixels * texelSize(texels.format);
}

// The `i`th texel of `texels`
glm::vec4 texelAt(const Texels& texels, size_t i) {
  if(texels.format == TexelFormat::Rgba16f) {
    uint64_t halves = 0;
    std::memcpy(&halves, texels.bytes.data() + i * sizeof(halves), sizeof(halves));
    return glm::unpackHalf4x16(halves);
  }
  glm::vec4 texel;
  std::memcpy(&texel, texels.bytes.data() + i * sizeof(texel), sizeof(texel));
  return texel;
}

// An encoded channel as an 8-bit level, rounded to the nearest as Vulkan converts a float to UNORM; a
// NaN black
uint8_t toByte(float encoded) {
  const float clamped = encoded > 0.0f ? std::min(encoded, 1.0f) : 0.0f;
  return uint8_t(clamped * kByteMax + 0.5f);
}

// A channel within [-`limit`, `limit`], and a NaN black: an infinite or NaN channel would otherwise
// spread to the others through the white balance's matrix
float within(float value, float limit) {
  return std::isnan(value) ? 0.0f : std::clamp(value, -limit, limit);
}

// The light a texel holds, each channel finite
glm::vec3 finiteLight(glm::vec4 texel) {
  constexpr float kFloatMax = std::numeric_limits<float>::max();
  return {within(texel.x, kFloatMax), within(texel.y, kFloatMax), within(texel.z, kFloatMax)};
}
}  // namespace

PixelRect frameCrop(glm::vec4 frameRect, uint32_t width, uint32_t height) {
  if(frameRect.z >= 1.0f && frameRect.w >= 1.0f)
    return {0, 0, width, height};  // no frame: the develop pass draws none
  // develop.slang's frameGuide leaves a pixel be whose centre lies within [lo, hi] on both axes, lo the
  // frame's start times the pixels across and hi its end, in floats as the shader works them out
  const auto span = [](float start, float size, uint32_t pixels) {
    const float lo     = start * float(pixels);
    const float hi     = (start + size) * float(pixels);
    const auto  centre = [](uint32_t pixel) { return float(pixel) + 0.5f; };
    // a first guess either side of the edge, then stepped to where the shader's test turns
    auto first = uint32_t(std::clamp(std::ceil(lo - 0.5f), 0.0f, float(pixels)));
    while(first > 0 && centre(first - 1) >= lo)
      --first;
    while(first < pixels && centre(first) < lo)
      ++first;
    auto end = uint32_t(std::clamp(std::floor(hi - 0.5f) + 1.0f, float(first), float(pixels)));
    while(end < pixels && centre(end) <= hi)
      ++end;
    while(end > first && centre(end - 1) > hi)
      --end;
    return std::pair{first, end - first};
  };
  const auto [x, w] = span(frameRect.x, frameRect.z, width);
  const auto [y, h] = span(frameRect.y, frameRect.w, height);
  return {x, y, w, h};
}

std::array<glm::vec3, 3> linearRows(const scene::Look& look) {
  scene::Look asSet = look;
  asSet.toneMap     = scene::Look::ToneMap::Neutral;  // whose exposure is the look's as it is (toneMapExposure)
  return developInputRows(asSet);
}

std::vector<uint8_t> developedRgb8(const Capture& capture) {
  const size_t pixels = size_t(capture.width) * capture.height;
  if(capture.kind != CaptureKind::Developed || !holds(capture.picture, pixels))
    return {};
  std::vector<uint8_t> rgb(pixels * kRgbChannels);
  for(size_t i = 0; i < pixels; ++i) {
    const glm::vec4 texel = texelAt(capture.picture, i);
    for(size_t c = 0; c < kRgbChannels; ++c)
      rgb[i * kRgbChannels + c] = toByte(texel[int(c)]);
  }
  return rgb;
}

glm::vec3 sceneLightOf(const Capture& capture, const glm::vec3& developed) {
  glm::mat3 rows(1.0f);
  for(int r = 0; r < 3; ++r)
    for(int c = 0; c < 3; ++c)
      rows[c][r] = capture.rows[size_t(r)][c];
  if(!(std::abs(glm::determinant(rows)) > 0.0f) || !(capture.lightScale > 0.0f))
    return glm::vec3(0.0f);
  return glm::inverse(rows) * developed / capture.lightScale;
}

std::vector<float> linearRgb(const Capture& capture) {
  const size_t pixels = size_t(capture.width) * capture.height;
  const float  share  = capture.lightShare;
  // as develop.slang: the still's light, the network's, or a blend of the two
  const bool readsLight    = share > 0.0f;
  const bool readsDenoised = share < 1.0f;
  if(capture.kind != CaptureKind::Linear || (readsLight && !holds(capture.light, pixels))
     || (readsDenoised && !holds(capture.denoised, pixels)))
    return {};
  std::vector<float> rgb(pixels * kRgbChannels);
  for(size_t i = 0; i < pixels; ++i) {
    const glm::vec3 light    = readsLight ? finiteLight(texelAt(capture.light, i)) : glm::vec3(0.0f);
    const glm::vec3 denoised = readsDenoised ? finiteLight(texelAt(capture.denoised, i)) : glm::vec3(0.0f);
    const glm::vec3 taken    = share >= 1.0f ? light : share <= 0.0f ? denoised : glm::mix(denoised, light, share);
    for(size_t c = 0; c < kRgbChannels; ++c)
      rgb[i * kRgbChannels + c] = within(glm::dot(capture.rows[c], taken), kHalfMax);
  }
  return rgb;
}

void CaptureReadback::deinit() {
  for(InFlight& flight : m_inFlight)
    m_alloc->destroyBuffer(flight.buffer);
  m_inFlight.clear();
  m_waiting.clear();
}

void CaptureReadback::record(VkCommandBuffer cmd, const DevelopedFrame& frame) {
  if(m_waiting.empty())
    return;
  // what the path tracer, the networks and the develop pass wrote, before it is copied (the picture's
  // writes are visible to transfers already)
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
  for(Waiting& waiting : std::exchange(m_waiting, {})) {
    PixelRect crop = frameCrop(frame.frameRect, frame.extent.width, frame.extent.height);
    if(waiting.at && frame.extent.width > 0 && frame.extent.height > 0) {
      const glm::uvec2 pixel = pickPixel(*waiting.at, frame.extent.width, frame.extent.height);
      crop                   = {.x = pixel.x, .y = pixel.y, .width = 1, .height = 1};
    }
    InFlight flight{.capture = {.kind       = waiting.kind,
                                .width      = crop.width,
                                .height     = crop.height,
                                .lightShare = waiting.kind == CaptureKind::Linear ? frame.lightShare : 1.0f,
                                .rows       = frame.flat ? kAsTheyAre : linearRows(frame.look),
                                .lightScale = frame.flat ? 1.0f : frame.lightScale,
                                .samples    = frame.samples,
                                .maxSamples = frame.maxSamples},
                    .done    = std::move(waiting.done)};
    if(std::string error = recordCopies(cmd, frame, crop, flight); !error.empty()) {
      m_alloc->destroyBuffer(flight.buffer);
      flight.done({.error = std::move(error)});
      continue;
    }
    m_inFlight.push_back(std::move(flight));
  }
  // the texels to the host once the frame is done; and the next frame's passes write the images only
  // once they are copied
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

std::string CaptureReadback::recordCopies(VkCommandBuffer cmd, const DevelopedFrame& frame, const PixelRect& crop, InFlight& flight) {
  if(crop.width == 0 || crop.height == 0)
    return "the frame holds no pixels";
  // the images the picture was made from, and where in the capture they go
  struct Source {
    FrameImage image;
    Texels Capture::* texels;
  };
  std::array<Source, 2> sources{};
  if(flight.capture.kind == CaptureKind::Developed)
    sources[0] = {frame.picture, &Capture::picture};
  else {
    if(flight.capture.lightShare > 0.0f)
      sources[0] = {frame.light, &Capture::light};
    if(flight.capture.lightShare < 1.0f)
      sources[1] = {frame.denoised, &Capture::denoised};
  }

  VkDeviceSize size = 0;
  for(size_t i = 0; i < sources.size(); ++i) {
    const Source& source = sources[i];
    if(!source.texels)
      continue;
    const std::optional<TexelFormat> format = texelFormatOf(source.image.format);
    if(!source.image.image || !format)
      return std::format("the renderer's image ({}) can't be read back", string_VkFormat(source.image.format));
    size            = (size + kPartAlignment - 1) / kPartAlignment * kPartAlignment;
    flight.parts[i] = {.texels = source.texels,
                       .format = *format,
                       .offset = size,
                       .size   = VkDeviceSize(crop.width) * crop.height * texelSize(*format)};
    size += flight.parts[i].size;
  }
  if(const VkResult r = m_alloc->createBuffer(flight.buffer, size, VK_BUFFER_USAGE_2_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                              VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
     r != VK_SUCCESS)
    return std::format("a buffer of {} bytes to read it back into could not be made ({})", size, string_VkResult(r));

  for(size_t i = 0; i < sources.size(); ++i) {
    if(!flight.parts[i].texels)
      continue;
    const VkBufferImageCopy region{
        .bufferOffset     = flight.parts[i].offset,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageOffset      = {int32_t(crop.x), int32_t(crop.y), 0},
        .imageExtent      = {crop.width, crop.height, 1},
    };
    vkCmdCopyImageToBuffer(cmd, sources[i].image.image, sources[i].image.layout, flight.buffer.buffer, 1, &region);
  }
  return {};
}

void CaptureReadback::submitted(uint64_t signal) {
  for(InFlight& flight : m_inFlight)
    if(flight.signal == kNotSubmitted)
      flight.signal = signal;
}

void CaptureReadback::poll(uint64_t completed) {
  // taken out first: a callback may ask for another
  std::vector<InFlight> done;
  for(auto it = m_inFlight.begin(); it != m_inFlight.end();) {
    if(it->signal != kNotSubmitted && it->signal <= completed) {
      done.push_back(std::move(*it));
      it = m_inFlight.erase(it);
    } else
      ++it;
  }
  for(InFlight& flight : done) {
    Capture capture = std::move(flight.capture);
    if(!flight.buffer.mapping)  // VMA maps memory it is asked to give the host random access to
      capture.error = "its buffer isn't mapped";
    else if(const VkResult r = m_alloc->invalidateBuffer(flight.buffer); r != VK_SUCCESS)
      capture.error = std::format("its texels could not be read ({})", string_VkResult(r));
    else
      for(const Part& part : flight.parts) {
        if(!part.texels)
          continue;
        const std::byte* begin = reinterpret_cast<const std::byte*>(flight.buffer.mapping) + part.offset;
        capture.*part.texels   = {.format = part.format, .bytes = std::vector<std::byte>(begin, begin + part.size)};
      }
    m_alloc->destroyBuffer(flight.buffer);
    flight.done(std::move(capture));
  }
}

}  // namespace fv::render
