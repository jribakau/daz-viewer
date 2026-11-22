#include "app/controls.hpp"

#include <gtest/gtest.h>

#include <QAbstractSpinBox>
#include <QApplication>
#include <QFocusEvent>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QSlider>
#include <QWidget>

using fv::app::Controls;
using fv::app::Count;
using fv::app::Range;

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

// Keys pressed in `widget`, as a keyboard would: each pressed and let go
void press(QWidget* widget, Qt::Key key, const QString& text = {}, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QKeyEvent down(QEvent::KeyPress, key, modifiers, text);
  QApplication::sendEvent(widget, &down);
  QKeyEvent up(QEvent::KeyRelease, key, modifiers, text);
  QApplication::sendEvent(widget, &up);
}
// `text` typed into `box` where its cursor is, then Enter
void type(QAbstractSpinBox* box, const QString& text) {
  for(const QChar c : text)
    press(box, Qt::Key(c.toLatin1()), QString(c));
  press(box, Qt::Key_Return);
}
// The same over what it holds
void typeInto(QAbstractSpinBox* box, const QString& text) {
  box->selectAll();
  type(box, text);
}

}  // namespace

// A panel's form, and a value its controls edit, shown again after each change as a panel does
struct ControlsTest : testing::Test {
  void SetUp() override { form = new QFormLayout(&panel); }
  template <class T>
  T* only() const {
    const auto found = panel.findChildren<T*>();
    EXPECT_EQ(found.size(), 1);
    return found.value(0);
  }

  QApplication& app = application();  // before any widget
  QWidget       panel;
  QFormLayout*  form = nullptr;
  Controls      controls;
};

TEST_F(ControlsTest, AValueTypedIntoASlidersBoxIsTaken) {
  // the Camera tab's focal length
  const Range range{.min = 14.0, .max = 200.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("mm")};
  double      value = 40.0;
  int         sets  = 0;
  controls.slider(
      form, "Focal length", {}, range, [&] { return value; },
      [&](double v) {
        value = v;
        ++sets;
        controls.refresh();
      });
  controls.refresh();
  auto* box = only<QAbstractSpinBox>();
  ASSERT_NE(box, nullptr);
  EXPECT_EQ(box->text(), "40");

  typeInto(box, "85");
  EXPECT_EQ(value, 85.0);
  EXPECT_EQ(sets, 1);  // once, as it is entered
  EXPECT_EQ(box->text(), "85");
}

TEST_F(ControlsTest, AValueCanBeEditedFromTheEndOfTheBox) {
  // where a click at the box's right leaves the cursor: the old value backspaced away, a new one typed
  const Range range{.min = 14.0, .max = 200.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("mm")};
  double      value = 40.0;
  controls.slider(
      form, "Focal length", {}, range, [&] { return value; },
      [&](double v) {
        value = v;
        controls.refresh();
      });
  controls.refresh();
  auto* box  = only<QAbstractSpinBox>();
  auto* line = box->findChild<QLineEdit*>();
  ASSERT_NE(line, nullptr);
  line->setCursorPosition(int(line->text().size()));
  press(box, Qt::Key_Backspace);
  press(box, Qt::Key_Backspace);
  type(box, "85");
  EXPECT_EQ(value, 85.0);
}

TEST_F(ControlsTest, AWholeNumberIsTypedAndItsLeastReadsAsItsName) {
  // the Render tab's frame limit
  const Count count{.min = 0, .max = 1000, .step = 10, .unit = QStringLiteral("fps"), .minText = QStringLiteral("Off")};
  int         value = 0;
  controls.number(
      form, "Frame limit", {}, count, [&] { return value; },
      [&](int v) {
        value = v;
        controls.refresh();
      });
  controls.refresh();
  auto* box = only<QAbstractSpinBox>();
  EXPECT_EQ(box->text(), "Off");
  typeInto(box, "60");
  EXPECT_EQ(value, 60);
  auto* line = box->findChild<QLineEdit*>();
  line->setCursorPosition(int(line->text().size()));
  press(box, Qt::Key_Backspace);
  press(box, Qt::Key_Backspace);
  type(box, "144");
  EXPECT_EQ(value, 144);
}

