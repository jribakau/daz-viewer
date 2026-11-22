#pragma once

#include "app/morph_list.hpp"

#include <QAbstractScrollArea>
#include <QTabBar>
#include <QTimer>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;

namespace fv::daz {
class EditableFigure;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// A list of a figure's dials as rows of sliders (MorphRow's), painted only where they show: a figure
/// has thousands. A row's star stars it; its slider is dragged, or clicked to a value, and double-clicked
/// back to its rest; its number is clicked and typed into. It takes the focus: Tab goes from dial to
/// dial, the arrow keys step the one with the focus a hundredth (Shift: a tenth), Page Up and Page Down
/// a tenth of its range, Home and End to its ends, Enter types into its number. A dragged dial stays
/// under the pointer as the rows about it come and go.
class DialList final : public QAbstractScrollArea {
public:
  /// How a value was set, which says how its edit joins the undo step before
  enum class Setting : uint8_t {
    DragStart,  ///< a drag's press: a gesture of its own begins
    Drag,       ///< a step of the drag: one undo step with the rest of it, however long it pauses
    DragEnd,    ///< its last step, as the pointer is let go: sent at once
    Step,       ///< a key's step: steps in quick succession are one undo step
    Typed,      ///< a value typed, or a double-click's reset: an undo step of its own, sent at once
  };

  /// What the list reads and tells
  struct Hooks {
    std::function<float(uint32_t dial)>                          value;    ///< as its slider shows it
    std::function<float(uint32_t dial)>                          applied;  ///< as its formulas leave it
    std::function<bool(uint32_t dial)>                           starred;  ///< it is a favourite
    std::function<void(uint32_t dial, float value, Setting how)> set;      ///< a value given it
    std::function<void(uint32_t dial)>                           star;     ///< its star clicked: starred, or not
    std::function<void(const std::string& section)>              fold;     ///< a pack's heading clicked
    std::function<QString(uint32_t dial)>                        tip;      ///< its row's tooltip
  };

  /// An empty list, reading and telling through `hooks`
  explicit DialList(Hooks hooks);
  /// The rows of `dials` to show
  void setRows(const std::vector<MorphDial>* dials, std::vector<MorphRow> rows);
  /// Back to the top (another view asked for)
  void toTop();
  /// The dial being dragged; none
  std::optional<uint32_t> dragging() const { return m_drag; }

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void scrollContentsBy(int dx, int dy) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  bool focusNextPrevChild(bool next) override;
  void leaveEvent(QEvent* event) override;
  bool viewportEvent(QEvent* event) override;

private:
  /// Where a dial row's parts are, in the viewport's pixels
  struct Layout {
    QRect star, label, track, number;
  };
  /// Where row `row`'s parts are, as the list is scrolled now
  Layout layoutOf(int row) const;
  /// The row at `y`, in the viewport's pixels; -1 for none
  int rowAt(int y) const;
  /// The row of `dial`; -1 when it isn't listed
  int rowOf(uint32_t dial) const;
  /// The value of `dial` the slider's track `track` gives at `x`, to the number's places
  float valueAtX(uint32_t dial, int x, const QRect& track) const;
  /// The scroll bar's range for the rows and the view's height
  void updateScroll();
  /// Types a value into `row`'s number, over it
  void edit(int row);
  /// `dial` stepped by `steps` of a hundredth from what it shows, within its range
  void step(uint32_t dial, float steps);
  /// The dial `row` (or the next one after it, going `forward`) has the keys; scrolled into view
  void focusRow(int row, bool forward);
  /// Shows `text` under `dial`'s number for a moment ("Limited to 0.00–1.00")
  void flash(uint32_t dial, const QString& text);

