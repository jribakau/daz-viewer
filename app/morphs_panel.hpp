#pragma once

#include "app/morph_list.hpp"

#include <QAbstractScrollArea>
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
class QTabBar;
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
/// back to its rest; its number is double-clicked and typed into. A dragged dial stays under the pointer
/// as the rows about it come and go.
class DialList final : public QAbstractScrollArea {
public:
  /// What the list reads and tells
  struct Hooks {
    std::function<float(uint32_t dial)>                        value;    ///< as its slider shows it
    std::function<float(uint32_t dial)>                        applied;  ///< as its formulas leave it
    std::function<bool(uint32_t dial)>                         starred;
    std::function<void(uint32_t dial, float value, bool done)> set;  ///< `done`: a drag's end, a value typed
    std::function<void(uint32_t dial)>                         star;
    std::function<void(const std::string& section)>            fold;  ///< a pack's heading clicked
    std::function<QString(uint32_t dial)>                      tip;
  };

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
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  bool viewportEvent(QEvent* event) override;

private:
  /// Where a dial row's parts are, in the viewport's pixels
  struct Layout {
    QRect star, label, track, number;
  };
  Layout layoutOf(int row) const;
  int    rowAt(int y) const;
  float  valueAtX(uint32_t dial, int x, const QRect& track) const;
  void   updateScroll();
  /// Types a value into `row`'s number, over it
  void edit(int row);

  Hooks                         m_hooks;
  const std::vector<MorphDial>* m_dials = nullptr;
  std::vector<MorphRow>         m_rows;
  std::optional<uint32_t>       m_drag;         // the dial being dragged
  int                           m_hover  = -1;  // the row under the pointer
  QLineEdit*                    m_editor = nullptr;
};

/// The sidebar's Morphs tab (the old app's MorphPanel): the selected DAZ figure's dials, sorted into a
/// character editor's tabs and their sections (morph_list.hpp), each a slider over its range; a search
/// across them, and what is changed, starred or changed last, across the tabs; Show all for the dials
/// that do nothing by themselves; and its More menu's resets. Dragging a slider reshapes the figure as
/// it goes (session::Session::setDials), the values sent at most a frame apart, a drag one undo step.
/// Its stars and the dials changed last are kept between runs (QSettings, "morphs/").
class MorphsPanel final : public QWidget {
public:
  explicit MorphsPanel(session::Session& session);
  /// Shows the selected figure's dials as the document has them: after an edit, a reshape, a selection
  void refresh();

private:
  /// The selected prop, a DAZ figure's dials taken in again when it is another figure
  void takeFigure();
  /// The rows, the tabs and their counts, as the view and the values now ask
  void showRows();
  /// `value` for `dial`, sent with the others waiting at most kSendIntervalMs from now (now, when `done`)
  void    set(uint32_t dial, float value, bool done);
  void    send();
  void    resetSliders();
  void    resetAll();
  void    setShow(MorphShow show);
  float   valueOf(uint32_t dial) const;
  float   appliedOf(uint32_t dial) const;
  bool    changed(uint32_t dial) const;
  QString tipOf(uint32_t dial) const;

  session::Session&                          m_session;
  uint32_t                                   m_prop = 0;  // the figure shown; 0 for none
  std::shared_ptr<const daz::EditableFigure> m_figure;
  std::vector<MorphDial>                     m_dials;
  std::vector<MorphPlace>                    m_places;
  std::vector<float>                         m_values, m_applied;  // one a dial, as the document has them
  std::map<uint32_t, float>                  m_pending;            // values set and not yet sent, by dial
  QTimer                                     m_sendTimer;
  MorphListOptions                           m_options;
  std::map<MorphTab, std::string>            m_sections;  // the section picked in each tab
  std::vector<MorphTabCount>                 m_tabs;
  QString                                    m_sectionKey;  // what the section box holds now
  QLabel*                                    m_empty      = nullptr;
  QWidget*                                   m_controls   = nullptr;
  QLineEdit*                                 m_search     = nullptr;
  QTabBar*                                   m_tabBar     = nullptr;
  QComboBox*                                 m_section    = nullptr;
  QToolButton*                               m_changed    = nullptr;
  QToolButton*                               m_favourites = nullptr;
  QToolButton*                               m_recent     = nullptr;
  QToolButton*                               m_showAll    = nullptr;
  QToolButton*                               m_more       = nullptr;
  QLabel*                                    m_nothing    = nullptr;  // what an empty list says
  DialList*                                  m_list       = nullptr;
};

}  // namespace fv::app
