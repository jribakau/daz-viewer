#pragma once

#include "app/pose_bones.hpp"
#include "app/pose_list.hpp"

#include <QTimer>
#include <QWidget>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QAction;
class QComboBox;
class QDoubleSpinBox;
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

/// The sidebar's Pose tab (the old app's PosePanel): a DAZ figure's bones by group, a search across them
/// and Posed only, each listed bone's sliders within its limits (PoseBoneList), and the tools: a pose
/// preset loaded, the pose mirrored or one side copied to the other, reset to how the figure loaded, the
/// default pose (DAZ's Zero Figure Pose), the eyes on the camera, the pose copied and pasted (as text,
/// onto another figure too), a bone reset. A bone's name picks it; while the tab shows, a click in the
/// view picks one too, and the gizmo at its joint turns it (session::Session::setPosing): its rings about
/// the joint's own axes or the world's (X), snapped or not (Shift+X), as kept between runs (QSettings,
/// "pose/"). Each edit is an undo step, a slider's drag one; values go to the session at most a frame
/// apart. Hidden, it only follows which figure it edits, and reads the rest once it shows.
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
  /// A value set and not yet sent: of a channel (its place in its bone's PoseBone::axes)
  struct Waiting {
    uint32_t bone  = 0;
    size_t   axis  = 0;
    float    value = 0.0f;
  };

  /// The figure the tab edits (the selected, else the last, else the only one), and the Editing box's
  void takeFigure();
  /// The pose as the document has it now, read again when it changed (m_reading)
  void readPose();
  /// The list: listed again when what it lists changed, but not under a slider held
  void showList();
  /// The values into the list, and the tools' states
  void showValues();
  /// The pose the document has for the figure, and its bones; none without a figure
  const daz::ShapeValues* values() const;
  const daz::PoseRig*     rig() const;
  /// Whether `bone` and `axis` name a channel of the figure's
  bool isChannel(uint32_t bone, size_t axis) const;
  /// `axis` of `bone` as its slider shows it: the value waiting to be sent, else the document's
  float valueOf(uint32_t bone, size_t axis) const;
  /// `value` for a channel, sent at most kSendIntervalMs from now (now for a value typed), after what
  /// waits of another channel or another gesture
  void set(uint32_t bone, size_t axis, double value, PoseSetting how);
  /// A slider's handle taken: a gesture of its own begins, sending nothing until it moves
  void press(uint32_t bone, size_t axis);
  /// The slider let go: what its drag left waiting goes now
  void release(uint32_t bone, size_t axis);
  /// What waits goes to the session now: one undo step, which those of the same gesture join
  void flush();
  /// The value waiting goes to the session: one undo step, which those of the same gesture join
  void send();
  /// `changes` to the figure at once as one undo step named `label`, what waits going first
  void apply(const std::vector<daz::PoseValue>& changes, const std::string& label);
  /// Mirror's choices: the pose's sides swapped, or one side posed as the other
  enum class Mirroring : uint8_t { Swap, RightAsLeft, LeftAsRight };
  void mirror(Mirroring how);
  /// Load…: a pose preset chosen from a content library, put on the figure
  void loadPreset();
  /// The gizmo's choices to the session, and kept
  void takeGizmoOptions();

  session::Session&                          m_session;
  uint32_t                                   m_prop       = 0;  // the figure shown; 0 for none
  uint32_t                                   m_lastFigure = 0;  // the figure selected last
  std::shared_ptr<const daz::EditableFigure> m_figure;
  bool                                       m_shown = false;  // the tab shows: what it shows is read
  // the pose as last read, and of which values and figure (each version's values are their own); what
  // the tools can do then
  std::shared_ptr<const daz::ShapeValues>    m_readValues;
  std::shared_ptr<const daz::EditableFigure> m_readFigure;
  std::optional<daz::PoseReading>            m_reading;
  bool                                       m_canStraighten = false;
  bool                                       m_hasEyes       = false;
  std::optional<bool>                        m_canPaste;  // the clipboard holds a pose; none until it is read again
  // the value set and not yet sent, and how it joins the step before: a gesture's (a drag's, by its
  // number), or a run of key steps
  std::optional<Waiting> m_pending;
  bool                   m_pendingKeys = false;
  uint64_t               m_gesture     = 0;
  QTimer                 m_sendTimer;
  // what the list lists, listed again only when it changes
  std::shared_ptr<const daz::EditableFigure> m_listedFigure;
  std::vector<PoseListGroup>                 m_listed;
  bool                                       m_narrowed = false;
  std::vector<uint32_t>                      m_targets;  // the Editing box's figures, by prop id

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
  PoseBoneList*   m_list      = nullptr;
};

}  // namespace fv::app
