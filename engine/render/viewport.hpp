#pragma once

#include "engine/core/command_queue.hpp"
#include "engine/core/frame_pacer.hpp"
#include "engine/core/worker.hpp"
#include "engine/render/display_hdr.hpp"
#include "engine/render/frame_history.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/scene_builder.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scene/stage.hpp"

#include <nvvk/swapchain.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fv::render {

class Device;

/// Draws into one native window on a render thread of its own, so the UI thread never waits on the
/// GPU or the engine: a shader build or a long frame stalls this thread, not the window. Putting a
/// scene on the GPU stalls neither: it is built on a thread of its own, on a queue of its own beside
/// the frames, and the render thread only swaps the finished scene in.
///
/// It draws what it is given (the stage, the framing, the scene), and knows no files or documents:
/// session::Session decides what to draw. The calls below post commands the render thread runs before
/// its next frame; stats() and failure() read back how it draws. The render thread owns the
/// swapchain, the frame ring and the renderer, and presents the renderer's picture, or a test pattern
/// when it has none.
///
/// It runs once: stop() closes its build thread and its command queue for good, so a stopped viewport
/// can't be started again; make another.
class Viewport {
public:
  struct Stats {
    uint64_t frames       = 0;  ///< frames presented since start()
    double   frameMs      = 0;  ///< time between presents, smoothed
    uint32_t width        = 0;  ///< the swapchain's size in pixels; 0 while the window is minimised
    uint32_t height       = 0;
    double   sinceFrameMs = 0;  ///< how long ago the last frame was presented: grows while the render thread is busy
    uint32_t samples      = 0;  ///< of each pixel's light so far, up to maxSamples
    uint32_t maxSamples   = 0;  ///< the samples the still stops at
    double   traceMs      = 0;  ///< the GPU's time over the path tracer's last sample
    uint32_t denoisedFromWidth = 0;  ///< the size DLSS Ray Reconstruction denoised the last frame from; 0 when it didn't
    uint32_t denoisedFromHeight = 0;
    uint32_t stillDenoisedFrom  = 0;      ///< the samples of the still the picture was denoised from; 0 when it wasn't
    bool     idle               = false;  ///< the picture is finished: no frame is drawn until something changes it
    /// Idle on a picture held while a scene builds without the one it showed (Renderer::holding): not the
    /// view's still, which is traced once the build lands
    bool held = false;
    /// From a stage sent (the camera moved) to the present of the first frame drawn with it, ms: smoothed,
    /// and the last; the display's refresh and the compositor add to it
    double   inputMs      = 0;
    double   inputLastMs  = 0;
    uint64_t inputSamples = 0;  ///< how many it is of
    /// No frame is drawn while the still waits for its denoiser to start (Renderer::waiting): not idle,
    /// as the picture isn't finished
    bool        waiting = false;
    DisplayMode display = DisplayMode::Shaded;  ///< the View › Display mode the frames draw (Renderer::displayDrawn)
    /// What keeps the mode set from being drawn as it says, for its legend (Renderer::displayNote)
    DisplayNote displayNote = DisplayNote::None;
    /// The window's display is in HDR and a swapchain can be made for it: the Render tab's HDR applies
    bool                      hdrDisplay = false;
    bool                      hdr        = false;  ///< frames are sent in HDR, as `hdrSignal` at `hdrLevels`
    RenderSettings::HdrSignal hdrSignal  = RenderSettings::HdrSignal::ScRgb;  ///< how, while `hdr`
    HdrLevels                 hdrLevels;  ///< how bright its SDR white and its peak are shown, while `hdr`
    /// The picture's size as last drawn: the window's, or setPictureSize's while it is set (drawn even while
    /// the window is minimised)
    uint32_t pictureWidth  = 0;
    uint32_t pictureHeight = 0;
    /// The picture's images couldn't be made at setPictureSize's size (the GPU's memory ran out): nothing is
    /// drawn at it, and the log says why
    bool pictureFailed = false;
    /// What the physical sky's clouds left of its light at its last settled bake (the camera's meter)
    scene::CloudReading cloudReading;
  };

  /// What came of putting a scene on the GPU (setScene)
  struct Built {
    std::string     error;  ///< empty on success
    GpuScene::Stats stats;
    /// On a failure: the scene drawn was let go first to make room for it (SceneBuilder::build), and the
    /// stage is drawn empty now
    bool dropped = false;
  };

  Viewport()                           = default;
  Viewport(const Viewport&)            = delete;
  Viewport& operator=(const Viewport&) = delete;
  ~Viewport() { stop(); }

