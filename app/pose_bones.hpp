#pragma once

#include "app/pose_list.hpp"

#include <QScrollArea>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

class QDoubleSpinBox;
class QGridLayout;
class QLabel;
class QSlider;
class QToolButton;
class QVBoxLayout;

namespace fv::app {

/// How a channel's value was set in the Pose tab's list, which says how its edit joins the undo step before
enum class PoseSetting : uint8_t {
  Drag,   ///< a step of a slider's drag: one undo step with the rest of it, however long it pauses
  Step,   ///< a key's, a page click's or the number's step: steps in quick succession are one undo step
  Typed,  ///< a value typed, or a double-click's reset: an undo step of its own, sent at once
};

/// The Pose tab's bones (the old app's PosePanel list): each group a heading that opens and folds, and
/// under an open one each of its bones, its name (a click picks it for the gizmo; a posed one bold in the
/// accent's colour, the one picked pressed), its reset, and a slider and a number for each channel it
/// poses, within its limits. A group's rows are made as it opens and let go as it folds, so a figure of
/// hundreds of channels makes only what shows. What the user opens or folds stays so while the app runs
/// (a search's opening every group isn't kept); the bone picked opens its group and is scrolled to. The
/// wheel scrolls the list: a slider or a number takes it only once it has the focus.
class PoseBoneList final : public QScrollArea {
public:
  /// What the list reads and tells
  struct Hooks {
    std::function<float(uint32_t bone, size_t axis)> value;  ///< as its slider shows it
    std::function<bool(uint32_t bone)>               posed;  ///< off its files' pose
    std::function<void(uint32_t bone)>               pick;   ///< its name clicked
    std::function<void(uint32_t bone)>               reset;  ///< its reset clicked
    std::function<void(uint32_t bone, size_t axis)>  press;  ///< a slider's handle taken: a drag begins
    std::function<void(uint32_t bone, size_t axis, double value, PoseSetting how)> set;  ///< a value given a channel
    std::function<void(uint32_t bone, size_t axis)> release;  ///< a slider let go: its drag ends
  };

  /// An empty list, reading and telling through `hooks`
  explicit PoseBoneList(Hooks hooks);
  /// Lists `listed` of `rig` (its bones by their place in it): made again where it changed, all of it for
  /// another rig; `narrowed` by a search or Posed only, when every group is open until the user folds one
  void setList(std::shared_ptr<const daz::PoseRig> rig, const std::vector<PoseListGroup>& listed, bool narrowed);
  /// The values into the sliders and numbers shown (but the slider held, and the number typed into),
  /// and the bones' marks: posed, and `picked` (its group opened and scrolled to when it is newly picked)
  void showValues(std::optional<uint32_t> picked);
  /// Whether a slider's handle is held: what lists it isn't made again under the pointer
  bool held() const { return m_held; }
  /// How many channels' rows are made
  size_t rowCount() const;

private:
  /// A channel's row: its slider and its number
  struct AxisRow {
    size_t          axis = 0;  ///< its place in its bone's PoseBone::axes
    PoseAxisRange   range;
    QLabel*         label  = nullptr;
    QSlider*        slider = nullptr;
    QDoubleSpinBox* number = nullptr;
  };
  /// A bone listed in an open group: its name, its reset and its rows
  struct Block {
    QToolButton*         name  = nullptr;
    QToolButton*         reset = nullptr;
    std::vector<AxisRow> rows;
  };
  /// A group: its heading and, open, its bones' rows
  struct Section {
    QWidget*              box    = nullptr;
    QToolButton*          header = nullptr;
    QWidget*              body   = nullptr;  // none while folded
    std::vector<uint32_t> bones;             // the bones it lists
    std::vector<uint32_t> made;              // those whose rows are made
    uint64_t              generation = 0;    // made again this many times: a row's signals of one let go are dropped
  };

  /// Whether group `group` is open: as the user left it, else at first (poseGroupOpenAtFirst)
  bool isOpen(size_t group) const;
  /// Group `group`'s rows made, or let go, as it is open and lists its bones
  void showSection(size_t group);
  /// `section`'s rows let go
  void dropRows(Section& section);
  /// Bone `bone`'s rows into `grid` from row `row` on, of section `group`
  /// @return the row after them
  int addBlock(QGridLayout* grid, int row, size_t group, uint32_t bone);
  /// Scrolls `bone`'s rows into view, once the list is laid out
  void scrollTo(uint32_t bone);

  Hooks                                             m_hooks;
  std::shared_ptr<const daz::PoseRig>               m_rig;
  bool                                              m_narrowed = false;
  bool                                              m_held     = false;
  std::array<Section, daz::kPoseGroups>             m_sections;
  std::array<std::optional<bool>, daz::kPoseGroups> m_open;            // what the user left each group as
  std::map<uint32_t, Block>                         m_blocks;          // the bones whose rows are made
  std::optional<uint32_t>                           m_picked;          // as last shown
  int                                               m_labelWidth = 0;  // the rig's widest channel label, px
  QVBoxLayout*                                      m_column     = nullptr;
};

}  // namespace fv::app
