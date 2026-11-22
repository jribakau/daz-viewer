// The notices up: the newest last, a few at most, an error kept until dismissed, one held while read
#include "app/notice_list.hpp"
#include "app/notices.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QEnterEvent>
#include <QMainWindow>
#include <QPointer>
#include <QToolButton>

#include <vector>

using namespace fv::app;
using namespace std::chrono_literals;

namespace {
const NoticeList::Clock::time_point kStart{};

// The one application widgets need, made on the test thread the first time a test asks (another file's
// tests may have made it first)
QApplication& application() {
  if(auto* made = qobject_cast<QApplication*>(QCoreApplication::instance()))
    return *made;
  static int          argc   = 1;
  static char         name[] = "fv_app_tests";
  static char*        argv[] = {name, nullptr};
  static QApplication app(argc, argv);
  return app;
}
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

TEST(Notices, AnOpensProblemsAreOneNoticeThatCountsThem) {
  std::vector<QString> errors;
  for(int i = 0; i < 5; ++i)
    errors.push_back(QStringLiteral("Scene.fvscene: item %1 isn't found").arg(i));
  errors.insert(errors.begin() + 2, QStringLiteral("Leyla 9: its figure has left the scene"));
  errors.push_back(QStringLiteral("nothing to say it of"));
  const FoldedErrors folded = foldErrors(errors);
  ASSERT_EQ(folded.notices.size(), 3u);
  // how many, the first few without their subject, the rest counted
  const QString& scene = folded.notices[0];
  EXPECT_TRUE(scene.startsWith(QStringLiteral("Scene.fvscene: 5 problems\n"))) << scene.toStdString();
  EXPECT_TRUE(scene.contains(QStringLiteral("\n• item 0 isn't found\n• item 1 isn't found\n• item 2 isn't found\n")))
      << scene.toStdString();
  EXPECT_FALSE(scene.contains(QStringLiteral("item 3")));
  EXPECT_TRUE(scene.endsWith(QStringLiteral("and 2 more, in the log"))) << scene.toStdString();
  EXPECT_EQ(folded.notices[1], QStringLiteral("Leyla 9: its figure has left the scene"));
  EXPECT_EQ(folded.notices[2], QStringLiteral("nothing to say it of"));
  ASSERT_EQ(folded.unshown.size(), 2u);  // whole, for the log
  EXPECT_EQ(folded.unshown[0], QStringLiteral("Scene.fvscene: item 3 isn't found"));
  EXPECT_EQ(folded.unshown[1], QStringLiteral("Scene.fvscene: item 4 isn't found"));
  // one alone, or a few, are told as they are
  EXPECT_EQ(foldErrors({QStringLiteral("A: b")}).notices, std::vector{QStringLiteral("A: b")});
  const FoldedErrors two = foldErrors({QStringLiteral("A: b"), QStringLiteral("A: c")});
  ASSERT_EQ(two.notices.size(), 1u);
  EXPECT_EQ(two.notices[0], QStringLiteral("A: 2 problems\n• b\n• c"));
  EXPECT_TRUE(two.unshown.empty());
}

TEST(Notices, ACardUnderThePointerKeepsItsHoldAsOthersComeAndGo) {
  application();
  QMainWindow window;
  QWidget     viewport(&window);
  Notices     notices(window, viewport);
  notices.notify(QStringLiteral("Saved"), NoticeKind::Info, 10s);
  const auto* dismiss = window.findChild<QToolButton*>();
  ASSERT_TRUE(dismiss);
  const QPointer<QWidget> card = dismiss->parentWidget();
  QEnterEvent             enter(QPointF(1, 1), QPointF(1, 1), QPointF(1, 1));
  QApplication::sendEvent(card, &enter);
  EXPECT_FALSE(notices.list().notices()[0].goesAt);  // held while it is read

  // another comes: the card under the pointer stays the one it is, so its leave comes to it
  notices.notify(QStringLiteral("Put on"), NoticeKind::Info);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  ASSERT_TRUE(card);
  EXPECT_EQ(window.findChildren<QToolButton*>().size(), 2);
  EXPECT_FALSE(notices.list().notices()[0].goesAt);
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(card, &leave);
  EXPECT_TRUE(notices.list().notices()[0].goesAt);  // let go: it goes its time after

  // dismissed, their cards come down
  notices.dismissAll();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  EXPECT_FALSE(card);
  EXPECT_TRUE(window.findChildren<QToolButton*>().empty());
}
