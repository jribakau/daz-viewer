#include "app/kit_download.hpp"

#include "engine/core/parallel.hpp"

#include <nvutils/logger.hpp>

namespace fv::app {

KitDownload::KitDownload(ToUi toUi, std::function<void()> changed)
    : m_toUi(std::move(toUi))
    , m_changed(std::move(changed)) {
  // what it does (its images compressed) yields to the frames and the UI
  m_worker.post([] { core::lowerThisThreadsPriority(); });
}

KitDownload::~KitDownload() {
  cancel();
  m_worker.stop();
}

void KitDownload::start(const std::filesystem::path& folder, bool mature, std::function<void(bool whole)> done) {
  if(m_state.running || folder.empty())
    return;
  m_state = {.running = true, .mature = mature};
  m_stop  = std::make_shared<std::atomic<bool>>(false);
  if(m_changed)
    m_changed();
  LOGI("Plants: fetching the kit into %s%s\n", folder.string().c_str(), mature ? ", the grown firs too" : "");
  m_worker.post([this, folder, mature, stop = m_stop, done = std::move(done)] {
    const auto transport = plants::httpTransport();
    const auto result    = plants::fetchKit(folder, mature, *transport, *stop, [this](plants::FetchProgress progress) {
      m_toUi([this, progress = std::move(progress)] {
        m_state.progress = progress;
        if(m_changed)
          m_changed();
      });
    });
    m_toUi([this, result, done] {
      m_state.running = false;
      m_state.mature  = false;
      bool whole      = false;
      if(result) {
        whole = result->ready;
        LOGI("Plants: the kit fetched\n");
      } else if(result.error() != plants::kCancelled) {
        m_state.error = result.error();
        LOGW("Plants: the kit's fetch stopped: %s\n", result.error().c_str());
      }
      if(m_changed)
        m_changed();
      if(done)
        done(whole);
    });
  });
}

void KitDownload::cancel() {
  if(m_stop)
    m_stop->store(true);
}

}  // namespace fv::app
