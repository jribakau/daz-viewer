#include "engine/core/later.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

using fv::core::Later;
using namespace std::chrono_literals;

namespace {
// Waits up to `most` for `done` (the test machine may be slow, its threads at idle priority)
template <class Done>
bool waitFor(Done done, std::chrono::milliseconds most = 5000ms) {
  const auto until = std::chrono::steady_clock::now() + most;
  while(!done() && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(1ms);
  return done();
}
}  // namespace

TEST(Later, CallsTheJobOnceItIsDueOnAThreadOfItsOwn) {
  Later                later;
  std::atomic<int>     ran{0};
  std::thread::id      where;
  std::atomic<bool>    seen{false};
  const auto           asked = std::chrono::steady_clock::now();
  std::atomic<int64_t> waitedMs{0};
  later.after(30ms, [&] {
    where    = std::this_thread::get_id();
    waitedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - asked).count();
    seen     = true;
    ++ran;
  });
  ASSERT_TRUE(waitFor([&] { return seen.load(); }));
  EXPECT_GE(waitedMs.load(), 29);
  EXPECT_NE(where, std::this_thread::get_id());
  std::this_thread::sleep_for(60ms);
  EXPECT_EQ(ran.load(), 1) << "once";
}

TEST(Later, AJobGivenBeforeItIsDueTakesThePlaceOfTheOneWaiting) {
  Later            later;
  std::atomic<int> first{0}, second{0};
  later.after(200ms, [&] { ++first; });
  later.after(20ms, [&] { ++second; });
  ASSERT_TRUE(waitFor([&] { return second.load() == 1; }));
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(first.load(), 0);
  EXPECT_EQ(second.load(), 1);

  // put off: each one given restarts the wait, and only the last is called
  std::atomic<int> last{0}, earlier{0};
  for(int i = 0; i < 5; ++i) {
    later.after(40ms, [&] { ++earlier; });
    std::this_thread::sleep_for(5ms);
  }
  later.after(40ms, [&] { ++last; });
  ASSERT_TRUE(waitFor([&] { return last.load() == 1; }));
  EXPECT_EQ(earlier.load(), 0);
}

TEST(Later, ACancelledOrStoppedJobIsNeverCalled) {
  std::atomic<int> ran{0};
  {
    Later later;
    later.after(20ms, [&] { ++ran; });
    later.cancel();
    std::this_thread::sleep_for(80ms);
    EXPECT_EQ(ran.load(), 0);
    later.after(10s, [&] { ++ran; });
  }  // stopped at once, not in ten seconds
  EXPECT_EQ(ran.load(), 0);
}
