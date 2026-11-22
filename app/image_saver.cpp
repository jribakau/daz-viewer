#include "app/image_saver.hpp"

#include "app/notices.hpp"
#include "engine/io/image_write.hpp"
#include "engine/render/viewport.hpp"

#include <nvutils/logger.hpp>

#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMainWindow>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStringList>

#include <filesystem>
#include <optional>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys for the folder and the format last saved in
constexpr char kFolderKey[] = "saveImage/folder";
constexpr char kFormatKey[] = "saveImage/format";
// How long a notice says that a picture was saved: long enough to read its path
constexpr auto kSavedNote = std::chrono::seconds(10);

// The formats the dialog offers, the first the default
struct FileType {
  io::ImageFileFormat format;
  const char*         key;     ///< in the settings (kFormatKey), and the extension a name without one gets
  const char*         filter;  ///< the dialog's
};
constexpr FileType kFileTypes[] = {
    {io::ImageFileFormat::Png, "png", QT_TRANSLATE_NOOP("fv::app::ImageSaver", "PNG image (*.png)")},
    {io::ImageFileFormat::Jpeg, "jpg", QT_TRANSLATE_NOOP("fv::app::ImageSaver", "JPEG image (*.jpg *.jpeg)")},
    {io::ImageFileFormat::Exr, "exr", QT_TRANSLATE_NOOP("fv::app::ImageSaver", "OpenEXR image, linear HDR (*.exr)")},
};

}  // namespace

render::CaptureKind captureKindOf(io::ImageFileFormat format) {
  return format == io::ImageFileFormat::Exr ? render::CaptureKind::Linear : render::CaptureKind::Developed;
}

std::string writeCapture(const std::filesystem::path& path, io::ImageFileFormat format, const render::Capture& capture) {
  if(!capture.error.empty())
    return "the picture couldn't be read back: " + capture.error;
  const io::EncodedImage encoded =
      format == io::ImageFileFormat::Exr ?
          io::encodeExr({.width = capture.width, .height = capture.height, .pixels = render::linearRgb(capture)}) :
          io::encodeImage({.width = capture.width, .height = capture.height, .pixels = render::developedRgb8(capture)}, format);
  if(!encoded.ok())
    return encoded.error;
  return io::writeImageFile(path, encoded.bytes);
}

ImageSaver::ImageSaver(QMainWindow& window, render::Viewport& viewport)
    : QObject(&window)
    , m_window(window)
    , m_viewport(viewport) {}

void ImageSaver::saveDialog() {
  QSettings     settings;
  const QString folder =
      settings.value(kFolderKey, QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
  const QString   savedKey = settings.value(kFormatKey).toString();
  const FileType* chosen   = &kFileTypes[0];
  QStringList     filters;
  for(const FileType& type : kFileTypes) {
    filters << tr(type.filter);
    if(savedKey == QLatin1String(type.key))
      chosen = &type;
  }
  // named for when it was made, so that one save never stands in for the last by accident
  const QString name = tr("Render %1.%2").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd hh.mm.ss"), chosen->key);
  QString filter = tr(chosen->filter);
  QString path =
      QFileDialog::getSaveFileName(&m_window, tr("Save Image"), QDir(folder).filePath(name), filters.join(";;"), &filter);
  if(path.isEmpty())
    return;
  // the filter chosen gives a name of no format of ours its extension
  for(const FileType& type : kFileTypes)
    if(filter == tr(type.filter))
      chosen = &type;
  if(const std::optional<io::ImageFileFormat> named = io::imageFileFormatOf(path.toStdWString())) {
    for(const FileType& type : kFileTypes)
      if(type.format == *named)
        chosen = &type;
  } else
    path += QLatin1Char('.') + QLatin1String(chosen->key);
  settings.setValue(kFolderKey, QFileInfo(path).absolutePath());
  settings.setValue(kFormatKey, QLatin1String(chosen->key));
  save(path);
}

void ImageSaver::save(const QString& path) {
  const std::filesystem::path              file   = path.toStdWString();
  const std::optional<io::ImageFileFormat> format = io::imageFileFormatOf(file);
  if(!format) {
    report({.path = path, .error = "its name doesn't end in .png, .jpg or .exr"});
    return;
  }
  if(!m_viewport.running() || !m_viewport.failure().empty()) {
    report({.path = path, .error = "the viewport isn't drawing"});
    return;
  }
  if(!m_unattended)
    m_window.statusBar()->showMessage(tr("Saving %1…").arg(QDir::toNativeSeparators(path)));
  // the picture comes back on the render thread, goes on to the writer's, and what came of it to the UI's
  m_viewport.capture(captureKindOf(*format), [this, path, file, fileFormat = *format](render::Capture capture) {
    m_writer.post([this, path, file, fileFormat, read = std::move(capture)] {
      const Outcome outcome{.path       = path,
                            .error      = writeCapture(file, fileFormat, read),
                            .width      = read.width,
                            .height     = read.height,
                            .samples    = read.samples,
                            .maxSamples = read.maxSamples};
      QMetaObject::invokeMethod(this, [this, outcome] { report(outcome); }, Qt::QueuedConnection);
    });
  });
}

void ImageSaver::report(const Outcome& outcome) {
  const QString path = QDir::toNativeSeparators(outcome.path);
  if(!outcome.error.empty()) {
    const QString text = tr("%1 couldn't be saved: %2.").arg(path, QString::fromStdString(outcome.error));
    if(m_unattended)
      LOGE("Save Image: %s\n", text.toStdString().c_str());
    else {
      m_window.statusBar()->clearMessage();
      notify(m_window, text, NoticeKind::Error);
    }
    emit finished(false);
    return;
  }
  QString text = tr("Saved %1 (%2 × %3)").arg(path).arg(outcome.width).arg(outcome.height);
  // a picture taken before its still was done, as the old app's export said
  if(outcome.samples == 0)
    text += tr(", drawn while the view moved");
  else if(outcome.samples < outcome.maxSamples)
    text += tr(", before the still was done: %1 of its %2 samples").arg(outcome.samples).arg(outcome.maxSamples);
  if(m_unattended)
    LOGI("Save Image: %s\n", text.toStdString().c_str());
  else {
    m_window.statusBar()->clearMessage();
    notify(m_window, text, NoticeKind::Info, kSavedNote);
  }
  emit finished(true);
}

}  // namespace fv::app
