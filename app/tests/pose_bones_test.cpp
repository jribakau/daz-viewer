// The Pose tab's bones: each open group's bones with their sliders, made as a group opens, what the
// sliders tell, and how long a big figure's list takes to make
#include "app/pose_bones.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QSlider>
#include <QToolButton>
#include <QWheelEvent>

#include <chrono>
#include <cstdio>
#include <map>
#include <memory>

using fv::app::PoseBoneList;
using fv::app::PoseListGroup;
using fv::app::PoseSetting;
using fv::daz::Motion;
using fv::daz::PoseAxis;
using fv::daz::PoseBone;
using fv::daz::PoseGroup;
using fv::daz::PoseRig;

namespace {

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

// A rig of `count` bones spread over the groups, each with Genesis 9's channels of a limb: three turns
// and four scales (three of them hidden in DAZ Studio)
std::shared_ptr<PoseRig> rigOf(uint32_t count) {
  auto rig = std::make_shared<PoseRig>();
  for(uint32_t b = 0; b < count; ++b) {
    PoseBone bone{.bone = b, .id = "bone" + std::to_string(b), .name = "bone" + std::to_string(b), .label = "Bone " + std::to_string(b)};
    bone.group = PoseGroup(b % fv::daz::kPoseGroups);  // the first Figure, the next Torso, and on
    for(int axis = 0; axis < 3; ++axis)
      bone.axes.push_back({.motion = Motion::Rotation, .axis = axis, .min = -90.0f, .max = 90.0f, .clamped = true});
    for(int axis = 0; axis <= fv::daz::kGeneralAxis; ++axis)
      bone.axes.push_back({.motion = Motion::Scale, .axis = axis, .hidden = axis != fv::daz::kGeneralAxis, .initial = 1.0f});
    rig->bones.push_back(std::move(bone));
  }
  return rig;
}

// Every bone of `rig` in its group, as the panel lists them unnarrowed
std::vector<PoseListGroup> everyBone(const PoseRig& rig) {
  std::vector<PoseListGroup> out;
  for(size_t g = 0; g < fv::daz::kPoseGroups; ++g) {
    PoseListGroup group{.group = PoseGroup(g)};
    for(uint32_t b = 0; b < rig.bones.size(); ++b)
      if(rig.bones[b].group == group.group)
        group.bones.push_back(b);
    if(!group.bones.empty())
      out.push_back(std::move(group));
  }
  return out;
}

// What the list told
struct Told {
  struct Set {
    uint32_t    bone  = 0;
    size_t      axis  = 0;
    double      value = 0.0;
    PoseSetting how   = PoseSetting::Step;
  };
  std::vector<Set>                             sets;
  std::vector<uint32_t>                        picks, presses, releases;
  std::map<std::pair<uint32_t, size_t>, float> values;
};

PoseBoneList::Hooks hooksOf(Told& told, const PoseRig& rig) {
  return {.value =
              [&](uint32_t bone, size_t axis) {
                const auto at = told.values.find({bone, axis});
                return at != told.values.end() ? at->second : rig.bones[bone].axes[axis].initial;
              },
          .posed   = [&](uint32_t bone) { return told.values.contains({bone, 0}); },
          .pick    = [&](uint32_t bone) { told.picks.push_back(bone); },
          .reset   = [](uint32_t) {},
          .press   = [&](uint32_t bone, size_t) { told.presses.push_back(bone); },
          .set     = [&](uint32_t bone, size_t axis, double value,
                         PoseSetting how) { told.sets.push_back({bone, axis, value, how}); },
          .release = [&](uint32_t bone, size_t) { told.releases.push_back(bone); }};
}

// The sliders of the rows made, the ones let go gone
QList<QSlider*> sliders(PoseBoneList& list) {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  return list.findChildren<QSlider*>();
}
}  // namespace

TEST(PoseBones, AnOpenGroupsBonesAreListedWithTheirSliders) {
  application();
  const auto   rig = rigOf(9);  // a bone in each group
  Told         told;
  PoseBoneList list(hooksOf(told, *rig));
  // unnarrowed: Figure and Torso open, the old app's; each bone's seven channels, its hidden scales too
  list.setList(rig, everyBone(*rig), false);
  EXPECT_EQ(list.rowCount(), 2u * 7u);
  EXPECT_EQ(sliders(list).size(), 14);
  // narrowed (a search): every group open
  list.setList(rig, everyBone(*rig), true);
  EXPECT_EQ(list.rowCount(), 9u * 7u);

  // a bone picked opens its group, folded or not, and is marked
  list.setList(rig, everyBone(*rig), false);
  const uint32_t face = 7;  // in the Face group, folded at first
  ASSERT_EQ(rig->bones[face].group, PoseGroup::Face);
  list.showValues(face);
  EXPECT_EQ(list.rowCount(), 3u * 7u);
  bool marked = false;
  for(QToolButton* button : list.findChildren<QToolButton*>())
    if(button->text() == "Bone 7")
      marked = button->isChecked();
  EXPECT_TRUE(marked);
  // its name clicked picks it
  for(QToolButton* button : list.findChildren<QToolButton*>())
    if(button->text() == "Bone 7")
      button->click();
  EXPECT_EQ(told.picks, (std::vector<uint32_t>{face}));
  // a group folded by the user lets its rows go, and stays folded however the list is narrowed after
  for(QToolButton* button : list.findChildren<QToolButton*>())
    if(button->text().startsWith("Face"))
      button->click();
  EXPECT_EQ(list.rowCount(), 2u * 7u);
  list.setList(rig, everyBone(*rig), true);
  EXPECT_EQ(list.rowCount(), 8u * 7u);
}

