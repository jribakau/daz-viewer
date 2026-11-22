// The renderer's View › Display modes and its HDR display output (renderer.hpp): what the frames draw in
// each mode, Display › Time's pipeline and sums, and the picture an HDR display is sent.

#include "engine/render/device.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/shaders/shader_io.h"
#include "engine/render/shaders/still_keep.h"

#include <nvutils/logger.hpp>
#include <volk.h>

#include <chrono>
#include <future>

namespace fv::render {

void Renderer::setDisplay(DisplayMode mode) {
  // Time asked for again after its pipeline failed: it is made again
  const bool retry = mode == DisplayMode::Time && m_timeFailed;
  if((mode == m_display && !retry) || mode >= DisplayMode::Count)
    return;
  const DisplayMode was = displayDrawn();
  m_display             = mode;
  // Time's pipeline, the first time it is asked for, on a thread of its own: the picture is shaded meanwhile
  if(mode == DisplayMode::Time && canDisplay(mode) && !m_timeStarted && !m_timeStarting.valid() && m_device) {
    m_timeFailed       = false;
    const VkDevice dev = m_device->context().getDevice();
    m_timeStarting = std::async(std::launch::async,
                                [this, dev] { return m_pathTraceTime.init(dev, PathTracePass::Variant::PixelTime); });
  }
  if(!keepsStill(was, displayDrawn()))
    lightChanged(true);           // its rays draw other things: the still starts over, and the network's history goes
  m_displayNote = noteOf(false);  // at once, for a viewport at rest until Time's pipeline comes
}

DisplayMode Renderer::displayDrawn() const {
  if(m_display == DisplayMode::Time && !m_timeStarted)
    return DisplayMode::Shaded;
  return m_display;
}

bool Renderer::canDisplay(DisplayMode mode) const {
  return mode != DisplayMode::Time || (m_device && m_device->shaderClock());
}

bool Renderer::startedPixelTime() {
  if(m_timeStarted || !m_timeStarting.valid() || m_timeStarting.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return m_timeStarted;
  const std::string error = m_timeStarting.get();
  m_timeStarted           = error.empty();
  if(!m_timeStarted) {
    LOGE("Renderer: %s Display › Time isn't drawn.\n", error.c_str());
    m_pathTraceTime.deinit();  // what the attempt made before it failed: the next one starts from nothing
    m_timeFailed = true;       // the legend says so; Time asked for again tries again
    return false;
  }
  LOGI("Renderer: Display › Time's pipeline is made\n");
  if(m_display == DisplayMode::Time)
    lightChanged(true);  // shaded until now: its still starts
  return true;
}

const PathTracePass& Renderer::stillPass() const {
  if(displayDrawn() == DisplayMode::Time)
    return m_pathTraceTime;
  return m_stillGuided ? m_pathTraceStill : m_pathTrace;
}

bool Renderer::samplesMapped() const {
  // the moving view's frames are the network's: the picture, as the still's moments are of the last still
  return displayDrawn() == DisplayMode::Samples && m_stillGuided && m_guideSamples > 0 && !m_lastFrameDlss;
}

DisplayNote Renderer::noteOf(bool moving) const {
  return displayNoteOf({.set              = m_display,
                        .timeStarted      = m_timeStarted,
                        .timeFailed       = m_timeFailed,
                        .samplesMapped    = samplesMapped(),
                        .moving           = moving || m_lastFrameDlss,
                        .denoiserStarting = stillDenoiserStarting()});
}

void Renderer::displayInputs(DevelopPass::Inputs& in) const {
  const DisplayMode mode = displayDrawn();
  in.view                = developView(mode);
  in.samples             = m_samples;
  in.maxSamples          = maxSamples();
  // Display › Samples: the still's own light beside its moments, where its denoiser averages them; the
  // picture as it is without (the legend says why)
  if(samplesMapped()) {
    in.light         = m_light.descriptor.imageView;
    in.lightShare    = 1.0f;
    in.moments       = m_still.guides().moments;
    in.guideSamples  = m_guideSamples;
    in.keepThreshold = shaderio::stillKeepThreshold(m_settings.keepDetailNoise(), m_stage.look.toneMapExposure());
  }
}

void Renderer::setHdrOutput(std::optional<HdrOutput> output) {
  if(output == m_hdrOutput)
    return;
  const bool wasOn = m_hdrOutput.has_value();
  m_hdrOutput      = output;
  if(wasOn && !output && m_hdr.made()) {
    vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read them
    m_hdr.release();
  }
}

VkImage Renderer::recordOutput(VkCommandBuffer cmd) {
  m_hdrShown = m_hdrMade && m_hdrOutput;
  if(!m_hdrShown)
    return m_output.image;
  return m_hdr.compose(cmd, m_output.image, m_output.descriptor.imageView, m_imageExtent, *m_hdrOutput);
}

}  // namespace fv::render
