#pragma once

#include "app/pose_list.hpp"

#include <QTimer>
#include <QWidget>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class QAction;
class QComboBox;
class QDoubleSpinBox;
class QGridLayout;
class QLabel;
class QLineEdit;
class QSlider;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::daz {
class EditableFigure;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// The sidebar's Pose tab (the old app's PosePanel): a DAZ figure's bones as a tree by group, a search
/// across them and Posed only; the bone picked (in the tree, or by a click on the figure in the view)
/// with a slider for each channel it poses, within its limits; and the tools: a pose preset loaded,
/// the pose mirrored or one side copied to the other, reset to how the figure loaded, the default pose
/// (DAZ's Zero Figure Pose), the eyes on the camera, the pose copied and pasted (as text, onto another
/// figure too), a bone reset. While it shows, a click in the view picks a bone and the gizmo at its
/// joint turns it (session::Session::setPosing): its rings about the joint's own axes or the world's
/// (X), snapped or not (Shift+X), as kept between runs (QSettings, "pose/"). Each edit is an undo
/// step, a slider's drag one; values go to the session at most a frame apart.
class PosePanel final : public QWidget {
public:
  /// The panel of `session`'s document, which it edits through the session
  explicit PosePanel(session::Session& session);
  /// Shows the figure's pose as the document has it: after an edit, a reshape, a selection
  void refresh();
  /// The figure the tab edits (doc::Prop::id), and a pose preset from the Library goes on; 0 for none
  uint32_t figure() const { return m_prop; }
  /// Whether the tab shows: a click in the view picks a bone only then, and the gizmo is drawn
  void setShown(bool shown);

private:
  /// How a value was set, which says how its edit joins the undo step before
  enum class Setting : uint8_t {
    DragStart,  ///< a slider's press: a gesture of its own begins
    Drag,       ///< a step of the drag: one undo step with the rest of it, however long it pauses
    DragEnd,    ///< as the slider is let go: sent at once
    Step,       ///< a key's or the number's arrows' step: steps in quick succession are one undo step
    Typed,      ///< a value typed, or a double-click's reset: an undo step of its own, sent at once
  };
  /// A channel's row of the bone shown: its slider and its number
  struct AxisRow {
    daz::PoseAxis   axis;
    PoseAxisRange   range;
    QLabel*         label  = nullptr;
    QSlider*        slider = nullptr;
    QDoubleSpinBox* number = nullptr;
  };

  /// The figure the tab edits (the selected, else the last, else the only one), and the Editing box's
  void takeFigure();
  /// The tree: listed again when what it lists changed, else its bones' marks (posed, picked) only
  void showTree();
  /// The picked bone's rows, made again when it is another bone
  void showBone();
  /// The values into the rows, and the tools' states
  void showValues();
  /// The pose the document has for the figure, and its bones; none without a figure
  const daz::ShapeValues* values() const;
  const daz::PoseRig*     rig() const;
  /// `value` for `row`'s channel, sent with those waiting at most kSendIntervalMs from now (now for a
  /// drag's end or a value typed)
  void set(size_t row, double value, Setting how);
  /// The values waiting go to the session: one undo step, which those of the same gesture join
  void send();
  /// `changes` to the figure at once as one undo step named `label`, what waits going first
  void apply(const std::vector<daz::PoseValue>& changes, const std::string& label);
  /// Load…: a pose preset chosen from the content library, put on the figure
  void loadPreset();
  /// The gizmo's choices to the session, and kept
  void takeGizmoOptions();

  session::Session&                          m_session;
  uint32_t                                   m_prop       = 0;  // the figure shown; 0 for none
  uint32_t                                   m_lastFigure = 0;  // the figure selected last
  std::shared_ptr<const daz::EditableFigure> m_figure;
  std::optional<uint32_t>                    m_bone;  // the bone whose rows show
  std::vector<AxisRow>                       m_rows;
  std::map<size_t, float>                    m_pending;  // values set and not yet sent, by row
  bool                                       m_pendingKeys = false;
  uint64_t                                   m_gesture     = 0;
  QTimer                                     m_sendTimer;
  // what the tree lists, listed again only when it changes
  std::shared_ptr<const daz::EditableFigure> m_listedFigure;
  std::vector<PoseListGroup>                 m_listed;
  bool                                       m_narrowed = false;
  std::optional<uint32_t>                    m_shownBone;  // the bone the tree last brought into view
  std::vector<uint32_t>                      m_targets;    // the Editing box's figures, by prop id

  QWidget*        m_targetRow = nullptr;
  QComboBox*      m_target    = nullptr;
  QLabel*         m_empty     = nullptr;
  QWidget*        m_controls  = nullptr;
  QLineEdit*      m_search    = nullptr;
  QToolButton*    m_onlyPosed = nullptr;
  QToolButton*    m_load      = nullptr;
  QToolButton*    m_mirror    = nullptr;
  QToolButton*    m_reset     = nullptr;
  QToolButton*    m_default   = nullptr;
  QToolButton*    m_eyes      = nullptr;
  QToolButton*    m_copy      = nullptr;
  QToolButton*    m_paste     = nullptr;
  QAction*        m_world     = nullptr;  // X
  QAction*        m_snap      = nullptr;  // Shift+X
  QDoubleSpinBox* m_turnStep  = nullptr;
  QDoubleSpinBox* m_moveStep  = nullptr;
  QTreeWidget*    m_tree      = nullptr;
  QWidget*        m_boneBox   = nullptr;
  QLabel*         m_boneTitle = nullptr;
  QToolButton*    m_resetBone = nullptr;
  QGridLayout*    m_axes      = nullptr;
};

}  // namespace fv::app