TEST_F(ControlsTest, ANumberWithAGapStepsAcrossItAndTakesNothingTypedIntoIt) {
  // the Render tab's HDR paper white: Windows' at 0, else 80 to 500 nits
  const Count count{.min = 0, .max = 500, .step = 10, .unit = QStringLiteral("nits"), .minText = QStringLiteral("Windows'"), .least = 80};
  int value = 0;
  controls.number(
      form, "Paper white", {}, count, [&] { return value; },
      [&](int v) {
        value = v;
        controls.refresh();
      });
  controls.refresh();
  auto* box = only<QAbstractSpinBox>();
  EXPECT_EQ(box->text(), "Windows'");
  // the arrows: from Windows' straight to 80 and back, then by tens above it
  box->stepUp();
  EXPECT_EQ(value, 80);
  box->stepUp();
  EXPECT_EQ(value, 90);
  box->stepDown();
  box->stepDown();
  EXPECT_EQ(value, 0);
  EXPECT_EQ(box->text(), "Windows'");
  // a value typed into the gap isn't taken: the box goes back to what it held
  typeInto(box, "120");
  EXPECT_EQ(value, 120);
  typeInto(box, "50");
  EXPECT_EQ(value, 120);
  EXPECT_EQ(box->text(), "120");
  // a step down from just above the least stops at it
  typeInto(box, "85");
  box->stepDown();
  EXPECT_EQ(value, 80);
}

TEST_F(ControlsTest, ABoxClickedIntoSelectsItsNumber) {
  double value = 40.0;
  controls.slider(
      form, "Focal length", {}, Range{.min = 14.0, .max = 200.0, .step = 1.0, .decimals = 0}, [&] { return value; },
      [&](double v) { value = v; });
  controls.refresh();
  auto*       box  = only<QAbstractSpinBox>();
  auto*       line = box->findChild<QLineEdit*>();
  QFocusEvent focus(QEvent::FocusIn, Qt::MouseFocusReason);
  QApplication::sendEvent(box, &focus);
  QApplication::processEvents();  // the selection follows the click's cursor
  EXPECT_EQ(line->selectedText(), "40");
}

TEST_F(ControlsTest, AButtonClickedIsTheOneShownPressed) {
  // the Light tab's presets
  int pressed = -1;
  controls.buttons(
      form, {"Studio", "Loop", "Split"}, {}, 2, [&] { return pressed; },
      [&](int i) {
        pressed = i;
        controls.refresh();
      });
  controls.refresh();
  const auto buttons = panel.findChildren<QPushButton*>();
  ASSERT_EQ(buttons.size(), 3);
  for(QPushButton* button : buttons)
    EXPECT_FALSE(button->isChecked());

  buttons[1]->click();
  EXPECT_EQ(pressed, 1);
  EXPECT_FALSE(buttons[0]->isChecked());
  EXPECT_TRUE(buttons[1]->isChecked());
  buttons[1]->click();  // still the one, not let go
  EXPECT_TRUE(buttons[1]->isChecked());

  pressed = -1;  // the value changed under them
  controls.refresh();
  EXPECT_FALSE(buttons[1]->isChecked());
}

TEST_F(ControlsTest, AVectorsBoxTypedIntoChangesItsPartAlone) {
  // the Scene tab's position
  glm::vec3 value(1.0f, 2.0f, 3.0f);
  int       sets = 0;
  controls.vector(
      form, "Position", {}, Range{.min = -10.0, .max = 10.0, .step = 1.0, .decimals = 0}, [&] { return value; },
      [&](glm::vec3 v) {
        value = v;
        ++sets;
        controls.refresh();
      });
  controls.refresh();
  const auto boxes = panel.findChildren<QAbstractSpinBox*>();
  ASSERT_EQ(boxes.size(), 3);
  EXPECT_EQ(boxes[1]->text(), "2");
  typeInto(boxes[1], "5");
  EXPECT_EQ(value, glm::vec3(1.0f, 5.0f, 3.0f));
  EXPECT_EQ(sets, 1);
  value = glm::vec3(7.0f);  // changed under it
  controls.refresh();
  EXPECT_EQ(boxes[2]->text(), "7");
}

