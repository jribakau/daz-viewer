#pragma once

#include "app/controls.hpp"

#include <QWidget>

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

class QTreeWidget;
class QTreeWidgetItem;

namespace fv::session {
class Session;
}

namespace fv::app {

/// The sidebar's Scene tab: the document's props, each under the one it stands in, with what kind it
/// is; the one selected (session::Session::selected) shown or hidden and placed in its parent (its
/// position, its turn as degrees about X, Y and Z, and one scale for all three axes). Each change is an
/// undo step, through the session.
class ScenePanel final : public QWidget {
public:
  explicit ScenePanel(session::Session& session, QWidget* parent = nullptr);
  /// Shows the document again: its version, its selection
  void refresh();

private:
  /// What the list shows of a prop: its id, its parent's, its name and its kind
  using Listed = std::tuple<uint32_t, uint32_t, std::string, std::string>;

  /// Lists the props anew, under their parents
  void rebuild();
  /// Each prop's look in the list: drawn, hidden, or drawn but with nothing to draw (not read)
  void restyle();

  session::Session&                    m_session;
  QTreeWidget*                         m_list = nullptr;
  Controls                             m_controls;
  std::vector<Listed>                  m_listed;  // what the list shows, to tell when it must be made again
  std::map<uint32_t, QTreeWidgetItem*> m_items;   // the list's, by prop id
};

}  // namespace fv::app
