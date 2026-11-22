#pragma once

#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace fv::daz {

/// What is made once and kept while its owner lives, by key (a figure's dials' deltas, its HD morphs'
/// detail, what its items are bound by): AssetStore::remember's, for what should go when the figure
/// goes rather than stay as long as the store. Built on the thread that asks first; others asking
/// meanwhile wait for it. Any thread may use it.
class KeptOnce {
public:
  /// What `make` builds for `key`, built once and kept; a build that throws is asked again next time
  template <class T>
  std::shared_ptr<const T> get(const std::string& key, const std::function<std::shared_ptr<const T>()>& make) {
    std::optional<std::promise<std::shared_ptr<const void>>> mine;  // this thread builds it: none had asked
    std::shared_future<std::shared_ptr<const void>>          made;
    {
      std::lock_guard lock(m_mutex);
      if(const auto found = m_made.find(key); found != m_made.end())
        made = found->second;
      else {
        mine.emplace();
        made = mine->get_future().share();
        m_made.emplace(key, made);
      }
    }
    if(mine) {
      try {
        mine->set_value(make());
      } catch(...) {
        mine->set_exception(std::current_exception());  // those waiting meanwhile are told
        std::lock_guard lock(m_mutex);
        m_made.erase(key);
        throw;
      }
    }
    return std::static_pointer_cast<const T>(made.get());
  }

private:
  std::mutex                                                                       m_mutex;
  std::unordered_map<std::string, std::shared_future<std::shared_ptr<const void>>> m_made;  // by key
};

}  // namespace fv::daz
