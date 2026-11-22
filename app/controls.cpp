#include "app/controls.hpp"

#include "engine/scene/color.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <array>
#include <cmath>

namespace fv::app {

namespace {
constexpr int kTrackSteps = 1000;  // a slider's positions, end to end
// what a slider's row marks an edit with after its label, and what its button that takes it off says
constexpr char     kEditedMark[] = " •";
constexpr char     kUnsetText[]  = "↺";
constexpr QSize    kSwatchSize{28, 14};   // px, a colour button's swatch
constexpr char     kHexFormat[] = "#%1";  // a colour's name on its button
constexpr int      kHexDigits   = 6;
constexpr int      kHexBase     = 16;
constexpr uint32_t kOpaque      = 0xff000000;  // QRgb's alpha
// a vector's boxes, in order
constexpr std::array<const char*, 3> kAxes = {"X", "Y", "Z"};

// The label's tooltip too: either says what the row is
void addRow(QFormLayout* form, const QString& label, const QString& tip, QWidget* field) {
  field->setToolTip(tip);
  form->addRow(label, field);
  // a row of no label (a button under the others) has none: QFormLayout makes none of an empty text
  if(QWidget* title = form->labelForField(field))
    title->setToolTip(tip);
}

// Selects what a number's box holds when it is clicked or tabbed into, so what is typed takes its
// place: the cursor a click leaves at the end can't otherwise get past the number's last digit
class SelectOnFocus final : public QObject {
public:
  explicit SelectOnFocus(QAbstractSpinBox* box)
      : QObject(box)
      , m_box(box) {}
  bool eventFilter(QObject* watched, QEvent* event) override {
    if(event->type() == QEvent::FocusIn)  // after the click has placed the cursor
      QTimer::singleShot(0, m_box, [box = m_box] { box->selectAll(); });
    return QObject::eventFilter(watched, event);
  }

private:
  QAbstractSpinBox* m_box;
};

// A whole number's box whose values skip from its minimum to `least` (Count::least): its arrows step
// between the two, and a value typed between them isn't taken (the box goes back to what it held)
class GappedSpinBox final : public QSpinBox {
public:
  explicit GappedSpinBox(int least)
      : m_least(least) {}
  void stepBy(int steps) override {
    const int at = value();
    if(steps > 0 && at < m_least)
      setValue(m_least);  // up from the minimum: the least value past it
    else if(steps < 0 && at <= m_least)
      setValue(minimum());  // down from the least: the minimum
    else
      setValue(std::clamp(at + steps * singleStep(), m_least, maximum()));  // a step down from above it stops at it
    selectAll();                                                            // as QSpinBox's own step leaves it
  }

protected:
  QValidator::State validate(QString& text, int& pos) const override {
    const QValidator::State state = QSpinBox::validate(text, pos);
    if(state != QValidator::Acceptable || text == specialValueText())
      return state;
    const int typed = valueFromText(text);
    return typed > minimum() && typed < m_least ? QValidator::Intermediate : state;
  }

private:
  int m_least;
};

// `box` as a number is typed into it: taken whole (on Enter, or when it is left), selected as it is
// clicked into, with its `unit` beside it rather than in it
QWidget* numberBox(QAbstractSpinBox* box, const QString& unit) {
  box->setKeyboardTracking(false);
  box->installEventFilter(new SelectOnFocus(box));
  if(unit.isEmpty())
    return box;
  auto* row    = new QWidget;
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(box, 1);
  layout->addWidget(new QLabel(unit));
  return row;
}

// The slider's place for `value`, and the value at a place, to the range's step
int trackOf(const Range& range, double value) {
  if(range.logarithmic && range.min > 0.0) {
    const double t = std::log(std::clamp(value, range.min, range.max) / range.min) / std::log(range.max / range.min);
    return int(std::lround(t * kTrackSteps));
  }
  const double t = std::clamp((value - range.min) / (range.max - range.min), 0.0, 1.0);
  return int(std::lround(std::pow(t, 1.0 / range.power) * kTrackSteps));
}
double valueAt(const Range& range, int place) {
  if(range.logarithmic && range.min > 0.0) {
    // two figures, as a log track's values are read (the old app's visibilityText)
    const double value = range.min * std::pow(range.max / range.min, double(place) / kTrackSteps);
    const double digit = std::pow(10.0, std::floor(std::log10(value)) - 1.0);
    return std::clamp(std::round(value / digit) * digit, range.min, range.max);
  }
  const double value = range.min + (range.max - range.min) * std::pow(double(place) / kTrackSteps, range.power);
  return std::clamp(range.min + std::round((value - range.min) / range.step) * range.step, range.min, range.max);
}

QColor qcolorOf(glm::vec3 linear) {
  return QColor::fromRgb(QRgb(kOpaque | scene::srgbFromLinear(linear)));
}
glm::vec3 linearOf(const QColor& color) {
  return scene::linearFromSrgb(uint32_t(color.rgb()) & ~kOpaque);
}
}  // namespace

void Controls::choice(QFormLayout*             form,
                      const QString&           label,
                      const QString&           tip,
                      const QStringList&       labels,
                      std::function<int()>     get,
                      std::function<void(int)> set,
                      std::function<bool()>    enabled) {
  auto* box = new QComboBox;
  box->addItems(labels);
  addRow(form, label, tip, box);
  QObject::connect(box, &QComboBox::activated, box, [this, set](int index) {
    newGesture();
    set(index);
  });
  m_refresh.push_back([box, get, enabled] {
    const QSignalBlocker quiet(box);
    box->setCurrentIndex(get());
    box->setEnabled(!enabled || enabled());
  });
}

void Controls::toggle(QFormLayout*              form,
                      const QString&            label,
                      const QString&            tip,
                      std::function<bool()>     get,
                      std::function<void(bool)> set,
                      std::function<bool()>     enabled) {
  auto* box = new QCheckBox;
  addRow(form, label, tip, box);
  QObject::connect(box, &QCheckBox::clicked, box, [this, set](bool on) {
    newGesture();
    set(on);
  });
  m_refresh.push_back([box, get, enabled] {
    const QSignalBlocker quiet(box);
    box->setChecked(get());
    box->setEnabled(!enabled || enabled());
  });
}

void Controls::number(QFormLayout*             form,
                      const QString&           label,
                      const QString&           tip,
                      const Count&             count,
                      std::function<int()>     get,
                      std::function<void(int)> set,
                      std::function<bool()>    enabled) {
  auto* box = count.least > count.min ? new GappedSpinBox(count.least) : new QSpinBox;
  box->setRange(count.min, count.max);
  box->setSingleStep(count.step);
  box->setSpecialValueText(count.minText);
  addRow(form, label, tip, numberBox(box, count.unit));
  box->setToolTip(tip);
  QObject::connect(box, &QSpinBox::valueChanged, box, [this, box, set](int value) {
    stepped(box);
    set(value);
  });
  m_refresh.push_back([box, get, enabled] {
    const QSignalBlocker quiet(box);
    box->setValue(get());
    box->setEnabled(!enabled || enabled());
  });
}

void Controls::slider(QFormLayout*                form,
                      const QString&              label,
                      const QString&              tip,
                      const Range&                range,
                      std::function<double()>     get,
                      std::function<void(double)> set,
                      std::function<bool()>       enabled,
                      Unset                       unset) {
  auto* track = new QSlider(Qt::Horizontal);
  track->setRange(0, kTrackSteps);
  auto* number = new QDoubleSpinBox;
  number->setRange(range.min, range.max);
  number->setSingleStep(range.step);
  number->setDecimals(range.decimals);
  auto* row = new QWidget;
  auto* box = new QHBoxLayout(row);
  box->setContentsMargins(0, 0, 0, 0);
  box->addWidget(track, 1);
  box->addWidget(numberBox(number, range.unit));
  QToolButton* off = nullptr;
  if(unset.edited && unset.unset) {
    off = new QToolButton;
    off->setText(QString::fromUtf8(kUnsetText));
    off->setAutoRaise(true);
    off->setToolTip(QObject::tr("%1 as it came: the edit taken off").arg(label));
    QObject::connect(off, &QToolButton::clicked, off, [act = unset.unset] { act(); });
    box->addWidget(off);
  }
  addRow(form, label, tip, row);
  auto* title = qobject_cast<QLabel*>(form->labelForField(row));
  // a drag of the track is one gesture, however long; a run of its steps (the wheel, the keys) or of the
  // box's (its arrows held, a value typed) another
  QObject::connect(track, &QSlider::sliderPressed, track, [this] { newGesture(); });
  QObject::connect(track, &QSlider::valueChanged, track, [this, track, range, set](int place) {
    if(!track->isSliderDown())
      stepped(track);
    set(valueAt(range, place));
  });
  QObject::connect(number, &QDoubleSpinBox::valueChanged, number, [this, number, set](double value) {
    stepped(number);
    set(value);
  });
  m_refresh.push_back([track, number, range, get, enabled, off, title, label, edited = unset.edited] {
    const QSignalBlocker quietTrack(track), quietNumber(number);
    const double         value = get();
    track->setValue(trackOf(range, value));
    number->setValue(value);
    const bool on = !enabled || enabled();
    track->setEnabled(on);
    number->setEnabled(on);
    if(off) {
      const bool changed = edited();
      off->setVisible(changed);
      off->setEnabled(on);
      if(title)
        title->setText(changed ? label + QString::fromUtf8(kEditedMark) : label);
    }
  });
}

void Controls::decimal(QFormLayout*                form,
                       const QString&              label,
                       const QString&              tip,
                       const Range&                range,
                       std::function<double()>     get,
                       std::function<void(double)> set,
                       std::function<bool()>       enabled) {
  auto* box = new QDoubleSpinBox;
  box->setRange(range.min, range.max);
  box->setSingleStep(range.step);
  box->setDecimals(range.decimals);
  addRow(form, label, tip, numberBox(box, range.unit));
  box->setToolTip(tip);
  QObject::connect(box, &QDoubleSpinBox::valueChanged, box, [this, box, set](double value) {
    stepped(box);
    set(value);
  });
  m_refresh.push_back([box, get, enabled] {
    const QSignalBlocker quiet(box);
    box->setValue(get());
    box->setEnabled(!enabled || enabled());
  });
}

void Controls::vector(QFormLayout*                   form,
                      const QString&                 label,
                      const QString&                 tip,
                      const Range&                   range,
                      std::function<glm::vec3()>     get,
                      std::function<void(glm::vec3)> set,
                      std::function<bool()>          enabled) {
  auto*                                     row    = new QWidget;
  auto*                                     layout = new QHBoxLayout(row);
  std::array<QDoubleSpinBox*, kAxes.size()> boxes{};
  layout->setContentsMargins(0, 0, 0, 0);
  for(size_t axis = 0; axis < kAxes.size(); ++axis) {
    auto* box = new QDoubleSpinBox;
    box->setRange(range.min, range.max);
    box->setSingleStep(range.step);
    box->setDecimals(range.decimals);
    box->setToolTip(QStringLiteral("%1 (%2)").arg(tip, QString::fromLatin1(kAxes[axis])));
    layout->addWidget(numberBox(box, {}), 1);
    QObject::connect(box, &QDoubleSpinBox::valueChanged, box, [this, box, get, set, axis](double value) {
      stepped(box);
      glm::vec3 v            = get();
      v[glm::length_t(axis)] = float(value);
      set(v);
    });
    boxes[axis] = box;
  }
  if(!range.unit.isEmpty())
    layout->addWidget(new QLabel(range.unit));
  form->addRow(label, row);
  if(QWidget* title = form->labelForField(row))
    title->setToolTip(tip);
  m_refresh.push_back([boxes, get, enabled] {
    const glm::vec3 v  = get();
    const bool      on = !enabled || enabled();
    for(size_t axis = 0; axis < boxes.size(); ++axis) {
      const QSignalBlocker quiet(boxes[axis]);
      boxes[axis]->setValue(double(v[glm::length_t(axis)]));
      boxes[axis]->setEnabled(on);
    }
  });
}

void Controls::action(QFormLayout*             form,
                      const QString&           label,
                      const QString&           tip,
                      std::function<QString()> text,
                      std::function<void()>    act,
                      std::function<bool()>    enabled) {
  auto* button = new QPushButton;
  addRow(form, label, tip, button);
  QObject::connect(button, &QPushButton::clicked, button, [this, act] {
    newGesture();
    act();
  });
  m_refresh.push_back([button, text, enabled] {
    button->setText(text());
    button->setEnabled(!enabled || enabled());
  });
}

void Controls::buttons(QFormLayout*             form,
                       const QStringList&       labels,
                       const QStringList&       tips,
                       int                      columns,
                       std::function<int()>     get,
                       std::function<void(int)> set) {
  auto* grid  = new QWidget;
  auto* cells = new QGridLayout(grid);
  cells->setContentsMargins(0, 0, 0, 0);
  for(int column = 0; column < columns; ++column)
    cells->setColumnStretch(column, 1);  // as wide as each other
  std::vector<QPushButton*> buttons;
  for(int i = 0; i < labels.size(); ++i) {
    auto* button = new QPushButton(labels[i]);
    button->setCheckable(true);
    button->setToolTip(tips.value(i));
    cells->addWidget(button, i / columns, i % columns);
    QObject::connect(button, &QPushButton::clicked, button, [this, set, i] {
      newGesture();
      set(i);
    });
    buttons.push_back(button);
  }
  form->addRow(grid);
  m_refresh.push_back([buttons, get] {
    const int pressed = get();
    for(int i = 0; i < int(buttons.size()); ++i) {
      const QSignalBlocker quiet(buttons[i]);
      buttons[i]->setChecked(i == pressed);
    }
  });
}

void Controls::color(QFormLayout*                   form,
                     const QString&                 label,
                     const QString&                 tip,
                     std::function<glm::vec3()>     get,
                     std::function<void(glm::vec3)> set,
                     std::function<bool()>          enabled) {
  auto* button = new QPushButton;
  addRow(form, label, tip, button);
  QObject::connect(button, &QPushButton::clicked, button, [this, button, label, get, set] {
    newGesture();  // the picking, and its cancel, one gesture
    const QColor start = qcolorOf(get());
    QColorDialog picker(start, button->window());
    picker.setWindowTitle(label);
    QObject::connect(&picker, &QColorDialog::currentColorChanged, &picker, [set](const QColor& c) { set(linearOf(c)); });
    if(picker.exec() != QDialog::Accepted)
      set(linearOf(start));
  });
  m_refresh.push_back([button, get, enabled] {
    const QColor color = qcolorOf(get());
    QPixmap      swatch(kSwatchSize);
    swatch.fill(color);
    button->setIcon(swatch);
    button->setIconSize(kSwatchSize);
    button->setText(QString(kHexFormat).arg(color.rgb() & ~kOpaque, kHexDigits, kHexBase, QLatin1Char('0')));
    button->setEnabled(!enabled || enabled());
  });
}

void Controls::stepped(const QObject* control) {
  if(control != m_stepping) {
    ++m_gesture;
    m_stepping = control;
  }
  m_held = false;
}

void Controls::refresh() const {
  for(const auto& control : m_refresh)
    control();
}

}  // namespace fv::app