TEST(PoseBones, ASlidersStepsAndDragsAreToldAndItsValueShown) {
  application();
  const auto   rig = rigOf(2);
  Told         told;
  PoseBoneList list(hooksOf(told, *rig));
  list.setList(rig, everyBone(*rig), false);
  told.values[{1, 0}] = 45.0f;
  list.showValues(std::nullopt);
  const QList<QSlider*> shown = sliders(list);
  ASSERT_EQ(shown.size(), 14);
  // the values shown: the hip's (bone 1) first turn at 45 degrees of -90 to 90, in half degrees
  QSlider* turn = nullptr;
  for(QSlider* slider : shown)
    if(slider->value() == 270)
      turn = slider;
  ASSERT_NE(turn, nullptr);
  // a key's step: told as a step, at the slider's value
  turn->setValue(272);
  ASSERT_EQ(told.sets.size(), 1u);
  EXPECT_EQ(told.sets[0].bone, 1u);
  EXPECT_EQ(told.sets[0].axis, 0u);
  EXPECT_DOUBLE_EQ(told.sets[0].value, 46.0);
  EXPECT_EQ(told.sets[0].how, PoseSetting::Step);
  // its handle taken: a press, nothing set; held, the list says so; moved, a drag; let go, a release
  turn->setSliderDown(true);
  EXPECT_EQ(told.presses, (std::vector<uint32_t>{1}));
  EXPECT_EQ(told.sets.size(), 1u);
  EXPECT_TRUE(list.held());
  turn->setValue(280);
  ASSERT_EQ(told.sets.size(), 2u);
  EXPECT_EQ(told.sets[1].how, PoseSetting::Drag);
  turn->setSliderDown(false);
  EXPECT_EQ(told.releases, (std::vector<uint32_t>{1}));
  EXPECT_FALSE(list.held());

  // the wheel over a slider without the focus scrolls the list, not the slider
  const int before = turn->value();
  QWheelEvent wheel(QPointF(5, 5), QPointF(5, 5), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
  QApplication::sendEvent(turn, &wheel);
  EXPECT_EQ(turn->value(), before);

  // another rig: its rows made again, the old ones' signals dropped
  const auto other = rigOf(2);
  list.setList(other, everyBone(*other), false);
  told.sets.clear();
  turn->setValue(100);  // a slider let go, not yet deleted
  EXPECT_TRUE(told.sets.empty());
}

// How long a figure the size of Genesis 9 with every channel listed (a search narrowing nothing away:
// every group open) takes to list, and to show its values once listed
TEST(PoseBones, AFiguresWholeListIsMadeQuickly) {
  application();
  constexpr uint32_t kBones = 130;  // Genesis 9's own posable bones, about
  const auto         rig    = rigOf(kBones);
  Told               told;
  PoseBoneList       list(hooksOf(told, *rig));
  list.resize(400, 800);
  const auto started = std::chrono::steady_clock::now();
  list.setList(rig, everyBone(*rig), true);
  list.widget()->adjustSize();  // laid out, as shown
  const double madeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  EXPECT_EQ(list.rowCount(), size_t(kBones) * 7u);
  const auto shownFrom = std::chrono::steady_clock::now();
  for(uint32_t b = 0; b < kBones; ++b)
    told.values[{b, 0}] = float(b % 90);
  list.showValues(std::nullopt);
  const double firstMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - shownFrom).count();
  const auto againFrom = std::chrono::steady_clock::now();
  list.showValues(std::nullopt);  // a drag's step: nothing but one value changed
  const double againMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - againFrom).count();
  std::printf("Pose list of %u bones, %zu channels: made in %.1f ms, its values shown in %.2f ms, again in %.2f ms\n",
              kBones, list.rowCount(), madeMs, firstMs, againMs);
  EXPECT_LT(againMs, 16.0);  // within a frame of a drag
}
