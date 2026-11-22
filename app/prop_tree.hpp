#pragma once

#include <QTreeWidget>

#include <cstdint>
#include <functional>
#include <vector>

namespace fv::app {

/// The Scene tab's list of props (the old app's PropList): a row a prop, each under the prop it stands
/// in, several chosen at once (Ctrl, Shift). A row dragged onto another puts its props in that one, onto
/// the list's empty space in the world; a name is renamed in place (a double click, F2) and its box shows
/// or hides it. What a row holds is its prop's id (kIdRole); what changes is told, and the list made
/// again from the document, never moved here.
class PropTree final : public QTreeWidget {
public:
  /// The data role a row's prop id is at, in its first column
  static constexpr int kIdRole = Qt::UserRole;

  explicit PropTree(QWidget* parent = nullptr);

  /// What to call when rows are dropped: the props dragged, and the prop dropped onto (0: the world)
  void setDropped(std::function<void(std::vector<uint32_t>, uint32_t)> dropped) { m_dropped = std::move(dropped); }
  /// Whether props `dragged` may go into `onto` (0: the world): not into one of them or what stands in one
  void setCanDrop(std::function<bool(const std::vector<uint32_t>&, uint32_t)> canDrop) {
    m_canDrop = std::move(canDrop);
  }
  /// The props of the rows chosen, the current row's first
  std::vector<uint32_t> chosenIds() const;
  /// The prop of `item`; 0 for none
  static uint32_t idOf(const QTreeWidgetItem* item);

protected:
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dropEvent(QDropEvent* event) override;

private:
  /// The prop a drop at `at` (the viewport's pixels) goes into: the row's under it, 0 for none
  uint32_t ontoAt(const QPoint& at) const;

  std::function<void(std::vector<uint32_t>, uint32_t)>        m_dropped;
  std::function<bool(const std::vector<uint32_t>&, uint32_t)> m_canDrop;
};

}  // namespace fv::app
