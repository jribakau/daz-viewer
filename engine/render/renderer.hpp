#pragma once

#include "engine/render/world_frame.hpp"
#include "engine/render/after_frame.hpp"
#include "engine/render/develop_pass.hpp"
#include "engine/render/display_mode.hpp"
#include "engine/render/environment.hpp"
#include "engine/render/frame_profiler.hpp"
#include "engine/render/gpu_scene.hpp"
#include "engine/render/gpu_timer.hpp"
#include "engine/render/hdr_pass.hpp"
#include "engine/render/path_trace_pass.hpp"
#include "engine/render/pixel_times.hpp"
#include "engine/render/rain_pass.hpp"
#include "engine/render/ray_reconstruction.hpp"
#include "engine/render/readback.hpp"
#include "engine/render/render_settings.hpp"
#include "engine/render/gizmo_pass.hpp"
#include "engine/render/selection_pass.hpp"
#include "engine/render/sky.hpp"
#include "engine/render/still_denoiser.hpp"
#include "engine/render/still_pace.hpp"
#include "engine/render/strand_settle.hpp"
#include "engine/render/strand_settle_pass.hpp"
#include "engine/render/weather.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/math.hpp"
#include "engine/scene/stage.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv::render {

class Device;
namespace shaderio {
struct PathFrame;  // shaders/shader_io.h, kept out of here with its macros
}

