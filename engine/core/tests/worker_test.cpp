#include "engine/core/worker.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <thread>

using fv::core::Worker;
using namespace std::chrono_literals;

TEST(Worker, RunsJobsInOrderOnAThreadOfItsOwn) {
  std::mutex       mutex;
  std::vector<int> ran;
  std::atomic<int> done{0};
  std::thread::id  where;
  {
    Worker worker;
    for(int i = 0; i < 50; ++i)
      worker.post([&, i] {
        std::lock_guard lock(mutex);
        ran.push_back(i);
        where = std::this_thread::get_id();
        ++done;
      });
    while(done < 50)
      std::this_thread::sleep_for(1ms);
  }
  std::vector<int> expected(50);
  for(int i = 0; i < 50; ++i)
    expected[i] = i;
  EXPECT_EQ(ran, expected);
  EXPECT_NE(where, std::this_thread::get_id());
}

TEST(Worker, StopLetsTheRunningJobFinishAndDropsTheRest) {
  std::atomic<bool> started{false}, finished{false};
  std::atomic<int>  laterRan{0};
  Worker            worker;
  worker.post([&] {
    started = true;
    std::this_thread::sleep_for(50ms);
    finished = true;
  });
  for(int i = 0; i < 10; ++i)
    worker.post([&] { ++laterRan; });
  while(!started)
    std::this_thread::sleep_for(1ms);
  worker.stop();
  EXPECT_TRUE(finished);
  EXPECT_EQ(laterRan, 0);
  EXPECT_FALSE(worker.post([] {}));
}
