#include "app/thumbnails.hpp"

#include "engine/core/parallel.hpp"

#include <QImageReader>

#include <algorithm>
#include <climits>
#include <cmath>
#include <iterator>
#include <utility>

namespace fv::app {

namespace {
// How many pictures are decoded side by side, and how many a batch takes: a few threads, so a fast
// scroll fills its cards in a frame or two without taking the cores a game or the renderer is using
constexpr size_t kDecodeThreads = 4;
constexpr size_t kBatch         = 16;
// How many pictures may wait to be decoded: a few screens of cards. Past it the oldest asked for are
// dropped: they scrolled by, and a card asks again when it is drawn again.
constexpr size_t kMostWanted = 256;
// How much memory the pictures made may hold, KiB: about a thousand cards' at 1.5x. Past it the least
// lately drawn are let go, and decoded again if they are drawn again.
constexpr qsizetype kKeptKiB = 64 * 1024;
constexpr qsizetype kKiB     = 1024;

// The picture in `file` fitted into `pixels`: a JPEG scaled as it is decoded (a product's promo picture
// is often 1000 pixels and more on a side), any other decoded and then scaled
QImage decode(const QString& file, QSize pixels) {
  QImageReader reader(file);
  reader.setAutoTransform(true);
  const QSize full = reader.size();
  if(full.isValid() && reader.supportsOption(QImageIOHandler::ScaledSize)
     && (full.width() > pixels.width() || full.height() > pixels.height()))
    reader.setScaledSize(full.scaled(pixels, Qt::KeepAspectRatio));
  QImage image = reader.read();
  if(image.isNull())
    return {};
  if(image.width() > pixels.width() || image.height() > pixels.height())
    image = image.scaled(pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}
}  // namespace

Thumbnails::Thumbnails(QObject* parent)
    : QObject(parent)
    , m_kept(kKeptKiB) {
  // decoding yields to the frames and the UI, as the session's loader does
  m_decoder.post([] { core::lowerThisThreadsPriority(); });
}

Thumbnails::~Thumbnails() {
  m_stopping = true;
  m_decoder.stop();  // after the batch it is decoding; what it hands back is dropped with this object
}

QPixmap Thumbnails::find(const QString& file, int size, qreal ratio) {
  const QString key = QStringLiteral("%1|%2|%3").arg(size).arg(ratio).arg(file);
  if(const QPixmap* kept = m_kept.object(key))
    return *kept;
  if(m_pending.contains(key) || m_unreadable.contains(key))
    return {};
  m_pending.insert(key);
  const int pixels = int(std::lround(size * ratio));
  bool      start  = false;
  {
    std::lock_guard lock(m_mutex);
    m_wanted.push_back({.key = key, .file = file, .pixels = QSize(pixels, pixels), .ratio = ratio});
    if(m_wanted.size() > kMostWanted) {
      const auto dropped = m_wanted.begin() + std::ptrdiff_t(m_wanted.size() - kMostWanted);
      for(auto wanted = m_wanted.begin(); wanted != dropped; ++wanted)
        m_pending.remove(wanted->key);
      m_wanted.erase(m_wanted.begin(), dropped);
    }
    start = !std::exchange(m_draining, true);
  }
  if(start)
    m_decoder.post([this] { drain(); });
  return {};
}

void Thumbnails::drain() {
  for(;;) {
    std::vector<Wanted> batch;
    {
      std::lock_guard lock(m_mutex);
      if(m_wanted.empty() || m_stopping) {
        m_draining = false;
        return;
      }
      const size_t taken = std::min(m_wanted.size(), kBatch);
      std::move(m_wanted.end() - std::ptrdiff_t(taken), m_wanted.end(), std::back_inserter(batch));  // the latest
      m_wanted.resize(m_wanted.size() - taken);
    }
    std::vector<Made> made(batch.size());
    core::parallelFor(batch.size(), kDecodeThreads, [&](size_t i) {
      made[i] = {.key = batch[i].key, .image = decode(batch[i].file, batch[i].pixels), .ratio = batch[i].ratio};
    });
    QMetaObject::invokeMethod(this, [this, made = std::move(made)]() mutable { take(std::move(made)); }, Qt::QueuedConnection);
  }
}

void Thumbnails::take(std::vector<Made> made) {
  for(Made& picture : made) {
    m_pending.remove(picture.key);
    if(picture.image.isNull()) {
      m_unreadable.insert(picture.key);
      continue;
    }
    auto* pixmap = new QPixmap(QPixmap::fromImage(std::move(picture.image)));
    pixmap->setDevicePixelRatio(picture.ratio);
    const qsizetype cost =
        std::max<qsizetype>(qsizetype(pixmap->width()) * pixmap->height() * pixmap->depth() / CHAR_BIT / kKiB, 1);
    m_kept.insert(picture.key, pixmap, cost);
  }
  emit ready();
}

}  // namespace fv::app
