#include "engine/core/command_queue.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <numeric>
#include <thread>

using fv::core::CommandQueue;
using namespace std::chrono_literals;

TEST(CommandQueue, DrainsInPostOrderAndEmpties) {
  CommandQueue<int> queue;
  for(int i = 0; i < 5; ++i)
    EXPECT_TRUE(queue.post(i));

  std::vector<int> out = {-1};
  queue.drain(out);
  EXPECT_EQ(out, (std::vector<int>{-1, 0, 1, 2, 3, 4}));  // appended after what was there

  out.clear();
  queue.drain(out);
  EXPECT_TRUE(out.empty());
}

TEST(CommandQueue, EveryPostFromManyThreadsArrivesOnceAndInEachThreadsOrder) {
  constexpr int             kThreads = 4;
  constexpr int             kEach    = 2000;
  CommandQueue<int>         queue;
  std::vector<std::jthread> posters;
  for(int t = 0; t < kThreads; ++t)
    posters.emplace_back([&queue, t] {
      for(int i = 0; i < kEach; ++i)
        queue.post(t * kEach + i);
    });

  std::vector<int> out;
  while(int(out.size()) < kThreads * kEach) {
    queue.waitFor(10ms);
    queue.drain(out);
  }
  posters.clear();

  // each poster's items keep their order among themselves
  for(int t = 0; t < kThreads; ++t) {
    std::vector<int> mine;
    std::copy_if(out.begin(), out.end(), std::back_inserter(mine), [t](int v) { return v / kEach == t; });
    EXPECT_TRUE(std::is_sorted(mine.begin(), mine.end()));
    EXPECT_EQ(int(mine.size()), kEach);
  }
  std::sort(out.begin(), out.end());
  std::vector<int> expected(kThreads * kEach);
  std::iota(expected.begin(), expected.end(), 0);
  EXPECT_EQ(out, expected);
}

TEST(CommandQueue, WaitForWakesOnAPostLongBeforeItsTimeout) {
  CommandQueue<int> queue;
  const auto        started = std::chrono::steady_clock::now();
  std::jthread      poster([&queue] {
    std::this_thread::sleep_for(20ms);
    queue.post(7);
  });
  EXPECT_TRUE(queue.waitFor(10s));
  EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
}

TEST(CommandQueue, WaitForReturnsFalseAfterItsTimeoutWhenNothingCame) {
  CommandQueue<int> queue;
  const auto        started = std::chrono::steady_clock::now();
  EXPECT_FALSE(queue.waitFor(30ms));
  EXPECT_GE(std::chrono::steady_clock::now() - started, 30ms);
}

TEST(CommandQueue, CloseWakesAWaiterKeepsWhatCameBeforeAndDropsWhatComesAfter) {
  CommandQueue<int> queue;
  queue.post(1);
  std::vector<int> out;
  queue.drain(out);

  std::jthread closer([&queue] {
    std::this_thread::sleep_for(20ms);
    queue.post(2);
    queue.close();
  });
  const auto   started = std::chrono::steady_clock::now();
  while(!queue.closed())
    queue.waitFor(10s);
  EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
  closer.join();

  EXPECT_FALSE(queue.post(3));
  queue.drain(out);
  EXPECT_EQ(out, (std::vector<int>{1, 2}));
  EXPECT_FALSE(queue.waitFor(1s));  // closed and empty: returns at once, with nothing
}