TEST_F(ControlsTest, ARowOfNoLabelIsAddedAndItsButtonTakesTheTip) {
  // the Wardrobe tab's Reset tint: a button under the rows above it, no label of its own
  int pressed = 0;
  controls.action(
      form, {}, QStringLiteral("Back to the colour of the preset on it"), [] { return QStringLiteral("Reset tint"); },
      [&] { ++pressed; });
  controls.refresh();
  auto* button = only<QPushButton>();
  ASSERT_NE(button, nullptr);
  EXPECT_EQ(button->text(), "Reset tint");
  EXPECT_EQ(button->toolTip(), "Back to the colour of the preset on it");
  EXPECT_EQ(form->labelForField(button), nullptr);
  button->click();
  EXPECT_EQ(pressed, 1);
}

TEST_F(ControlsTest, ARunOfOneControlsStepsIsOneGestureADragAnother) {
  // the Light tab's: an arrow held on a box, or the wheel turned over a slider, is one undo step while it
  // goes on (History's merge window), where every step had been one of its own
  const Range range{.min = 0.0, .max = 10.0, .step = 0.1, .decimals = 1};
  double      sun = 1.0, air = 5.0;
  bool        on = false;
  controls.slider(
      form, "Intensity", {}, range, [&] { return sun; },
      [&](double v) {
        sun = v;
        controls.refresh();
      });
  controls.decimal(
      form, "Air", {}, range, [&] { return air; },
      [&](double v) {
        air = v;
        controls.refresh();
      });
  controls.toggle(form, "Sunlight", {}, [&] { return on; }, [&](bool v) { on = v; });
  controls.refresh();
  const auto boxes = panel.findChildren<QAbstractSpinBox*>();
  ASSERT_EQ(boxes.size(), 2);
  auto* slider = only<QSlider>();
  ASSERT_NE(slider, nullptr);

  // the slider's box's arrows, held: one gesture, joined within the window
  boxes[0]->stepBy(1);
  const uint64_t run = controls.gesture();
  EXPECT_FALSE(controls.held());
  for(int i = 0; i < 20; ++i)
    boxes[0]->stepBy(1);
  EXPECT_EQ(controls.gesture(), run);
  EXPECT_NEAR(sun, 3.1, 1e-9);
  // the other box's: another
  boxes[1]->stepBy(-1);
  EXPECT_NE(controls.gesture(), run);
  EXPECT_FALSE(controls.held());
  const uint64_t other = controls.gesture();
  // the slider's own steps (its wheel, its keys) are another control's
  slider->triggerAction(QSlider::SliderSingleStepAdd);
  EXPECT_NE(controls.gesture(), other);
  const uint64_t wheel = controls.gesture();
  slider->triggerAction(QSlider::SliderSingleStepAdd);
  EXPECT_EQ(controls.gesture(), wheel);
  // a drag: a gesture of its own, joined however long it pauses
  slider->setSliderDown(true);
  EXPECT_NE(controls.gesture(), wheel);
  EXPECT_TRUE(controls.held());
  const uint64_t drag = controls.gesture();
  slider->setValue(slider->value() + 100);
  EXPECT_EQ(controls.gesture(), drag);
  slider->setSliderDown(false);
  // a click: one of its own; and the box stepped after it starts a run anew
  only<QCheckBox>()->click();
  EXPECT_TRUE(on);
  EXPECT_NE(controls.gesture(), drag);
  const uint64_t click = controls.gesture();
  boxes[0]->stepBy(1);
  EXPECT_NE(controls.gesture(), click);
  EXPECT_NE(controls.gesture(), run);
  EXPECT_FALSE(controls.held());
}
