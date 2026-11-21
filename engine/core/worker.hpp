#pragma once

#include "engine/core/command_queue.hpp"

#include <chrono>
#include <cstdio>
#include <exception>
#include <functional>
#include <thread>
#include <vector>

namespace fv::core {

/// A thread that runs posted jobs one at a time, in the order they came: work that may take long (a
/// file's import) and must keep off both the UI thread and the render thread.
class Worker {
public:
  Worker()
      : m_thread([this](std::stop_token stop) { run(stop); }) {}
  Worker(const Worker&)            = delete;
  Worker& operator=(const Worker&) = delete;
  ~Worker() { stop(); }

  /// Queues `job`. Returns false, dropping it, once the worker is stopping.
  bool post(std::function<void()> job) { return m_jobs.post(std::move(job)); }

  /// Lets the job running now finish, drops the ones waiting, and joins the thread.
  void stop() {
    m_jobs.close();
    if(m_thread.joinable()) {
      m_thread.request_stop();
      m_thread.join();
    }
  }

private:
  static constexpr auto kIdleWait = std::chrono::milliseconds(100);

  void run(std::stop_token stop) {
    std::vector<std::function<void()>> jobs;
    while(!stop.stop_requested()) {
      jobs.clear();
      m_jobs.drain(jobs);
      for(auto& job : jobs) {
        if(stop.stop_requested())
          return;
        // a job reports its own failures; one that throws anyway is told of here, and the worker
        // goes on to the next rather than ending the process
        try {
          job();
        } catch(const std::exception& e) {
          std::fprintf(stderr, "Worker: a job failed: %s\n", e.what());
        } catch(...) {
          std::fprintf(stderr, "Worker: a job failed\n");
        }
      }
      if(m_jobs.closed())
        return;
      m_jobs.waitFor(kIdleWait);
    }
  }

  CommandQueue<std::function<void()>> m_jobs;  // before the thread, which reads it from its start
  std::jthread                        m_thread;
};

}  // namespace fv::core
