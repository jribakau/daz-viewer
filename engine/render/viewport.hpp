#pragma once

#include "engine/core/command_queue.hpp"
#include "engine/core/worker.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/scene_builder.hpp"

#include <nvvk/swapchain.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fv::render {

class Device;

/// Draws into one native window on a render thread of its own, so the UI thread never waits on the
/// GPU or the engine: a shader build or a long frame stalls this thread, not the window. Loading a
/// file stalls neither: the import and the scene's GPU build run on a loader thread of their own,
/// the build on a queue of its own beside the frames, and the render thread only swaps the finished
/// scene in.
///
/// The UI talks to it only through the calls below, each of which posts a command the render thread
/// runs before its next frame, and reads back stats(), sceneInfo(), takeErrors() and failure(). The
/// render thread owns the swapchain, the frame ring and the renderer, and presents the renderer's
/// picture, or a test pattern when it has none.
///
/// It runs once: stop() closes its loader and its command queue for good, so a stopped viewport
/// can't be started again; make another.
class Viewport {
public:
  struct Stats {
    uint64_t frames       = 0;  ///< frames presented since start()
    double   frameMs      = 0;  ///< time between presents, smoothed
    uint32_t width        = 0;  ///< the swapchain's size in pixels; 0 while the window is minimised
    uint32_t height       = 0;
    double   sinceFrameMs = 0;  ///< how long ago the last frame was presented: grows while the render thread is busy
  };

  /// The scene drawn, and the file on its way
  struct SceneInfo {
    std::string name;               ///< the scene drawn's file; empty before one
    std::string loadingName;        ///< the last file asked for, while `loading`
    bool        loading   = false;  ///< until every load asked for has finished
    uint64_t    triangles = 0;
    uint32_t    parts     = 0;
    uint32_t    blases    = 0;
    uint32_t    instances = 0;
    double      importMs  = 0;
    double      buildMs   = 0;
  };

  Viewport()                           = default;
  Viewport(const Viewport&)            = delete;
  Viewport& operator=(const Viewport&) = delete;
  ~Viewport() { stop(); }

  /// Starts drawing into `hwnd`, a native window the caller keeps alive until stop() returns. Once:
  /// a viewport that has been stopped can't be started again.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string start(Device& device, void* hwnd);
  /// Waits for an import under way and for the render thread's frame, then frees what they drew with.
  void stop();
  /// Started and not stopped; still true after a failure() stopped the drawing
  bool running() const { return m_thread.joinable(); }

  /// The window changed size: the swapchain is made again at the next frame.
  void resized();
  /// Present at the display's refresh (true), or as fast as frames are drawn (false).
  void setVsync(bool on);
  /// Blocks the render thread for `duration`, as a long shader build would; the window must stay live.
  void stall(std::chrono::milliseconds duration);

  /// Imports a .gltf or .glb and builds it on the GPU, on the loader, then draws it in place of the
  /// scene drawn.
  void load(const std::filesystem::path& path);
  /// Reads a .fvscene on the loader and takes its view, and what it gives of the look and the
  /// lighting (io::readSceneFile): the rest stays as it was. A scene loaded after it keeps the view.
  /// What it asks for that isn't drawn yet goes to the log.
  void openSceneFile(const std::filesystem::path& path);
  /// Camera moves, in the view's pixels (see scene::OrbitCamera)
  void orbit(float dx, float dy);
  void pan(float dx, float dy, float viewWidth, float viewHeight);
  void dolly(float steps);
  void frameScene();
  /// Composes the view for a frame of `aspect` (width over height), drawn as a guide; 0 for none
  void setFrameAspect(float aspect);

  Stats     stats() const;
  SceneInfo sceneInfo() const;
  /// Why each open (a load or a scene file) failed since the last call, in order; each is given once
  std::vector<std::string> takeErrors();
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

  void         post(std::function<void()> command);
  void         run(std::stop_token stop);
  VkExtent2D   surfaceExtent() const;
  FrameOutcome drawFrame(double timeSeconds);
  /// Copies the renderer's `picture` into the acquired swapchain image and leaves it ready to present
  void recordPresent(VkCommandBuffer cmd, VkImage picture);
  /// Draws the test pattern into the acquired swapchain image, for a frame the renderer has nothing for
  void recordTestPattern(VkCommandBuffer cmd, double timeSeconds);
  /// Stops the drawing for good: logs `why`, keeps it for failure(), and drops what is posted from now on
  void fail(std::string why);
  /// The frame timeline's value the last frame submitted signals
  uint64_t                  lastSubmittedFrame() const;
  [[nodiscard]] std::string createFrames();
  void                      destroyFrames();

  Device*                                   m_device        = nullptr;
  VkSurfaceKHR                              m_surface       = VK_NULL_HANDLE;
  VkCommandPool                             m_transientPool = VK_NULL_HANDLE;  // the swapchain's layout changes
  nvvk::Swapchain                           m_swapchain;
  Renderer                                  m_renderer;
  SceneBuilder                              m_builder;  // the loader's, or the render thread's without an upload queue
  VkExtent2D                                m_extent{};
  std::vector<Frame>                        m_frames;
  VkSemaphore                               m_timeline               = VK_NULL_HANDLE;  // a frame's GPU work done
  uint32_t                                  m_ring                   = 0;
  bool                                      m_vsync                  = true;
  bool                                      m_started                = false;  // start() was called: it runs once
  bool                                      m_reportedSwapchainError = false;  // logged once until a frame is presented
  std::stop_token                           m_stop;
  core::CommandQueue<std::function<void()>> m_commands;
  std::jthread                              m_thread;
  core::Worker                              m_loader;

  mutable std::mutex       m_sceneMutex;  // guards the four below
  SceneInfo                m_sceneInfo;
  std::vector<std::string> m_errors;             // failed opens not yet taken (takeErrors)
  uint32_t                 m_loadsUnderWay = 0;  // asked for and not yet finished
  std::string              m_failure;            // why the drawing stopped (failure)

  std::atomic<uint64_t> m_statFrames{0};
  std::atomic<double>   m_statFrameMs{0};
  std::atomic<uint32_t> m_statWidth{0};
  std::atomic<uint32_t> m_statHeight{0};
  std::atomic<int64_t>  m_statPresentedNs{0};  // steady clock, when the last frame was presented
};

}  // namespace fv::render