  /// Starts drawing into `hwnd`, a native window the caller keeps alive until stop() returns. Once:
  /// a viewport that has been stopped can't be started again. The renderer is made on the render
  /// thread, which failure() reports a failure of.
  /// @return what went wrong before the render thread started, for the user; empty on success
  [[nodiscard]] std::string start(Device& device, void* hwnd);
  /// Waits for an import under way and for the render thread's frame, then frees what they drew with.
  void stop();
  /// Started and not stopped; still true after a failure() stopped the drawing
  bool running() const { return m_thread.joinable(); }

  /// The window changed size: the swapchain is made again at the next frame.
  void resized();
  /// Draws as `settings` say from the next frame on: their vsync and frame limit here, the rest by the
  /// renderer (Renderer::setSettings)
  void setSettings(const RenderSettings& settings);
  /// Blocks the render thread for `duration`, as a long shader build would; the window must stay live.
  void stall(std::chrono::milliseconds duration);

  /// Builds `scene` on the GPU, beside the frames, and draws it in place of the scene drawn, its ground
  /// under `bounds`. When the GPU has the memory for it only without the scene drawn, that is let go
  /// first, its last picture held meanwhile; a build that fails after that leaves the stage empty
  /// (Built::dropped). `done` gets what came of it once it is drawn or has failed: on the render thread
  /// or the build's. A viewport that isn't running, or has failed, never calls it.
  void setScene(std::shared_ptr<const scene::RenderScene> scene, const scene::Bounds& bounds, std::function<void(Built)> done);
  /// How long after a version with BLASes built to be refitted (a drag's) is drawn, with none after it, a
  /// polish builds them again compacted (SceneBuilder::polish): a drag's steps come faster than this, and
  /// a slider let go is traced at full speed soon after
  static constexpr auto kPolishDelay = std::chrono::milliseconds(400);
  /// Draws with `stage` (the view, the look, the light) from the next frame on
  void setStage(const scene::Stage& stage);
  /// Lights an environment of scene::Environment::Source::Image with `image` from the next frame on,
  /// in place of the last (Renderer::setEnvironmentImage): how it is sampled is worked out on the
  /// build thread, and it goes up to the GPU on the render thread. `done` gets what went wrong (empty
  /// once it is drawn), on either. A viewport that isn't running, or has failed, never calls it.
  void setEnvironmentImage(std::shared_ptr<const scene::EnvironmentImage> image, std::function<void(std::string)> done);
  /// Composes the view for `framing`, drawn as a guide
  void setFraming(const scene::Framing& framing);
  /// Draws the picture `size` big from the next frame on rather than the window's size (an image rendered
  /// at a size of its own: File › Render Image), composed for its own shape without the frame guide, and
  /// shows it scaled to fit the window; drawn offscreen while the window is minimised. Only its still is
  /// drawn (Renderer::setStillOnly), without the outline, the grid or the gizmo over it; a pick waits.
  /// None: the window's size and framing again.
  void setPictureSize(std::optional<VkExtent2D> size);
  /// Nobody watches the frames from now on, only the stills they refine to, or someone does again
  /// (Renderer::setUnwatched): a still sequence's, whose dForce hair settles out of sight, quickest
  void setUnwatched(bool unwatched);
  /// Reads back the next picture drawn as `kind` says, cropped to the frame guide, or the pixel under
  /// `at` alone (CaptureReadback::request): copied in that frame's commands, and handed to `done` on the
  /// render thread once the GPU is done with it, never waited for. A viewport that isn't running, or
  /// fails first, never calls it.
  void capture(CaptureKind kind, std::function<void(Capture)> done, std::optional<glm::vec2> at = std::nullopt);
  /// Picks what is under `at`, from (0, 0) at the view's top left corner to (1, 1) at its bottom right:
  /// the camera's ray through that pixel's centre traced in the next frame's commands (SelectionPass),
  /// and handed to `done` on the render thread once the GPU is done with it, never waited for. A viewport
  /// that isn't running, or fails first, never calls it.
  void pick(glm::vec2 at, std::function<void(Pick)> done);
  /// Outlines the placements of `prop` (scene::Placement::prop) from the next frame on, over the picture
  /// shown but not a capture of it; 0 outlines nothing
  void setSelection(uint32_t prop);
  /// Draws `gizmo` over the picture shown from the next frame on, after the outline, but not over a
  /// capture of it; one not shown: none
  void setGizmo(scene::Gizmo gizmo);
  /// Draws `markers` (cameras', lights') over the picture shown from the next frame on, under the gizmo,
  /// but not over a capture of it (Renderer::setMarkers)
  void setMarkers(std::vector<scene::Marker> markers);
  /// Draws the ground grid over the picture shown from the next frame on, or not (Renderer::showGrid)
  void setGrid(bool shown);
  /// Draws as View › Display's `mode` says from the next frame on (Renderer::setDisplay)
  void setDisplay(DisplayMode mode);
  /// Display › Time's breakdown of the newest frame read back: what took its time, the largest share
  /// first (PixelTimeReading::shares); empty before one, or once another mode is set. Any thread.
  std::vector<PixelTimeShare> pixelTimes() const;
  /// The lines Display › Time's breakdown lists, the rest summed into one more
  static constexpr size_t kPixelTimeParts = 8;

