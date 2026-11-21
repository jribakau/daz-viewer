#include "app/library_cards.hpp"

#include "app/thumbnails.hpp"

#include <QPainter>
#include <QPainterPath>
#include <QTextLayout>

#include <algorithm>

namespace fv::app {

namespace {
// How many lines a card's name may take; past them it is cut short with an ellipsis
constexpr int kNameLines = 2;
// a card's corners' radius, px, and how strongly the selection and the mouse tint it (alpha, of 255)
constexpr qreal kCardRadius   = 6.0;
constexpr int   kSelectedTint = 96;
constexpr int   kHoverTint    = 40;
// the gap between a card's picture and its name, and the tint's inset from the card's edge, px
constexpr int kPictureGap = 4;
constexpr int kTintInset  = 1;

QString textOf(const std::string& utf8) {
  return QString::fromStdString(utf8);
}

// `text` laid out in `width` on at most kNameLines lines, the last cut short with an ellipsis
QStringList nameLines(const QString& text, const QFont& font, int width) {
  const QFontMetrics metrics(font);
  QStringList        lines;
  QTextLayout        layout(text, font);
  layout.beginLayout();
  for(int start = 0; lines.size() < kNameLines;) {
    QTextLine line = layout.createLine();
    if(!line.isValid())
      break;
    line.setLineWidth(width);
    if(lines.size() == kNameLines - 1) {
      lines.append(metrics.elidedText(text.mid(start), Qt::ElideRight, width));
      break;
    }
    lines.append(text.mid(line.textStart(), line.textLength()).trimmed());
    start = line.textStart() + line.textLength();
  }
  layout.endLayout();
  return lines;
}
}  // namespace

CardModel::CardModel(Thumbnails& thumbnails, QObject* parent)
    : QAbstractListModel(parent)
    , m_thumbnails(thumbnails) {}

void CardModel::show(std::shared_ptr<const library::Index> index, bool products, std::vector<uint32_t> rows) {
  beginResetModel();
  m_index    = std::move(index);
  m_products = products;
  m_rows     = std::move(rows);
  endResetModel();
}

int CardModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant CardModel::data(const QModelIndex& index, int role) const {
  if(!m_index || !index.isValid() || index.row() >= int(m_rows.size()))
    return {};
  const uint32_t at = m_rows[size_t(index.row())];
  if(m_products) {
    const library::Product& product = m_index->products[at];
    switch(role) {
      case Qt::DisplayRole:
        return textOf(product.name);
      case SubtitleRole:
        return product.artist.empty() ? QObject::tr("%n file(s)", nullptr, int(product.files.size())) : textOf(product.artist);
      case Qt::ToolTipRole: {
        QString tip = textOf(product.name);
        if(!product.artist.empty())
          tip += QObject::tr("\nby %1").arg(textOf(product.artist));
        if(!product.token.empty())
          tip += QObject::tr("\n%1 %2").arg(textOf(product.store), textOf(product.token));
        tip += QObject::tr("\n%n file(s)", nullptr, int(product.files.size()));
        if(product.manifest.empty())
          tip += QObject::tr("\nNo product's install metadata lists them: the files of a folder");
        return tip;
      }
      case PictureRole:
        if(product.image.empty())
          return QPixmap();
        return m_thumbnails.find(QString::fromStdWString(m_index->onDisk(product.root, product.image).wstring()),
                                 kCardPicture, m_ratio);
      case PlaceholderRole:
        return QObject::tr("No picture");
      default:
        return {};
    }
  }
  const library::File& file = m_index->files[at];
  switch(role) {
    case Qt::DisplayRole:
      return textOf(file.name);
    case SubtitleRole:
    case PlaceholderRole:
      return textOf(std::string(library::kindLabel(file.kind)));
    case Qt::ToolTipRole: {
      QString tip = QObject::tr("%1\n%2").arg(textOf(file.name), textOf(file.path));
      if(file.product != library::kNoProduct)
        tip += QObject::tr("\nin %1").arg(textOf(m_index->products[file.product].name));
      tip += QObject::tr("\n%1").arg(textOf(std::string(library::kindLabel(file.kind))));
      if(!file.type.empty())
        tip += QObject::tr(" (%1)").arg(textOf(file.type));
      return tip;
    }
    case PictureRole:
      if(file.thumbnail.empty())
        return QPixmap();
      return m_thumbnails.find(QString::fromStdWString(m_index->onDisk(file.root, file.thumbnail).wstring()), kCardPicture, m_ratio);
    default:
      return {};
  }
}

QSize CardDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const {
  const int line = option.fontMetrics.lineSpacing();
  return {kCardPicture + 2 * kCardPadding, kCardPadding + kCardPicture + kPictureGap + (kNameLines + 1) * line + kCardPadding};
}

void CardDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  const QRect     card    = option.rect;
  const QPalette& palette = option.palette;
  if(option.state & (QStyle::State_Selected | QStyle::State_MouseOver)) {
    QColor tint = palette.color(QPalette::Highlight);
    tint.setAlpha(option.state & QStyle::State_Selected ? kSelectedTint : kHoverTint);
    QPainterPath shape;
    shape.addRoundedRect(QRectF(card).adjusted(kTintInset, kTintInset, -kTintInset, -kTintInset), kCardRadius, kCardRadius);
    painter->fillPath(shape, tint);
  }

  const QRect picture(card.left() + (card.width() - kCardPicture) / 2, card.top() + kCardPadding, kCardPicture, kCardPicture);
  const QPixmap pixmap = index.data(CardModel::PictureRole).value<QPixmap>();
  QColor        muted  = palette.color(QPalette::PlaceholderText);
  if(!pixmap.isNull()) {
    QRect drawn(QPoint(), pixmap.deviceIndependentSize().toSize());
    drawn.moveCenter(picture.center());
    painter->drawPixmap(drawn, pixmap);
  } else {
    QPainterPath shape;
    shape.addRoundedRect(QRectF(picture), kCardRadius, kCardRadius);
    painter->fillPath(shape, palette.color(QPalette::AlternateBase));
    painter->setPen(muted);
    painter->drawText(picture, Qt::AlignCenter | Qt::TextWordWrap, index.data(CardModel::PlaceholderRole).toString());
  }

  const QFontMetrics& metrics = option.fontMetrics;
  const int           width   = card.width() - 2 * kCardPadding;
  int                 y       = picture.bottom() + 1 + kPictureGap;
  painter->setPen(palette.color(QPalette::Text));  // the selection's tint is light: the text stays as it is
  for(const QString& line : nameLines(index.data(Qt::DisplayRole).toString(), option.font, width)) {
    painter->drawText(QRect(card.left() + kCardPadding, y, width, metrics.lineSpacing()), Qt::AlignHCenter | Qt::AlignTop, line);
    y += metrics.lineSpacing();
  }
  painter->setPen(muted);
  painter->drawText(QRect(card.left() + kCardPadding, y, width, metrics.lineSpacing()), Qt::AlignHCenter | Qt::AlignTop,
                    metrics.elidedText(index.data(CardModel::SubtitleRole).toString(), Qt::ElideRight, width));
  painter->restore();
}

}  // namespace fv::app
