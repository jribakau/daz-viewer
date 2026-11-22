#pragma once

#include <glm/glm.hpp>

#include <QString>
#include <QStringList>

#include <cstdint>

#include <functional>
#include <vector>

class QFormLayout;
class QObject;

namespace fv::app {

/// A slider's values: `min` to `max` in steps of `step`, shown to `decimals` places in `unit`s. Its
/// travel runs as the value's `power`: 2 gives the low end more of it; or, `logarithmic`, as its
/// logarithm (a min above 0), each value it gives to two figures.
struct Range {
  double  min         = 0.0;
  double  max         = 1.0;
  double  step        = 0.01;
  int     decimals    = 2;
  QString unit        = {};  ///< beside the box, which holds only the number
  double  power       = 1.0;
  bool    logarithmic = false;
};

/// A whole number's values: `min` to `max`, the box's arrows a `step` apart, in `unit`s; `min` shown as
/// `minText` when there is one (a limit's "Off")
struct Count {
  int     min     = 0;
  int     max     = 100;
  int     step    = 1;
  QString unit    = {};
  QString minText = {};
  /// The least value above `min` when those between aren't values (HDR's paper white: Windows' at 0, else
  /// 80 nits or more): the arrows step from `min` straight to it and back, and one typed between isn't
  /// taken; `min` or less: every value is
  int least = 0;
};

/// What a slider's row shows of an edit (Controls::slider): a mark on its label while `edited()`, and a
/// button beside its box that takes the edit off (`unset`), so the value is as it came again, not one set
/// to it. None of either: neither.
struct Unset {
  std::function<bool()> edited;  ///< the value is an edit of the user's
  std::function<void()> unset;   ///< takes the edit off
};

/// The rows of a sidebar panel's form that edit the parts of one value: each control shows its part
/// (`get`) and changes it (`set`), and refresh() shows the value again in every control, and which
/// apply (`enabled`: always when none). A panel calls refresh() after each change, so a control that
/// depends on another follows it. A number's box selects what it holds when it is clicked into, so what
/// is typed takes its place, and is taken on Enter or when the box is left.
class Controls {
public:
  /// A choice among `labels`, get() the index of the one shown
  void choice(QFormLayout*             form,
              const QString&           label,
              const QString&           tip,
              const QStringList&       labels,
              std::function<int()>     get,
              std::function<void(int)> set,
              std::function<bool()>    enabled = {});
  void toggle(QFormLayout*              form,
              const QString&            label,
              const QString&            tip,
              std::function<bool()>     get,
              std::function<void(bool)> set,
              std::function<bool()>     enabled = {});
  /// A box a whole number is typed into
  void number(QFormLayout*             form,
              const QString&           label,
              const QString&           tip,
              const Count&             count,
              std::function<int()>     get,
              std::function<void(int)> set,
              std::function<bool()>    enabled = {});
  /// A slider beside a box the value can be typed into; with an `unset`, its label marked while it is
  /// edited and a button to take the edit off
  void slider(QFormLayout*                form,
              const QString&              label,
              const QString&              tip,
              const Range&                range,
              std::function<double()>     get,
              std::function<void(double)> set,
              std::function<bool()>       enabled = {},
              Unset                       unset   = {});
  /// A box a number is typed into, `range`'s, without a slider
  void decimal(QFormLayout*                form,
               const QString&              label,
               const QString&              tip,
               const Range&                range,
               std::function<double()>     get,
               std::function<void(double)> set,
               std::function<bool()>       enabled = {});
  /// Three boxes a vector's x, y and z are typed into, each in `range`: one typed into changes its
  /// part, the others as get() has them
  void vector(QFormLayout*                   form,
              const QString&                 label,
              const QString&                 tip,
              const Range&                   range,
              std::function<glm::vec3()>     get,
              std::function<void(glm::vec3)> set,
              std::function<bool()>          enabled = {});
  /// A button that does `act`, its text text()'s: a file it chooses, say
  void action(QFormLayout*             form,
              const QString&           label,
              const QString&           tip,
              std::function<QString()> text,
              std::function<void()>    act,
              std::function<bool()>    enabled = {});
  /// Buttons across the form in rows of `columns`, each `labels`' with `tips`' tooltip: one clicked
  /// gives set() its index, and get()'s (-1 for none) shows pressed
  void buttons(QFormLayout*             form,
               const QStringList&       labels,
               const QStringList&       tips,
               int                      columns,
               std::function<int()>     get,
               std::function<void(int)> set);
  /// A linear colour, shown and picked as sRGB; the picture follows the picker until it is cancelled
  void color(QFormLayout*                   form,
             const QString&                 label,
             const QString&                 tip,
             std::function<glm::vec3()>     get,
             std::function<void(glm::vec3)> set,
             std::function<bool()>          enabled = {});

  /// Calls `refresh` with the controls' own each time they are shown again: what else a panel shows of
  /// the value (a row shown for one kind of it alone, a list of what it may be)
  void onRefresh(std::function<void()> refresh) { m_refresh.push_back(std::move(refresh)); }

  void refresh() const;

  /// Which gesture the user's last edit is of: each slider's drag one however long it pauses, a run of one
  /// control's steps (its arrows held, its wheel turned, its keys, a value typed into it) one, each other
  /// edit (a click, a colour picked) one of its own, so a panel can make each one undo step: by a kind
  /// naming it, joined as held() says
  uint64_t gesture() const { return m_gesture; }
  /// Whether the last edit's gesture joins its undo step whenever it comes (a drag, however long it pauses:
  /// doc::History::Merge::Gesture), not only within the history's merge window (a run of steps, which a
  /// pause ends: Merge::Window)
  bool held() const { return m_held; }
  /// Starts another gesture: an edit of a control of the panel's own
  void newGesture() {
    ++m_gesture;
    m_held     = true;
    m_stepping = nullptr;
  }
  /// A step of `control` (an arrow, a wheel's turn, a key, a value typed): the gesture of the steps of it
  /// just before, else another
  void stepped(const QObject* control);

private:
  std::vector<std::function<void()>> m_refresh;  // each control's
  uint64_t                           m_gesture  = 0;
  bool                               m_held     = true;
  const QObject*                     m_stepping = nullptr;  // the control the last edit stepped, if it was a step
};

}  // namespace fv::app
