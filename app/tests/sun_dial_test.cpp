// The sun dial (app/sun_dial.*): a press and a drag place the sun as the old dial did, one gesture a drag,
// the arrow keys step it, a click on a stop takes the stop's hour; and the Light tab's controls tell their
// gestures apart and run a log track
#include "app/controls.hpp"
#include "app/sun_dial.hpp"
#include "engine/scene/surroundings.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QFormLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSlider>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using fv::app::Controls;
using fv::app::Range;
using fv::app::SunDial;

namespace {
QApplication& application() {
  if(auto* made = qobject_cast<QApplication*>(QCoreApplication::instance()))
    return *made;
  static int          argc   = 1;
  static char         name[] = "fv_app_tests";
  static char*        argv[] = {name, nullptr};
  static QApplication app(argc, argv);
  return app;
}

struct Moved {
  double azimuth, elevation;
  bool   began;
};

void mouse(QWidget* widget, QEvent::Type type, QPointF at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QMouseEvent event(type, at, widget->mapToGlobal(at), Qt::LeftButton,
                    type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, modifiers);
  QApplication::sendEvent(widget, &event);
}
}  // namespace

TEST(SunDial, ADragPlacesTheSunAsTheOldDialDidOneGestureADrag) {
  application();
  std::vector<Moved>  moved;
  std::vector<double> stops;
  SunDial             dial([&](double a, double e, bool began) { moved.push_back({a, e, began}); },
                           [&](double hour) { stops.push_back(hour); });
  dial.resize(264, 264);  // a unit of the dial is 100 pixels (its view is 2.64 across)
  dial.show({.azimuth = 35, .elevation = 50});
  // the centre is the zenith; the rim's bottom the horizon in front (+Z, azimuth 0)
  mouse(&dial, QEvent::MouseButtonPress, {132, 132});
  ASSERT_EQ(moved.size(), 1u);
  EXPECT_TRUE(moved[0].began);
  EXPECT_DOUBLE_EQ(moved[0].elevation, 90.0);
  EXPECT_DOUBLE_EQ(moved[0].azimuth, 35.0);  // at the very centre the azimuth stays
  mouse(&dial, QEvent::MouseMove, {132, 232});
  ASSERT_EQ(moved.size(), 2u);
  EXPECT_FALSE(moved[1].began);
  EXPECT_NEAR(moved[1].elevation, 0.0, 0.1);
  EXPECT_NEAR(moved[1].azimuth, 0.0, 0.1);
  // to the right is +X, azimuth 90; Shift keeps the height the drag began at
  mouse(&dial, QEvent::MouseMove, {232, 132}, Qt::ShiftModifier);
  EXPECT_NEAR(moved[2].azimuth, 90.0, 0.1);
  EXPECT_DOUBLE_EQ(moved[2].elevation, 50.0);
  mouse(&dial, QEvent::MouseButtonRelease, {232, 132});
  mouse(&dial, QEvent::MouseMove, {132, 182});
  EXPECT_EQ(moved.size(), 3u);  // released: no more
  // the keys step it a degree, ten with Shift, each its own
  QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::ShiftModifier);
  QApplication::sendEvent(&dial, &up);
  ASSERT_EQ(moved.size(), 4u);
  EXPECT_TRUE(moved[3].began);
  EXPECT_DOUBLE_EQ(moved[3].elevation, 60.0);
  // a stop takes its own click
  fv::scene::Sky clock;
  clock.hour                                 = 15.0f;
  const std::vector<fv::scene::DialStop> day = fv::scene::dayStops(fv::scene::Sun{.azimuthDeg = 35}, clock);
  dial.show({.azimuth = 35, .elevation = 50, .stops = day});
  const fv::scene::DialStop& noon =
      *std::ranges::find_if(day, [](const auto& s) { return std::string(s.stop->id) == "noon"; });
  const glm::dvec2 at = fv::scene::dialPoint(noon.place.azimuth, noon.place.elevation);
  mouse(&dial, QEvent::MouseButtonPress, {132 + at.x * 100, 132 + at.y * 100});
  ASSERT_EQ(stops.size(), 1u);
  EXPECT_DOUBLE_EQ(stops[0], 12.0);
  EXPECT_EQ(moved.size(), 4u);
  EXPECT_FALSE(dial.said().isEmpty());
}

TEST(SunDial, TheControlsTellTheirGesturesApartAndALogTrackReadsTwoFigures) {
  application();
  QWidget               panel;
  auto*                 form = new QFormLayout(&panel);
  Controls              controls;
  double                km = 49.0;
  std::vector<uint64_t> gestures;
  controls.slider(
      form, "Air", "", Range{.min = 1.0, .max = 200.0, .step = 0.1, .logarithmic = true}, [&] { return km; },
      [&](double v) {
        km = v;
        gestures.push_back(controls.gesture());
      });
  controls.refresh();
  QSlider* track = panel.findChild<QSlider*>();
  ASSERT_NE(track, nullptr);
  // the track's middle is the range's geometric mean: sqrt(200) km, to two figures
  track->setValue(track->maximum() / 2);
  EXPECT_DOUBLE_EQ(km, 14.0);
  track->setValue(track->maximum());
  EXPECT_DOUBLE_EQ(km, 200.0);
  // its steps outside a drag one gesture, joined only while they come within the history's window; a
  // drag's moves another, joined however long it pauses
  EXPECT_EQ(gestures[0], gestures[1]);
  EXPECT_FALSE(controls.held());
  track->setSliderDown(true);
  emit track->sliderPressed();
  track->setValue(track->maximum() / 4);
  track->setValue(track->maximum() / 3);
  track->setSliderDown(false);
  ASSERT_EQ(gestures.size(), 4u);
  EXPECT_EQ(gestures[2], gestures[3]);
  EXPECT_NE(gestures[2], gestures[1]);
  EXPECT_TRUE(controls.held());
}
