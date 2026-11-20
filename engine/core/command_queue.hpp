#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>
#include <vector>

namespace fv::core {

/// Work handed from any thread to one consumer, taken in the order it was posted.
///
/// The consumer takes everything queued at once (`drain`), so a frame loop sees a frame's commands
/// together, and can sleep until something arrives (`waitFor`) when it has nothing to draw. `close`
/// wakes a waiting consumer for good: what was posted before it still drains, posts after it are dropped.
template <typename T>
class CommandQueue
{
public:
  /// Queues `item` for the consumer. Returns false, dropping it, once the queue is closed.
  bool post(T item)
  {
    {
      std::lock_guard lock(m_mutex);
      if(m_closed)
        return false;
      m_items.push_back(std::move(item));
    }
    m_wake.notify_one();
    return true;
  }

  /// Appends everything queued to `out`, in post order, and empties the queue. Never blocks.
  void drain(std::vector<T>& out)
  {
    std::lock_guard lock(m_mutex);
    for(T& item : m_items)
      out.push_back(std::move(item));
    m_items.clear();
  }

  /// Blocks until something is queued, the queue is closed or `timeout` passes, whichever is first.
  /// @return true when something is queued
  template <typename Rep, typename Period>
  bool waitFor(std::chrono::duration<Rep, Period> timeout)
  {
    std::unique_lock lock(m_mutex);
    m_wake.wait_for(lock, timeout, [this] { return m_closed || !m_items.empty(); });
    return !m_items.empty();
  }

  /// Ends the queue: a waiting consumer wakes, and later posts are dropped.
  void close()
  {
    {
      std::lock_guard lock(m_mutex);
      m_closed = true;
    }
    m_wake.notify_all();
  }

  bool closed() const
  {
    std::lock_guard lock(m_mutex);
    return m_closed;
  }

private:
  mutable std::mutex      m_mutex;
  std::condition_variable m_wake;
  std::vector<T>          m_items;
  bool                    m_closed = false;
};

}  // namespace fv::core