  Stats stats() const;
  /// The frames presented after `since` (FrameHistory::since): the stats overlay's graph; any thread
  FrameHistory::Recent frameTimes(uint64_t since) const { return m_history.since(since); }
  /// What each stretch of a frame takes, smoothed (the stats overlay's function times); any thread
  FrameProfiler::Times profile() const { return m_renderer.profiler().times(); }
  /// Why the render thread stopped drawing for good (the GPU lost, a frame that couldn't be made or
  /// submitted), for the user; empty while it draws. The window and the UI carry on without it.
  std::string failure() const;

private:
  struct Frame {
    VkCommandPool   pool   = VK_NULL_HANDLE;
    VkCommandBuffer cmd    = VK_NULL_HANDLE;
    uint64_t        signal = 0;  ///< the frame timeline's value this slot signals when its GPU work ends
  };
  /// What came of a turn at drawing a frame
  enum class FrameOutcome {
    Presented,
    NotNow,  ///< no image to draw into yet, or the swapchain is out of date: try again next turn
    Failed,  ///< failure() says why; the render thread stops
  };

  void       post(std::function<void()> command);
  void       run(std::stop_token stop);
  VkExtent2D surfaceExtent() const;
  /// Draws a frame and presents it; one not `presented` is drawn offscreen alone (a picture of a size of
  /// its own while the window is minimised)
  FrameOutcome drawFrame(double timeSeconds, bool presented = true);
  /// What a frame drawn tells the stats, `drawn` its present (or its submission, offscreen)
  void countFrame(std::chrono::steady_clock::time_point drawn);
  /// Copies the renderer's `picture`, `pictureExtent` big, into the acquired swapchain image (scaled to fit
  /// it when it is another size) and leaves it ready to present
  void recordPresent(VkCommandBuffer cmd, VkImage picture, VkExtent2D pictureExtent);
  /// Draws the test pattern into the acquired swapchain image, for a frame the renderer has nothing for
  void recordTestPattern(VkCommandBuffer cmd, double timeSeconds);
  /// Frees the scenes the renderer holds (SceneBuilder::DropDrawn) for a build that needs their memory:
  /// on the render thread, waited for from the build thread's
  [[nodiscard]] bool dropDrawnScene();
  /// On the render thread: lets go of the scene drawn, the last picture held on screen, and frees it and
  /// those replaced once the frames in flight are done with them
  void dropScenesHeld();
  /// On the render thread: a polish of the version drawn is due (kPolishDelay since it was, no build on its
  /// way): it is built on the build thread (on a GPU without an upload queue, here, as builds are), and
  /// drawn in its place if it is still the version drawn
  void polishWhenDue();
  /// Stops the drawing for good: logs `why`, keeps it for failure(), and drops what is posted from now on
  void fail(std::string why);
  /// On the render thread: looks at the window's display once a second (or at once, `now`), and asks the
  /// swapchain for the format that sends the picture as the settings and the display say (HDR or SDR)
  void checkDisplay(bool now);
  /// On the render thread: the renderer told what the swapchain sends, before a frame
  /// @return whether that changed: the picture is drawn again
  bool setRendererHdr();
  /// The frame timeline's value the last frame submitted signals
  uint64_t                  lastSubmittedFrame() const;
  [[nodiscard]] std::string createFrames();
  void                      destroyFrames();

  Device*            m_device        = nullptr;
  void*              m_window        = nullptr;  // the native window, whose display decides HDR
  VkSurfaceKHR       m_surface       = VK_NULL_HANDLE;
  VkCommandPool      m_transientPool = VK_NULL_HANDLE;  // the swapchain's layout changes
  nvvk::Swapchain    m_swapchain;
  Renderer           m_renderer;
  CaptureReadback    m_capture;  // capture()'s requests and what is on its way back
  SceneBuilder       m_builder;  // the build thread's, or the render thread's without an upload queue
  VkExtent2D         m_extent{};
  std::vector<Frame> m_frames;
  VkSemaphore        m_timeline = VK_NULL_HANDLE;  // a frame's GPU work done
  uint32_t           m_ring     = 0;
  bool               m_vsync    = true;
  core::FramePacer   m_pacer;                           // the frame limit
  bool               m_started                = false;  // start() was called: it runs once
  bool               m_reportedSwapchainError = false;  // logged once until a frame is presented
  std::stop_token    m_stop;
  core::CommandQueue<std::function<void()>> m_commands;
  std::jthread                              m_thread;
  core::Worker                              m_buildThread;  // puts scenes on the GPU, one at a time