/// What a frame draws, on the render thread only, into a picture of its own that the caller presents
/// or copies: the scene path traced in its surroundings (PathTracePass), or the surroundings alone
/// while there is no scene, as the stage it is given says (the view, the look, the light), developed
/// into the picture (DevelopPass). Each frame adds samples to the light, as many as fit a share of the
/// display's frame (StillPace), while the view, the surroundings, the framing, the scene and the size
/// stay as they were, up to the settings' still samples; any change to them starts it over, and the
/// look only develops it again. How it draws is the user's (RenderSettings).
///
/// While the view changes, and for a moment after, DLSS Ray Reconstruction draws it instead: a sample
/// a frame at a smaller size, denoised and upscaled by the network from its history. The still's
/// accumulation then takes over, the picture blending from the network's last frame into it as its
/// samples come in.
///
/// Owns the scene drawn, the light and the picture, the environment's image and what each frame's
/// passes read; its GPU memory comes from the device's allocator, which the SceneBuilder makes the
/// scenes it is given with.
class Renderer {
public:
  Renderer();
  Renderer(const Renderer&)            = delete;
  Renderer& operator=(const Renderer&) = delete;
  ~Renderer();

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Draws `scene` from the next frame on, in place of the last one, its ground under `bounds`: its TLAS
  /// built first, in that frame. The next submission waits for `ready` first (takeSceneWait). The last
  /// scene is kept until no frame in flight reads it: frames up to `lastFrame`, the frame timeline's value
  /// last submitted. What its change from the last says still holds is kept (GpuScene::Change): the still
  /// where it draws the same picture, the settled hair where it and what it collides with stayed.
  void setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame);
  /// Lets go of the scene drawn, which is freed once no frame in flight reads it (frames up to
  /// `lastFrame`, as setScene's): a scene about to be built needs its memory. With `holdPicture` the
  /// picture drawn last is shown meanwhile, developed as the look says but traced no further, until the
  /// next setScene; without, the stage is drawn empty.
  void dropScene(uint64_t lastFrame, bool holdPicture);
  bool hasScene() const { return m_scene && !m_scene->empty(); }
  /// Whether the stage's floor is drawn (its ground's mode, the ground's water and the shadow catcher on it):
  /// not where land stands round the scene (a planet's ground, a meadow's, a forest's), which takes its place
  bool floorDrawn() const {
    return m_stage.surroundings.ground.mode != scene::Ground::Mode::Off && !(hasScene() && m_scene->world());
  }
  /// What the next submission must wait for before it reads a scene just set; given once
  std::optional<VkSemaphoreSubmitInfo> takeSceneWait() { return std::exchange(m_sceneWait, std::nullopt); }
  /// Frees the scenes and environment images replaced at or before `completedFrame` on the frame
  /// timeline, and hands back the picks done by then; with the device idle, every one
  void releaseRetired(uint64_t completedFrame);

  /// Draws with `stage` from the next frame on: its view, look and light
  void setStage(const scene::Stage& stage);
  /// Lights an environment of scene::Environment::Source::Image with a `width` x `height` image, from
  /// its `sampling` (environmentSampling's), from the next frame on: in place of the last, which is kept
  /// until no frame in flight reads it (frames up to `lastFrame`). Uploads it on the device's queue and
  /// waits: on the render thread.
  /// @return what went wrong, for the user; empty on success, and the last image stays on a failure
  [[nodiscard]] std::string setEnvironmentImage(const EnvironmentSampling& sampling, uint32_t width, uint32_t height, uint64_t lastFrame);
  /// Composes the view for `framing`, drawn as a guide
  void setFraming(const scene::Framing& framing);
  /// Draws as `settings` say from the next frame on (RenderSettings: what each change starts over).
  /// Their vsync is the viewport's.
  void setSettings(const RenderSettings& settings);
  /// The samples of each pixel's light so far
  uint32_t samples() const { return m_samples; }
  /// Whether another frame would draw the picture as the last one did: the still has every sample it
  /// takes and its last denoise, nothing settles or hands off, the view stands, and nothing waits on a
  /// frame (a pick, a scene or image to free); a picture held (dropScene) is, as nothing traces it; and
  /// one that waits for its denoiser to start (waiting()). Until something changes it (a setter), the
  /// viewport needn't draw.
  bool settled() const;
  /// Whether the still is settled only for now: it has every sample it takes before its denoiser starts
  /// (NGX's 1.5 s from launch), which hasn't yet, and draws on once it has, as nothing else changes it.
  /// A frame before then would draw the picture as the last one did (the old renderer drew them flat out).
  bool waiting() const;
  /// Whether the picture is the last scene's, held while a build waits for its memory (dropScene): not
  /// traced, so neither the view's still nor its scene's, whatever the view does meanwhile
  bool holding() const { return m_holding; }
  /// The viewport stopped drawing a settled picture: the gap until the next frame isn't the display's.
  /// The log says how many frames before it traced nothing, and why they were drawn.
  void idled();
  /// What the images the frames make only once they use them would take for a picture `extent`'s size
  /// that aren't made yet, bytes: Ray Reconstruction's for the moving view (from the picture's size, the
  /// most it takes) and the still denoiser's, for those turned on and NGX has or may yet have. What a
  /// scene's build keeps free for them (SceneBuilder::build's framesToCome); their networks' own memory
  /// isn't known, and kBuildHeadroom keeps room for it.
  uint64_t imagesToCome(VkExtent2D extent) const;
  /// What the images a picture `extent` big takes as `settings` draw it take, bytes: the light, the
  /// picture, bloom's and the still denoiser's (when on), and the rain's where it `rains`; not the moving
  /// view's network's, which a picture of a size of its own (setStillOnly) doesn't make. What making a
  /// picture of another size asks of the GPU's memory past those it frees.
  static uint64_t pictureBytes(VkExtent2D extent, const RenderSettings& settings, bool rains = false);
  /// Draws the still alone, or the moving view's network again: a picture rendered at a size of its own
  /// (Viewport::setPictureSize) is refined and kept, never drawn moving nor kept drawing, and the network's
  /// memory is given back meanwhile; a pick waits for the view to come back
  void setStillOnly(bool stillOnly);
  /// Nobody watches the frames from now on, only the stills they refine to (a still sequence's, saved one
  /// after another), or someone does again: unwatched, a dForce hair settles out of sight, quickest, not
  /// drawn as it moves (RenderSettings::liveHair), as for a picture of a size of its own
  void setUnwatched(bool unwatched);
  /// The samples the still stops at
  uint32_t maxSamples() const { return stillSamplesIn(displayDrawn(), m_settings.stillSamples); }

  /// Draws as View › Display's `mode` says from the next frame on (DisplayMode): a mode whose rays draw
  /// other than the last's starts the still over, one that only develops it otherwise doesn't. Time's
  /// pipeline is made on a thread of its own the first time it is asked for, the picture shaded meanwhile.
  void setDisplay(DisplayMode mode);
  /// The mode the frames draw: the one set, but Shaded while Time's pipeline is being made, or where it
  /// can't be (a GPU without the device's clock)
  DisplayMode displayDrawn() const;
  /// Whether `mode` can be drawn on this GPU: Time takes the device's clock (Device::shaderClock)
  bool canDisplay(DisplayMode mode) const;
  /// What keeps the mode set from being drawn as it says, as the last frame recorded found it: Time's
  /// pipeline being made or failed, Samples' map not drawn and why
  DisplayNote displayNote() const { return m_displayNote; }
  /// What the physical sky's clouds left of its light at its last settled bake, as read back
  const scene::CloudReading& cloudReading() const { return m_cloudReading; }
  /// Display › Time's newest reading, once: the breakdown of the picture's time by what its pixels met (a
  /// large one's over the frames that traced each band of it); none new
  std::optional<PixelTimeReading> takePixelTimes() { return std::exchange(m_pixelTimeReading, std::nullopt); }
  /// Writes the picture for an HDR display as `output` says from the next frame on; none: SDR alone
  void setHdrOutput(std::optional<HdrOutput> output);
  /// After recordSelection: what the swapchain is given, the picture's size in
  /// VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL with its writes visible to transfers: the HDR picture where frames
  /// are HDR and this frame made it (hdrShown()), else the picture record() returned
  [[nodiscard]] VkImage recordOutput(VkCommandBuffer cmd);
  /// Whether the last recordOutput() gave the HDR picture
  bool hdrShown() const { return m_hdrShown; }
  /// How long the GPU took over a sample of the path tracer's last frame read back (its last DLSS
  /// frame, when the frame was one), ms; 0 before one
  double traceMs() const { return m_lastFrameDlss ? m_dlssTimer.lastMs() : m_timer.lastMs() * double(m_bands); }
  /// The size Ray Reconstruction denoised the last frame from; zero when the frame wasn't its
  VkExtent2D denoisedFrom() const {
    return m_lastFrameDlss ? m_rr.createdInput(RayReconstruction::Network::Moving) : VkExtent2D{};
  }
  /// The samples of the still the shown picture was denoised from; 0 when it isn't denoised
  uint32_t stillDenoisedFrom() const { return m_stillGuided && !m_lastFrameDlss ? m_still.denoisedSamples() : 0; }

  /// Records the frame, `extent`'s size, into the renderer's picture.
  /// @return the picture, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL with its writes visible to
  /// transfers, for the caller to present or copy; null when there is nothing to show (the pass
  /// didn't start, or its image couldn't be made)
  [[nodiscard]] VkImage record(VkCommandBuffer cmd, VkExtent2D extent);
  /// What the picture record() last returned was developed from, for a capture to copy after it in the
  /// same command buffer (CaptureReadback)
  const DevelopedFrame& developed() const { return m_developed; }

  /// Picks what is under `at` in the next frame recorded (SelectionPass::request: from (0, 0) at the
  /// view's top left corner to (1, 1) at its bottom right); `done` gets it on the render thread
  void pick(glm::vec2 at, SelectionPass::Done done) { m_selection.request(at, std::move(done)); }
  /// Outlines `prop` (scene::Placement::prop) from the next frame on; 0 none
  void select(uint32_t prop) { m_selection.select(prop); }
  /// Draws `gizmo` over the picture from the next frame on, after the outline (GizmoPass)
  void setGizmo(scene::Gizmo gizmo) { m_gizmo.set(std::move(gizmo)); }
  /// Draws `markers` (cameras', lights') over the picture from the next frame on, under the gizmo
  void setMarkers(std::vector<scene::Marker> markers) { m_gizmo.setMarkers(std::move(markers)); }
  /// Draws the ground grid over the picture from the next frame on, on the scene's floor, or not
  void showGrid(bool shown) { m_selection.showGrid(shown); }
  /// Records the picks asked for, and the ground grid, the selection's outline and the gizmo over the
  /// picture record() returned, which it leaves as record() did: after the caller has copied what a
  /// capture takes of the picture, so a saved picture has none of them
  void recordSelection(VkCommandBuffer cmd);
  /// The frame recorded last is submitted, done when the frame timeline reaches `signal`: its picks', and
  /// what it replaced (the settled hair's BLASes compacted) is freed once it is done
  void submitted(uint64_t signal);
  /// What each stretch of a frame takes (the stats overlay's): the caller begins and ends each frame
  /// round what it records, the renderer times its passes inside
  FrameProfiler&       profiler() { return m_profiler; }
  const FrameProfiler& profiler() const { return m_profiler; }

