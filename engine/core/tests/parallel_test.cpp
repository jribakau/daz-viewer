#include "engine/core/cancel.hpp"
#include "engine/core/parallel.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

using fv::core::parallelFor;

TEST(ParallelFor, RunsEveryIndexOnce) {
  for(const size_t threads : {size_t(1), size_t(4), size_t(64)}) {
    std::vector<std::atomic<int>> runs(1000);
    parallelFor(runs.size(), threads, [&](size_t i) { runs[i].fetch_add(1); });
    for(size_t i = 0; i < runs.size(); ++i)
      ASSERT_EQ(runs[i].load(), 1) << "index " << i << " with " << threads << " threads";
  }
}

TEST(ParallelFor, NothingToDoReturnsAtOnce) {
  int calls = 0;
  parallelFor(0, 8, [&](size_t) { ++calls; });
  EXPECT_EQ(calls, 0);
}

TEST(ParallelFor, OneThreadIsTheCallersInOrder) {
  std::vector<size_t>   order;
  const std::thread::id caller = std::this_thread::get_id();
  parallelFor(5, 1, [&](size_t i) {
    EXPECT_EQ(std::this_thread::get_id(), caller);
    order.push_back(i);
  });
  EXPECT_EQ(order, (std::vector<size_t>{0, 1, 2, 3, 4}));
}

TEST(ParallelFor, UsesNoMoreThreadsThanAsked) {
  std::mutex                mutex;
  std::set<std::thread::id> seen;
  parallelFor(200, 3, [&](size_t) {
    std::this_thread::sleep_for(std::chrono::microseconds(200));
    std::lock_guard lock(mutex);
    seen.insert(std::this_thread::get_id());
  });
  EXPECT_LE(seen.size(), 3u);
}

TEST(BackgroundThreads, LeavesCoresFreeButAlwaysAtLeastOne) {
  EXPECT_GE(fv::core::backgroundThreads(), 1u);
  EXPECT_LE(fv::core::backgroundThreads(), std::max(std::thread::hardware_concurrency(), 1u));
}

TEST(ParallelFor, RunsInsideAnothersJobsRunEveryIndexOnce) {
  const size_t                  outer = fv::core::backgroundThreads() * 2;
  std::vector<std::atomic<int>> runs(outer * 50);
  parallelFor(outer, outer, [&](size_t o) {
    parallelFor(50, 8, [&](size_t i) {
      std::this_thread::sleep_for(std::chrono::microseconds(100));
      runs[o * 50 + i].fetch_add(1);
    });
  });
  for(size_t i = 0; i < runs.size(); ++i)
    ASSERT_EQ(runs[i].load(), 1) << i;
}

TEST(ParallelFor, LateWorkRunsEveryIndexBesideNormalWork) {
  // its helpers a job at a time in the late slots, which Late runs beside each other share
  std::vector<std::atomic<int>> others(300);
  std::jthread                  later(
      [&] { parallelFor(others.size(), 64, [&](size_t i) { others[i].fetch_add(1); }, fv::core::Urgency::Late); });
  std::vector<std::atomic<int>> late(300), normal(300);
  std::jthread beside([&] { parallelFor(normal.size(), 8, [&](size_t i) { normal[i].fetch_add(1); }); });
  parallelFor(late.size(), 8, [&](size_t i) { late[i].fetch_add(1); }, fv::core::Urgency::Late);
  beside.join();
  later.join();
  for(size_t i = 0; i < late.size(); ++i)
    ASSERT_TRUE(late[i].load() == 1 && normal[i].load() == 1 && others[i].load() == 1) << i;
}

TEST(ParallelFor, AJobsExceptionReachesTheCallerAndStopsTheRest) {
  std::atomic<size_t> ran{0};
  const auto          throwing = [&] {
    parallelFor(10000, 8, [&](size_t i) {
      ran.fetch_add(1);
      if(i == 10)
        throw std::runtime_error("job 10");
      std::this_thread::sleep_for(std::chrono::microseconds(50));
    });
  };
  EXPECT_THROW(throwing(), std::runtime_error);
  EXPECT_LT(ran.load(), size_t(10000));
  // and the pool's threads are free for the next
  std::vector<std::atomic<int>> runs(500);
  parallelFor(runs.size(), 8, [&](size_t i) { runs[i].fetch_add(1); });
  for(size_t i = 0; i < runs.size(); ++i)
    ASSERT_EQ(runs[i].load(), 1) << i;
}

TEST(ParallelFor, AStoppedJobStopsTheRestAndReachesTheCallerAsCancelled) {
  std::stop_source    source;
  std::atomic<size_t> ran{0};
  const auto          stopping = [&] {
    parallelFor(1000, 8, [&](size_t i) {
      fv::core::throwIfStopped(source.get_token());
      ran.fetch_add(1);
      if(i == 5)
        source.request_stop();
    });
  };
  EXPECT_THROW(stopping(), fv::core::Cancelled);
  EXPECT_LT(ran.load(), size_t(1000));
  fv::core::throwIfStopped(std::stop_token());  // a token of no source never stops
}

TEST(ParallelFor, OnesInsideAnothersJobsShareThePoolsThreads) {
  // every job of every inner call asks for many threads; together they take no more than the pool's
  // and the outermost caller
  std::mutex                mutex;
  std::set<std::thread::id> seen;
  const size_t              outer = fv::core::backgroundThreads() * 2;
  parallelFor(outer, 64, [&](size_t) {
    parallelFor(20, 64, [&](size_t) {
      std::this_thread::sleep_for(std::chrono::microseconds(200));
      std::lock_guard lock(mutex);
      seen.insert(std::this_thread::get_id());
    });
  });
  EXPECT_LE(seen.size(), fv::core::backgroundThreads() + 1);
}
