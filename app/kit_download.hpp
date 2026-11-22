#pragma once

#include "engine/core/worker.hpp"
#include "engine/plants/kit_fetch.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace fv::app {

/// The World tab's Download the plants (the old app's backdropKit.svelte.ts): the kit fetched into its
/// folder on a thread of its own when the user asks, never by itself; its progress told on the UI thread as
/// it goes, cancelled when asked, and what it fetched kept when it stops
class KitDownload {
public:
  using ToUi = std::function<void(std::function<void()>)>;
  /// What it is doing, as the tab says it
  struct State {
    bool                  running = false;
    bool                  mature  = false;  ///< fetching Mature woods' grown firs
    plants::FetchProgress progress;
    std::string           error;  ///< why the last one stopped; empty when it didn't or was cancelled
  };

  /// `changed` is called on the UI thread each time the state has
  KitDownload(ToUi toUi, std::function<void()> changed);
  KitDownload(const KitDownload&)            = delete;
  KitDownload& operator=(const KitDownload&) = delete;
  ~KitDownload();

  /// Fetches the kit into `folder` (with `mature`, Mature woods' grown firs too); `done` is called on the UI
  /// thread with whether it is all there. Nothing when one is under way.
  void start(const std::filesystem::path& folder, bool mature, std::function<void(bool whole)> done);
  /// Stops the one under way at its next block
  void         cancel();
  const State& state() const { return m_state; }

private:
  ToUi                               m_toUi;
  std::function<void()>              m_changed;
  State                              m_state;
  std::shared_ptr<std::atomic<bool>> m_stop;
  core::Worker                       m_worker;  // last: its job reads the rest
};

}  // namespace fv::app
