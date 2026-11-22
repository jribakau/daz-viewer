#include "app/prop_tree.hpp"

#include <QDragMoveEvent>
#include <QDropEvent>

#include <algorithm>

namespace fv::app {

PropTree::PropTree(QWidget* parent)
    : QTreeWidget(parent) {
  setSelectionMode(QAbstractItemView::ExtendedSelection);
  setDragEnabled(true);
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::InternalMove);
  setDefaultDropAction(Qt::MoveAction);
  setDropIndicatorShown(true);
  setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
}

uint32_t PropTree::idOf(const QTreeWidgetItem* item) {
  return item ? item->data(0, kIdRole).toUInt() : 0;
}

std::vector<uint32_t> PropTree::chosenIds() const {
  std::vector<uint32_t> ids;
  if(const QTreeWidgetItem* current = currentItem(); current && current->isSelected())
    ids.push_back(idOf(current));
  for(const QTreeWidgetItem* item : selectedItems())
    if(const uint32_t id = idOf(item); id != 0 && !std::ranges::contains(ids, id))
      ids.push_back(id);
  return ids;
}

uint32_t PropTree::ontoAt(const QPoint& at) const {
  return idOf(itemAt(at));
}

void PropTree::dragEnterEvent(QDragEnterEvent* event) {
  if(event->source() == this)
    event->acceptProposedAction();
  else
    event->ignore();
}

void PropTree::dragMoveEvent(QDragMoveEvent* event) {
  // anywhere on a row puts what is dragged in it; off the rows, in the world
  const uint32_t onto = ontoAt(event->position().toPoint());
  if(event->source() == this && (!m_canDrop || m_canDrop(chosenIds(), onto))) {
    event->setDropAction(Qt::MoveAction);
    event->accept();
  } else
    event->ignore();
}

void PropTree::dropEvent(QDropEvent* event) {
  const uint32_t              onto    = ontoAt(event->position().toPoint());
  const std::vector<uint32_t> dragged = chosenIds();
  // the document moves them, and the list is made again from it: nothing moves here
  event->setDropAction(Qt::IgnoreAction);
  event->accept();
  if(event->source() == this && m_dropped && (!m_canDrop || m_canDrop(dragged, onto)))
    m_dropped(dragged, onto);
}

}  // namespace fv::app
