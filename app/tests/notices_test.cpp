// The notices up: the newest last, a few at most, an error kept until dismissed, one held while read
#include "app/notice_list.hpp"

#include <gtest/gtest.h>

using namespace fv::app;
using namespace std::chrono_literals;

namespace {
const NoticeList::Clock::time_point kStart{};
}  // namespace

TEST(Notices, AnInfoGoesOnceItsTimeIsUpAndAnErrorStaysUntilDismissed) {
  NoticeList list;
  list.add(QStringLiteral("Saved"), NoticeKind::Info, 5s, kStart);
  const uint64_t error = list.add(QStringLiteral("Error: the file can't be read"), NoticeKind::Error, 5s, kStart);
  ASSERT_EQ(list.notices().size(), 2u);
  EXPECT_EQ(list.notices()[1].text, QStringLiteral("the file can't be read"));  // the message, not "Error: "
  EXPECT_EQ(list.nextExpiry(), kStart + 5s);
  EXPECT_FALSE(list.expire(kStart + 4s));
  EXPECT_TRUE(list.expire(kStart + 5s));
  ASSERT_EQ(list.notices().size(), 1u);
  EXPECT_EQ(list.notices()[0].kind, NoticeKind::Error);
  EXPECT_FALSE(list.nextExpiry());  // the error never goes by itself
  EXPECT_FALSE(list.expire(kStart + 1h));
  list.dismiss(error);
  EXPECT_TRUE(list.notices().empty());
}

TEST(Notices, ANoticeHeldStaysAndGoesItsTimeAfterItIsLetGo) {
  NoticeList     list;
  const uint64_t id = list.add(QStringLiteral("Put on"), NoticeKind::Warning, 5s, kStart);
  list.hold(id);  // the pointer over it
  EXPECT_FALSE(list.nextExpiry());
  EXPECT_FALSE(list.expire(kStart + 1min));
  list.release(id, kStart + 1min);
  EXPECT_EQ(list.nextExpiry(), kStart + 1min + 5s);
  EXPECT_FALSE(list.expire(kStart + 1min + 4s));
  EXPECT_TRUE(list.expire(kStart + 1min + 5s));
  EXPECT_TRUE(list.notices().empty());
}

TEST(Notices, PastTheMostTheOldestGoesFirst) {
  NoticeList list;
  for(size_t i = 0; i < NoticeList::kMostNotices + 2; ++i)
    list.add(QString::number(i), NoticeKind::Error, 0s, kStart);
  ASSERT_EQ(list.notices().size(), NoticeList::kMostNotices);
  EXPECT_EQ(list.notices().front().text, QStringLiteral("2"));
  EXPECT_EQ(list.notices().back().text, QString::number(NoticeList::kMostNotices + 1));
  // each its own id, newest last
  for(size_t i = 1; i < list.notices().size(); ++i)
    EXPECT_GT(list.notices()[i].id, list.notices()[i - 1].id);
}

TEST(Notices, TheNextToGoIsTheSoonest) {
  NoticeList list;
  list.add(QStringLiteral("long"), NoticeKind::Info, 15s, kStart);
  list.add(QStringLiteral("short"), NoticeKind::Info, 5s, kStart + 1s);
  EXPECT_EQ(list.nextExpiry(), kStart + 6s);
  EXPECT_TRUE(list.expire(kStart + 6s));
  ASSERT_EQ(list.notices().size(), 1u);
  EXPECT_EQ(list.notices()[0].text, QStringLiteral("long"));
  EXPECT_EQ(list.nextExpiry(), kStart + 15s);
}