  mutable std::mutex m_failureMutex;
  std::string        m_failure;  // why the drawing stopped (failure)

  std::atomic<uint64_t> m_statFrames{0};
  std::atomic<double>   m_statFrameMs{0};
  std::atomic<uint32_t> m_statWidth{0};
  std::atomic<uint32_t> m_statHeight{0};
  std::atomic<int64_t>  m_statPresentedNs{0};  // steady clock, when the last frame was presented
  std::atomic<uint32_t> m_statSamples{0};
  std::atomic<uint32_t> m_statMaxSamples{0};
  std::atomic<double>   m_statTraceMs{0};
  std::atomic<uint32_t> m_statDenoisedFromWidth{0};
  std::atomic<uint32_t> m_statDenoisedFromHeight{0};
  std::atomic<uint32_t> m_statStillDenoisedFrom{0};
  /// Where the render loop rests: Stats::idle, Stats::held and Stats::waiting as one value, so they are
  /// read together
  enum class Rest : uint8_t {
    Drawing,   ///< a frame is drawn each turn
    Finished,  ///< idle on the picture traced
    Held,      ///< idle on a picture held while a scene builds
    Waiting,   ///< no frame while the still waits for its denoiser to start
  };
  std::atomic<Rest>        m_statRest{Rest::Drawing};
  std::atomic<DisplayMode> m_statDisplay{DisplayMode::Shaded};    ///< Stats::display
  std::atomic<DisplayNote> m_statDisplayNote{DisplayNote::None};  ///< Stats::displayNote
  // HDR display output: the settings' (the render thread's), the display as last looked at, and whether
  // HDR failed (its images, its swapchain) since the settings last changed, which keeps it SDR
  bool                                  m_hdrWanted     = false;
  RenderSettings::HdrSignal             m_hdrSignal     = RenderSettings::HdrSignal::ScRgb;
  uint32_t                              m_hdrPaperWhite = 0;
  uint32_t                              m_hdrPeak       = 0;
  bool                                  m_hdrFailed     = false;
  DisplayHdr                            m_display;
  std::chrono::steady_clock::time_point m_displayAsked;
  mutable std::mutex                    m_statMutex;  // the stats below, which aren't one word
  bool                                  m_statHdrDisplay = false;
  std::optional<HdrOutput>              m_statHdr;
  scene::CloudReading                   m_statCloudReading;  ///< Stats::cloudReading
  std::vector<PixelTimeShare>           m_pixelTimes;
  /// The renderer's imagesToCome at the frame's size, after the last frame drawn: what a scene's build
  /// keeps free for them
  std::atomic<uint64_t> m_imagesToCome{0};
  std::atomic<double>   m_statInputMs{0};
  std::atomic<double>   m_statInputLastMs{0};
  std::atomic<uint64_t> m_statInputSamples{0};
  std::atomic<uint32_t> m_statPictureWidth{0};
  std::atomic<uint32_t> m_statPictureHeight{0};
  std::atomic<bool>     m_statPictureFailed{false};
  // the render thread's: setPictureSize's, and the framing setFraming last sent, which a picture of a size
  // of its own draws without
  std::optional<VkExtent2D> m_pictureSize;
  scene::Framing            m_framing;
  // the time the last frame was presented, and the longest gap after the warm-up (the log's at the end)
  std::chrono::steady_clock::time_point m_lastPresent;
  double                                m_longestMs = 0;
  FrameHistory                          m_history;  // the frames presented, for the stats overlay's graph
  /// When the earliest stage not yet presented was sent: the render thread's
  std::optional<std::chrono::steady_clock::time_point> m_stageSent;
  /// The scenes on their way to the build thread, not yet drawn: a polish waits for none
  std::atomic<uint32_t> m_buildsOnTheWay{0};
  /// When the version drawn is polished, if it has BLASes to polish (render thread's), and its bounds
  std::optional<std::chrono::steady_clock::time_point> m_polishAt;
  scene::Bounds                                        m_drawnBounds;
};

}  // namespace fv::render