  Hooks                         m_hooks;
  const std::vector<MorphDial>* m_dials = nullptr;
  std::vector<MorphRow>         m_rows;
  std::optional<uint32_t>       m_drag;         // the dial being dragged
  std::optional<uint32_t>       m_current;      // the dial the keys step, while the list has the focus
  int                           m_hover  = -1;  // the row under the pointer
  QLineEdit*                    m_editor = nullptr;
};

/// The Morphs tab's tab bar: a tab for each part of a character, none of them shown as the one open
/// while the list looks across every tab (a search, Changed, Favourites, Recent)
class MorphTabBar final : public QTabBar {
public:
  /// Whether no tab is shown as the one open
  void setNoneOpen(bool none);

protected:
  void initStyleOption(QStyleOptionTab* option, int tabIndex) const override;

private:
  bool m_noneOpen = false;
};

/// The sidebar's Morphs tab (the old app's MorphPanel): a DAZ figure's dials, sorted into a character
/// editor's tabs and their sections (morph_list.hpp), each a slider over its range; a search across
/// them, and what is changed, starred or changed last, across the tabs; Show all for the dials that do
/// nothing by themselves; and its More menu's resets. It edits the figure selected, else the one last
/// selected, else the only one (morphTarget); with several, it says which it edits and picks another.
/// Dragging a slider reshapes the figure as it goes (session::Session::setDials), the values sent at
/// most a frame apart, a drag one undo step. Its stars and the dials changed last are kept between
/// runs (QSettings, "morphs/").
class MorphsPanel final : public QWidget {
public:
  /// The panel of `session`'s document, which it edits through the session
  explicit MorphsPanel(session::Session& session);
  /// Shows the figure's dials as the document has them: after an edit, a reshape, a selection
  void refresh();
  /// The figure the tab edits (doc::Prop::id), and a shape preset from the Library goes on; 0 for none
  uint32_t figure() const { return m_prop; }

private:
  /// The figure the tab edits (morphTarget), a DAZ figure's dials taken in again when it is another;
  /// the Editing box's figures
  void takeFigure();
  /// The rows, the tabs and their counts, as the view and the values now ask; nothing is listed again
  /// when none of that changed (a drag's values but for what crosses its rest)
  void showRows();
  /// `value` for `dial`, sent with the others waiting at most kSendIntervalMs from now (now, for a
  /// drag's end or a value typed)
  void set(uint32_t dial, float value, DialList::Setting how);
  /// The values waiting go to the session: one undo step, which those of the same gesture join
  void send();
  /// The general body sliders back to 0 (More › Reset these sliders)
  void resetSliders();
  /// Every dial back to its default (More › Reset all dials)
  void resetAll();
  /// The list shows `show` (Favourites, Recent) across the tabs, or a tab
  void setShow(MorphShow show);
  /// `dial` as its slider shows it: the value waiting to be sent, else the document's
  float valueOf(uint32_t dial) const;
  /// `dial` as its formulas leave it, as far as the shape drawn tells: its value where it changed since
  float appliedOf(uint32_t dial) const;
  /// Whether `dial` is off its rest, or applied away from it through what drives it
  bool changed(uint32_t dial) const;
  /// Its row's tooltip: its label and name, where it is applied, what it does, what the clicks do
  QString tipOf(uint32_t dial) const;

  session::Session&                          m_session;
  uint32_t                                   m_prop       = 0;  // the figure shown; 0 for none
  uint32_t                                   m_lastFigure = 0;  // the figure selected last, which the tab stays on
  std::shared_ptr<const daz::EditableFigure> m_figure;
  std::vector<MorphDial>                     m_dials;
  std::vector<MorphPlace>                    m_places;
  std::vector<float>                         m_values, m_applied;  // one a dial, as the document has them
  std::map<uint32_t, float>                  m_pending;            // values set and not yet sent, by dial
  // how the values waiting join the undo step before: a gesture's (a drag's, by its number), or a run
  // of key steps
  bool                            m_pendingKeys = false;
  uint64_t                        m_gesture     = 0;
  QTimer                          m_sendTimer;
  MorphListOptions                m_options;
  std::map<MorphTab, std::string> m_sections;  // the section picked in each tab
  std::vector<MorphTabCount>      m_tabs;
  QString                         m_sectionKey;  // what the section box holds now
  // what the rows shown were listed from: listed again only when one of them changes
  struct Shown {
    uint32_t                                   prop = 0;
    std::shared_ptr<const daz::EditableFigure> figure;
    MorphListOptions                           options;
    std::vector<uint8_t>                       changed;  // one a dial
    bool                                       operator==(const Shown&) const = default;
  };
  std::optional<Shown>  m_shown;
  std::vector<uint32_t> m_targets;               // the Editing box's figures, by prop id
  QWidget*              m_targetRow  = nullptr;  // "Editing [figure]", with more than one figure
  QComboBox*            m_target     = nullptr;
  QLabel*               m_empty      = nullptr;
  QWidget*              m_controls   = nullptr;
  QLineEdit*            m_search     = nullptr;
  MorphTabBar*          m_tabBar     = nullptr;
  QComboBox*            m_section    = nullptr;
  QToolButton*          m_changed    = nullptr;
  QToolButton*          m_favourites = nullptr;
  QToolButton*          m_recent     = nullptr;
  QToolButton*          m_showAll    = nullptr;
  QToolButton*          m_more       = nullptr;
  QLabel*               m_nothing    = nullptr;  // what an empty list says
  DialList*             m_list       = nullptr;
};

}  // namespace fv::app
