// The Light tab's ground and weather rows (app/weather_controls.cpp) and the Physics tab's line under the rain
// (app/physics_panel.cpp's rainSaid): the rows each mode and switch shows, and what an edit of them sets
#include "app/physics_panel.hpp"
#include "app/weather_controls.hpp"

#include <QApplication>
#include <QComboBox>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QWidget>

#include <gtest/gtest.h>

using fv::scene::Ground;
using fv::scene::Surroundings;

namespace {
// The one application widgets need, made the first time a test asks (another file's tests may have made it)
QApplication& application() {
  if(auto* made = qobject_cast<QApplication*>(QCoreApplication::instance()))
    return *made;
  static int          argc   = 1;
  static char         name[] = "fv_app_tests";
  static char*        argv[] = {name, nullptr};
  static QApplication app(argc, argv);
  return app;
}

// how many of `form`'s rows show
int shownRows(QFormLayout* form) {
  int shown = 0;
  for(int row = 0; row < form->rowCount(); ++row)
    shown += form->isRowVisible(row) ? 1 : 0;
  return shown;
}
}  // namespace

TEST(WeatherControls, TheFloorShowsOnItsOwnAndUnderWater) {
  Surroundings s;
  EXPECT_TRUE(fv::app::floorShown(s));
  s.ground.mode = Ground::Mode::Water;
  EXPECT_TRUE(fv::app::floorShown(s));
  s.ground.mode = Ground::Mode::Catcher;
  EXPECT_FALSE(fv::app::floorShown(s));
  s.ground.mode = Ground::Mode::Off;
  EXPECT_FALSE(fv::app::floorShown(s));
}

TEST(WeatherControls, EachGroundShowsItsOwnRowsAndAChoiceSetsIt) {
  application();
  QWidget           panel;
  auto*             form = new QFormLayout(&panel);
  Surroundings      s;
  fv::app::Controls controls;
  fv::app::addGroundRows(
      controls, form, [&]() -> const Surroundings& { return s; },
      [&](const std::function<void(Surroundings&)>& edit) { edit(s); });
  controls.refresh();
  const int floor = shownRows(form);  // the choice and Wet; Ripples only once it has puddles
  EXPECT_EQ(floor, 2);
  s.ground.wet = 0.6f;
  controls.refresh();
  EXPECT_EQ(shownRows(form), 3);
  // Water: its depth, waves and ripples, not Wet
  auto* choice = panel.findChild<QComboBox*>();
  ASSERT_NE(choice, nullptr);
  // (a choice is taken as the user makes it: activated)
  choice->setCurrentIndex(1);
  emit choice->activated(1);
  EXPECT_EQ(s.ground.mode, Ground::Mode::Water);
  controls.refresh();
  EXPECT_EQ(shownRows(form), 4);
  choice->setCurrentIndex(2);
  emit choice->activated(2);
  EXPECT_EQ(s.ground.mode, Ground::Mode::Catcher);
  controls.refresh();
  EXPECT_EQ(shownRows(form), 1);
}

TEST(WeatherControls, TheHazeAndTheRainShowTheirRowsWhileOn) {
  application();
  QWidget           panel;
  auto*             column = new QVBoxLayout(&panel);
  Surroundings      s;
  fv::app::Controls controls;
  fv::app::addWeatherSections(
      controls, column, [&]() -> const Surroundings& { return s; },
      [&](const std::function<void(Surroundings&)>& edit) { edit(s); });
  controls.refresh();
  const QList<QFormLayout*> forms = panel.findChildren<QFormLayout*>();
  ASSERT_EQ(forms.size(), 2);
  EXPECT_EQ(shownRows(forms[0]), 1);  // the haze's switch alone
  EXPECT_EQ(shownRows(forms[1]), 1);  // the rain's
  s.haze.on = true;
  s.rain.on = true;
  controls.refresh();
  EXPECT_EQ(shownRows(forms[0]), 5);  // visibility, glow, even, patches; height while it thins
  EXPECT_EQ(shownRows(forms[1]), 5);  // rate, its stops, wind, falling
  s.haze.heightM = 3.0f;
  controls.refresh();
  EXPECT_EQ(shownRows(forms[0]), 6);
}

TEST(WeatherControls, ThePhysicsTabSaysWhatTheRainLeft) {
  EXPECT_EQ(fv::app::rainSaid(0, 0, 0, 0, true), QStringLiteral("Falling…"));
  EXPECT_TRUE(fv::app::rainSaid(0, 0, 0, 0, false).isEmpty());
  EXPECT_EQ(fv::app::rainSaid(120, 8, 0, 300, false), QStringLiteral("120 beads, 8 runs"));
  EXPECT_EQ(fv::app::rainSaid(120, 8, 2, 300, false), QStringLiteral("120 beads, 8 runs, 2 dripped off"));
}
