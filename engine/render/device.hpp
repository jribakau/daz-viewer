#pragma once

#include <nvvk/context.hpp>

#include <string>

namespace fv::render {

/// The Vulkan instance and device the engine renders with: Vulkan 1.4, every feature the GPU offers,
/// and what presenting to a window needs. One per process, made on the UI thread before any viewport
/// starts, and released after the last one stops.
class Device
{
public:
  struct Options
  {
    bool validation = false;  ///< the Khronos validation layer, its messages to the log
  };

  Device() = default;
  Device(const Device&)            = delete;
  Device& operator=(const Device&) = delete;
  ~Device() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  std::string init(const Options& options);
  void        deinit();

  const nvvk::Context&   context() const { return m_context; }
  const nvvk::QueueInfo& queue() const { return m_context.getQueueInfo(0); }
  /// The GPU's name, as the driver gives it
  const std::string& gpuName() const { return m_gpuName; }

private:
  nvvk::Context m_context;
  std::string   m_gpuName;
  bool          m_ready = false;
};

}  // namespace fv::render
