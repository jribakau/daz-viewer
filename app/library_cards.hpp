#pragma once

#include "engine/library/index.hpp"

#include <QAbstractListModel>
#include <QStyledItemDelegate>

#include <memory>
#include <vector>

namespace fv::app {

class Thumbnails;

/// Cards' measures, in logical pixels: a card's picture is a square this wide, and the gap about it
constexpr int kCardPicture = 112;
constexpr int kCardPadding = 6;

/// The Library's cards: products or files of an index, as a list a view lays out as a grid. A card's
/// picture comes from Thumbnails, asked for as the card is drawn.
class CardModel final : public QAbstractListModel {
public:
  /// What a card shows beside its name (Qt::DisplayRole) and its tooltip
  enum Role {
    SubtitleRole = Qt::UserRole + 1,  ///< a product's artist or its count of files; a file's kind
    PictureRole,                      ///< its picture (QPixmap), null until it is decoded
    PlaceholderRole,                  ///< what its card shows while it has no picture: its kind
  };

  CardModel(Thumbnails& thumbnails, QObject* parent = nullptr);

  /// Shows `rows`: `index`'s products (`products`) or its files, by their indexes there
  void show(std::shared_ptr<const library::Index> index, bool products, std::vector<uint32_t> rows);
  /// The pictures' scale: device pixels to a logical one
  void setPixelRatio(qreal ratio) { m_ratio = ratio; }

  bool products() const { return m_products; }
  /// The product or file a row shows, by its index in the index
  uint32_t              at(int row) const { return m_rows.at(size_t(row)); }
  const library::Index* index() const { return m_index.get(); }

  int      rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;

private:
  Thumbnails&                           m_thumbnails;
  std::shared_ptr<const library::Index> m_index;
  std::vector<uint32_t>                 m_rows;
  bool                                  m_products = true;
  qreal                                 m_ratio    = 1.0;
};

/// Draws a card: its picture above its name (two lines at most) and its subtitle, highlighted when
/// selected or under the mouse
class CardDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
  void  paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

}  // namespace fv::app