private:
  /// Makes the light and the picture `extent`'s size, when they aren't
  bool ensureImages(VkExtent2D extent);
  /// The light no longer holds: the still starts over, and Ray Reconstruction draws the view for a while.
  /// A change of `appearance` (what a surface shows where it stands) drops the network's history too.
  void lightChanged(bool appearance);
  /// Adds this frame's samples to the still's light (StillPace), up to the settings' still samples
  void recordSample(VkCommandBuffer cmd, VkExtent2D extent);
  /// Settles the scene's strand hair by a frame's share of its steps, out of sight, while it settles,
  /// and draws it where it came to rest on the last; puts it back as drawn when the settings turn
  /// settling off, and settles it anew when on. The light changes as it is drawn. Once the frame that
  /// drew it is done, its BLASes are compacted and its scratch let go (GpuScene::compactSettled).
  void recordSettle(VkCommandBuffer cmd);
  /// Puts the scene's settling hair back as styled, its BLASes built over it, before the frame's first TLAS
  /// build reads them: where the build left them to the first frame that draws it (GpuScene::settleBuilt),
  /// or where it shows as it settled while a settle anew waits (kSettleAfter) for the edits to pause
  void putBackHair(VkCommandBuffer cmd);
  /// What the scene replaced as it was recorded (GpuScene::takeReplaced), freed once this frame is done
  void retireReplaced();
  /// Whether NGX has started (on its thread, since init): said in the log the frame it's known
  bool startedRayReconstruction();
  /// Whether the still denoiser's pipelines have been made (on their thread, since init): said in the
  /// log the frame it's known
  bool startedStillDenoiser();
  /// Whether the still's denoiser is on and hasn't started yet, NGX or its pipelines, as far as this
  /// frame knows: it may yet denoise this still (never one of display values, View › Display's checks)
  bool stillDenoiserStarting() const;
  /// Decides whether this frame's sample of the still carries the still denoiser's guides (`ready`:
  /// it can run), making its images when they aren't. None while the view `moving`: the still starts
  /// over each frame, and a resize would make them each frame.
  void prepareStill(VkCommandBuffer cmd, VkExtent2D extent, bool ready, bool moving);
  /// The still as its denoiser reads it, at `extent`
  StillDenoiser::Still stillOf(VkExtent2D extent) const;
  /// Makes Ray Reconstruction's network and images for `extent`, when they aren't; false when it can't
  bool ensureRayReconstruction(VkCommandBuffer cmd, VkExtent2D extent);
  /// Frees the network's images; the caller makes sure no frame in flight reads them
  void destroyRayReconstructionImages();
  /// Frees the moving view's network and its images, once the frames in flight are done with them;
  /// nothing before NGX has started
  void releaseMovingNetwork();
  /// Traces a frame for Ray Reconstruction and has the network denoise it into its output.
  /// @return false when the network failed: the frame is the path tracer's to draw
  bool recordDlssFrame(VkCommandBuffer cmd);
  /// Writes what this frame's path tracer reads into m_frameData, after the last frame's has read it
  void writeFrameData(VkCommandBuffer cmd, const shaderio::PathFrame& frame);
  /// What the path tracer reads this frame, at `extent`, its rays `jitter`ed in a DLSS frame
  shaderio::PathFrame pathFrame(VkExtent2D extent, glm::vec2 jitter) const;
  /// Whether Display › Time's pipeline has been made (on its thread, since setDisplay asked): said in the
  /// log the frame it's known
  bool startedPixelTime();
  /// The path tracer the still's samples go through in the mode drawn
  const PathTracePass& stillPass() const;
  /// The develop pass's light and view for the mode drawn: the Samples map's moments, where they are
  void displayInputs(DevelopPass::Inputs& in) const;
  /// Whether this frame's develop pass draws Display › Samples' map: a still whose denoiser takes its
  /// moments, not the moving view's frame
  bool samplesMapped() const;
  /// The note on the mode set for this frame, the view `moving` or not (displayNoteOf)
  DisplayNote noteOf(bool moving) const;

  // A scene or an environment image replaced while frames up to `lastFrame` may still read it
  struct Retired {
    std::shared_ptr<void> held;
    uint64_t              lastFrame = 0;
  };
  /// The environment image the stage lights with: the loaded one for Source::Image, the studio's
  /// otherwise
  const EnvironmentMap& environmentMap() const;
  /// The image the path tracer lights with as the environment: the physical sky's field while it draws,
  /// else environmentMap()'s (renderer_sky.cpp)
  VkDescriptorImageInfo environmentImage() const;
  /// The look the light is developed through: the stage's, its exposure the camera's under the physical sky
  /// (scene::skyExposure: following the sun and the clouds) over the light's scale
  scene::Look developedLook() const;
  /// What the physical sky's exposure multiplies the look's by (1 under any other sky)
  float skyExposureFactor() const;
  /// Brings the physical sky up to the stage for this frame (Sky::record), and the light's scale to its
  /// exposure: either changed, the still starts over
  void recordSky(VkCommandBuffer cmd, std::chrono::steady_clock::time_point now);
  /// The weather this frame (renderer_weather.cpp): the rain prepared (its clock, its shelter map) and what the
  /// path tracer reads of the haze, the ground's water, the rain and the skin's water, written with its frame
  void recordWeather(VkCommandBuffer cmd, VkExtent2D extent, std::chrono::steady_clock::time_point now);
  /// The light the develop pass takes with the rain's drops over it, `light` and `denoised` blended by
  /// `lightShare` (renderer_weather.cpp); null where it doesn't rain. `sameView`: the frame goes on with the
  /// still the frames before drew, whose depth the rain keeps
  VkImageView composeRain(VkCommandBuffer cmd, VkImageView light, VkImageView denoised, float lightShare, bool sameView);

  Device*                              m_device = nullptr;
  nvvk::ResourceAllocator*             m_alloc  = nullptr;  // the device's
  std::shared_ptr<GpuScene>            m_scene;
  std::optional<VkSemaphoreSubmitInfo> m_sceneWait;
  std::vector<Retired>                 m_retired;
  std::vector<std::shared_ptr<void>>   m_retiring;  // replaced in the frame being recorded, until it is submitted
  /// The settled hair's compaction, once the frame its settle ended in is done (and again each frame until
  /// its answers are in)
  AfterFrame    m_compaction;
  scene::Bounds m_sceneBounds;
  /// A planet's part of the frames: its water's clock, the bodies' light summed, the eye's water (pathFrame's)
  mutable WorldFrame m_worldFrame;
  scene::Stage       m_stage;
  scene::Framing     m_framing;
  RenderSettings     m_settings;           ///< as setSettings was given them, within their ranges
  float              m_viewAspect = 0.0f;  // this frame's width over height

  StrandSettlePass m_strandSettle;
  double           m_settledSeconds = 0.0;   ///< how long the scene's strand hair has settled, of kSettleSeconds
  bool             m_settleDone     = true;  ///< it has, or has nothing to settle: no more steps
  bool             m_settleOn       = true;  ///< the settings' settleHair as the hair last was
  SettlePace       m_settlePace;             ///< its steps a frame, and whether it is drawn as it moves
  uint32_t         m_settleFrames  = 0;      ///< the frames it has settled over, for the log
  double           m_settleSeconds = 0.0;    ///< and how long that took
  bool             m_settleLog     = false;  ///< the log is yet to say so, once the GPU's times are read back
  std::chrono::steady_clock::time_point m_settleStarted;  ///< for the log
  /// When a scene that settles its hair anew was drawn: its settle waits for the edits to pause
  /// (kSettleAfter), so a drag's steps don't each wait behind one
  std::chrono::steady_clock::time_point m_settleAsked;
  PathTracePass                         m_pathTrace;
  GpuTimer                              m_timer;           ///< the path tracer's bands of samples, a stretch a frame
  StillPace                             m_pace;            ///< how many of them a frame traces
  std::chrono::steady_clock::time_point m_lastFrameBegan;  ///< record()'s last call, which the pace's gaps are from
  double      m_frameGap = 0.0;  ///< the time between the last two frames' starts, seconds: a live hair's steps a frame
  uint32_t    m_mostFrameSamples = 0;  ///< the most this still's frames have traced, for the log
  DevelopPass m_develop;
  nvvk::Image m_light;   ///< the scene's light, linear: the mean of m_samples samples, developed into the picture
  nvvk::Image m_output;  ///< the frame's picture, sRGB-encoded, blitted to the swapchain
  EnvironmentMap m_environment;                 ///< the studio's image, which lights the scene and the background reads
  std::shared_ptr<EnvironmentMap> m_image;      ///< the image loaded last (Source::Image's); none before one is
  nvvk::Buffer                    m_frameData;  ///< this frame's PathFrame, written before each dispatch
  nvvk::AccelerationStructure     m_emptyTlas;  ///< what the path tracer traces while there is no scene
  VkExtent2D                      m_imageExtent{};  ///< m_light's and m_output's
  uint32_t                        m_samples = 0;    ///< in m_light, since it last started over
  uint32_t m_bands     = 1;  ///< the bands of rows a sample of the picture is traced in (bandCount), m_timer's things
  uint32_t m_band      = 0;  ///< of the next sample's, those traced: it is added to m_samples once all are
  bool     m_stillOnly = false;                                ///< setStillOnly's
  bool     m_unwatched = false;                                ///< setUnwatched's
  std::chrono::steady_clock::time_point m_lightStarted;        ///< when the first of them was recorded
  std::chrono::steady_clock::time_point m_lastChange;          ///< when the light last stopped holding (lightChanged)
  bool                                  m_lightFresh = false;  ///< m_light was just made: nothing in it is kept
  bool  m_holding = false;        ///< the scene was dropped for another's memory: the last picture is shown (dropScene)
  float m_lastLightShare = 1.0f;  ///< the share of the still's light in the last picture developed
  bool  m_ready          = false;

  // DLSS Ray Reconstruction: the view while it changes
  struct RayReconstructionImages {
    nvvk::Image color, diffuseAlbedo, specularAlbedo, normalRoughness, motion, depth;  ///< at the network's input size
    nvvk::Image output;  ///< the denoised light, the picture's size
  };
  RayReconstruction m_rr;
  PathTracePass     m_pathTraceDlss;
  GpuTimer          m_dlssTimer;  ///< its traces, apart from the still's samples
  // the still's denoiser
  PathTracePass m_pathTraceStill;  ///< the still with its guides
  StillDenoiser m_still;
  bool          m_stillGuided  = false;  ///< this still's samples carry its guides, and it denoises them
  uint32_t      m_guideSamples = 0;      ///< in its guides: they begin when it comes up, as the light goes on
  /// its pipelines, made on a thread of their own beside NGX's start: what went wrong, empty when nothing did
  std::future<std::string> m_stillStarting;
  bool m_stillStarted = false;  ///< m_stillStarting came back empty: the render thread may use m_still
  /// NGX's start and the DLSS frame's pipeline, on a thread of their own while the first frames are
  /// path traced: why Ray Reconstruction isn't available, empty when it is
  std::future<std::string> m_rrStarting;
  bool                     m_rrStarted = false;  ///< m_rrStarting came back empty: the render thread may use m_rr
  RayReconstructionImages  m_rrImages;
  scene::RayFrame          m_lastDlssRay;     ///< the last DLSS frame's camera, unjittered: what motion is from
  uint32_t                 m_dlssFrames = 0;  ///< traced, for the jitter and the random numbers
  VkExtent2D m_rrFailedAt{};           ///< the size it last failed at: not tried there again until it's turned on anew
  bool       m_rrReset       = true;   ///< the next DLSS frame drops the network's history
  bool       m_lastFrameDlss = false;  ///< the last frame was the network's
  /// The network holds a frame its next one can follow: one it evaluated, from m_lastDlssRay, with
  /// nothing since that motion can't describe (that sets m_rrReset). Stills between don't end it.
  bool m_rrHistory = false;
  bool m_handoff   = false;  ///< the picture still blends from the network's last frame

  DevelopedFrame m_developed;  ///< the last picture's sources (developed)
  SelectionPass  m_selection;  ///< picks, and the selection's outline over the picture
  GizmoPass      m_gizmo;      ///< a posed bone's handles over the picture, after the outline
  FrameProfiler  m_profiler;   ///< each stretch of a frame's time
  // the physical sky (renderer_sky.cpp)
  Sky                 m_sky;
  bool                m_skyDrawn = false;    ///< this frame draws it
  scene::SkyLight     m_skyLight;            ///< what it lights with, for the stage's surroundings
  scene::CloudReading m_cloudReading;        ///< what its clouds left of its light, as last read back
  bool                m_redevelop  = false;  ///< the exposure moved with a reading: the picture is developed again
  float               m_lightScale = 1.0f;   ///< PathFrame::lightScale

  // the weather (renderer_weather.cpp): the rain's drops, and what the path tracer reads of it
  RainPass              m_rain;
  WeatherBuffer         m_weatherBuffer;
  shaderio::PathWeather m_weather{};  ///< this frame's, written beside its PathFrame

  // View › Display (renderer_display.cpp)
  DisplayMode   m_display = DisplayMode::Shaded;  ///< as setDisplay was given it
  PathTracePass m_pathTraceTime;                  ///< Display › Time's still
  /// its pipeline, made on a thread of its own the first time Time is asked for: what went wrong
  std::future<std::string> m_timeStarting;
  bool                     m_timeStarted = false;  ///< m_timeStarting came back empty
  bool                     m_timeFailed  = false;  ///< it came back with an error: asked for again, it is tried again
  DisplayNote              m_displayNote = DisplayNote::None;  ///< displayNote()'s, the last frame's
  PixelTimeSums            m_pixelTimeSums;                    ///< Time's sums, read back
  PixelTimeSweep           m_pixelTimeSweep;           ///< its frames' readings, until they hold the whole picture
  float                    m_pixelTimeScale = 0.0f;    ///< from the newest whole reading (PathFrame::pixelTimeScale)
  std::optional<PixelTimeReading> m_pixelTimeReading;  ///< the newest whole one, until taken
  // HDR display output
  HdrPass                  m_hdr;
  std::optional<HdrOutput> m_hdrOutput;         ///< as setHdrOutput was given it
  bool                     m_hdrMade  = false;  ///< this frame's develop wrote the HDR picture
  bool                     m_hdrShown = false;  ///< recordOutput() gave it
  /// What kept a frame that traced nothing (no sample, not the network's) from letting the picture settle
  enum class Untraced : uint8_t {
    Denoise,  ///< the still's last denoise was still to come
    Handoff,  ///< the picture still blended from the network's last frame
    Holding,  ///< the view changed a moment ago (kDlssHold)
    Rest,     ///< anything else
    Count,
  };
  /// The frames since the viewport last rested that traced nothing, by what kept the picture from settling
  std::array<uint32_t, size_t(Untraced::Count)> m_untraced{};
};

}  // namespace fv::render
