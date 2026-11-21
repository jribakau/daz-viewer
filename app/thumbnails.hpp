#pragma once

#include "engine/core/worker.hpp"

#include <QCache>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QSize>
#include <QString>

#include <atomic>
#include <mutex>
#include <vector>

namespace fv::app {

/// The content library's pictures made small for the Library's cards, decoded off the UI thread as
/// they are asked for (a card asks as it is drawn, so only what scrolls into view is decoded): the
/// latest asked first, and only so many waiting, the oldest dropped (a card scrolled past asks again
/// if it comes back). What is made is kept in memory, the least lately used let go past a budget.
class Thumbnails final : public QObject {
  Q_OBJECT

public:
  explicit Thumbnails(QObject* parent = nullptr);
  ~Thumbnails() override;

  /// The picture in `file` fitted into a square of `size` logical pixels, made for `ratio` device
  /// pixels to each; null until it is made, which this asks for, and for a file that can't be read
  QPixmap find(const QString& file, int size, qreal ratio);

signals:
  /// Pictures asked for are made: find() has them now
  void ready();

private:
  // a picture asked for, and as it was made: its key in m_kept, the file, and its size in device pixels
  struct Wanted {
    QString key;
    QString file;
    QSize   pixels;
    qreal   ratio = 1.0;
  };
  struct Made {
    QString key;
    QImage  image;  // null for a file that can't be read
    qreal   ratio = 1.0;
  };
  /// Decodes what is wanted until nothing is, the latest first, a batch at a time; on the decoder
  void drain();
  /// Keeps what a batch made; on the UI thread
  void take(std::vector<Made> made);

  QCache<QString, QPixmap> m_kept;              // by key; its cost in KiB
  QSet<QString>            m_unreadable;        // keys of files that couldn't be read
  QSet<QString>            m_pending;           // keys asked for and not yet made (the UI thread's)
  std::mutex               m_mutex;             // guards m_wanted and m_draining
  std::vector<Wanted>      m_wanted;            // the oldest first
  bool                     m_draining = false;  // a drain() is posted or running
  std::atomic<bool>        m_stopping{false};
  core::Worker             m_decoder;  // last: its job reads the rest
};

}  // namespace fv::app
