#pragma once

#include "app/controls.hpp"

#include <QWidget>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPushButton;
class QTreeWidgetItem;

namespace fv::session {
class Session;
}

namespace fv::app {

class PropTree;
class Section;

/// The sidebar's Scene tab (the old app's PropList, PropInspector and SelectionInspector): the
/// document's props, each under the one it stands in, found by kind or name, chosen one or several at a
/// time; added (a model file, the Library, a group, a camera from the view, a light), copied, removed,
/// grouped, renamed, shown or hidden, and put in one another by dragging. The prop selected
/// (session::Session::selected) is placed in what it stands in (position, turn, scale), aimed, treated as
/// another kind of DAZ prop; a camera locked or looked through, a light's light edited; a model's counts
/// shown. Several chosen are grouped, shown, hidden, copied, removed or put in one prop together. Each
/// change is an undo step, through the session.
class ScenePanel final : public QWidget {
public:
  /// @param showLibrary shows the Library, where figures, props and sets are added from
  explicit ScenePanel(session::Session& session, std::function<void()> showLibrary, QWidget* parent = nullptr);
  /// Shows the document again: its version, its selection
  void refresh();
  /// Adds what is done to the props chosen to `menu` (the Edit menu): duplicate, group, ungroup, rename,
  /// hide or show, remove, and choosing every prop (Ctrl+A, from anywhere), each with its key
  void addToEditMenu(QMenu* menu);
  /// Fills `menu` with what can be added to the scene (the Add button's, the old app's)
  void fillAddMenu(QMenu* menu);
  /// The props chosen in the list, the one selected first; else the one selected
  std::vector<uint32_t> chosen() const;

private:
  /// What the list shows of a prop: its id, its parent's, its name, its kind as listed
  using Listed = std::tuple<uint32_t, uint32_t, std::string, QString>;

  /// Lists the props anew, under their parents, or those the filter finds alone
  void rebuild();
  /// Each prop's look in the list: drawn, hidden, or drawn but with nothing to draw (not read)
  void restyle();
  /// The kinds the filter offers, with how many of each
  void refillKinds();
  /// The inspector of the prop selected, or of the props chosen
  void refreshInspector();
  /// A row's name or box changed in the list: a rename, or shown or hidden
  void rowEdited(QTreeWidgetItem* item, int column);
  /// The list's menu at `at` (the list's pixels)
  void showRowMenu(const QPoint& at);
  /// Adds the model files chosen in a dialog, several at once: a glTF (.gltf, .glb), a DAZ file of the
  /// content library (.duf, .dsf) as the Library adds one
  void addModelFile();
  /// Chooses every prop in the list (the old app's Select every prop)
  void chooseAll();
  /// Chooses prop `id` alone in the list
  void chooseOnly(uint32_t id);
  /// Starts renaming the row of the prop selected
  void startRename();
  /// Removes the props chosen
  void removeChosen();
  /// Shows them all, or hides them all when all are shown
  void toggleChosenShown();
  /// Draws the props chosen alone (and what stands in them), or everything again when some are
  void toggleIsolated();

  session::Session&                    m_session;
  std::function<void()>                m_showLibrary;
  PropTree*                            m_list   = nullptr;
  QComboBox*                           m_kinds  = nullptr;  // the filter's kinds
  QLineEdit*                           m_search = nullptr;
  QLabel*                              m_empty  = nullptr;  // what the list says with nothing in it
  Controls                             m_controls;
  std::vector<Listed>                  m_listed;  // what the list shows, to tell when it must be made again
  std::map<uint32_t, QTreeWidgetItem*> m_items;   // the list's, by prop id
  bool                                 m_rebuilding = false;
  // the inspector of one prop
  QWidget*     m_one     = nullptr;
  QLabel*      m_title   = nullptr;
  QPushButton* m_frame   = nullptr;
  QPushButton* m_look    = nullptr;
  QComboBox*   m_parent  = nullptr;  // what it stands in
  QComboBox*   m_aim     = nullptr;  // what a camera or a light is turned to
  Section*     m_camera  = nullptr;
  Section*     m_light   = nullptr;
  Section*     m_model   = nullptr;
  QLabel*      m_stats   = nullptr;
  bool         m_uniform = true;  // one scale for all three axes
  // and of several
  Section*     m_several   = nullptr;
  QLabel*      m_summary   = nullptr;
  QComboBox*   m_allParent = nullptr;
  QPushButton* m_allShown  = nullptr;
  QListWidget* m_members   = nullptr;  // each of them, a click choosing it alone
};

}  // namespace fv::app
